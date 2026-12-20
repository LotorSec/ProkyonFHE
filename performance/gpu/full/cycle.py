"""Match the release clock. Measure every plaintext output error separately."""
import os,sys,json,hashlib,tempfile,subprocess
from pathlib import Path
from statistics import median
work=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(work/'base'))
from measure import run,p,np
def go(x,truth,coefs,arm,count):
    cfg,threads=arm.split('-')
    env={k:v for k,v in os.environ.items() if not k.startswith(('VR_','OMP_'))}
    env.update(VR_FULL_COUNT=str(count),VR_POINT='1',VR_CONCURRENT='1',OMP_NUM_THREADS=threads,
               VR_OWNER_THREADS=threads,OMP_PROC_BIND='close',OMP_PLACES='cores',OMP_WAIT_POLICY='PASSIVE',OPENBLAS_NUM_THREADS='1')
    with tempfile.TemporaryDirectory() as d:
        for name,a in zip(('input','truth','coefs'),(x,truth,coefs)):
            a.astype('<f8').tofile(Path(d)/name)
        b=work/'full'/('compiled-'+cfg)/'cycle'
        out=json.loads(subprocess.check_output([b,'32768',d,work/cfg/'gpu.cubin','1'],env=env))
    if (out['switches']!=60 or out['words_per_pair']!=4718592 or
        out['arch']!=80 or out['threads']!=int(threads) or
        out['nodes']!=([315,137] if cfg=='base' else [240,92]) or
        not (0<=out['cycle_peak']<1e-6 and 0<=out['cycle_sum_error']<1e-6)):
        raise ValueError('Invalid workload or output')
    for k in ('prepare','decode','transfer_eval','total','checked'):
        data=out['cycle_'+k+'_ms']
        if len(data)!=count or not all(0<t<10000 for t in data):raise ValueError(k)
    return out
def main():
    path=Path(sys.argv[1])
    start,n,count=map(int,sys.argv[2:5]);arms=sys.argv[5:]
    coefs=np.concatenate(run.coefficients())
    with path.open('x') as f:
        for i in range(n):
            seed=start+i
            x=run.batch(seed,32768)
            truth=np.stack([p.softmax_float64(x),p.layernorm_float64(x)])
            order=arms[i%len(arms):]+arms[:i%len(arms)]
            if i//len(arms)%2: order=order[::-1]
            for arm in order:
                r=go(x,truth,coefs,arm,count)
                print(json.dumps(dict(seed=seed,input_hash=hashlib.sha256(x.tobytes()).hexdigest(),arm=arm,r=r),allow_nan=False),file=f,flush=True)
                print(seed,arm,*(round(median(r['cycle_'+k+'_ms']),3) for k in ('prepare','transfer_eval','decode','total','checked')),round(r['cycle_peak']*1e9,1),flush=True)
if __name__=='__main__': main()
