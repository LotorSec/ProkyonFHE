#!/usr/bin/env bash
# Supply the same installed SEAL/HEXL dependencies and production wrapper object used in the release comparison.
set -euo pipefail
prefix=$(realpath "${1:?SEAL deps prefix required}")
wrapper=$(realpath "${2:?candidate wrapper object required}")
shift 2
extras=()
for obj in "$@";do extras+=("$(realpath "$obj")");done
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
c++ -std=c++17 -O3 -march=native -DNDEBUG -pthread -Wall -Wextra -DPROKYON_EQUIVALENCE_TEST_ONLY \
   -isystem "$prefix/include/SEAL-4.1" -isystem "$prefix/include" -isystem "$prefix/include/cpu_features" \
   -c "$here/fixture.cpp" -o fixture.o
libs=(-L"$prefix/lib" -lseal-4.1 -lhexl -lcpu_features -lzstd)
c++ -pthread fixture.o "${libs[@]}" -o stock
c++ -pthread fixture.o "$wrapper" "${extras[@]}" -Wl,--wrap=blake2xb "${libs[@]}" -o candidate
for arm in stock candidate; do
  objdump -Cd "$arm" > "$arm.asm"
  ./"$arm" "$arm-results"
done
sha256sum "$here/fixture.cpp" "$prefix/lib/libseal-4.1.a" "$wrapper" "${extras[@]}" | awk '{n=split($2,p,"/");print $1,p[n]}'
python3 -B "$here/verify.py"
