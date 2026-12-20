#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
p=${1:-build/deps}
flags=()
libs=()
if [[ ${2:-gpu} = gpu ]]; then
    nvcc -std=c++17 --cubin -O3 -arch=sm_${ARCH:-80} pg7.cu -o pg7.cubin
    flags+=(-DVR_CUDA -I"${CUDA_HOME:-/usr/local/cuda}/include")
    libs+=(-l:libcuda.so.1)
fi
if grep -q '^#define SEAL_USE_ZSTD' "$p/include/SEAL-4.1/seal/util/config.h"; then libs+=(-lzstd); fi
g++ -std=c++17 -O3 -DNDEBUG -march=native -I"$p/include/SEAL-4.1" -I"$p/include" -I"$p/include/cpu_features" "${flags[@]}" -fopenmp active.cpp -o active -L"$p/lib" -lseal-4.1 -lhexl -lcpu_features -ldl "${libs[@]}"
