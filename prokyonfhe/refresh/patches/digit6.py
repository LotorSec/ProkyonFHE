"""Compile static digit counts into the fused relinearization kernel.
Install after the launch-bounded fuse or reduce patch, remove before it.
VR6_FUSE=1 or 2 selects the same arithmetic as the base overlay.
"""
import argparse,subprocess
from pathlib import Path
from patch5 import REV,sub
KEY='src/core/NTT.cu'
OLD=r'''  if(mode==2)kernel::VR6Fuse<true><<<grid,64,2048,gpu::stream()>>>(p,info,rx,bias,digits);
  else kernel::VR6Fuse<false><<<grid,64,2048,gpu::stream()>>>(p,info,rx,bias,digits);'''
NEW='  switch(digits){\n'
for d in range(1,5):
    NEW+=f'    case {d}:\n'+OLD.replace('<true>',f'<true,{d}>').replace('<false>',f'<false,{d}>')+'\n      break;\n'
NEW+='  }'
def transform(s,undo=False):
    def swap(s,a,b):
        return sub(s,b,a) if undo else sub(s,a,b)
    tag='template<bool Grouped>\n__global__ void __launch_bounds__(64,Grouped?12:16) VR6Fuse('
    s=swap(s,tag,tag.replace('bool Grouped>','bool Grouped,int D>'))
    s=swap(s,'#pragma unroll 1\n  for(int d=0;d<digits;d++){','#pragma unroll\n  for(int d=0;d<D;d++){')
    s=swap(s,OLD,NEW)
    return s
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unexpected Cheddar revision')
    n=a.root/KEY
    original=n.read_text()
    new=transform(original,a.restore)
    if transform(new,not a.restore)!=original:raise ValueError('Source roundtrip failed')
    n.write_text(new)
    print('VR6Fuse static digits', 'removed' if a.restore else 'installed')
