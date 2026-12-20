#!/usr/bin/env bash
# Recalculate from recorded measurements. Does not need CUDA or a GPU.
set -euo pipefail
cd "$(dirname "$0")"
export OPENBLAS_NUM_THREADS=1
unset PYTHONOPTIMIZE
sha256sum -c --quiet SHA256SUMS
echo 'File digests passed'
python3 -B gpu/verify_results.py
python3 -B gpu/verify_cycles.py
A100_SOURCE="$PWD/gpu/base" python3 -B gpu/harness/test_pair_gpu.py
python3 -B cpu/verify_saved.py
python3 -B refresh/report.py
python3 -B refresh/test_report.py
(cd gpu && tail -n 4 evidence/cycle-host.txt | sha256sum -c -)
python3 -B refresh/profile/test_profile.py
python3 -B refresh/next/check_split.py
python3 -B dashboard.py --check
echo 'All offline checks passed.'
