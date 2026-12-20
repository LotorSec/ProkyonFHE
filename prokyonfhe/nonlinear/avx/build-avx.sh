#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p bin
opt=(-O3 -std=c++17 -fopenmp -fno-fast-math -ffp-contract=off -fno-lto -Wall -Wextra -Wno-maybe-uninitialized -Wno-uninitialized)
g++ "${opt[@]}" -mavx2 -mfma -mno-avx512f -DWIDTH=256 -c kernels.cpp -o bin/avx2.o
g++ "${opt[@]}" -mavx512f -mfma -DWIDTH=512 -c kernels.cpp -o bin/avx512.o
g++ "${opt[@]}" -mavx512f -mfma -c bench.cpp -o bin/bench.o
g++ -fopenmp bin/bench.o bin/avx2.o bin/avx512.o -o bin/bench -lmvec -lm
python3 -B verify-isa.py >bin/isa.json
