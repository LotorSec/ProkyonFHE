#!/usr/bin/env bash
# Standalone A100 CKKS study. Use a clean copy for each host.
set -euo pipefail
cd "$(dirname "$0")"
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=8 OMP_PROC_BIND=close CMAKE_POLICY_VERSION_MINIMUM=3.5
export ARCH=${ARCH:-80} JOBS=${JOBS:-8}
export CUDA_HOME=${CUDA_HOME:-/usr/local/cuda}
unset VR_STAGED VR_SEPARATE VR_MATCHED VR_NORM_FIRST VR_UNFUSED VR_FRESH VR_PIN_END VR_SCREEN VR_POINT VR_CONCURRENT
if [[ ${1:-} == build ]]; then
    nvidia-smi --query-gpu=name,driver_version,compute_cap,memory.total,power.limit --format=csv
    nvcc --version |tail -2
    g++ --version |head -1
    python3 -c 'import numpy as np; print(np.__version__)'
    if [[ ! -f base/build/deps/lib/libseal-4.1.a ]];then bash base/build.sh >deps.log 2>&1; fi
    p="$PWD/base/build/deps"
    echo Building kernel controls
    bash base/compile.sh "$p"
    nvcc -std=c++17 -O3 -arch="sm_$ARCH" base/plain.cu -o base/plain
    bash dev/compile.sh "$p"
    mv dev/gpu.cubin dev/ref.cubin
    nvcc -std=c++17 -O3 -arch="sm_$ARCH" -DVR_RADIX4=1 --cubin dev/kernels.cu -o dev/gpu.cubin
    sha256sum dev/{bench,*.cubin} base/{bench,plain,*.cubin} >bins.sha256
    echo Build_complete
elif [[ ${1:-} == screen ]]; then
    export VR_POINT=1 VR_SCREEN="$PWD/dev/ref.cubin"
    python3 screen.py "${2:-3}"
elif [[ ${1:-} == smoke || ${1:-} == confirm ]]; then
    export VR_POINT=1 VR_CONCURRENT=${2:-0}
    python3 -B harness/pair_gpu.py base dev --mode "$1" --out "${3:-$1}.json"
else
    echo 'Expected build, screen, smoke or confirm' >&2; exit 1
fi
