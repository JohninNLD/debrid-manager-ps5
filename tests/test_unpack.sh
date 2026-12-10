#!/usr/bin/env bash
# Tests src/extract.c on real zip and rar files. The rar fixtures come from libarchive's own tests (BSD licence).
set -uo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/unpack-test.XXXXXX")
trap 'rm -rf "$work"' EXIT
la=${HOST_ARCHIVE:-}
for d in /home/linuxbrew/.linuxbrew/opt/libarchive /opt/homebrew/opt/libarchive /usr/local/opt/libarchive; do
    [[ -n $la || ! -d $d ]] || la=$d
done
ssl=${HOST_OPENSSL:-}
for d in /home/linuxbrew/.linuxbrew/opt/openssl@3 /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3; do
    [[ -n $ssl || ! -d $d ]] || ssl=$d
done
unrar=$here/build/unrar-host
"$BASH" "$here/tools/build_unrar.sh" "$unrar" c++ ar || exit 1
c++ -g -std=c++17 -Wall -Wextra -c "$here/src/rar.cpp" -o "$work/rar.o" || exit 1
for f in "$here/tests/unpack_cli.c" "$here/src/aeszip.c" "$here/src/extract.c" "$here/src/util.c" "$here/src/json.c"; do
    cc -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I"$here/src" ${la:+-I"$la/include"} \
        ${ssl:+-I"$ssl/include"} -c "$f" -o "$work/$(basename "$f" .c).o" || exit 1
done
c++ "$work"/*.o "$unrar/libunrar.a" ${la:+-L"$la/lib" -Wl,-rpath,"$la/lib"} -larchive ${ssl:+-L"$ssl/lib" -Wl,-rpath,"$ssl/lib"} -lcrypto -lz -lpthread -o "$work/unpack" || exit 1
fx=$here/tests/fixtures
fails=0
check() { local name=$1; shift; if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fails=$((fails + 1)); fi; }
case_dir() { rm -rf "$work/c"; mkdir -p "$work/c"; c=$work/c; }
run() { out=$("$work/unpack" "$@" 2>&1); rc=$?; }
size_of() { wc -c < "$1" 2>/dev/null | tr -d ' '; }
files_in() { (cd "$c" && find . -type f | LC_ALL=C sort | tr '\n' ' '); }
mkzip() { python3 -I - "$@" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
for spec in sys.argv[2:]:
    name, src = spec.split("=", 1)
    z.writestr(name, open(src, "rb").read() if src.startswith("/") else src)
PY
}

case_dir; cp "$fx"/old.part*.rar "$c/"
run "$c" old.part1.rar 1
check "rar, three parts (rc $rc $out)" test $rc -eq 0
check "rar, three parts: the file is whole" test "$(size_of "$c/LibarchiveAddingTest.html")" = 20111
check "rar, three parts: the parts are removed" test "$(files_in)" = "./LibarchiveAddingTest.html "

case_dir; cp "$fx/old.part1.rar" "$c/show.rar"; cp "$fx/old.part2.rar" "$c/show.r00"; cp "$fx/old.part3.rar" "$c/show.r01"
run "$c" show.r00 1
check "rar named .rar .r00 .r01 (rc $rc $out)" test "$(files_in)" = "./LibarchiveAddingTest.html "

case_dir; cp "$fx"/new.part*.rar "$c/"
run "$c" new.part03.rar 1
check "rar5, eight parts (rc $rc $out)" test $rc -eq 0
check "rar5, eight parts: both files, parts removed" test "$(files_in)" = \
    "./home/antek/temp/build/unrar5/libarchive/bin/bsdcat_test ./home/antek/temp/build/unrar5/libarchive/bin/bsdtar_test "
check "rar5, eight parts: first file whole" test "$(size_of "$c/home/antek/temp/build/unrar5/libarchive/bin/bsdcat_test")" = 144608

case_dir; cp "$fx"/old.part1.rar "$fx"/old.part3.rar "$c/"
run "$c" old.part1.rar 1
check "a missing part is named, nothing is removed ($out)" bash -c "[[ $rc == 5 && '$out' == *'part 2'* ]] && [[ -f $c/old.part1.rar && -f $c/old.part3.rar ]]"
check "a missing part leaves nothing behind" test "$(files_in)" = "./old.part1.rar ./old.part3.rar "

case_dir; cp "$fx/old.part1.rar" "$c/"
run "$c" old.part1.rar 1
check "only the first part: waits for the rest ($rc $out)" bash -c "[[ $rc == 5 && -f $c/old.part1.rar ]]"

# Passwords: rar (old and new format, hidden file names, split) and zip. All of these use "test".
for f in locked-rar4.rar locked-rar4-headers.rar locked-rar5.rar locked-rar5-headers.rar locked.zip locked-parts.part01.rar \
    locked-aes.zip locked-aes64.zip; do
    case_dir
    if [[ $f == locked-parts.* ]]; then cp "$fx"/locked-parts.part*.rar "$c/"; else cp "$fx/$f" "$c/"; fi
    run "$c" "$f" 1
    check "$f: asks for a password, keeps the archive ($out)" bash -c "[[ $rc == 4 && '$out' == *'needs a password'* && -f $c/$f ]]"
    export UNPACK_PASSWORD=nope; run "$c" "$f" 1
    check "$f: says the password is wrong ($rc $out)" bash -c "[[ $rc == 4 && '$out' == *'wrong password'* && -f $c/$f ]]"
    export UNPACK_PASSWORD=test; run "$c" "$f" 1
    check "$f: opens with the password ($rc $out)" bash -c "[[ $rc == 0 && ! -e $c/$f ]] && [[ -n \"\$(find $c -type f -size +0)\" ]]"
    unset UNPACK_PASSWORD
done

# AES with ZIP64 records: the contents byte for byte, deflated and stored.
case_dir; cp "$fx/locked-aes64.zip" "$c/"
UNPACK_PASSWORD=test run "$c" locked-aes64.zip 1
check "AES ZIP64: contents exact ($rc $out)" python3 -I -c "import sys; a=open(sys.argv[1]+'/folder/big.bin','rb').read(); \
b=open(sys.argv[1]+'/stored – ü.txt','rb').read(); sys.exit(not (a==bytes(i%251 for i in range(70000)) and b==b'stored text\n'*10))" "$c"

# A changed byte in the encrypted data is noticed.
case_dir; python3 -I -c "import sys; d=bytearray(open(sys.argv[1],'rb').read()); d[len(d)//4]^=1; open(sys.argv[2],'wb').write(d)" \
    "$fx/locked-aes64.zip" "$c/bent.zip"
UNPACK_PASSWORD=test run "$c" bent.zip 1
check "AES: damaged data is refused and the archive kept ($rc $out)" bash -c "[[ $rc != 0 && -f $c/bent.zip && ! -e $c/folder/big.bin ]]"

# A locked archive inside an open one: the whole job asks, then succeeds.
case_dir; mkzip "$c/outer-locked.zip" "inside/locked.zip=$fx/locked.zip" "note.txt=n"
run "$c" outer-locked.zip 1
check "a locked archive inside asks for the password ($rc $out)" bash -c "[[ $rc == 4 && -f $c/outer-locked.zip && ! -e $c/note.txt ]]"
UNPACK_PASSWORD=test run "$c" outer-locked.zip 1
check "and unpacks with it ($rc $out)" bash -c "[[ $rc == 0 && -f $c/note.txt && ! -e $c/outer-locked.zip ]]"

# A folder with a non-ASCII name, with no UTF-8 locale.
case_dir; mkdir "$c/Spiele – ü"; cp "$fx"/old.part*.rar "$c/Spiele – ü/"
LC_ALL=C run "$c/Spiele – ü" old.part1.rar 1
check "rar in a folder with a non-ASCII name ($rc $out)" test -f "$c/Spiele – ü/LibarchiveAddingTest.html"

# Three levels: a zip holding a zip holding a zip, in subfolders.
case_dir; printf 'GAME' > "$work/game.pkg"
mkzip "$work/deeper.zip" "disc/game.pkg=$work/game.pkg"
mkzip "$work/inner.zip" "more/deeper.zip=$work/deeper.zip"
mkzip "$c/outer.zip" "Release/CD1/inner.zip=$work/inner.zip" "Release/readme.txt=read me"
run "$c" outer.zip 1
check "nested archives are unpacked (rc $rc $out)" test $rc -eq 0
check "nested: results land in the download folder, archives gone" test "$(files_in)" = "./Release/readme.txt ./disc/game.pkg "

# Split rar files inside a zip's subfolder.
case_dir; mkzip "$c/wrap.zip" "Sub/x.part1.rar=$fx/old.part1.rar" "Sub/x.part2.rar=$fx/old.part2.rar" "Sub/x.part3.rar=$fx/old.part3.rar"
run "$c" wrap.zip 1
check "split rar inside a zip (rc $rc $out)" test "$(files_in)" = "./LibarchiveAddingTest.html "

case_dir; mkzip "$c/slip.zip" "../../escape.txt=x" "/abs/path.txt=y"
run "$c" slip.zip 1
check "entries cannot leave the folder (rc $rc)" bash -c "[[ ! -e $work/escape.txt && ! -e $c/../escape.txt && -f $c/escape.txt && -f $c/abs/path.txt ]]"

case_dir; mkzip "$c/names.zip" "Ünïcode – 名前.txt=hi"
run "$c" names.zip 1
check "names outside ASCII survive (rc $rc $out)" test -f "$c/Ünïcode – 名前.txt"

case_dir; echo mine > "$c/save.txt"; mkzip "$c/a.zip" "save.txt=theirs"
run "$c" a.zip 1
check "an existing file is never overwritten" bash -c "[[ \$(cat $c/save.txt) == mine && \$(cat '$c/save (2).txt') == theirs ]]"

case_dir; echo garbage > "$work/bad.zip"; mkzip "$c/b.zip" "x/bad.zip=$work/bad.zip" "ok.txt=fine"
run "$c" b.zip 1
check "a bad archive inside: the rest is unpacked, the download kept ($out)" bash -c "[[ $rc == 0 && -n '$out' && -f $c/ok.txt && -f $c/x/bad.zip && -f $c/b.zip ]]"

case_dir; mkzip "$c/k.zip" "k.txt=k"
run "$c" k.zip 0
check "archives are kept when asked" bash -c "[[ -f $c/k.zip && -f $c/k.txt ]]"

case_dir; cp "$fx"/old.part*.rar "$c/"
run "$c" old.part1.rar 1 1000
check "too little space: refused, nothing removed (rc $rc $out)" bash -c "[[ $rc == 2 && '$out' == *space* ]] && [[ -f $c/old.part1.rar ]]"

echo "$fails failure(s)"
exit "$fails"
