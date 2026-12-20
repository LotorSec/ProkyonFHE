#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
p=${1:-build/deps}
flags=()
libs=()
if [[ ${2:-gpu} = gpu ]];then
  arch=${ARCH:-80}
  nvcc --cubin --std=c++17 -arch=sm_$arch -O3 kernels.cu -o gpu.cubin
  flags+=(-DVR_CUDA -I"${CUDA_HOME:-/usr/local/cuda}/include")
  libs+=(-l:libcuda.so.1)
fi
if grep -q '^#define SEAL_USE_ZSTD' "$p/include/SEAL-4.1/seal/util/config.h";then libs+=(-lzstd);fi
python3 generate.py
g++ -std=c++17 -O3 -DNDEBUG -fopenmp -march=native -I"$p/include/SEAL-4.1" -I"$p/include" -I"$p/include/cpu_features" "${flags[@]}" main.cpp -o bench -L"$p/lib" -lseal-4.1 -lhexl -lcpu_features -ldl "${libs[@]}"
