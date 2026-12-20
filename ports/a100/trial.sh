#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export OMP_PROC_BIND=spread OMP_PLACES=cores
unset VR_CPU_WORKER
output=${1:-trial}
test ! -e "$output.ndjson"
for mode in gpu cpu cpu gpu gpu cpu; do
    if [[ $mode == cpu ]];then
        VR_CPU_WORKER=1 ./active 28 384
    else
        ./active 28 384
    fi
done > "$output.ndjson"
python3 - "$output" <<'PY'
import json,sys
data=[dict(d,mode=m) for d,m in zip(map(json.loads,open(sys.argv[1]+'.ndjson')),'gpu cpu cpu gpu gpu cpu'.split())]
assert len(data)==6 and all(d['passed'] for d in data)
json.dump(data,open(sys.argv[1]+'.json','x'))
for d in data:print(d['mode'], round(d['slots_per_second']/1e6,4),d['p50_us'])
PY
