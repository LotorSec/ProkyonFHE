"""Optional Cheddar full-complex transform changes. Run after wide5.py.
VR6_HOIST selects flags 1 = static digit loops and 2 = fused giant step.
"""
from pathlib import Path
import argparse,subprocess
from patch5 import REV,sub
KEY='src/extension/Hoist.cu'
HOOK='src/extension/HoistKernels.cuh'
PRE=r'''
namespace kernel {
static int VR6Flags() {
  static const int mode=[]{
    const char *s=std::getenv("VR6_HOIST");
    int k=s?std::atoi(s):0;
    if(k<0 || k>3)std::abort();
    return k;
  }();
  return mode;
}

template<class W>
struct VR6RotPtrs {
  const W *up[4]{};
  const W *kb[4]{};
  const W *ka[4]{};
  const W *src_b{};
  W *dst_b{};
  W *dst_a{};
  uint32_t gf{};
  int extra{};
};

// Fuse MultKeyNoModDown + Permute + Add + the corresponding Bx term
// from PermuteAccum. HoistHandler allocates independent inputs. This
// launch's (i -> src) is the original Permute gather within each limb.
template<int D,class W>
__global__ void VR6Giant(VR6RotPtrs<W> p,const W *primes,
                         const make_signed_t<W> *inv,int num_q,bool add) {
  int i=blockIdx.x*blockDim.x+threadIdx.x;
  int limb=i>>16;
  const W q=basic::StreamingLoadConst(primes+limb);
  const auto qi=basic::StreamingLoadConst(inv+limb);
  const uint32_t z=basic::BitReverse(i&65535,17)+1;
  const int src=(limb<<16)+basic::BitReverse(z*p.gf-1,17);
  const int kidx=src+(limb>=num_q?p.extra:0);
  W b=0,a=0;
#pragma unroll
  for(int d=0;d<D;++d) {
    const W x=basic::StreamingLoad(p.up[d]+src);
    const W b0=basic::StreamingLoad(p.kb[d]+kidx);
    const W a0=basic::StreamingLoad(p.ka[d]+kidx);
    b=basic::Add(b,basic::MultMontgomery(x,b0,q,qi),q);
    a=basic::Add(a,basic::MultMontgomery(x,a0,q,qi),q);
  }
  b=basic::Add(b,p.src_b[src],q);
  if(add) {
    b=basic::Add(b,p.dst_b[i],q);
    a=basic::Add(a,p.dst_a[i],q);
  }
  p.dst_b[i]=b;
  p.dst_a[i]=a;
}
'''
LAUNCH=r'''
  const bool vr6_giant = (kernel::VR6Flags()&2) && sizeof(word)==4 &&
      degree==65536 && num_slots==32768 && num_digits>=1 && num_digits<=4;
  if(vr6_giant) {
    bool add=gs_idx_0_exists;
    for(const auto &[rot,ct]:accum) {
      if(rot==0)continue;
      AssertTrue(rot>0 && rot<degree/2,"unexpected GS rotation");
      auto down=tmp_moddown.View(0);
      mod_switcher.ModDown(down,ct.AxConstView());
      mod_switcher.ModUp(tmp_modup_view,down);
      const auto &key=evk_map.GetRotationKey(rot);
      AssertTrue(key.GetBeta()>=beta && key.GetNP().num_aux_==num_p &&
                 key.GetNP().GetNumQ()>=num_q+prime_offset,
                 "VR6 incompatible giant step key");
      kernel::VR6RotPtrs<word> p;
      p.gf=param.GetGaloisFactor(rot);
      p.extra=key.AxConstView(0,prime_offset).QSize()-num_q*degree;
      p.src_b=ct.BxConstView().data();
      p.dst_b=final_accum->bx_.data();
      p.dst_a=final_accum->ax_.data();
      for(int k=0;k<num_digits;++k) {
        p.up[k]=tmp_modup[first_digit+k].data();
        p.kb[k]=key.bx_[first_digit+k].data()+prime_offset*degree;
        p.ka[k]=key.ax_[first_digit+k].data()+prime_offset*degree;
      }
      constexpr int t=128;
      int grid=np.GetNumTotal()*degree/t;
      switch(num_digits){
        case 1: kernel::VR6Giant<1><<<grid,t,0,gpu::stream()>>>(p,primes,inv_primes,num_q,add); break;
        case 2: kernel::VR6Giant<2><<<grid,t,0,gpu::stream()>>>(p,primes,inv_primes,num_q,add); break;
        case 3: kernel::VR6Giant<3><<<grid,t,0,gpu::stream()>>>(p,primes,inv_primes,num_q,add); break;
        case 4: kernel::VR6Giant<4><<<grid,t,0,gpu::stream()>>>(p,primes,inv_primes,num_q,add); break;
      }
      add=true;
    }
    AssertTrue(add,"VR6 missing giant-step output");
    EvaluateFinalModDown(context,res,*final_accum,input.GetNumSlots(),input.GetScale());
    return;
  }
'''
def kernels(header):
    key='__global__ void BSGSFusedKernel('
    block=key+header.split(key)[1].split('\n}\n')[0]+'\n}\n'
    block=sub(block,key,'template <typename word, int GSPerLane, int D>\n__global__ void VR6Tile(')
    block=sub(block,'int num_gs, int num_digits,','int num_gs,')
    block=sub(block,'const HoistWarpTile tile(Direct ? 5 : log_lanes);','const HoistWarpTile tile(5);')
    block=sub(block,'    if constexpr (!Direct) {\n      result_b = tile.Broadcast(result_b);\n      result_a = tile.Broadcast(result_a);\n    }','')
    block=sub(block,'const int log_degree = cm_log_degree();','constexpr int log_degree = 16;')
    block=sub(block,'        for (int k = 0; k < num_digits; ++k) {','#pragma unroll\n        for (int k = 0; k < D; ++k) {')
    return PRE+block+'\n} // namespace kernel\n'
def apply(src,header):
    cc='#include <cstdlib>\n'+sub(src,'namespace cheddar {\n','namespace cheddar {\n'+kernels(header))
    k='  kernel::LaunchBSGSFused(ptrs, num_bs, num_gs, num_digits, primes, inv_primes,'
    opts=[]
    for d in (1,4):
        for g in (1,2,4,8):
            opts.append(f'''if (vr6_tile && num_digits=={d} && num_gs=={g}) {{
    kernel::VR6Tile<word,{g},{d}><<<vr6_blocks,vr6_threads,0,gpu::stream()>>>(
      ptrs,num_bs,num_gs,primes,inv_primes,num_q,pseudo_b.data(),zero_a.data(),5);
  }}''')
    cc=sub(cc,k,'''  const bool vr6_tile=(kernel::VR6Flags()&1) && degree==65536 && sizeof(word)==4 && num_slots==32768;
  const int vr6_threads=kernel::kHoistBlockSize;
  const int vr6_blocks=np.GetNumTotal()*degree/vr6_threads;
  '''+' else '.join(opts)+' else\n'+k)
    pre,post=cc.split('void HoistHandler<word>::EvaluateFusedBSGS(')
    post=sub(post,'  bool first = true;',LAUNCH+'\n  bool first = true;')
    return pre+'void HoistHandler<word>::EvaluateFusedBSGS('+post
if __name__=='__main__':
    a=argparse.ArgumentParser()
    a.add_argument('--root',type=Path,default=Path('cheddar'))
    a.add_argument('--restore',action='store_true')
    args=a.parse_args()
    def git(*s):return subprocess.check_output(['git','-C',str(args.root),*s]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected upstream revision')
    src=git('show','HEAD:'+KEY)
    dst=apply(src,(args.root/HOOK).read_text())
    target=args.root/KEY
    if target.read_text() not in (src,dst):raise SystemExit('Unrecognized Hoist.cu content')
    target.write_text(src if args.restore else dst)
