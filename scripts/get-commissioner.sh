#!/bin/sh
# Builds OpenThread's own commissioner at a pinned commit, to test thread-share against code we didn't write.
# Needs git and uv (which brings CMake), and on Linux libreadline-dev. Takes a minute or two the first time.
set -eu
commit=41527be8ce2c4e3204fac517004d1878da39e1bf

cd "$(dirname "$0")/.."
target=$PWD/build/ot-commissioner
[ -x "$target/commissioner-cli" ] && [ "$(cat "$target/.commit" 2>/dev/null)" = "$commit" ] && exit 0

rm -rf "$target"
mkdir -p "$target"
log=$target/build.log
run() { "$@" >>"$log" 2>&1 || { tail -30 "$log" >&2; echo "failed: $* (see $log)" >&2; exit 1; }; }

echo "Building OpenThread's commissioner (first time only)..."
run git clone --filter=blob:none https://github.com/openthread/ot-commissioner.git "$target/source"
cd "$target/source"
run git checkout "$commit"
run git submodule update --init --recursive --depth 1 --jobs 8
run uv tool run --from cmake cmake -S . -B ../out -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DOT_COMM_TEST=OFF -DOT_COMM_CCM=OFF -DMBEDTLS_FATAL_WARNINGS=OFF
run uv tool run --from cmake cmake --build ../out --parallel 6 --target commissioner-cli
cp "$(find ../out -name commissioner-cli -type f | head -1)" "$target/commissioner-cli"
echo "$commit" >"$target/.commit"
