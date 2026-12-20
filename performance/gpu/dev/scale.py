"""Paired worker sweep. Fixed row counts per request. One process and new key per trial."""
import json, os, random, subprocess
from pathlib import Path
from statistics import median
os.chdir(Path(__file__).resolve().parent)
trials=[]
order=[1,4,8,12,16,20,24,28,30]
rng=random.Random(41097)
os.environ.update(OMP_PROC_BIND="spread",OMP_PLACES="cores")
os.environ.pop("VR_CPU_WORKER",None)
with open('scale.ndjson','x') as sink:
    for block in range(3):
        rng.shuffle(order)
        for j,n in enumerate(order):
            for i in range(2):
                cpu=(block+i+j)%2
                env=dict(os.environ)
                if cpu:env['VR_CPU_WORKER']='1'
                r=json.loads(subprocess.check_output(['./active',str(n),'128'],env=env,timeout=125))
                assert r['passed'] and r['selections']==4096*n*128 and abs(r['selections']/r['seconds']/r['slots_per_second']-1)<1e-9
                r.update(mode='cpu' if cpu else 'gpu',block=block,sequence=len(trials))
                print(json.dumps(r),file=sink,flush=True)
                trials.append(r)
            print('Block',block,'lanes',n,'GPU then CPU in millions per second',*[round(next(d['slots_per_second']*1e-6 for d in trials[-2:] if d['mode']==mode),3) for mode in ('gpu','cpu')],flush=True)
with open('scale.json','x') as out:json.dump(trials,out)
