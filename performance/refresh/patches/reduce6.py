"""Fuse the second ModUp NTT phase with relinearization on all+v8.

Apply after relin6, mirror6, post6 and vector6. No public header changes.
Set VR6_FUSE=1 for a per-term modular sum or 2 for the existing grouped sum.
The default 0 retains the separate kernels. Undo before changing overlays.
"""
from pathlib import Path
import argparse,subprocess
import relin6,vector6
REV=relin6.REV
PATHS=('src/core/Context.cpp','src/core/ModSwitch.cu','src/core/NTT.cu')
DESC=r"""
// This descriptor lives only on the submitting CPU thread. ModUp records
// the twiddle table for the deferred phase. The consuming launch receives
// a by-value copy on the parent stream after all digit workers rejoin.
struct VR6FuseInfo {
  const uint32_t* tw{};
  int tw_extra{};
};
extern thread_local VR6FuseInfo *vr6Deferred;
"""
PROTO=r"""
void VR6FuseLaunch(VR6RelinPack, VR6FuseInfo, const uint32_t*,int,int,int,int);
struct VR6FuseGuard {
  VR6FuseInfo *old;
  explicit VR6FuseGuard(VR6FuseInfo* next):old(vr6Deferred){vr6Deferred=next;}
  ~VR6FuseGuard(){vr6Deferred=old;}
};
"""
BEFORE=r"""
    VR6FuseInfo deferred{};
    int fused_mode=0;
    if constexpr(std::is_same_v<word,uint32_t>){
      static const int request=[]{
        const char *v=std::getenv("VR6_FUSE");
        int m=v?std::atoi(v):0;
        if(m<0 || m>2)std::abort();
        return m;
      }();
      if(request && param_.degree_==65536 && a.GetNumSlots()==32768 &&
         level>0 && num_aux==12 && prime_offset>=0 && prime_offset<12 &&
         beta>=1 && beta<=4 && padded_num_q>12*(beta-1) &&
         padded_num_q<=12*beta && a_np.GetNumQ()==num_q) fused_mode=request;
    }
    {
      VR6FuseGuard scope(fused_mode?&deferred:nullptr);
      mod_switcher.ModUp(mod_up_result_view, a.RxConstView());
    }
"""
CONSUME=r"""
        if(fused_mode) {
          AssertTrue(deferred.tw!=nullptr && first==0 && digits==beta &&
                     p.extra>=0,"VR6Fuse incomplete ModUp");
          VR6FuseLaunch(p,deferred,a.RxConstView().data(),prime_offset,
                        digits,np.GetNumTotal(),fused_mode);
          return;
        }
"""
DEFER=r"""
  if constexpr(sizeof(word)==4) {
    if(vr6Deferred){
      AssertTrue(log_degree==16 && np.num_aux_==12 &&
          (!vr6Deferred->tw || (vr6Deferred->tw==tw_ptr &&
            vr6Deferred->tw_extra==main_left)), "VR6Fuse inconsistent transform");
      vr6Deferred->tw=tw_ptr;
      vr6Deferred->tw_extra=main_left;
      return;
    }
  }
"""
CUDA=vector6.REDUCE.replace('VR6KReduce','VR6FReduce')+r"""
// One block owns 512 coefficients at a single modulus. For each digit the
// original Phase2 output stays in eight registers per thread. Every branch
// guarding a barrier is uniform across the block.
template<bool Grouped>
__global__ void __launch_bounds__(64,Grouped?12:16) VR6Fuse(VR6RelinPack p,VR6FuseInfo info,
                        const uint32_t *rx,int bias,int digits) {
  using W=uint32_t;
  using S=int32_t;
  using Acc=typename std::conditional<Grouped,uint64_t,uint32_t>::type;
  extern __shared__ char shared_mem[];
  auto *tmp=reinterpret_cast<S*>(shared_mem);
  const int lane=threadIdx.x;
  const int limb=blockIdx.y;
  const bool main=limb<p.num_q;
  const W q=basic::StreamingLoadConst(p.primes+limb);
  const S qi=basic::StreamingLoadConst(p.inv+limb);
  const int row=(limb<<16)+(blockIdx.x<<9);
  const int pos=row+(lane<<3);
  const int kp=pos+(main?0:p.extra);
  const W *w=info.tw+((limb+(main?0:info.tw_extra))<<16);
  const int tw=8192+(blockIdx.x<<6)+lane;
  Acc aa[8]{},bb[8]{};
  const int preserved=main?(limb+bias)/12:-1;
#pragma unroll 1
  for(int d=0;d<digits;d++){
    S local[8];
    if(d==preserved) {
      // Original Q rows are already in the transform domain.
      vr6Read<S,8,16>(local,reinterpret_cast<const S*>(rx)+pos);
    } else {
      const W *up=d<2?(d==0?p.up[0]:p.up[1]):(d==2?p.up[2]:p.up[3]);
      const auto *src=reinterpret_cast<const S*>(up)+row+lane;
#pragma unroll
      for(int j=0;j<8;j++)local[j]=basic::StreamingLoad(src+(j<<6));
      MultiRadixNTTFirst<W,8,3>(local,tw>>6,w,q,qi);
      // Finish all prior reads before recycling the tile for this digit.
      if(d!=0)__syncthreads();
#pragma unroll
      for(int j=0;j<8;j++)tmp[vr6Address<W,16>(lane+(j<<6))]=local[j];
      __syncthreads();
      const int mid=((lane>>3)<<6)+(lane&7);
#pragma unroll
      for(int j=0;j<8;j++)local[j]=tmp[vr6Address<W,16>(mid+(j<<3))];
      MultiRadixNTT<W,8,3>(local,tw>>3,w,q,qi);
#pragma unroll
      for(int j=0;j<8;j++)tmp[vr6Address<W,16>(mid+(j<<3))]=local[j];
      __syncthreads();
#pragma unroll
      for(int j=0;j<8;j++)local[j]=tmp[vr6Address<W,16>((lane<<3)+j)];
      MultiRadixNTT<W,8,3>(local,tw,w,q,qi);
#pragma unroll
      for(int j=0;j<8;j++)basic::AddIfNegative<W>(local[j],q);
    }
    const W* ka=d<2?(d==0?p.ka[0]:p.ka[1]):(d==2?p.ka[2]:p.ka[3]);
    const W* kb=d<2?(d==0?p.kb[0]:p.kb[1]):(d==2?p.kb[2]:p.kb[3]);
    W keys[8];
    vr6Read<W,8,16>(keys,ka+kp);
#pragma unroll
    for(int j=0;j<8;j++){
      if constexpr(Grouped)aa[j]+=uint64_t(W(local[j]))*keys[j];
      else aa[j]=basic::Add(aa[j],basic::MultMontgomery(W(local[j]),keys[j],q,qi),q);
    }
    vr6Read<W,8,16>(keys,kb+kp);
#pragma unroll
    for(int j=0;j<8;j++){
      if constexpr(Grouped)bb[j]+=uint64_t(W(local[j]))*keys[j];
      else bb[j]=basic::Add(bb[j],basic::MultMontgomery(W(local[j]),keys[j],q,qi),q);
    }
  }
  W a[8],b[8];
#pragma unroll
  for(int j=0;j<8;j++){
    if constexpr(Grouped){
      a[j]=VR6FReduce(aa[j],q,qi);
      b[j]=VR6FReduce(bb[j],q,qi);
    } else {a[j]=aa[j]; b[j]=bb[j];}
  }
  if(main) {
    const W c=basic::StreamingLoadConst(p.prod+limb);
    W y[8];
    vr6Read<W,8,16>(y,p.src_a+pos);
#pragma unroll
    for(int j=0;j<8;j++)a[j]=basic::Add(a[j],basic::MultMontgomery(y[j],c,q,qi),q);
    vr6Read<W,8,16>(y,p.src_b+pos);
#pragma unroll
    for(int j=0;j<8;j++)b[j]=basic::Add(b[j],basic::MultMontgomery(y[j],c,q,qi),q);
  }
  vr6Write<W,8,16>(p.dst_a+pos,a);
  vr6Write<W,8,16>(p.dst_b+pos,b);
}
"""
LAUNCH=r"""
thread_local VR6FuseInfo *vr6Deferred=nullptr;
void VR6FuseLaunch(VR6RelinPack p, VR6FuseInfo info, const uint32_t *rx,
                   int bias,int digits,int limbs,int mode) {
  AssertTrue(limbs==p.num_q+12 && digits>0 && digits<=4 &&
      bias>=0 && bias<12 && p.num_q+bias<=12*digits &&
      p.num_q+bias>12*(digits-1), "VR6Fuse bad layout");
  const dim3 grid(128,limbs);
  if(mode==2)kernel::VR6Fuse<true><<<grid,64,2048,gpu::stream()>>>(p,info,rx,bias,digits);
  else kernel::VR6Fuse<false><<<grid,64,2048,gpu::stream()>>>(p,info,rx,bias,digits);
}
"""
def transform(cpp,mod,ntt,restore=False):
    def swap(s,k,v):
        return relin6.sub(s,v,k) if restore else relin6.sub(s,k,v)
    if not all(x in ntt for x in ['void vr6Read(','void vr6Write(','int vr6Address(', 'if constexpr (Batched', 'Config::OFTwiddle() && !(sizeof(word)==4 && log_degree==16)']):
        raise ValueError('Use the all v8 + mirror6 + post6 configuration')
    if 'VR6Launch<' in ntt or 'VR6Width<' in ntt:raise ValueError('Use the 7+9 transform')
    tag='namespace cheddar {\n'
    cpp=swap(cpp,tag+relin6.PACK,'#include <cstdlib>\n'+tag+relin6.PACK+DESC+PROTO)
    cpp=swap(cpp,'    mod_switcher.ModUp(mod_up_result_view, a.RxConstView());\n',BEFORE)
    tag2='        VR6RelinLaunch(p,digits,np.GetNumTotal());\n'
    cpp=swap(cpp,tag2,CONSUME+tag2)
    mod=swap(mod,tag,tag+DESC)
    for plan in ('local','plan'):
        key='VR6MirrorScope scope(fuse?&'+plan+':nullptr);'
        mod=swap(mod,key,key.replace('fuse?', 'fuse && !vr6Deferred?'))
    mod=swap(mod,'    if(!fuse)\n      cudaMemcpyAsync(', '    if(!fuse && !vr6Deferred)\n      cudaMemcpyAsync(')
    ntt=swap(ntt,tag,'#include <type_traits>\n'+tag+relin6.PACK+DESC)
    a=ntt.index('void NTTHandler<word>::NTTForModUp(')
    b=ntt.index('void NTTHandler<word>::NTTForModDown(',a)
    key='  // Phase 2\n'
    ntt=ntt[:a]+swap(ntt[a:b],key,DEFER+key)+ntt[b:]
    key='}  // namespace kernel\n'
    ntt=swap(ntt,key,CUDA+key+LAUNCH)
    return cpp,mod,ntt
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',type=Path,default=Path('cheddar'))
    parser.add_argument('--restore',action='store_true')
    a=parser.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unexpected Cheddar revision')
    files=[a.root/f for f in PATHS]
    before=tuple(f.read_text() for f in files)
    after=transform(*before,a.restore)
    if transform(*after,not a.restore)!=before:raise SystemExit('Source roundtrip failed')
    for f,s in zip(files,after):f.write_text(s)
    print('VR6_FUSE', 'removed' if a.restore else 'installed')
