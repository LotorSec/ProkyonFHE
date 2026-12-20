"""VR7_ROT runtime bitmask for dense, full-slot 35_stc_first rotations.
1: When the source stays in the same warp, evaluate at natural positions
   before shuffling. 2: Use aligned coefficient pairs on the other tiles.
3: Both, prefer 1 where applicable. 4: skip D=1. 8: skip D=4.
16: group plaintext products in fours in the new kernels.
0: original path. Requires VR6_ROT=2 and VR6_FLAT=3 for all shapes.
No key layout, parameter, capture or data lifetime changes.
"""
from pathlib import Path
from patch5 import REV,sub
import argparse,subprocess,flat6
KEY=flat6.KEY
SHAPES=((8,2,4),(16,2,4),(32,1,1),(32,2,1))
BODY=r'''
// For a warp-local permutation compute the key dot at natural locations,
// reducing D or D+1 shuffles to two on the four-digit path. The two key
// streams here no longer depend on the coefficient permutation.
template<int B,int G,int D,bool Grouped>
__global__ void VR7Natural(const BSGSPointers<uint32_t> p,
    const uint32_t *primes,const int32_t *inv,int num_q,
    const uint32_t *pseudo_b,const uint32_t *zero_a) {
  using W=uint32_t;
  using U=uint64_t;
  const int i=blockIdx.x*blockDim.x+threadIdx.x;
  const int l=i>>16;
  const bool main=l<num_q;
  const W z=basic::BitReverse(i&65535,17)+1;
  const W q=basic::StreamingLoadConst(primes+l);
  const int32_t qi=basic::StreamingLoadConst(inv+l);
  const W local_b=pseudo_b[i];
  W saved[D], sa[G]{},sb[G]{};
#pragma unroll
  for(int d=0;d<D;d++)saved[d]=p.modup[d][i];
#pragma unroll
  for(int base=0;base<B;base+=4) {
    U ta[G]{},tb[G]{};
#pragma unroll
    for(int r=0;r<4;r++) {
      const int b=base+r;
      W a=0,h=0;
      if(b==0) {
        a=zero_a[i];
        h=local_b;
      } else {
        const int src_lane=basic::BitReverse(z*p.galois[b]-1,17)&31;
        const int ki=i+(main?0:p.key_extra[b]);
        U da=0,db=0;
#pragma unroll
        for(int d=0;d<D;d++){
          const int j=b*kFusedMaxKM+d;
          const W ka=basic::StreamingLoad(p.key_a[j]+ki);
          const W kb=basic::StreamingLoad(p.key_b[j]+ki);
          if constexpr(D==4){
            da+=U(saved[d])*ka;
            db+=U(saved[d])*kb;
          } else {
            a=basic::MultMontgomery(saved[d],ka,q,qi);
            h=basic::MultMontgomery(saved[d],kb,q,qi);
          }
        }
        if constexpr(D==4){
          a=VR6Dot4(da,q,qi);
          h=VR6Dot4(db,q,qi);
        }
        if(main)h=basic::Add(h,local_b,q);
        a=__shfl_sync(0xffffffffu,a,src_lane);
        h=__shfl_sync(0xffffffffu,h,src_lane);
      }
#pragma unroll
      for(int g=0;g<G;g++){
        const W *pt=p.plaintext[b*G+g];
        if((b*G+g==0 || b*G+g==B*G-1)&&!pt)continue;
        const W c=LoadHoistPlaintext(pt,i,p.log_stride);
        if constexpr(Grouped){
          ta[g]+=U(a)*c;
          tb[g]+=U(h)*c;
        } else {
          sa[g]=basic::Add(sa[g],basic::MultMontgomery(a,c,q,qi),q);
          sb[g]=basic::Add(sb[g],basic::MultMontgomery(h,c,q,qi),q);
        }
      }
    }
    if constexpr(Grouped){
#pragma unroll
      for(int g=0;g<G;g++){
        sa[g]=basic::Add(sa[g],VR6Dot4(ta[g],q,qi),q);
        sb[g]=basic::Add(sb[g],VR6Dot4(tb[g],q,qi),q);
      }
    }
  }
#pragma unroll
  for(int g=0;g<G;g++) {
    p.dst_a[g][i]=sa[g];
    p.dst_b[g][i]=sb[g];
  }
}

// Adjacent outputs differ by 2^16 before multiplying by the odd Galois
// factor. Modulo 2^17 this difference remains 2^16. Thus the source pair
// is also aligned and only the order needs correction.
__device__ __forceinline__ void VR7PairKey(uint32_t *x,const uint32_t *p){
#if defined(__CUDA_ARCH__)
  asm("ld.global.cs.v2.u32 {%0,%1},[%2];":"=r"(x[0]),"=r"(x[1]):"l"(p));
#else
  x[0]=p[0];x[1]=p[1];
#endif
}
template<int B,int G,int D,bool Grouped>
__global__ void VR7Pair(const BSGSPointers<uint32_t> p,
    const uint32_t *primes,const int32_t *inv,int num_q,
    const uint32_t *pseudo_b,const uint32_t *zero_a) {
  using W=uint32_t;
  using U=uint64_t;
  const int i=(blockIdx.x*blockDim.x+threadIdx.x)*2;
  const int l=i>>16;
  const bool main=l<num_q;
  const W z=basic::BitReverse(i&65535,17)+1;
  const W q=basic::StreamingLoadConst(primes+l);
  const int32_t qi=basic::StreamingLoadConst(inv+l);
  alignas(8) W sa[G][2]{},sb[G][2]{};
#pragma unroll
  for(int base=0;base<B;base+=4) {
    U ta[G][2]{},tb[G][2]{};
#pragma unroll
    for(int r=0;r<4;r++) {
      const int b=base+r;
      alignas(8) W a[2]{},h[2]{};
      if(b==0) {
        basic::VectorizedMove<W,2>(a,zero_a+i);
        basic::VectorizedMove<W,2>(h,pseudo_b+i);
      } else {
        const int pos=(l<<16)+basic::BitReverse(z*p.galois[b]-1,17);
        const int src=pos&~1;
        const int ki=src+(main?0:p.key_extra[b]);
        U da[2]{},db[2]{};
#pragma unroll
        for(int d=0;d<D;d++){
          const int j=b*kFusedMaxKM+d;
          alignas(8) W x[2],ka[2],kb[2];
          basic::VectorizedMove<W,2>(x,p.modup[d]+src);
          VR7PairKey(ka,p.key_a[j]+ki);
          VR7PairKey(kb,p.key_b[j]+ki);
#pragma unroll
          for(int k=0;k<2;k++){
            if constexpr(D==4){
              da[k]+=U(x[k])*ka[k];
              db[k]+=U(x[k])*kb[k];
            }else{
              a[k]=basic::MultMontgomery(x[k],ka[k],q,qi);
              h[k]=basic::MultMontgomery(x[k],kb[k],q,qi);
            }
          }
        }
        alignas(8) W pseudo[2];
        if(main)basic::VectorizedMove<W,2>(pseudo,pseudo_b+src);
#pragma unroll
        for(int k=0;k<2;k++){
          if constexpr(D==4){
            a[k]=VR6Dot4(da[k],q,qi);
            h[k]=VR6Dot4(db[k],q,qi);
          }
          if(main)h[k]=basic::Add(h[k],pseudo[k],q);
        }
        if(pos&1){
          const W t=a[0],u=h[0];
          a[0]=a[1];a[1]=t;
          h[0]=h[1];h[1]=u;
        }
      }
#pragma unroll
      for(int g=0;g<G;g++){
        const W *pt=p.plaintext[b*G+g];
        if((b*G+g==0 || b*G+g==B*G-1)&&!pt)continue;
        W c[2];
        if(p.log_stride)c[0]=c[1]=pt[i>>p.log_stride];
        else VR7PairKey(c,pt+i);
#pragma unroll
        for(int k=0;k<2;k++){
          if constexpr(Grouped){
            ta[g][k]+=U(a[k])*c[k];
            tb[g][k]+=U(h[k])*c[k];
          } else {
            sa[g][k]=basic::Add(sa[g][k],basic::MultMontgomery(a[k],c[k],q,qi),q);
            sb[g][k]=basic::Add(sb[g][k],basic::MultMontgomery(h[k],c[k],q,qi),q);
          }
        }
      }
    }
    if constexpr(Grouped){
#pragma unroll
      for(int g=0;g<G;g++){
#pragma unroll
        for(int k=0;k<2;k++){
          sa[g][k]=basic::Add(sa[g][k],VR6Dot4(ta[g][k],q,qi),q);
          sb[g][k]=basic::Add(sb[g][k],VR6Dot4(tb[g][k],q,qi),q);
        }
      }
    }
  }
#pragma unroll
  for(int g=0;g<G;g++) {
    basic::VectorizedMove<W,2>(p.dst_a[g]+i,sa[g]);
    basic::VectorizedMove<W,2>(p.dst_b[g]+i,sb[g]);
  }
}
'''
LAUNCH=r'''
  if constexpr((D==4 && (B==8 || B==16) && G==2) ||
               (D==1 && B==32 && G<=2)){
    const char* setting=std::getenv("VR7_ROT");
    const int mask=setting?std::atoi(setting):0;
    if(mask<0 || mask>31)std::abort();
    if(dense && (mask&3) && !(mask&(D==1?4:8))){
      const bool grouped=mask&16;
      if((mask&1) && local){
        if(grouped)VR7Natural<B,G,D,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
        else VR7Natural<B,G,D,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
        return;
      }
      if((mask&2) && !(blocks&1)){
        auto good=[](const uint32_t* x){return (reinterpret_cast<std::size_t>(x)&7u)==0;};
        bool aligned=good(zero)&&good(pseudo);
        for(int d=0;d<D;d++)aligned&=good(p.modup[d]);
        for(int g=0;g<G;g++)aligned&=good(p.dst_a[g])&&good(p.dst_b[g]);
        for(int b=1;b<B;b++){
          aligned&=!(p.key_extra[b]&1) && (p.galois[b]&1);
          for(int d=0;d<D;d++){
            int j=b*kFusedMaxKM+d;
            aligned&=good(p.key_a[j])&&good(p.key_b[j]);
          }
        }
        if(!p.log_stride)for(int j=0;j<B*G;j++)aligned&=good(p.plaintext[j]);
        if(aligned){
          if(grouped)VR7Pair<B,G,D,true><<<blocks/2,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
          else VR7Pair<B,G,D,false><<<blocks/2,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
          return;
        }
      }
    }
  }
'''
def apply(src,restore=False):
    def add(s,at,content):
        return sub(s,content+at,at) if restore else sub(s,at,content+at)
    z=add(src,'template<int B,int G,int D>\ninline void VR6RotateLaunch(',BODY)
    return add(z,'  if(dense){\n    if(local) {',LAUNCH)
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',type=Path,default=Path('cheddar'))
    parser.add_argument('--restore',action='store_true')
    a=parser.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:raise ValueError('Unexpected revision')
    path=a.root/KEY
    before=path.read_text()
    if not a.restore and 'void VR7Natural(' in before:raise ValueError('Already installed')
    after=apply(before,a.restore)
    if apply(after,not a.restore)!=before:raise ValueError('Round trip mismatch')
    path.write_text(after)
