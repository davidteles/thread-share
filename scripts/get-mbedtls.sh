#!/bin/sh
# Downloads the pinned Mbed TLS release and checks its fingerprint before unpacking it.
set -eu
version=3.6.8
sha256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b

cd "$(dirname "$0")/.."
target=third_party/mbedtls
[ "$(cat "$target/.version" 2>/dev/null)" = "$version" ] && exit 0

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL --retry 3 -o "$work/mbedtls.tar.bz2" \
    "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$version/mbedtls-$version.tar.bz2"
if command -v sha256sum >/dev/null; then sum="sha256sum"; else sum="shasum -a 256"; fi
echo "$sha256  $work/mbedtls.tar.bz2" | $sum -c - >/dev/null || { echo "Mbed TLS: wrong fingerprint" >&2; exit 1; }
tar -xjf "$work/mbedtls.tar.bz2" -C "$work"
rm -rf "$target"
mv "$work/mbedtls-$version" "$target"
echo "$version" >"$target/.version"
