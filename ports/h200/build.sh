#!/usr/bin/env bash
# Assemble the full-complex H200 implementation in a fresh scratch directory.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
work=${1:?Choose a new scratch directory}
export ARCH=90 JOBS=${JOBS:-8} LC_ALL=C
unset PYTHONOPTIMIZE VR5_REAL_ONLY
ulimit -c 0
nvidia-smi --query-gpu=name,compute_cap --format=csv | grep -q 'H200.*9\.0'
mkdir -m 700 -- "$work"
cp -R "$src/offline" "$src"/*.{py,cpp,cu,inc,json,sh,txt} "$work/"
cd "$work"
bash cheddar_build.sh
python3 -B cheddar_link.py
bash build_tuned.sh
bash build_next.sh
python3 -B cycle5.py
python3 -B cycle_link.py
test -x cheddar/build/cycle5
export CHEDDAR_THREADS=8 CHEDDAR_DECODE=check COMPLEX5=1
python3 -B cycle_trials.py smoke cheddar_arms.json --select swide --reference swide --count 2 --rounds 1 --offset 600
grep -q 'ICRT5 verified.*byte_equal=1' smoke_00_swide.log
echo 'H200 full-complex smoke check passed.'
