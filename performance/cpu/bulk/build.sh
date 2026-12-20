#!/usr/bin/env bash
set -euo pipefail
dep=$(realpath "${1:?Dependency build folder}")
rel=$(realpath "${2:?Release output folder}")
cd "$(dirname "$0")"
mkdir -p bin
python3 -B schedule.py "$rel/bin"
p=$dep/deps
flags=(-std=c++17 -march=native -mprefer-vector-width=512 -O3 -DNDEBUG -Wall -Wextra -pthread -isystem "$p/include/SEAL-4.1" -isystem "$p/include" -isystem "$p/include/cpu_features")
libs=(-L"$p/lib" -lseal-4.1 -lhexl -lcpu_features -lzstd -pthread)
c++ "${flags[@]}" bin/check.cpp "${libs[@]}" -o bin/check
bin/check
c++ "${flags[@]}" -c bin/grouped.cpp -o bin/grouped.o
c++ ../work1/bin/lane.o "$rel/bin/fold.o" bin/grouped.o ../vector/bin/parallel.o -Wl,--wrap=blake2xb "${libs[@]}" -o bin/packed_bulk
