#!/usr/bin/env bash
# Capture new measurements in a clean working copy. No external upload.
set -euo pipefail
cd "$(dirname "$0")"
umask 077
set -o noclobber
for program in nvcc python3 g++; do command -v "$program" >/dev/null; done
prefix=${1:-build/deps}
test -d "$prefix/include/SEAL-4.1"
for f in source_hashes.json scale.ndjson study.ndjson compare.ndjson scale.json study.json compare.json holdout.json endurance.json cpu_long.json verified_path.json summary.json; do
  if [[ -e "$f" ]]; then printf 'Found %s. Start from a fresh working copy.\n' "$f" >&2; exit 1; fi
done
unset VR_CPU_WORKER VR_MATCHED VR_PIN_END VR_FRESH VR_STAGED VR_SEPARATE VR_NORM_FIRST
export ARCH=${ARCH:-80} OMP_NUM_THREADS=8 OMP_PROC_BIND=close OPENBLAS_NUM_THREADS=1
python3 -B - <<'PY'
import hashlib, json
from pathlib import Path
files = [f for folder in (Path('.'),Path('spread')) for f in folder.iterdir()
         if f.is_file() and f.suffix in {'.cu','.py','.inc','.sh','.cpp','.hpp','.txt'}
         and f.name not in {'main.cpp','circuit.inc','baseline.inc'}]
with open('source_hashes.json','x') as out:
    json.dump({str(f):hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(files)},out,indent=2)
PY
bash runstudy.sh "$prefix"
python3 -B holdout.py
(
  export OMP_PROC_BIND=spread OMP_PLACES=cores
  ./active 28 4096 > endurance.json
  VR_CPU_WORKER=1 ./active 28 4096 > cpu_long.json
)
VR_PIN_END=1 VR_FRESH=1 VR_MATCHED=1 python3 -B measure.py ./bench gpu.cubin --runs 8 --cases 3 --out verified_path.json
python3 -B analyze.py . >summary.json
printf 'New local measurements summarized in summary.json\n'
