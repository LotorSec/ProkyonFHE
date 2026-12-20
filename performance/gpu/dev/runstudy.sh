#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export ARCH=${ARCH:-80} OMP_NUM_THREADS=8 OMP_PROC_BIND=close OPENBLAS_NUM_THREADS=1
p=${1:-build/deps}
bash compile.sh "$p"
nvcc -std=c++17 -O3 -arch=sm_$ARCH plain.cu -o plain
g++ -std=c++17 -O3 -march=native -fopenmp clear.cpp -o clear
bash active.sh "$p"
python3 -B scale.py
python3 -B study.py
python3 -B compare.py
