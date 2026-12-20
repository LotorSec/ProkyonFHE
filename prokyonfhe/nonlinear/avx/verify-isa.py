"""Verify actual vector instructions in each object and dynamic math symbols at link."""
import hashlib, json, subprocess
from pathlib import Path
def call(*args):return subprocess.check_output(args,text=True)
out={}
for name,reg,markers in [
        ('avx2','%ymm',['_ZGVdN4v_exp','vmaxpd','vsqrtpd','vdivpd','vfmadd']),
        ('avx512','%zmm',['_ZGVeN8v_exp','vmaxpd','vsqrtpd','vdivpd','vfmadd']),
        ('bench','%zmm',['vrcp14pd','vrsqrt14pd','vfmadd'])]:
    f=Path('bin',name+'.o')
    ins=call('objdump','-drC',f)
    if reg not in ins or (name=='avx2' and '%zmm' in ins): raise ValueError(name)
    evidence={}
    for k in markers:
        a=next(line.strip() for line in ins.splitlines() if k in line and (reg in line or '_ZGV' in k))
        evidence[k]=a
    out[name]={'object_sha256':hashlib.sha256(f.read_bytes()).hexdigest(),'examples':evidence}
final=Path('bin/bench')
symbols=call('objdump','-T',final)
if not all(k in symbols for k in ['_ZGVdN4v_exp','_ZGVeN8v_exp']):raise ValueError('vector exp missing')
out['linked_sha256']=hashlib.sha256(final.read_bytes()).hexdigest()
print(json.dumps(out,indent=2))
