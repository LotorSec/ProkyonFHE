#!/usr/bin/env bash
set -euo pipefail
dep=$(realpath "${1:?SEAL dependency build root}")
rel=$(realpath "${2:?Release build path}")
lane=$(realpath "${3:?Reusable lane build path}")
cd "$(dirname "$0")"
mkdir -p bin
src="$dep/SEAL-4.1.2/native/src/seal/util"
python3 -B generate.py "$src" bin/parallel.c
gcc -I"$src" -std=c11 -O3 -Wall -Wextra -c bin/parallel.c -o bin/parallel.o
gcc -I"$src" -std=c11 -O2 -Wall -Wextra -c compare.c -o bin/compare.o
libs=(bin/parallel.o -Wl,--wrap=blake2xb -L"$dep/deps/lib" -lseal-4.1 -lhexl -lcpu_features -lzstd -pthread)
c++ bin/compare.o "${libs[@]}" -o bin/test_refills
bin/test_refills
c++ "$rel"/bin/{owner,fold,width}.o "${libs[@]}" -o bin/packed_vector
c++ "$lane/bin/lane.o" "$rel"/bin/{fold,width}.o "${libs[@]}" -o bin/packed_combined
