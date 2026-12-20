#!/usr/bin/env bash
# Run on a B300 only. A new result directory is required to repeat trials.
set -euo pipefail
cmd=${2:-smoke}
src=$(cd -- "$(dirname -- "$0")" && pwd)
cd -- "${1:?Choose the run directory emitted by prepare.py}"
export LC_ALL=C CHEDDAR_HOST7=1 CHEDDAR_THREADS=8 CHEDDAR_DECODE=fast
unset PYTHONOPTIMIZE
ulimit -c 0
nvidia-smi --query-gpu=name,compute_cap --format=csv | grep -q 'B300.*10\.3'
for feature in avx512f avx512dq; do grep -qw "$feature" /proc/cpuinfo; done
python3 -B "$src/verify.py" .
case "$cmd" in
  smoke)
    export CHEDDAR_DECODE=check
    tag=lift_smoke
    arms=$(python3 -Bc 'import json; print(",".join(json.load(open("arms.json"))))')
    opts=(--count 2 --rounds 1 --offset 27100)
    ;;
  screen)
    tag=lift_screen
    arms=$(python3 -Bc 'import json; print(",".join(json.load(open("arms.json"))))')
    opts=(--count 8 --rounds 4 --offset 36000)
    ;;
  full)
    tag=lift_full
    arms=baseline,both
    opts=(--count 64 --rounds 4 --offset 30000)
    ;;
  *)
    echo "Expected smoke, screen or full" >&2
    exit 2
    ;;
esac
if [[ $cmd != smoke ]]; then
  cmp -s build.sha256 lift_smoke.passed || { echo "Run smoke first on this build" >&2; exit 1; }
fi
python3 -Bu scoreB.py "$tag" arms.json --select "$arms" --reference baseline "${opts[@]}"
report=$(mktemp "./$tag-audit.XXXXXXXX.tmp")
trap 'rm -f -- "$report"' EXIT
python3 -B audit6.py . --tag "$tag" --csv "$tag-tables" > "$report"
mv -- "$report" "$tag-audit.json"
trap - EXIT
if [[ $cmd == smoke ]]; then
  python3 -B - <<'PY'
import json, re
from pathlib import Path
for arm in json.loads(Path("arms.json").read_text()):
    log = Path(f"lift_smoke_00_{arm}.log").read_text()
    verified = len(re.findall(r"ICRT5 verified slots=32768 primes=\d+ byte_equal=1", log))
    converted = len(re.findall(r"VR8_RANGE \d+ \d+", log))
    if not (verified >= 30 and 0 < converted <= 8*verified and "VR8_ENC 1" in log
            and log.count("EXACT11 SpecialFFT 32768") >= 30
            and log.count("EXACT11 SpecialIFFT 32768") >= 8):
        raise ValueError(f"Host conversion checks failed for {arm}")
with Path("lift_smoke.passed").open("xb") as output:
    output.write(Path("build.sha256").read_bytes())
PY
fi
printf 'Verified results in %s/%s-tables/summary.csv\n' "$PWD" "$tag"
