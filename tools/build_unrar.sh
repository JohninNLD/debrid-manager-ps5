#!/usr/bin/env bash
# Builds third_party/unrar as a static library: tools/build_unrar.sh <out dir> <c++ compiler> <ar> [flags...]
# The sources are compiled as the RAR DLL (extraction only, no console output), multithreaded (RAR_SMP, as in
# UnRAR's own makefile: without it RAR5 unpacks on one core). Kept between builds.
set -euo pipefail
out=$1 cxx=$2 ar=$3
shift 3
flags=("$@")
src=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../third_party/unrar" && pwd)
mkdir -p "$out"
settings="$cxx ${flags[*]-} $(cat "${BASH_SOURCE[0]}")"
# built already, from these sources, with this compiler and these flags
if [[ -f $out/libunrar.a && -f $out/settings && $(<"$out/settings") == "$settings" &&
    -z $(find "$src" -newer "$out/libunrar.a" -print -quit) ]]; then exit 0; fi
# the file lists of UnRAR's own makefile (target "lib")
units=(rar strlist strfn pathfn smallfn global file filefn filcreat archive arcread unicode system crypt crc
    rawread encname resource match timefn rdwrfn consio options errhnd rarvm secpassword rijndael getbits sha1
    sha256 blake2s hash extinfo extract volume list find unpack headers threadpool rs16 cmddata ui largepage
    filestr scantree dll qopen)
objs=()
pids=()
for u in "${units[@]}"; do
    "$cxx" -O2 -std=c++17 -w -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -DRARDLL -DSILENT -DRAR_SMP ${flags[@]+"${flags[@]}"} -c "$src/$u.cpp" -o "$out/$u.o" &
    pids+=("$!")
    objs+=("$out/$u.o")
    if (( ${#pids[@]} == 8 )); then
        failed=0
        for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
        (( failed == 0 )) || exit 1
        pids=()
    fi
done
failed=0
for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
(( failed == 0 )) || exit 1
for o in "${objs[@]}"; do [[ -f $o ]] || { echo "unrar: $o was not built" >&2; exit 1; }; done
rm -f "$out/libunrar.a"
"$ar" rcs "$out/libunrar.a" "${objs[@]}"
printf '%s' "$settings" > "$out/settings"
