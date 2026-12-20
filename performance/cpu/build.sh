#!/usr/bin/env bash
# Construct separate local release and candidate builds with matching dependencies.
set -euo pipefail
cd "$(dirname "$0")"
export OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
unset PYTHONOPTIMIZE
if [[ $# == 0 ]];then
    bash deps.sh deps-build
    dep=$PWD/deps-build
else
    dep=$(realpath "$1")
fi
export SELECTOR_SOURCE="$PWD/selector"
PREFIX="$dep/deps" SEAL_SOURCE="$dep/SEAL-4.1.2" bash selector/run.sh smoke "$PWD/control"
bash work1/build.sh control "$dep/deps"
bash vector/build.sh "$dep" control work1
bash bulk/build.sh "$dep" control
bash equivalence/check.sh "$dep/deps" vector/bin/parallel.o bulk/bin/grouped.o control/bin/fold.o
(cd run && bash build_clear.sh)
PYTHONPATH="$PWD/selector" CHECK_BINARY="$PWD/bulk/bin/packed_bulk" python3 -B work1/smoke_lane.py
mkdir -p fast/bin
cp bulk/bin/packed_bulk fast/bin/packed_owner
cp selector/{check_selector,selector}.py fast/
(cd fast && python3 -B check_selector.py)
python3 -B selector/selector.py --build fast selector/example.csv
sha256sum control/bin/packed_owner fast/bin/packed_owner run/bin/clear_timed
