"""Independent launches with one or 28 simultaneous requests on the same host."""
import json,os,random,subprocess
from pathlib import Path
os.chdir(Path(__file__).resolve().parent)
os.environ.update(OMP_PROC_BIND="spread",OMP_PLACES="cores")
os.environ.pop("VR_CPU_WORKER",None)
rows=[]
rng=random.Random(9819)
with open("compare.ndjson","x") as log:
    for i in range(5):
        group=[(lane,worker)for lane in (1,28)for worker in ('cpu','gpu','plain')]
        rng.shuffle(group)
        for lane,mode in group:
            env=dict(os.environ)
            if mode=='cpu':env['VR_CPU_WORKER']='1'
            cmd=['./clear',str(lane),'2048'] if mode=='plain' else ['./active',str(lane),'160']
            r=json.loads(subprocess.check_output(cmd,env=env,timeout=130))
            if not r['passed']:raise RuntimeError(r)
            r.update(block=i,mode=mode,sequence=len(rows))
            print(json.dumps(r),file=log,flush=True);rows.append(r)
        print('finished block',i+1,flush=True)
with open('compare.json','x')as f:json.dump(rows,f)
