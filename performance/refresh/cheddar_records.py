"""Validate and collect output from the paired Cheddar benchmark."""
from pathlib import Path
import hashlib,json,math,statistics,sys
def parse(t):
    lines=t.splitlines()
    headers=[s.split() for s in lines if s.startswith("C5 ")]
    if len(headers)!=1 or lines.count('END5')!=1 or any('FAILED' in s for s in lines):
        raise ValueError('Expected one complete, passing test')
    _,preset,*fields=headers[0]
    slots,level,first,last,n,offset,warm,mode=map(int,fields)
    if slots<16 or slots>32768 or slots&(slots-1) or level<first or last-first<2 or mode not in (0,1,2) or min(n,warm)<1: raise ValueError('Invalid configuration')
    expect=[]
    for j in range(n):
        for k in (0,1):
            methods=((j+k)%2,1-(j+k)%2)if mode==2 else (mode,)
            expect.extend([[j+offset,k,v] for v in methods])
    rows=[]
    for l in lines:
        if not l.startswith("R5 "): continue
        _,idx,kind,meth,us,b,a,sq,f,er,e2,e4,imag=l.split()
        row=[int(idx),int(kind),int(meth),float(us),int(b),int(a),int(sq),int(f),float(er),float(e2),float(e4),float(imag)]
        if not all(map(math.isfinite,row)) or row[3]<=0: raise ValueError('time or finite')
        if row[4:8]!=[level,last,last-1,last-2]: raise ValueError('level mismatch')
        if min(row[8:])<0 or max(row[8:])>=.001: raise ValueError('precision exceeded')
        rows.append(row)
    if [r[:3]for r in rows]!=expect: raise ValueError('incomplete or misordered')
    return dict(preset=preset,slots=slots,level_in=level,level_min=first,level_out=last,n=n,offset=offset,warm=warm,mode=mode,rows=rows)
def report(data):
    for k in (0,1):
        for m in (0,1):
            selected=[r for r in data['rows']if r[1:3]==[k,m]]
            if selected:
                times=sorted(x[3]for x in selected)
                p=.95*(len(times)-1)
                a=int(p)
                p95=times[a]+(p-a)*(times[math.ceil(p)]-times[a])
                yield [k,m,len(times),round(statistics.median(times),3),round(p95,3),max(max(x[8:]) for x in selected)]
if __name__=='__main__':
    dst=Path(sys.argv[1])
    out={}
    for filename in sys.argv[2:]:
        f=Path(filename)
        d=parse(f.read_text(errors='replace'))
        d['sha256']=hashlib.sha256(f.read_bytes()).hexdigest()
        if f.stem in out:raise ValueError('duplicate log stem')
        out[f.stem]=d
        print(f.stem,d['preset'],d['slots'],list(report(d)))
    if not out:raise ValueError('No inputs')
    with dst.open('x') as stream:json.dump(out,stream,allow_nan=False,separators=(',',':'))
