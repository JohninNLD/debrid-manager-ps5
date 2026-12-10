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
#   PREMIUMIZE_CLIENT_ID   this app's Premiumize OAuth client ID for its sign-in (else PREMIUMIZE_CLIENT_ID in
#                    ../PS5VR/.env); only the client ID is used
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
# PREMIUMIZE_CLIENT_ID in the environment, or else PREMIUMIZE_CLIENT_ID in ../PS5VR/.env. It is a build setting,
# not part of the repository. Without it Premiumize cannot be signed in to (the other services are not affected).
pm_id=${PREMIUMIZE_CLIENT_ID:-${DEBRID_PM_CLIENT_ID:-}}
if [[ -z $pm_id && -f $here/../PS5VR/.env ]]; then
    pm_id=$(sed -n 's/^[[:space:]]*PREMIUMIZE_CLIENT_ID[[:space:]]*=[[:space:]]*//p' "$here/../PS5VR/.env" | head -n 1)
    pm_id=$(printf '%s' "$pm_id" | tr -d -c 'A-Za-z0-9_-') # drop a quote, spaces or a CR around it
fi
pm_define=(-DPM_CLIENT_ID="\"$pm_id\"")
[[ -n $pm_id ]] || echo "warning: no Premiumize client ID (PREMIUMIZE_CLIENT_ID or ../PS5VR/.env): Premiumize cannot be signed in to" >&2
srcs=("$here"/src/*.c)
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
    mkdir -p "$out/host"
    cc -O2 -g "${warn[@]}" "${pm_define[@]}" -I"$here/src" "${cflags[@]}" "${srcs[@]}" "$out/gen/assets.c" \
        "${ldflags[@]}" -o "$out/host/debrid-manager"
    echo "host: $out/host/debrid-manager"
}

build_payload() {
    gen_assets
    local hb=${PS5_HOMEBREW:-$sdk/target/user/homebrew}
    local ppath=$PATH # macOS: the SDK's clang wrapper needs Homebrew's LLVM 18 on PATH
    for llvm in /opt/homebrew/opt/llvm@18/bin /usr/local/opt/llvm@18/bin; do
        if [[ -d $llvm ]]; then ppath="$llvm:$ppath"; break; fi
    done
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang" -O2 "${warn[@]}" "${pm_define[@]}" -DCURL_STATICLIB -I"$here/src" -I"$hb/include" \
        "${srcs[@]}" "$out/gen/assets.c" -L"$hb/lib" -lcurl -lpsl -lssl -lcrypto -lzstd -lz -lpthread \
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
all) build_host && build_payload && package ;;
*) echo "usage: $0 host|payload|package|all" >&2; exit 2 ;;
esac
