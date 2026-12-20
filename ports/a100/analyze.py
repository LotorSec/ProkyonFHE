"""Rebuild the headline statistics and check each archived record. No GPU required."""
from pathlib import Path
import hashlib,json,sys
import numpy as np
root=Path(__file__).resolve().parent
base=Path(sys.argv[1]) if len(sys.argv)>1 else root/'data'
def read(k):
    return json.loads((base/(k+'.json')).read_text())
def stats(v):
    x=np.asarray(v,dtype=float)
    assert x.ndim==1 and len(x) and np.all(np.isfinite(x)) and np.all(x>0)
    return dict(n=len(x),min=float(x.min()),median=float(np.median(x)),p95=float(np.quantile(x,.95)),max=float(x.max()))
def rate(a):
    assert a['passed'] and abs(a['selections']/a['seconds']/a['slots_per_second']-1)<1e-8
    return a['slots_per_second']/1e6
def service(data):
    vals=list(map(rate,data))
    return dict(throughput=stats(vals),over10=sum(v>=10 for v in vals),
                selections=sum(d['selections'] for d in data),
                median_request_ms=float(np.median([d['p50_us']for d in data]))/1000)
def report():
    scale=read('scale')
    assert len(scale)==54
    for r in scale:
        assert r['lanes']*r['per_lane']*4096==r['selections']
    sweep={str(n):{m:service([r for r in scale if r['lanes']==n and r['mode']==m])for m in ('cpu','gpu')}for n in sorted({v['lanes']for v in scale})}
    for row in sweep.values():
        for c in row.values():assert c['throughput']['n']==3
    res=dict(sweep=sweep)
    long=read('endurance');cpu=read('cpu_long')
    assert long['selections']==cpu['selections']==469762048
    res['long_ratio']=rate(long)/rate(cpu)
    res['long']={'gpu':long,'cpu':cpu}
    results=read('compare')
    assert len(results)==30
    res['compare']={}
    for n in [1,28]:
        trials={m:[d for d in results if d['lanes']==n and d['mode']==m]for m in ['gpu','cpu','plain']}
        assert all(len(v)==5 for v in trials.values())
        sub={m:service(trials[m])for m in ('gpu','cpu')}
        for gen in ('generated','prepared'):
            sub[gen]=service([d[gen]for d in trials['plain']])
            sub[gen+'_over_gpu']=sub[gen]['throughput']['median']/sub['gpu']['throughput']['median']
        res['compare'][str(n)]=sub
    d=read('study')
    assert len(d)==43
    assert all(r['passed'] and max(r['max_abs'])<=1e-6 and r['words_compared']>=4718592 for r in d)
    rows=[v for v in d if v['kind']=='performance']
    assert len(rows)==16
    # Paired trials are ordered [staged, two-pass, gathered]. One pair per synchronization.
    tm=np.array([r['matched_us']for r in rows])/1000.
    assert tm.shape==(16,36,3)
    pt=np.array([r['plain_sync_ns']for r in rows])/1e6
    assert pt.shape==(16,11)
    g=np.median(tm[:,:,2],axis=1);p=np.median(pt,axis=1)
    c=np.array([r['cpu_us']for r in rows]).sum(axis=2)/1000.
    gpu=np.array([r['gpu_us']for r in rows]).sum(axis=2)/1000.
    res['accuracy']=dict(batches=len(d),computed_rows=len(d)*32768,
        rows_excluding_padding=sum(r['nonpadding_rows']for r in d),words_compared=sum(r['words_compared']for r in d),
        max_abs=np.max([r['max_abs']for r in d],axis=0).tolist(),
        groups={k:dict(rows=sum(r['nonpadding_rows']for r in d if r['kind']==k),
                       max_abs=np.max([r['max_abs']for r in d if r['kind']==k],axis=0).tolist())for k in sorted({r['kind']for r in d})})
    res['timings']={k:stats(tm[:,:,i].ravel())for i,k in enumerate(['staged','two_pass','gathered'])}
    res['timings'].update(dict(plain_ms=stats(p),key_ms=stats(g),cpu_ms=stats(c.ravel()),separate_sync_ms=stats(gpu.ravel()),
        slowdown=stats(g/p),key_speedup=stats(np.median(c,axis=1)/g),
        staged_over_fused=stats(tm[:,:,0].ravel()/tm[:,:,2].ravel()),
        fusions_won=int((tm[:,:,2]<tm[:,:,0]).sum()),
        pinned_pack_ms=stats(np.array([r['pinned_pack_us']for r in rows]).ravel()/1000),
        pageable_ms=stats(np.array([r['with_transfer_us']for r in rows]).ravel()/1000)))
    h=read("holdout")
    assert len(h)==12 and all(v["passed"] and max(v["max_abs"])<=1e-6 for v in h)
    res["holdout"]=dict(batches=len(h),rows=sum(v["nonpadding_rows"]for v in h),max_abs=np.max([r["max_abs"]for r in h],axis=0).tolist())
    f=read('verified_path')['cases'][:2]
    res['full_ms']={k:stats(np.concatenate([r['benchmark'][k] for r in f]))for k in ['pin_fresh_owner_ms','pin_fresh_worker_ms','pin_fresh_decode_ms','pin_fresh_total_ms']}
    res['full_ms']['pageable']=stats(np.concatenate([np.sum(r['benchmark']['fresh_ms'],axis=1) for r in f]))
    for fn,digest in read('source_hashes').items():
        assert hashlib.sha256((root/fn).read_bytes()).hexdigest()==digest,fn
    return res
if __name__=='__main__':
    print(json.dumps(report(),indent=2,allow_nan=False))
