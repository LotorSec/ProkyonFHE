#!/usr/bin/env bash
# Use the same fold and width objects as the release.
set -euo pipefail
release=$(realpath "${1:?selector smoke output}")
prefix=$(realpath "${2:?dependencies prefix}")
cd "$(dirname "$0")"
mkdir -p bin
python3 -B lanes.py "$release/bin/owner.cpp" bin/lane.cpp
opt=(-std=c++17 -O3 -march=native -DNDEBUG -pthread -Wall -Wextra
     -isystem "$prefix/include/SEAL-4.1" -isystem "$prefix/include" -isystem "$prefix/include/cpu_features")
libs=(-L"$prefix/lib" -lseal-4.1 -lhexl -lcpu_features -lzstd)
c++ "${opt[@]}" -I"$release" -I"${SELECTOR_SOURCE:-../selector}" -c bin/lane.cpp -o bin/lane.o
c++ "${opt[@]}" bin/lane.o "$release"/bin/{fold,width}.o "${libs[@]}" -o bin/packed_lane
