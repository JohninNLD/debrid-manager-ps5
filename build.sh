#!/usr/bin/env bash
# Builds Debrid Manager for PS5.
#
#   ./build.sh host      Linux build for testing on the PC        -> build/host/debrid-manager
#   ./build.sh payload   PS5 payload for elfldr (port 9021)       -> build/debrid-manager.elf
#   ./build.sh package   payload + README in a zip               -> build/debrid-manager-<version>.zip
#   ./build.sh all       all of the above
#
# Toolchains are used where they are (read-only, not copied into this repo):
#   PS5_PAYLOAD_SDK  payload SDK with curl/OpenSSL  (default ../deps/ps5-sdk-full)
#   PS5_DEPS         the deps folder                (default ../deps)
#   PS5_HOMEBREW     libcurl/OpenSSL for the payload (default $PS5_PAYLOAD_SDK/target/user/homebrew)
#   CA_BUNDLE        CA certificates to embed       (default /etc/ssl/certs/ca-certificates.crt, else /etc/ssl/cert.pem)
#   HOST_CURL        libcurl prefix for the host build (default: linuxbrew's or Homebrew's, else the system's)
#   HOST_ARCHIVE     libarchive prefix for the host build (same defaults)
#   HOST_OPENSSL     OpenSSL prefix for the host build (same defaults)
#   PREMIUMIZE_CLIENT_ID   this app's Premiumize OAuth client ID for its sign-in (else PREMIUMIZE_CLIENT_ID in
#                    .env or ../PS5VR/.env); only the client ID is used
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
deps=${PS5_DEPS:-$(cd -- "$here/.." && pwd)/deps}
sdk=${PS5_PAYLOAD_SDK:-$deps/ps5-sdk-full}
if [[ -n ${CA_BUNDLE:-} ]]; then
    ca=$CA_BUNDLE
elif [[ -f /etc/ssl/certs/ca-certificates.crt ]]; then
    ca=/etc/ssl/certs/ca-certificates.crt
else
    ca=/etc/ssl/cert.pem
fi
out=$here/build
version=$(sed -n 's/^#define APP_VERSION "\(.*\)"/\1/p' "$here/src/app.h")

# Premiumize's sign-in needs this app's OAuth client ID (not the client secret, which is never used here):
# PREMIUMIZE_CLIENT_ID in the environment, or else the project .env or ../PS5VR/.env. It is a build setting,
# not part of the repository. Without it Premiumize cannot be signed in to (the other services are not affected).
pm_id=${PREMIUMIZE_CLIENT_ID:-${DEBRID_PM_CLIENT_ID:-}}
if [[ -z $pm_id ]]; then
    for pm_env in "$here/.env" "$here/../PS5VR/.env"; do
        [[ -f $pm_env ]] || continue
        # Parse one public setting as data. Never source .env or load its client secret into the build environment.
        pm_id=$(python3 -I - "$pm_env" <<'PYCONFIG'
from pathlib import Path
import re, shlex, sys
with Path(sys.argv[1]).open(encoding="utf-8-sig") as config:
    for line in config:
        match = re.match(r"^\s*(?:export\s+)?PREMIUMIZE_CLIENT_ID\s*=\s*(.*)$", line)
        if not match:
            continue
        values = shlex.split(match.group(1), comments=True, posix=True)
        if not values:
            break
        if len(values) != 1 or not re.fullmatch(r"[A-Za-z0-9_-]+", values[0]):
            raise SystemExit("invalid Premiumize client ID in build configuration")
        print(values[0])
        break
PYCONFIG
)
        [[ -z $pm_id ]] || break
    done
fi
pm_define=(-DPM_CLIENT_ID="\"$pm_id\"")
[[ -n $pm_id ]] || echo "warning: no Premiumize client ID (PREMIUMIZE_CLIENT_ID, .env or ../PS5VR/.env): Premiumize cannot be signed in to" >&2
srcs=("$here"/src/*.c) # and src/rar.cpp, built with the C++ compiler
warn=(-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -Wno-format-truncation -Wno-unknown-warning-option)

gen_assets() {
    mkdir -p "$out/gen"
    python3 -I "$here/tools/embed.py" "$here/web" "$ca" "$out/gen/assets.c"
}

build_host() {
    gen_assets
    local curl=${HOST_CURL:-}
    if [[ -z $curl ]]; then
        for candidate in /home/linuxbrew/.linuxbrew/opt/curl /opt/homebrew/opt/curl /usr/local/opt/curl; do
            if [[ -d $candidate ]]; then curl=$candidate; break; fi
        done
    fi
    local cflags=() ldflags=(-lcurl -lpthread)
    if [[ -n $curl && -d $curl ]]; then
        cflags+=(-I"$curl/include")
        ldflags=(-L"$curl/lib" -Wl,-rpath,"$curl/lib" -lcurl -lpthread)
    fi
    local la=${HOST_ARCHIVE:-}
    for candidate in /home/linuxbrew/.linuxbrew/opt/libarchive /opt/homebrew/opt/libarchive /usr/local/opt/libarchive; do
        [[ -n $la || ! -d $candidate ]] || la=$candidate
    done
    if [[ -n $la ]]; then
        cflags+=(-I"$la/include")
        ldflags+=(-L"$la/lib" -Wl,-rpath,"$la/lib")
    fi
    local ssl=${HOST_OPENSSL:-}
    for candidate in /home/linuxbrew/.linuxbrew/opt/openssl@3 /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3; do
        [[ -n $ssl || ! -d $candidate ]] || ssl=$candidate
    done
    if [[ -n $ssl ]]; then
        cflags+=(-I"$ssl/include")
        ldflags+=(-L"$ssl/lib" -Wl,-rpath,"$ssl/lib")
    fi
    mkdir -p "$out/host"
    # RAR support: src/rar.cpp and third_party/unrar are C++
    bash "$here/tools/build_unrar.sh" "$out/unrar-host" c++ ar
    c++ -O2 -g -std=c++17 -Wall -Wextra -c "$here/src/rar.cpp" -o "$out/host/rar.o"
    local objs=() src obj
    for src in "${srcs[@]}" "$out/gen/assets.c"; do
        obj=$out/host/$(basename "$src" .c).o
        cc -O2 -g "${warn[@]}" "${pm_define[@]}" -I"$here/src" "${cflags[@]}" -c "$src" -o "$obj"
        objs+=("$obj")
    done
    c++ "${objs[@]}" "$out/host/rar.o" "$out/unrar-host/libunrar.a" "${ldflags[@]}" -larchive -lcrypto -lz -o "$out/host/debrid-manager"
    echo "host: $out/host/debrid-manager"
}

build_payload() {
    gen_assets
    local hb=${PS5_HOMEBREW:-$sdk/target/user/homebrew}
    [[ -x $sdk/bin/prospero-clang && -x $sdk/bin/prospero-clang++ ]] || { echo "PS5 payload SDK compiler not found: $sdk/bin" >&2; return 1; }
    rm -f "$out/debrid-manager.elf"
    local ppath=$PATH # macOS: the SDK's clang wrapper needs Homebrew's LLVM 18 on PATH
    for llvm in /opt/homebrew/opt/llvm@18/bin /usr/local/opt/llvm@18/bin; do
        if [[ -d $llvm ]]; then ppath="$llvm:$ppath"; break; fi
    done
    # RAR support is C++ (src/rar.cpp, third_party/unrar); zip is the SDK's prebuilt libarchive.
    local llvm_ar
    llvm_ar=$(PATH=$ppath command -v llvm-ar)
    # The console's CPU is fixed (AMD Zen 2: AES, AVX2), and the SDK has no runtime CPU detection to link.
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk bash "$here/tools/build_unrar.sh" "$out/unrar-ps5" "$sdk/bin/prospero-clang++" "$llvm_ar" \
        '-D__builtin_cpu_supports(x)=1' -march=znver2
    mkdir -p "$out/obj-ps5"
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang++" -O2 -std=c++17 -Wall -Wextra -c "$here/src/rar.cpp" \
        -o "$out/obj-ps5/rar.o"
    local objs=() src obj
    for src in "${srcs[@]}" "$out/gen/assets.c"; do
        obj=$out/obj-ps5/$(basename "$src" .c).o
        PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang" -O2 "${warn[@]}" "${pm_define[@]}" -DCURL_STATICLIB \
            -I"$here/src" -I"$hb/include" -c "$src" -o "$obj"
        objs+=("$obj")
    done
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang++" "${objs[@]}" "$out/obj-ps5/rar.o" \
        "$out/unrar-ps5/libunrar.a" -L"$hb/lib" -larchive -lcurl -lpsl -lssl -lcrypto -llzma -lzstd -lbz2 -lz \
        -liconv -lpthread \
        -Wl,--no-as-needed -lSceNetCtl -lSceUserService -lSceSystemService -lSceAppInstUtil -Wl,--as-needed \
        -o "$out/debrid-manager.elf"
    PATH=$ppath "$sdk/bin/llvm-strip" --strip-debug "$out/debrid-manager.elf" 2>/dev/null || true
    echo "payload: $out/debrid-manager.elf ($(wc -c < "$out/debrid-manager.elf" | tr -d ' ') bytes)"
}

package() {
    [[ -f $out/debrid-manager.elf ]] || build_payload
    local pkg=$out/debrid-manager-$version
    rm -rf "$pkg" "$pkg.zip"
    mkdir -p "$pkg"
    cp "$out/debrid-manager.elf" "$pkg/"
    cp "$here/README.md" "$pkg/"
    (cd "$out" && python3 -I -m zipfile -c "debrid-manager-$version.zip" "debrid-manager-$version")
    echo "package: $pkg.zip"
}

case ${1:-all} in
host) build_host ;;
payload) build_payload ;;
package) package ;;
all) build_host; build_payload; package ;;
*) echo "usage: $0 host|payload|package|all" >&2; exit 2 ;;
esac
