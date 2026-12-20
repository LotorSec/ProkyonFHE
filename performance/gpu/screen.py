import sys,os,tempfile,json,subprocess
from pathlib import Path
sys.path.insert(0,'dev')
from measure import run,p,np
exe=Path('dev/bench').resolve()
gpu=Path('dev/gpu.cubin').resolve()
print('Control | transform | transform+reduce | transform+point | combined | dual stream')
for i in range(int(sys.argv[1])):
    x=run.batch(882310+i,32768)
    with tempfile.TemporaryDirectory() as t:
        w=Path(t)
        x.astype('<f8').tofile(w/'input')
        np.concatenate(run.coefficients()).astype('<f8').tofile(w/'coefs')
        raw=json.loads(subprocess.check_output([exe,'32768',w,gpu,'1']))
        raw['max_abs']=[float(np.max(np.abs(np.fromfile(w/k,'<f8').reshape(32768,4)-f(x)))) for k,f in zip(['softmax','layernorm'],[p.softmax_float64,p.layernorm_float64])]
        if not all(0<=u<1e-6 for u in raw['max_abs']) or raw['switches']!=60:raise RuntimeError('incorrect')
        a=np.asarray(raw['screen_ms'])
        if a.shape!=(36,6) or not (np.isfinite(a) & (a>0)).all():raise RuntimeError('invalid data')
        print(i,raw['device'],raw['screen_nodes'],max(raw['max_abs']),np.round(np.median(a,axis=0),4),flush=True)
        with open('screen.ndjson','a') as f:print(json.dumps(raw,allow_nan=False),file=f)
