#!/usr/bin/env bash
# Every run has its own sources, binaries, generated fixtures and evidence.
set -euo pipefail
if [[ $# != 2 || ( "$1" != smoke && "$1" != paired ) ]]; then
  echo "Usage: bash run.sh {smoke|paired} NEW_DIRECTORY" >&2
  exit 2
fi
mode=$1
work=$(realpath -m -- "$2")
if [[ -n "${PREFIX:-}" ]]; then PREFIX=$(realpath -- "$PREFIX"); fi
cd "$(dirname "$0")"
python3 -B - <<'PY'
import os, platform
from pathlib import Path
import numpy
if not __debug__:
    raise SystemExit("Unset PYTHONOPTIMIZE before running correctness checks.")
if platform.system() != "Linux" or platform.machine() != "x86_64":
    raise SystemExit("This benchmark requires Linux on x86-64.")
if not set(range(8)).issubset(os.sched_getaffinity(0)):
    raise SystemExit("Logical CPUs 0 through 7 must be available.")
flags = next(line for line in Path("/proc/cpuinfo").read_text().splitlines()
             if line.startswith("flags")).split()
missing = {"avx2", "fma", "avx512f", "avx512dq", "avx512ifma", "sse4_2"} - set(flags)
if missing:
    raise SystemExit("Unsupported CPU. Missing " + ", ".join(sorted(missing)))
PY
mkdir -m 700 -- "$work"
cp -- *.inc *.cpp *.hpp *.py deps.sh "$work/"
mkdir "$work/avx"
cp -- avx/*.{cpp,hpp,sh,py} "$work/avx/"
cd "$work"
if [[ -z "${PREFIX:-}" ]]; then
  bash deps.sh build
  PREFIX="$work/build/deps"
fi
test -d "$PREFIX/include/SEAL-4.1" || { echo "Missing SEAL headers under $PREFIX" >&2; exit 1; }
for tag in fine candidate; do
  g++ -DCOMPUTE_FILE="\"$tag.inc\"" -O3 -DNDEBUG -march=native -Wall -Wextra -fopenmp -std=c++17 \
    -I"$PREFIX/include/SEAL-4.1" -I"$PREFIX/include" -I"$PREFIX/include/cpu_features" \
    service.cpp -o "service_$tag" -L"$PREFIX/lib" -lseal-4.1 -lzstd -lhexl -lcpu_features -ldl
done
bash avx/build-avx.sh
export OMP_NUM_THREADS=8 OMP_PLACES='{0},{1},{2},{3},{4},{5},{6},{7}'
export OMP_PROC_BIND=close OMP_DYNAMIC=FALSE GOMP_SPINCOUNT=5000
export OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 VR_TRIPLES=1 VR_ROWS=2
unset VR_VERIFY_LN VR_RELIN VR_RESCALE VR_DYAD
ulimit -c 0
taskset -c 0-7 python3 -B benchmark.py "$mode"
echo "Results saved in $work/results"
