"""Rebuild A100 activation results from saved independent and same-key runs."""
import json,math,hashlib,sys
from pathlib import Path
from statistics import median,quantiles
ROOT=Path(__file__).resolve().parent
def require(ok,n):
    if not ok: raise ValueError(n)
def digest(filename):return hashlib.sha256(filename.read_bytes()).hexdigest()
def rows(path):return [json.loads(s) for s in path.read_text().splitlines() if s.strip()]
def stats(data):
    return {'n':len(data),'median':median(data),'p95':quantiles(data,n=100,method='inclusive')[94],'p99':quantiles(data,n=100,method='inclusive')[98],'min':min(data),'max':max(data),'below_5ms':sum(v<5 for v in data)}
def compare(folder):
    result=json.loads((folder/'confirm.json').read_text())
    stream=folder/'confirm.json.ndjson'
    require(result['meta']['records_sha256']==digest(stream),'timing record digest')
    raw=rows(stream)
    require(len(raw)==55 and len({(r['kind'],r['seed']) for r in raw})==55,'case count')
    timed=[r for r in raw if r['kind']=='performance']
    require(len(timed)==16 and len({r['input_sha256'] for r in timed})==16,'timing inputs')
    out={}
    for i,row in enumerate(raw):
        require(row['order']==(['candidate','base'] if i%2 else ['base','candidate']),'process order')
        for arm in ('base','candidate'):
            b=row[arm]['benchmark']
            require('A100' in b['device'] and b['arch']==80 and b['switches']==60 and b['words_per_pair']==4718592,'device or workload')
            require(b['nodes']==([315,137] if arm=='base' else [240,92]),'unexpected kernels')
            require(b['words_compared']>=4718592*(29 if row['kind']=='performance' else 7),'SEAL comparisons missing')
            require(all(0<=x<1e-6 for x in row[arm]['max_abs'].values()),'precision failure')
    series={}
    for arm in ('base','candidate'):
        t=[[a[2] for a in row[arm]['benchmark']['matched_ms']] for row in timed]
        require(all(len(a)==36 and all(0<v<1e4 for v in a) for a in t),'timing capture')
        series[arm]=list(map(median,t))
        out[arm]=stats(sum(t,[]))
        for key in ('median','min','max','p95'):
            require(math.isclose(out[arm][key],result['summary']['resident_ms'][arm][key]),key)
        out[arm]['peak_error']=max(max(row[arm]['max_abs'].values()) for row in raw)
        out[arm]['ratio_vs_fp64']=median(z/median(row['plain_ms']) for z,row in zip(series[arm],timed))
        require(math.isclose(out[arm]['ratio_vs_fp64'],result['summary']['slowdown'][arm]['median']),'plaintext comparison')
    out['wins_out_of_16']=sum(a<b for a,b in zip(series['candidate'],series['base']))
    out['speedup']=out['base']['median']/out['candidate']['median']
    screens=rows(folder/'screen.ndjson')
    require(len(screens)>=4,'screen size')
    for row in screens:
        require(row['screen_nodes']==[452,452,412,372,332,332] and max(row['max_abs'])<1e-6 and len(row['screen_ms'])==36,'screen')
    out['same_key_ms']={name:stats([record[c] for group in screens for record in group['screen_ms']]) for c,name in enumerate(('original','transform','transform_reduce','transform_point','combined','combined_parallel'))}
    return out
if __name__=='__main__':
    print(json.dumps(compare(Path(sys.argv[1]) if len(sys.argv)>1 else ROOT/'evidence'),indent=2,allow_nan=False))
