#!/usr/bin/env python3
"""Parse one or more complete Cheddar driver logs, with no third-party modules.

Usage: python3 -B cheddar_output_times.py --json stages.json pilot_*.log
Add --summary-only to omit the per-output raw timing rows from the JSON.
Each log is summarized independently to avoid pooling incompatible runs.
The decrypt/decoder times include synchronization. Decode includes the
library's INTT, internal device-to-host copy, host reconstruction and FFT.
Logical D2H bytes count just the transformed plaintext. Transfer latency is
not independently timed. The check loop includes expected-value advancement.
"""
import argparse,hashlib,json,math,sys
from pathlib import Path
from collections import defaultdict

def require(ok,msg):
    if not ok:raise ValueError(msg)
def percentiles(xs):
    xs=sorted(xs)
    def p(f):
        k=(len(xs)-1)*f
        a=int(k)
        return xs[a]+(k-a)*(xs[math.ceil(k)]-xs[a])
    return [round(p(f),6) for f in (.5,.95,.99)]
def parse(text):
    lines=text.splitlines()
    headers=[l.split()for l in lines if l.startswith("C5 ")]
    require(len(headers)==1 and lines.count("END5")==1 and not any("FAILED" in l for l in lines),"expected a single completed, passing log")
    _,preset,*args=headers[0]
    slots,level,first,last,n,offset,warm,mode=map(int,args)
    require(n>0 and mode in (0,1,2) and level>=first and last-first>=2,"invalid header")
    expected=[]
    for j in range(n):
        for k in (0,1):
            m=(j+k)%2
            expected.extend([(j+offset,k,q)for q in ((m,1-m) if mode==2 else (mode,))])
    rows=[];groups=defaultdict(list);completed=0;partial=[]
    for line in lines:
        if line.startswith("D5 "):
            _,idx,k,m,o,a,b,c,size=line.split()
            key=tuple(map(int,(idx,k,m)))
            require(completed<len(expected) and key==expected[completed] and int(o)==len(partial)<3,"misordered D5")
            a,b,c=map(float,(a,b,c));size=int(size)
            require(all(math.isfinite(t) and t>=0 for t in (a,b,c))and size>0,"invalid output timing")
            partial.append((a,b,c,size))
            groups[key[1],key[2],int(o)].append((a,b,c,a+b+c,size))
            rows.append([*key,int(o),a,b,c,size])
        elif line.startswith("R5 "):
            _,i,k,m,us,orig,a,b,c,*e=line.split()
            key=tuple(map(int,(i,k,m)))
            require(completed<len(expected) and key==expected[completed] and len(partial)==3,"missing D5 timing or invalid R5 order")
            require(tuple(map(int,(orig,a,b,c)))==(level,last,last-1,last-2),"invalid level transition")
            require(math.isfinite(float(us))and float(us)>0 and len(e)==4 and all(0<=float(v)<.001 for v in e),"invalid refresh time or failed accuracy")
            sums=tuple(map(sum,zip(*partial)))
            groups[key[1],key[2],3].append((*sums[:3],sum(sums[:3]),sums[3]))
            completed+=1;partial=[]
    require(completed==len(expected)and not partial,"incomplete log")
    result=[]
    for (k,m,o),group in sorted(groups.items()):
        times=list(zip(*group))
        require(len(group)==n and len(set(times[4]))==1,"inconsistent output count or logical size")
        d=dict(kind=['computed','direct'][k],method=['basic','graph'][m],
               stage=['refresh','square','fourth','three_outputs'][o],n=n,logical_d2h_bytes=times[4][0])
        d.update({key:percentiles(seq)for key,seq in zip(('decrypt_us','decode_us','check_us','sum_us'),times)})
        result.append(d)
    return {'preset':preset,'slots':slots,'level_in':level,'level_out':last,'summary':result,'rows':rows}
def tests():
    lines=['C5 bootparam_35.json 32768 0 0 16 2 0 5 1']
    for i in range(2):
        for k in (0,1):
            for j in range(3):
                lines.append(f'D5 {i} {k} 1 {j} {1+i} 2 3 {40-4*j}')
            lines.append(f'R5 {i} {k} 1 20500 0 16 15 14 .0002 .0001 .0003 .0002')
    lines.append('END5')
    s='\n'.join(lines)
    d=parse(s)
    require(len(d['rows'])==12 and d['summary'][3]['sum_us']==[19.5,20.85,20.97],"quantile test")
    for bad in (s.replace('D5 0 0 1 0','D5 0 0 1 2'),s.replace('.0002','.001'),s.replace('1 2 3 40','nan 2 3 40'),s[:-1]):
        try:parse(bad)
        except ValueError:continue
        raise AssertionError('missing rejection')
    print('Output timing and rejection tests passed')
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('logs',nargs='*',type=Path);p.add_argument('--json',type=Path)
    p.add_argument('--summary-only',action='store_true');p.add_argument('--test',action='store_true')
    args=p.parse_args()
    if args.test: tests();return
    require(bool(args.logs),'pass one or more *.log filenames')
    result={'quantiles':['p50','p95','p99'],'columns':['index','kind','method','output','decrypt_us','decode_us','check_us','logical_d2h_bytes'],'logs':{}}
    for path in args.logs:
        raw=path.read_bytes()
        try:run=parse(raw.decode(errors='replace'))
        except ValueError as ex:raise ValueError(f'{path}: {ex}')from ex
        run['sha256']=hashlib.sha256(raw).hexdigest()
        if args.summary_only:run.pop('rows')
        require(path.name not in result['logs'],'repeated basename')
        result['logs'][path.name]=run
        for row in run['summary']:
            print(path.name,row['kind'],row['method'],row['stage'],'n',row['n'],*(f'{k}='+','.join(f'{x:.3f}'for x in row[k])for k in ('decrypt_us','decode_us','check_us','sum_us')), 'D2H_bytes',row['logical_d2h_bytes'])
    if args.json:
        with args.json.open('x') as f:json.dump(result,f,allow_nan=False,separators=(',',':'))
if __name__=='__main__':main()
