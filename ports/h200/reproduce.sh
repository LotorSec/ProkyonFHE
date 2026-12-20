#!/usr/bin/env bash
# Run from lab/ on one H200 in a clean build folder.
set -euo pipefail
ulimit -c 0
export ARCH=90 JOBS=10
unset CHEDDAR_DECODE CHEDDAR_THREADS COMPLEX5
bash cheddar_build.sh
bash cheddar_stock.sh >stock.log 2>&1
nvcc -O3 -arch=sm_90 check_dpx5.cu -o check_dpx5
./check_dpx5 >arith.log
python3 -B cheddar_link.py
N5=3 INPUT5=1 bash cheddar_run.sh 35 >smoke.log 2>&1
bash build_tuned.sh
python3 -B cheddar_trials.py pilot cheddar_arms.json --select stock,tuned,pair,tile2 --count 10 --rounds 1
bash build_next.sh
bash stage2.sh
bash build_control.sh
export CHEDDAR_DECODE=fast CHEDDAR_THREADS=8
python3 -B cheddar_trials.py paired cheddar_arms.json --select stockfast,swide,srwide --reference stockfast --rounds 3 --count 32 --offset 64
python3 -B cycle5.py
python3 -B cycle_link.py
bash build_layout.sh
COMPLEX5=0 python3 -B cycle_trials.py layout5 cheddar_arms.json --select srwide,rst,rbs,rcs,rct,stockfast --reference srwide --rounds 1 --count 18 --offset 208
COMPLEX5=1 CHEDDAR_DECODE=fast CHEDDAR_THREADS=8 python3 -B cycle_trials.py truecx cheddar_arms.json --select stockfast,swide --reference stockfast --rounds 2 --count 24 --offset 260
export CHEDDAR_DECODE=fast CHEDDAR_THREADS=8 COMPLEX5=1
for preset in 35 40; do python3 -B cycle_trials.py level$preset cheddar_arms.json --select stockfast,swide --reference stockfast --rounds 1 --count 20 --offset 320 --preset $preset --input 1 >level$preset.out 2>&1; done
