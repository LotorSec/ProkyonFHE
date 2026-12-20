#!/usr/bin/env bash
# Exercise both workloads in a private temporary directory without CUDA.
set -euo pipefail
cd "$(dirname "$0")"
prefix=$(realpath "${1:-build/deps}")
test -d "$prefix/include/SEAL-4.1"
umask 077
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
cp -- *.py *.sh *.cpp *.cu *.inc *.hpp "$scratch/"
cp -R -- spread "$scratch/"
cd "$scratch"
unset VR_CPU_WORKER VR_MATCHED VR_PIN_END VR_FRESH VR_STAGED VR_SEPARATE VR_NORM_FIRST
export OMP_NUM_THREADS=8 OMP_PROC_BIND=close OPENBLAS_NUM_THREADS=1
bash pg7.sh "$prefix" model
bash active.sh "$prefix" model
# A zero flag must request the GPU even in a CPU-only build.
for value in 0 broken; do
    if VR_CPU_WORKER="$value" ./active 1 4 > guard.json 2> guard.err; then
        echo "CPU-only worker accepted VR_CPU_WORKER=$value" >&2
        exit 1
    fi
done
VR_CPU_WORKER=1 ./active 2 8 | tee cpu.json
python3 -B - <<'PYCODE'
import json
from pathlib import Path
result = json.loads(Path("cpu.json").read_text())
if result.get("backend") != "cpu" or result.get("passed") is not True:
    raise SystemExit("CPU selector result missing backend or correctness check")
PYCODE
g++ -std=c++17 -O3 -march=native -fopenmp clear.cpp -o clear
./clear 2 8
bash compile.sh "$prefix" model
python3 -B measure.py ./bench - --runs 1 --cases 3 --out model.json
printf 'Passed CPU functional checks. No GPU timings were collected.\n'
