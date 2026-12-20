"""Optional exact full-complex rotation microkernels for graph6.py.
VR6_ROT=0 baseline, 1 fixed tiles, 2 fixed + input shuffles,
3 shuffles and grouped plaintext accumulation. No key layout changes.
"""
from pathlib import Path
from patch5 import REV,sub
import graph6, argparse,subprocess
KEY=graph6.KEY
SHAPES=((8,2,4),(8,4,4),(32,1,1),(32,2,1))
BODY=r"""
// Four reduced products fit in uint64: 4*(q-1)^2 < 2^64 for q<2^31.
// For t=sum(products), u=lo(t)*q^-1 mod 2^32, the low halves cancel.
// hi(t)<2q, hi(u*q)<q, so reduce hi(t) once and subtract modulo q.
__device__ __forceinline__ uint32_t VR6Dot4(uint64_t t,uint32_t q,int32_t qi){
  const uint32_t u=uint32_t(t)*uint32_t(qi);
  const uint32_t m=__umulhi(u,q);
  const uint32_t high=uint32_t(t>>32);
  return basic::Sub(high>=q?high-q:high,m,q);
}
template<int B,int G,int D,bool Warp,bool Grouped>
__global__ void VR6Rotate(const BSGSPointers<uint32_t> p,
     const uint32_t *primes,const int32_t *inv,int num_q,
     const uint32_t *pseudo_b,const uint32_t *zero_a) {
  using W=uint32_t;
  using U=uint64_t;
  const int i=blockIdx.x*blockDim.x+threadIdx.x;
  const int l=i>>16;
  const int off=l<<16;
  const bool main=l<num_q;
  const W z=basic::BitReverse(i&65535,17)+1;
  const W q=basic::StreamingLoadConst(primes+l);
  const int32_t qi=basic::StreamingLoadConst(inv+l);
  W saved[D]{},local_b=0,sa[G]{},sb[G]{};
  if constexpr(Warp) {
    local_b=pseudo_b[i];
#pragma unroll
    for(int d=0;d<D;d++)saved[d]=p.modup[d][i];
  }
#pragma unroll 1
  for(int base=0;base<B;base+=4) {
    U sums_a[G]{},sums_b[G]{};
#pragma unroll 4
    for(int r=0;r<4;r++) {
      const int b=base+r;
      W a=0,h=0;
      if(p.key_a[b*kFusedMaxKM]==nullptr) {
        a=zero_a[i];
        h=Warp?local_b:pseudo_b[i];
      } else {
        const int src=off+basic::BitReverse(z*p.galois[b]-1,17);
        const int ki=src+(main?0:p.key_extra[b]);
        U da=0,db=0;
#pragma unroll
        for(int d=0;d<D;d++) {
          W x;
          if constexpr(Warp)x=__shfl_sync(0xffffffffu,saved[d],src&31);
          else x=p.modup[d][src];
          const int j=b*kFusedMaxKM+d;
          const W ka=basic::StreamingLoad(p.key_a[j]+ki);
          const W kb=basic::StreamingLoad(p.key_b[j]+ki);
          if constexpr(D==4) {
            da+=U(x)*ka;
            db+=U(x)*kb;
          } else {
            a=basic::MultMontgomery(x,ka,q,qi);
            h=basic::MultMontgomery(x,kb,q,qi);
          }
        }
        if constexpr(D==4) {
          a=VR6Dot4(da,q,qi);
          h=VR6Dot4(db,q,qi);
        }
        if(main) {
          W mapped;
          if constexpr(Warp)mapped=__shfl_sync(0xffffffffu,local_b,src&31);
          else mapped=pseudo_b[src];
          h=basic::Add(h,mapped,q);
        }
      }
#pragma unroll
      for(int g=0;g<G;g++) {
        const W *pt=p.plaintext[b*G+g];
        if(!pt)continue;
        const W c=LoadHoistPlaintext(pt,i,p.log_stride);
        if constexpr(Grouped) {
          sums_a[g]+=U(a)*c;
          sums_b[g]+=U(h)*c;
        } else {
          sa[g]=basic::Add(sa[g],basic::MultMontgomery(a,c,q,qi),q);
          sb[g]=basic::Add(sb[g],basic::MultMontgomery(h,c,q,qi),q);
        }
      }
    }
    if constexpr(Grouped) {
#pragma unroll
      for(int g=0;g<G;g++){
        sa[g]=basic::Add(sa[g],VR6Dot4(sums_a[g],q,qi),q);
        sb[g]=basic::Add(sb[g],VR6Dot4(sums_b[g],q,qi),q);
      }
    }
  }
#pragma unroll
  for(int g=0;g<G;g++) {
    p.dst_a[g][i]=sa[g];
    p.dst_b[g][i]=sb[g];
  }
}
"""
LAUNCH=r"""
template<int B,int G,int D>
inline void VR6RotateLaunch(int mode,BSGSPointers<uint32_t> p,const uint32_t *primes,
    const int32_t *inv,int num_q,const uint32_t *pseudo,const uint32_t *zero,
    int blocks,int threads) {
  // If every nontrivial Galois factor is one modulo 4096, multiplying
  // an odd index preserves its bottom 12 bits. Reversing 17 bits leaves
  // the top 12 unchanged, hence every source belongs to the same warp.
  bool local=mode>=2;
  for(int b=0;b<B;b++)if(p.key_a[b*kFusedMaxKM] && (p.galois[b]&4095u)!=1u)local=false;
  if(local){
    if(mode==3)VR6Rotate<B,G,D,true,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
    else VR6Rotate<B,G,D,true,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
  } else {
    if(mode==3)VR6Rotate<B,G,D,false,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
    else VR6Rotate<B,G,D,false,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
  }
}
"""
def apply(src):
    kernel_end='} // namespace kernel\n'
    src=sub(src,kernel_end,BODY+LAUNCH+kernel_end)
    tag='  if (vr6_tile && num_digits==1 && num_gs==1) {'
    opt='''
  bool rotated=false;
  if constexpr(std::is_same_v<word,uint32_t>) {
    static const int priority=[]{
      const char *s=std::getenv("VR6_ROT");
      const int value=s?std::atoi(s):0;
      if(value<0 || value>3)std::abort();
      return value;
    }();
    if(priority && vr6_tile) {
'''
    for b,g,d in SHAPES:
        opt+=f'''      if(num_bs=={b} && num_gs=={g} && num_digits=={d}) {{
        kernel::VR6RotateLaunch<{b},{g},{d}>(priority,ptrs,primes,inv_primes,num_q,
            pseudo_b.data(),zero_a.data(),vr6_blocks,vr6_threads);
        rotated=true;
      }}
'''
    return sub(src,tag,opt+'    }\n  }\n  if(rotated) {{}} else '+tag.lstrip()).replace('if(rotated) {{}}','if(rotated) {}')
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    tuned=graph6.apply(git('show','HEAD:'+KEY),(a.root/graph6.HOOK).read_text())
    result=apply(tuned)
    dest=a.root/KEY
    if dest.read_text() not in (tuned,result):raise SystemExit('Expected graph6.py first')
    dest.write_text(tuned if a.restore else result)
