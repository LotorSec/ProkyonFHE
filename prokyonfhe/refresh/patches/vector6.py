"""Paired giant-step rotations and relinearization. Apply after graph6.py
and relin6.py, optional rotate6.py and mirror6.py are compatible.
VR6_KEYV 0 = prior, 1 = grouped products, 2 = pairs, 3 = wider relin.
"""
import argparse,subprocess
from pathlib import Path
import relin6,graph6,rotate6
from patch5 import REV,sub
REDUCE=rotate6.BODY.split('template<int B,int G,int D,')[0].replace('uint32_t VR6Dot4','uint32_t VR6KReduce').replace('__device__ __forceinline__','static __device__ __forceinline__')
BODY=REDUCE+r"""
// For odd gf the two consecutive output locations i and i+1 map to
// the same aligned pair in either order. The input high bit toggles
// before the multiply, and an odd multiple preserves this toggle.
template<int D,int V,bool Relin,class P>
static __global__ void VR6KFast(P p,const uint32_t *primes,
       const int32_t *inv,int num_q,bool add) {
  using W=uint32_t;
  using U=uint64_t;
  const int i=(blockIdx.x*blockDim.x+threadIdx.x)*V;
  const int l=i>>16;
  const bool main=l<num_q;
  const W q=basic::StreamingLoadConst(primes+l);
  const int32_t qi=basic::StreamingLoadConst(inv+l);
  int src=i;
  bool reverse=false;
  if constexpr(!Relin) {
    const W z=basic::BitReverse(i&65535,17)+1;
    const int unaligned=(l<<16)+basic::BitReverse(z*p.gf-1,17);
    src=unaligned&~(V-1);
    reverse=src!=unaligned;
  }
  const int kidx=src+(main?0:p.extra);
  U da[V]{},db[V]{};
#pragma unroll
  for(int d=0;d<D;d++) {
    W x[V],a0[V],b0[V];
    basic::VectorizedMove<W,V>(x,p.up[d]+src);
    basic::VectorizedMove<W,V>(a0,p.ka[d]+kidx);
    basic::VectorizedMove<W,V>(b0,p.kb[d]+kidx);
#pragma unroll
    for(int t=0;t<V;t++) {
      da[t]+=U(x[t])*a0[t];
      db[t]+=U(x[t])*b0[t];
    }
  }
  W a[V],b[V];
#pragma unroll
  for(int t=0;t<V;t++) {
    a[t]=VR6KReduce(da[t],q,qi);
    b[t]=VR6KReduce(db[t],q,qi);
  }
  W r[V],s[V];
  if constexpr(Relin){
    if(main){
      const W c=basic::StreamingLoadConst(p.prod+l);
      basic::VectorizedMove<W,V>(r,p.src_a+i);
      basic::VectorizedMove<W,V>(s,p.src_b+i);
#pragma unroll
      for(int t=0;t<V;t++) {
        a[t]=basic::Add(a[t],basic::MultMontgomery(r[t],c,q,qi),q);
        b[t]=basic::Add(b[t],basic::MultMontgomery(s[t],c,q,qi),q);
      }
    }
  } else {
    basic::VectorizedMove<W,V>(s,p.src_b+src);
#pragma unroll
    for(int t=0;t<V;t++)b[t]=basic::Add(b[t],s[t],q);
    if constexpr(V==2){
      if(reverse){
        W u=a[0],v=b[0];
        a[0]=a[1];a[1]=u;
        b[0]=b[1];b[1]=v;
      }
    }
    if(add) {
      basic::VectorizedMove<W,V>(r,p.dst_a+i);
      basic::VectorizedMove<W,V>(s,p.dst_b+i);
#pragma unroll
      for(int t=0;t<V;t++){
        a[t]=basic::Add(a[t],r[t],q);
        b[t]=basic::Add(b[t],s[t],q);
      }
    }
  }
  basic::VectorizedMove<W,V>(p.dst_a+i,a);
  basic::VectorizedMove<W,V>(p.dst_b+i,b);
}
"""
HOST=r"""
static inline int VR6KMode(){
  static const int policy=[]{
    auto val=std::getenv("VR6_KEYV");
    int k=val?std::atoi(val):0;
    if(k<0 || k>3)std::abort();
    return k;
  }();
  return policy;
}
template<int V,bool Relin,class P>
static inline void VR6KLaunch(P p,const uint32_t *q,const int32_t *qi,
                            int num_q,int limbs,int digits,bool add){
  constexpr int threads=128;
  const int blocks=limbs*(65536/(V*threads));
  switch(digits){
    case 1:VR6KFast<1,V,Relin><<<blocks,threads,0,gpu::stream()>>>(p,q,qi,num_q,add);break;
    case 2:VR6KFast<2,V,Relin><<<blocks,threads,0,gpu::stream()>>>(p,q,qi,num_q,add);break;
    case 3:VR6KFast<3,V,Relin><<<blocks,threads,0,gpu::stream()>>>(p,q,qi,num_q,add);break;
    case 4:VR6KFast<4,V,Relin><<<blocks,threads,0,gpu::stream()>>>(p,q,qi,num_q,add);break;
    default: std::abort();
  }
}
"""
GIANT=r"""
      if constexpr(std::is_same_v<word,uint32_t>){
        const int mode=kernel::VR6KMode();
        if(mode){
          if(mode==1)kernel::VR6KLaunch<1,false>(p,primes,inv_primes,num_q,np.GetNumTotal(),num_digits,add);
          else kernel::VR6KLaunch<2,false>(p,primes,inv_primes,num_q,np.GetNumTotal(),num_digits,add);
          add=true;
          continue;
        }
      }
"""
RELIN=r"""
  switch(kernel::VR6KMode()){
    case 1:return kernel::VR6KLaunch<1,true>(p,p.primes,p.inv,p.num_q,limbs,digits,false);
    case 2:return kernel::VR6KLaunch<2,true>(p,p.primes,p.inv,p.num_q,limbs,digits,false);
    case 3:return kernel::VR6KLaunch<4,true>(p,p.primes,p.inv,p.num_q,limbs,digits,false);
    default:break;
  }
"""
def apply(h,m,restore=False):
    def insert(s,k,p):
        return sub(s,p+k,k) if restore else sub(s,k,p+k)
    h=insert(h,'// Fuse MultKeyNoModDown + Permute + Add + the corresponding Bx term',BODY+HOST)
    h=insert(h,'      constexpr int t=128;\n      int grid=np.GetNumTotal()*degree/t;',GIANT)
    m=insert(m,'template<int D>\n__global__ void VR6Relin(',BODY+HOST)
    m=insert(m,'  constexpr int t=128;\n  const int blocks=limbs*(65536/t);',RELIN)
    m=insert(m,'#include "core/Execution.h"\n','#include <cstdlib>\n')
    return h,m
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV: raise SystemExit('Unexpected Cheddar revision')
    files=[a.root/graph6.KEY,a.root/relin6.CUDA]
    before=tuple(k.read_text() for k in files)
    if not a.restore and any('VR6KFast(' in s for s in before):raise SystemExit('Already patched')
    out=apply(*before,a.restore)
    if apply(*out,not a.restore)!=before:raise SystemExit('Roundtrip failed')
    for k,src in zip(files,out):k.write_text(src)
