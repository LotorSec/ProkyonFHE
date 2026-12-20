"""Optional Cheddar uint32 graph optimization for full-slot relinearization.
Combines existing PAccum and CAccum into one pass at unmodified dimensions.
Uses the existing, separate ModUp and ModDown. Apply after any Phase 5/6
tuning and rebuild the library. Use --restore to return to stock here only.
"""
import argparse,subprocess
from pathlib import Path
from patch5 import REV,sub
CPP='src/core/Context.cpp'
CUDA='src/core/ModSwitch.cu'
PACK=r"""
struct VR6RelinPack {
  const uint32_t *up[4]{}, *kb[4]{}, *ka[4]{};
  const uint32_t *src_b{}, *src_a{}, *prod{}, *primes{};
  const int32_t *inv{};
  uint32_t *dst_b{}, *dst_a{};
  int num_q{}, extra{};
};
void VR6RelinLaunch(const VR6RelinPack &p,int digits,int limbs);
"""
KERNEL=r"""
namespace kernel {
template<int D>
__global__ void VR6Relin(VR6RelinPack p) {
  const int i=blockIdx.x*blockDim.x+threadIdx.x;
  const int l=i>>16;
  const bool main=l<p.num_q;
  const int ki=i+(main?0:p.extra);
  const uint32_t q=basic::StreamingLoadConst(p.primes+l);
  const int32_t qi=basic::StreamingLoadConst(p.inv+l);
  uint32_t b=0,a=0;
#pragma unroll
  for(int d=0;d<D;d++) {
    const uint32_t x=basic::StreamingLoad(p.up[d]+i);
    const uint32_t kb=basic::StreamingLoad(p.kb[d]+ki);
    const uint32_t ka=basic::StreamingLoad(p.ka[d]+ki);
    b=basic::Add(b,basic::MultMontgomery(x,kb,q,qi),q);
    a=basic::Add(a,basic::MultMontgomery(x,ka,q,qi),q);
  }
  if(main) {
    const uint32_t c=basic::StreamingLoadConst(p.prod+l);
    const uint32_t yb=basic::StreamingLoad(p.src_b+i);
    const uint32_t ya=basic::StreamingLoad(p.src_a+i);
    b=basic::Add(b,basic::MultMontgomery(c,yb,q,qi),q);
    a=basic::Add(a,basic::MultMontgomery(c,ya,q,qi),q);
  }
  p.dst_b[i]=b;
  p.dst_a[i]=a;
}
}  // namespace kernel
"""
LAUNCH=r"""
void VR6RelinLaunch(const VR6RelinPack &p,int digits,int limbs) {
  constexpr int t=128;
  const int blocks=limbs*(65536/t);
  switch(digits) {
    case 1: kernel::VR6Relin<1><<<blocks,t,0,gpu::stream()>>>(p); break;
    case 2: kernel::VR6Relin<2><<<blocks,t,0,gpu::stream()>>>(p); break;
    case 3: kernel::VR6Relin<3><<<blocks,t,0,gpu::stream()>>>(p); break;
    case 4: kernel::VR6Relin<4><<<blocks,t,0,gpu::stream()>>>(p); break;
    default: AssertTrue(false,"VR6RelinLaunch invalid dimensions");
  }
}
"""
BRANCH=r"""
    if constexpr(std::is_same_v<word,uint32_t>) {
      const int first=prime_offset/num_aux;
      const int digits=beta-first;
      if(param_.degree_==65536 && a.GetNumSlots()==32768 && level>0 &&
          digits>0 && digits<=4) {
        AssertTrue(key.GetBeta()>=beta && key.GetNP().GetNumQ()>=padded_num_q &&
                   static_cast<int>(mod_up_result.size())==beta,
                   "VR6Relin incompatible key");
        NPInfo np(a_np.num_main_,a_np.num_ter_,num_aux);
        accum.RemoveRx();
        accum.ModifyNP(np);
        accum.SetScale(a.GetScale());
        accum.SetNumSlots(a.GetNumSlots());
        VR6RelinPack p;
        p.primes=param_.GetPrimesPtr(np);
        p.inv=param_.GetInvPrimesPtr(np);
        p.prod=p_prod.data();
        p.num_q=num_q;
        p.extra=key.AxConstView(first,prime_offset).QSize()-num_q*param_.degree_;
        p.src_b=a.BxConstView().data();
        p.src_a=a.AxConstView().data();
        p.dst_b=accum.BxView().data();
        p.dst_a=accum.AxView().data();
        for(int d=0;d<digits;d++) {
          p.up[d]=mod_up_result[first+d].data();
          p.kb[d]=key.BxConstView(first+d,prime_offset).data();
          p.ka[d]=key.AxConstView(first+d,prime_offset).data();
        }
        VR6RelinLaunch(p,digits,np.GetNumTotal());
        return;
      }
    }
"""
def apply(cpp,cu):
    ns='namespace cheddar {\n'
    needle='    mod_switcher.ModUp(mod_up_result_view, a.RxConstView());\n'
    cpp='#include <type_traits>\n#include <cstdint>\n'+sub(cpp,ns,ns+PACK)
    cpp=sub(cpp,needle,needle+BRANCH)
    cu='#include "core/Execution.h"\n'+sub(cu,ns,ns+PACK+KERNEL+LAUNCH)
    return cpp,cu
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    names=(CPP,CUDA)
    originals=[git('show','HEAD:'+k) for k in names]
    updated=apply(*originals)
    for k,x,y in zip(names,originals,updated):
        if (a.root/k).read_text() not in (x,y):
            raise SystemExit('Unexpected local edit in '+k)
    for k,t in zip(names,originals if a.restore else updated):
        (a.root/k).write_text(t)
