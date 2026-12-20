#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0
export CHEDDAR_THREADS=8
CHEDDAR_DECODE=check N5=2 MODE5=1 WARM5=1 TIMING5=1 LD_LIBRARY_PATH="$PWD/scratch:${LD_LIBRARY_PATH:-}" bash cheddar_run.sh 35_stc_first >equal.log 2>&1
test "$(grep -c 'ICRT5 verified' equal.log)" = 15
export CHEDDAR_DECODE=fast
python3 -B cheddar_trials.py p2 cheddar_arms.json --select client,scratch,sreal,swide,srwide --reference client --count 12 --rounds 1 --offset 10
