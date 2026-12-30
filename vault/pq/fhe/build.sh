#!/usr/bin/env bash
# Linux only. The same owner supports count (default) and --sum-u16.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
prefix=${SEAL_PREFIX:-"$PWD/../../build/engine/seal"}
mkdir -p build
export TMPDIR="$PWD/build"
libs=("$prefix/lib/libseal-4.1.a")
if grep -q '^#define SEAL_USE_INTEL_HEXL' "$prefix/include/SEAL-4.1/seal/util/config.h"; then
    libs+=("$prefix/lib/libhexl.a" "$prefix/lib/libcpu_features.a")
fi
g++ -std=c++17 -march=x86-64 -mtune=generic -O3 -DNDEBUG -Wall -Wextra -Wpedantic \
    -isystem "$prefix/include/SEAL-4.1" -isystem "$prefix/include" \
    sum.cpp "${libs[@]}" -lzstd -ldl -pthread -o build/count.tmp
printf '\1\0\377\377' | build/count.tmp --sum-u16 | grep '"sum":65536,' >/dev/null
printf '\1\0\1' | build/count.tmp | grep '"count":2,' >/dev/null
mv build/count.tmp build/count
g++ --version | head -1
sha256sum sum.cpp worker_channels.h "${libs[@]}" build/count
