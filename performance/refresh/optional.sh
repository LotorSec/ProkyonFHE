#!/usr/bin/env bash
# Additional matched scheduling comparisons. Run after execute.sh.
set -euo pipefail
cd "$(dirname "$0")"
ulimit -c 0
export CHEDDAR_HOST7=1 CHEDDAR_THREADS=8 CHEDDAR_DECODE=fast
python3 -B probe.py
python3 -Bu scoreB.py optionsrun options.json --select selected,twin1,twin2,lighter --reference selected --offset 49000 --count 8 --rounds 1
python3 -B audit6.py . --tag optionsrun >optionsrun.audit
