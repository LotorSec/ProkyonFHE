"""Validate all recorded A100 full-cycle pairs and recompute latencies, in ms."""
import hashlib,math,json,sys
from pathlib import Path
from statistics import median,quantiles

def check(ok,reason):
    if not ok:raise ValueError(reason)

def stats(v):
    q=quantiles(v,n=100,method="inclusive")
    return dict(n=len(v),median=median(v),p95=q[94],p99=q[98],max=max(v),below50=sum(t<50 for t in v))

def test(folder,file,start,n,count,arms):
    data=[json.loads(t) for t in (folder/(file+'.ndjson')).read_text().splitlines()]
    check(len(data)==n*len(arms),'missing arms')
    h=set()
    d={arm:[] for arm in arms}
    pooled={}
    for i in range(n):
        batch=data[i*len(arms):(i+1)*len(arms)]
        j=i%len(arms)
        order=arms[j:]+arms[:j]
        if i//len(arms)%2: order=order[::-1]
        check(order==[a['arm'] for a in batch],'unbalanced ordering')
        check(len(set(a['input_hash'] for a in batch))==1,'different inputs')
        h.add(batch[0]['input_hash'])
        for a in batch:
            arm=a['arm']
            s=a['r']
            cfg,t=arm.split('-')
            check(a['seed']==start+i and int(t)==s['threads'],'seed or team size')
            check(s['device']=='NVIDIA A100-SXM4-80GB' and s['arch']==80,'A100')
            check(s['switches']==60 and s['nodes']==([315,137] if cfg=='base' else [240,92]),'workload')
            check(s['words_per_pair']==4718592 and s['words_compared']>=9*s['words_per_pair'],'replay')
            check(s['pinned_input_bytes']==33554432 and s['pinned_output_bytes']==37748736,'transfers')
            check(0<=s['cycle_peak']<1e-6 and 0<=s['cycle_sum_error']<1e-6,'accuracy')
            series=[s['cycle_'+k+'_ms'] for k in ('prepare','transfer_eval','decode','total','checked')]
            check(all(len(x)==count for x in series),'sample count')
            for p,x,y,z,w in zip(*series):
                check(0<min(p,x,y) and math.isclose(p+x+y,z,abs_tol=1e-6) and z<=w<10000,'clock')
            d[arm].append(s)
    check(len(h)==n,'duplicate batches')
    for arm,v in d.items():
        def vals(k):return [x for s in v for x in s['cycle_'+k+'_ms']]
        pooled[arm]=dict(total=stats(vals('total')),checked=stats(vals('checked')),
             max_abs=max(s['cycle_peak'] for s in v),max_row_sum_error=max(s['cycle_sum_error'] for s in v),
             by_index_median=list(map(median,zip(*(s['cycle_total_ms'] for s in v)))))
        if arm.startswith('dev'):
            base=arm.replace('dev','base')
            wins=sum(median(a['cycle_total_ms'])<median(b['cycle_total_ms']) for a,b in zip(v,d[base]))
            pooled[arm].update(paired_wins=wins,pairs=n,saved_pct=100*(1-pooled[arm]['total']['median']/pooled[base]['total']['median']))
    return pooled

def verify(folder):
    return {a[0]:test(folder,*a) for a in [('cycles',144010,8,8,['base-8','dev-8','base-16','dev-16']),
              ('follow',146010,12,12,['base-16','dev-16']),('extended',148010,4,64,['base-16','dev-16'])]}
if __name__=='__main__':
    print(json.dumps(verify(Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).parent/'evidence'),indent=2,allow_nan=False))
