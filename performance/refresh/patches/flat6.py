"""Specialize full transform descriptors on top of rotate6.py.
VR6_FLAT flags 1 = eight-step, 2 = thirty-two-step. Requires VR6_ROT>0.
All key pointers and plaintext interior pointers checked before capture.
"""
from pathlib import Path
import argparse,subprocess,rotate6
from patch5 import REV,sub
KEY=rotate6.KEY
def body():
    s=rotate6.BODY
    s=s[s.index('template<int B,int G,int D,'):]
    s=sub(s,'VR6Rotate(','VR6Straight(')
    s=sub(s,'#pragma unroll 1\n  for(int base','#pragma unroll\n  for(int base')
    s=sub(s,'if(p.key_a[b*kFusedMaxKM]==nullptr)','if(b==0)')
    s=sub(s,'if(!pt)continue;','if((b*G+g==0 || b*G+g==B*G-1) && !pt)continue;')
    return s
BODY=body()
LAUNCH=r"""
  static const int flat_mode=[]{
    const char *s=std::getenv("VR6_FLAT");
    const int m=s?std::atoi(s):0;
    if(m<0||m>3)std::abort();
    return m;
  }();
  bool dense=(flat_mode&(B==8?1:2)) && p.key_a[0]==nullptr && zero;
  if(dense){
    for(int b=1;b<B;b++)if(!p.key_a[b*kFusedMaxKM])dense=false;
    for(int j=1;j<B*G-1;j++)if(!p.plaintext[j])dense=false;
  }
  if(dense){
    if(local) {
      if(mode==3)VR6Straight<B,G,D,true,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
      else VR6Straight<B,G,D,true,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
    } else {
      if(mode==3)VR6Straight<B,G,D,false,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
      else VR6Straight<B,G,D,false,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
    }
    return;
  }
"""
def apply(s,restore=False):
    def insert(s,k,p):return sub(s,p+k,k) if restore else sub(s,k,p+k)
    s=insert(s,'template<int B,int G,int D>\ninline void VR6RotateLaunch(',BODY)
    s=insert(s,'  if(local){\n    if(mode==3)VR6Rotate<',LAUNCH)
    return s
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    path=a.root/KEY
    s=path.read_text()
    if not a.restore and 'VR6Straight(' in s:raise SystemExit('Already patched')
    dest=apply(s,a.restore)
    if apply(dest,not a.restore)!=s:raise SystemExit('Roundtrip failure')
    path.write_text(dest)
