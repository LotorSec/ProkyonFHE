"""Phase 6 paired CPU-submission/GPU-completion trials for Cheddar on a single GPU.
Each process generates fresh test keys. Pairs share deterministic input plaintexts.
The upstream test client is unsuitable for handling private user data.
"""
import argparse,hashlib,json,math,os,re,statistics,subprocess,time,sys
from pathlib import Path
from cheddar_records import parse
from statistics import median
H='ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a'
LIMITS={'VR7_SURGE':range(8),'VR7_BRIDGE':range(3),'VR7_HIGH':range(8),'VR7_LAYOUT':range(8),'VR7_ROW':range(16),'VR7_FOLD':range(4),'VR7_ROT':range(32),'VR7_SPLIT':range(9),'VR7_NTT':range(32),'VR7_JOIN':range(5),'VR7_PANEL':range(3),'VR7_NEST':range(5),'VR7_TWIN':range(8),'VR6_FUSE':range(3),'VR6_POLY':range(8),'VR6_PACK':range(4),'VR6_FLAT':range(4),'VR6_KEYV':range(4),'VR6_POST':range(2),'VR6_MIRROR':range(4),'VR6_ROT':range(4),'VR6_MATRIX':range(9),'VR6_HOIST':range(4),'VR5_ST':range(3),'VR5_CT':range(4),'VR5_BS':{8,16},'VR5_SCRATCH':range(3),'VR5_ELEM':{64,128,256},'VR5_HOIST':{64,128,256},'VR5_STREAMS':range(1,5),'VR5_TILE':range(8),'VR5_PAIR':range(2),'VR5_GS':range(4)}
def require(ok,why):
    if not ok:raise ValueError(why)
def fingerprint(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def pct(values,p):
    xs=sorted(values);h=(len(xs)-1)*p;i=int(h)
    return xs[i]+(h-i)*(xs[math.ceil(h)]-xs[i])
def selected(data,arm,kind,meth):
    return {(r['round'],row[0]):row for r in data['jobs'] if r['arm']==arm and r['ok']for row in r['record']['rows']if row[1]==kind and row[2]==meth}
def summarize(data,partial=False):
    cfg=data['config'];ref=cfg['reference']
    result=[]
    for arm in cfg['arms']:
        jobs=[r for r in data['jobs']if r['arm']==arm]
        if not jobs:continue
        if any(not r['ok']for r in jobs):continue
        if not partial and len(jobs)!=cfg['rounds']:continue
        for meth in ([0,1]if cfg['mode']==2 else [cfg['mode']]):
            for kind in (0,1):
                rows=selected(data,arm,kind,meth)
                ts=[v[3] for v in rows.values()]
                if not ts: continue
                detail={'arm':arm,'method':meth,'kind':kind,'keys':len(jobs),'n':len(ts),
                        'min_us':min(ts),'median_us':median(ts),'p95_us':pct(ts,.95),'p99_us':pct(ts,.99),'max_us':max(ts),
                        'peak_errors':[max(v[i] for v in rows.values()) for i in range(8,12)]}
                groups={i:median(v[3]for (k,_),v in rows.items() if i==k) for i,_ in rows}
                detail['key_medians_us']=[groups[i] for i in sorted(groups)]
                baseline=selected(data,ref,kind,meth)
                if arm!=ref and rows.keys()==baseline.keys() and all(r['ok']for r in data['jobs']if r['arm']==ref):
                    ratios=[baseline[k][3]/v[3] for k,v in rows.items()]
                    ref_groups={i:median(v[3]for (k,_),v in baseline.items() if i==k) for i in groups}
                    detail.update(relative_to=ref,ratio_of_medians=median(v[3]for v in baseline.values())/median(ts),
                        paired_median_speedup=median(ratios),faster_inputs=sum(r>1. for r in ratios),
                        faster_key_blocks=sum(groups[k]<ref_groups[k] for k in groups))
                result.append(detail)
    return result
def verify_record(rec,cfg,block):
    preset=cfg['preset']
    first,last={'35_stc_first':(3,19),'30':(0,19),'35':(0,16),'40':(0,13)}[preset]
    actual=cfg['input'] if cfg['input']>=0 else first
    fields=dict(preset='bootparam_'+preset+'.json',slots=cfg['slots'],level_in=actual,level_min=first,
        level_out=last,n=cfg['count'],offset=cfg['offset']+block*cfg['count'],warm=cfg['warm'],mode=cfg['mode'])
    require(all(rec[k]==v for k,v in fields.items()),'driver and trial request differ')
    return rec
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('tag')
    p.add_argument('arms_file')
    p.add_argument('--select',help='comma-separated subset of named settings')
    p.add_argument('--reference',default='stock')
    p.add_argument('--preset',default='35_stc_first',choices=['30','35','40','35_stc_first'])
    p.add_argument('--count',type=int,default=12)
    p.add_argument('--rounds',type=int,default=3)
    p.add_argument('--offset',type=int,default=0)
    p.add_argument('--mode',type=int,default=1,choices=[0,1,2])
    p.add_argument('--slots',type=int,default=32768)
    p.add_argument('--input',type=int,default=-1)
    p.add_argument('--warm',type=int,default=5)
    p.add_argument('--timeout',type=int,default=240)
    a=p.parse_args()
    require(re.fullmatch('[a-zA-Z0-9_-]+',a.tag),'use a simple run name')
    target=Path(a.tag+'.json')
    require(not target.exists(),'output exists')
    require(0<a.rounds<=100 and 0<a.count<=4096 and 0<=a.offset and a.offset+a.rounds*a.count<=100000 and 0<a.warm<=100,'invalid count')
    require(256<=a.slots<=32768 and a.slots&(a.slots-1)==0,'invalid slot count')
    arms=json.loads(Path(a.arms_file).read_text())
    if a.select:arms={n:arms[n]for n in a.select.split(',')}
    names=list(arms)
    require(names and a.reference in names,'reference missing')
    metadata={}
    exe=Path('cheddar/build/prokyon_refresh').resolve(strict=True)
    ensure_repo=subprocess.check_output(['git','-C','cheddar','rev-parse','HEAD'],text=True).strip()
    require(ensure_repo==H,'unexpected commit')
    preset=Path('cheddar/build/unittest/bootparam_'+a.preset+'.json')
    ref_json=subprocess.check_output(['git','-C','cheddar','show','HEAD:parameters/'+preset.name])
    require(preset.read_bytes()==ref_json,'stock parameter file differs')
    envs={}
    for n,arm in arms.items():
        require(re.fullmatch('[a-zA-Z0-9_-]+',n),'arm name')
        cfg=arm.get('env',{})
        require(all(k in LIMITS and int(v) in LIMITS[k] for k,v in cfg.items()),'unsupported tuning options')
        env={k:v for k,v in os.environ.items() if not (k.startswith(('VR5_','VR6_','VR7_','GTEST_'))or k in ('INPUT5','MODE5','N5','SLOTS5','OFFSET5','WARM5','LD_PRELOAD'))}
        lib=(Path(arm['lib'])/'libcheddar.so').resolve(strict=True)
        env.update({k:str(v)for k,v in cfg.items()})
        env['LD_LIBRARY_PATH']=str(lib.parent)+(':'+env['LD_LIBRARY_PATH'] if env.get('LD_LIBRARY_PATH') else '')
        ld=subprocess.check_output(['ldd',str(exe)],env=env,text=True)
        linked=re.search(r'libcheddar\.so\s+=>\s+(\S+)',ld)
        require(linked and Path(linked[1]).resolve()==lib,'failed to select '+n)
        metadata[n]=fingerprint(lib)
        envs[n]=env
    cfg=vars(a).copy()
    cfg['complex']=1
    cfg['host_decode']=os.getenv('CHEDDAR_DECODE','stock')
    cfg['host_threads']=os.getenv('CHEDDAR_THREADS','8')
    cfg['arms']=arms
    out={'config':cfg,'commit':H,'lib_hashes':metadata,'driver_hash':fingerprint(exe),'preset_hash':fingerprint(preset),'jobs':[]}
    failed=set()
    for block in range(a.rounds):
        order=names[block%len(names):]+names[:block%len(names)]
        for arm in order:
            if arm in failed:continue
            env=envs[arm].copy()
            env.update(N5=str(a.count),WARM5=str(a.warm),SLOTS5=str(a.slots),OFFSET5=str(a.offset+block*a.count),MODE5=str(a.mode))
            if a.input>=0:env['INPUT5']=str(a.input)
            log=Path(f'{a.tag}_{block:02}_{arm}.log')
            cmd=[str(exe),'--gtest_filter=Cheddar/Testbed32.ProkyonFHE/bootparam_'+a.preset+'_json']
            start=time.monotonic()
            with log.open('xb')as stream:
                try:code=subprocess.run(cmd,env=env,stdout=stream,stderr=subprocess.STDOUT,timeout=a.timeout).returncode
                except subprocess.TimeoutExpired:code=-1000
            job={'arm':arm,'round':block,'rc':code,'wall_s':time.monotonic()-start,'sha256':fingerprint(log)}
            t=log.read_text(errors='replace')
            try:
                require(code==0,'nonzero exit')
                expected_domain='complex' if cfg['complex'] else 'real'
                require('DOMAIN5 '+expected_domain in t.splitlines(),'wrong domain')
                require(sum(line.startswith('W5 ') for line in t.splitlines())==2*a.count,'incomplete wall timings')
                job['record']=verify_record(parse(t),cfg,block)
                require('PROFILE6 full_complex computed_box direct_unit_circle' in t.splitlines(),'missing profile')
                P=[list(map(float,l.split()[1:])) for l in t.splitlines() if l.startswith('P6 ')]
                G=[list(map(float,l.split()[1:])) for l in t.splitlines() if l.startswith('G6 ')]
                require([p[:2]for p in P]==[r[:2] for r in job['record']['rows']] and all(0<p[3]<=p[2]<.001 for p in P),'wrong precision rows')
                require([g[0]for g in G]==list(range(3)) and all(0<g[1]<1000000 and 0<g[3]<=g[2]<.001 for g in G),'wrong replay rows')
                job['ok']=True
                labels=[]
                for meth in ([0,1] if a.mode==2 else [a.mode]):
                    vals=[round(median(v[3]for v in job['record']['rows'] if v[1:3]==[k,meth]),2)for k in (0,1)]
                    labels.append(('graph'if meth else'basic',*vals))
                print(a.tag,block,arm,'us',*labels,'rep',round(median(g[1] for g in G),1),'bits',round(-math.log2(max(p[2] for p in P if p[1])),2),round(-math.log2(median(p[3]for p in P if p[1])),2),flush=True)
            except (ValueError,KeyError) as ex:
                failed.add(arm)
                job.update(ok=False,why=str(ex),output=[l for l in t.splitlines() if l.startswith(('R5 ','C5 '))],errors=[l[:210] for l in t.splitlines() if any(k in l.lower() for k in ('error','exception','failed','assert'))][-6:])
                print(a.tag,block,arm,'FAIL',code,str(ex),job['errors'][:1],flush=True)
            out['jobs'].append(job)
            out['summary']=summarize(out)
            tmp=target.with_suffix('.tmp')
            tmp.write_text(json.dumps(out,allow_nan=False,separators=(',',':')))
            tmp.replace(target)
        if a.reference in failed:break
    if failed:raise SystemExit(1)
if __name__=='__main__':main()
