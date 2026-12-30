#!/usr/bin/env bash
# Build the separate stock SEAL circuit evaluator without changing the selector.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Usage: build.sh NEW_DIRECTORY [PREFIX]" >&2
    exit 2
fi
PREFIX=${2:-${PREFIX:-}}
mkdir -m 700 -- "$1"
out=$(realpath -- "$1")
if [[ -z "${PREFIX:-}" ]]; then
    bash "$src/../compute/deps.sh" "$out/build"
    PREFIX="$out/build/deps"
fi
p=$(realpath -- "$PREFIX")
test -f "$p/lib/libseal-4.1.a" || { echo "Missing SEAL under $p" >&2; exit 1; }
mkdir "$out/bin"
libs=("$p/lib/libseal-4.1.a")
if grep -q '^#define SEAL_USE_INTEL_HEXL' "$p/include/SEAL-4.1/seal/util/config.h"; then
    libs+=("$p/lib/libhexl.a" "$p/lib/libcpu_features.a")
fi
c++ -std=c++17 -march=x86-64 -mtune=generic -O3 -DNDEBUG -pthread -Wall -Wextra -Wpedantic \
    -isystem "$p/include/SEAL-4.1" -isystem "$p/include" -isystem "$p/include/cpu_features" \
    "$src/main.cpp" "${libs[@]}" -Wl,--as-needed -lzstd -ldl \
    -o "$out/bin/circuits"
(cd "$out" && sha256sum bin/circuits > executables.sha256)
