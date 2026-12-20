#!/usr/bin/env bash
set -euo pipefail
cd "${1:?Pass the build directory}"
ulimit -c 0
unset PYTHONOPTIMIZE
export LC_ALL=C CHEDDAR_HOST7=1 CHEDDAR_THREADS=8 CHEDDAR_DECODE=fast
sha256sum -c build.sha256
case "${2:-smoke}" in
  smoke)
    tag=smoke
    export CHEDDAR_DECODE=check
    options=(--select combined --reference combined --offset 27100 --count 2 --rounds 1)
    ;;
  full)
    tag=g12final
    options=(--select combo,combined --reference combo --offset 30000 --count 64 --rounds 4)
    ;;
  stress)
    tag=g13stress
    export CHEDDAR_THREADS=1
    options=(--select combined --reference combined --offset 32000 --count 128 --rounds 3)
    ;;
  *) echo "Expected smoke, full or stress" >&2; exit 2 ;;
esac
if [[ $tag != smoke ]];then test -e smoke.passed || { echo 'Run smoke first' >&2;exit 1; };fi
python3 -Bu scoreB.py "$tag" arms.json "${options[@]}"
# The auditor scans every *.json file here. Publish its output only on success.
report=$(mktemp "./$tag-audit.XXXXXXXX.tmp")
trap 'rm -f -- "$report"' EXIT
python3 -B audit6.py . --tag "$tag" --csv "$tag-tables" > "$report"
mv -- "$report" "$tag-audit.json"
trap - EXIT
if [[ $tag == smoke ]];then
    python3 -B - <<'PY'
from pathlib import Path
import re
s=Path("smoke_00_combined.log").read_text()
verified=len(re.findall(r'ICRT5 verified slots=32768 primes=\d+ byte_equal=1',s))
converted=len(re.findall(r'VR8_RANGE \d+ \d+',s))
assert verified>=30 and 0<converted<=8*verified and s.count('VR8_ENC 1')>0
assert s.count('EXACT11 SpecialFFT 32768')>=30
assert s.count('EXACT11 SpecialIFFT 32768')>=8
Path('smoke.passed').touch(exist_ok=False)
PY
fi
printf 'Results in %s/%s-tables/summary.csv\n' "$PWD" "$tag"
