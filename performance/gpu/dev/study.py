"""Independent launches, each with a new key. Do not pool stress rows into timing samples."""
import hashlib,itertools,json,os,subprocess,sys,tempfile
from pathlib import Path
import numpy as np
import measure as m
from measure import p,run,stress
os.chdir(Path(__file__).resolve().parent)
N=32768

def fixtures():
    for seed in range(62120,62136):
        yield 'performance',seed,run.batch(seed,N),N
    g=np.linspace(-1,1,25)
    grid=np.stack(np.meshgrid(*([g]*4),indexing='ij'),axis=-1).reshape(-1,4)
    grid=grid[grid.var(axis=1)>=.25]
    for j in range(0,len(grid),N):
        a=grid[j:j+N]
        yield 'grid25',j,np.resize(a,(N,4)),len(a)
    for seed in range(91121,91125):
        yield 'floor',seed,stress.edge_rows(seed,N),N
    for seed in range(51121,51125):
        rng=np.random.default_rng(seed)
        # Exact dyadic boundary, four-way permutations and offset invariance.
        v=rng.integers(-512,513,(N,1))/1024.
        a=rng.permuted(v+np.array([-.5,-.5,.5,.5]),axis=1)
        yield 'exact_variance',seed,a,N
    for seed in range(3101,3105):
        rng=np.random.default_rng(seed)
        a=np.tile([-1.,-1.,1.,1.],(N,1))*(1-rng.uniform(0,.001,(N,4)))
        yield 'extremes',seed,rng.permuted(a,axis=1),N

    for column in range(4):
        for sign in (-1,1):
            a=np.full((N,4),-float(sign))
            a[:,column]=sign
            yield 'constant_outlier',2*column+(sign+1)//2,a,N

def evaluate(kind,seed,x,count):
    timed=kind=='performance'
    p.check_fixture(x)
    env=os.environ.copy()
    for k in ['VR_STAGED','VR_SEPARATE','VR_FRESH','VR_PIN_END','VR_MATCHED']:
        env.pop(k,None)
    if timed:env['VR_MATCHED']='1'
    with tempfile.TemporaryDirectory() as d:
        q=Path(d)
        x.astype('<f8').tofile(q/'input')
        np.concatenate(run.coefficients()).astype('<f8').tofile(q/'coefs')
        raw=json.loads(subprocess.check_output(['./bench',str(N),d,'gpu.cubin','2' if timed else '1'],env=env))
        assert raw['arch']>0 and raw['switches']==60 and raw['words_per_pair']==4718592
        vals=[np.fromfile(q/op,'<f8').reshape(N,4) for op in m.OPS]
        ref=[p.softmax_float64(x),p.layernorm_float64(x)]
        errors=[float(np.abs(a-b).max())for a,b in zip(vals,ref)]
        errors.append(float(np.abs(vals[0].sum(axis=1)-1).max()))
        if not np.all(np.isfinite(errors)):raise ValueError('nonfinite output')
        dct=dict(kind=kind,seed=seed,nonpadding_rows=count,input_sha256=m.sha(q/'input'),
                 max_abs=errors,passed=max(errors)<=1e-6,words_compared=raw['words_compared'])
        if timed:
            # One synchronized CPU timer for each pair. 1 us resolution in the archive.
            for k in ('matched_ms','cpu_ms','gpu_ms','pinned_pack_ms','with_transfer_ms'):
                dct[k[:-2]+'us']=np.rint(np.asarray(raw[k])*1000).astype(int).tolist()
            # Run the same matched plaintext GPU kernel for the same input.
            out=subprocess.check_output(['./plain'],input=x.T.astype('<f8').tobytes())
            n=2*x.nbytes
            samples=np.fromstring(out[:-n].decode('ascii'),sep=' ').reshape(11,3)
            answer=np.frombuffer(out[-n:],'<f8').reshape(2,4,N).transpose(0,2,1)
            assert np.max(abs(answer-np.stack(ref)))<3e-14 and np.all(samples>0)
            dct['plain_sync_ns']=np.rint(samples[:,2]*1000).astype(int).tolist()
        return dct

if __name__=='__main__':
    results=[]
    with open('study.ndjson','x') as f:
        for kind,seed,x,n in fixtures():
            d=evaluate(kind,seed,x,n)
            print(json.dumps(d,separators=(',',':')),file=f,flush=True);results.append(d)
            print(len(results),kind,seed,*(round(v*1e9,1) for v in d["max_abs"][:2]),d['passed'],flush=True)
    json.dump(results,open('study.json','x'))
    if not all(d['passed'] for d in results): raise SystemExit('accuracy gate failed')
