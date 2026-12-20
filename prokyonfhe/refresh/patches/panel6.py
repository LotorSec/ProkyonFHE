"""Expand the one-barrier panel to common tail sizes with the same math.
Only 32-bit degree 65536. Same reduction bounds and fallback as matrix6.
VR6_MATRIX=4..8 adds specializations for tails, small rescale and lifted rows.
"""
from pathlib import Path
from patch5 import REV,patch,sub
import matrix6 as mat
import argparse,subprocess
allmodes={4:(2,4),5:(1,4),6:(3,4),7:(4,2),8:(2,2)}
def extended(s):
    tag='    if(mode && degree==65536 && dst_len>0) {\n'
    select=''
    for l in range(1,15):
        b,v=(2,4) if l>4 else (4,2)
        if l in (12,14):
            for m,(b1,v1) in allmodes.items():
                select+=f'      if(src_len=={l} && mode=={m}) return VR6LaunchPanel<{l},{b1},{v1}>(dst,primes,inv_primes,dst_len,skip_start,skip_end,src,table,skip_reduction);\n'
        else:
            select+=f'      if(src_len=={l} && mode>=4) return VR6LaunchPanel<{l},{b},{v}>(dst,primes,inv_primes,dst_len,skip_start,skip_end,src,table,skip_reduction);\n'
    return sub(sub(s,'if(m<0||m>3)std::abort();','if(m<0||m>8)std::abort();'),tag,tag+select)
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    k=mat.KEY
    tuned=mat.apply(patch({k:git('show','HEAD:'+k)},['tiles'])[k])
    result=extended(tuned)
    dest=a.root/k
    if dest.read_text() not in (tuned,result):raise SystemExit('Expected matrix6 first')
    dest.write_text(tuned if a.restore else result)
