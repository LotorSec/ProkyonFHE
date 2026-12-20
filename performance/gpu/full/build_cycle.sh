#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"/..
p=${PREFIX:-$PWD/base/build/deps}
flags=(-DVR_CUDA -std=c++17 -O3 -DNDEBUG -fopenmp -march=native -I"$p/include/SEAL-4.1" -I"$p/include" -I"$p/include/cpu_features" -I"${CUDA_HOME:-/usr/local/cuda}/include")
libs=(-L"$p/lib" -lseal-4.1 -lhexl -lcpu_features -ldl -l:libcuda.so.1)
if grep -q '^#define SEAL_USE_ZSTD' "$p/include/SEAL-4.1/seal/util/config.h";then libs+=(-lzstd);fi
for b in base dev;do
    d="full/compiled-$b"
    mkdir -p "$d"
    cp "$b"/*.{cu,hpp,py,inc} "$d"
    cp -R "$b/spread" "$d/"
    cp full/{cycle,owner}.inc "$d/"
    sed -i '/if(getenv("VR_PIN_END"))/i#include "cycle.inc"' "$d/pinned.inc"
    python3 "$d/generate.py"
    extra=()
    if [[ $b == dev ]];then extra=(-DPROKYON_OPT);fi
    if [[ ${OFFLINE:-0} == 1 ]];then
      g++ "${flags[@]}" "${extra[@]}" -c "$d/main.cpp" -o "$d/cycle.o"
    else
      g++ "${flags[@]}" "${extra[@]}" "$d/main.cpp" -o "$d/cycle" "${libs[@]}"
      sha256sum "$d/cycle" "$b/gpu.cubin"
    fi
done
