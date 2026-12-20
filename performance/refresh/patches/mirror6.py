"""Combine the Q-limb inverse transforms and retain the original input in one pass.

Apply after ntt6 or v8ntt6 and optional relin6. Use --restore before changing
one of those source patches. VR6_MIRROR defaults to 2. 0 = original, 1 = copy
from registers per digit, 2 = merged inverse plus register copy, 3 = merged
inverse with original device copies. All options retain every Q-limb output.
"""
import argparse,subprocess
from pathlib import Path
REV='ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a'
NTT='src/core/NTT.cu'
MOD='src/core/ModSwitch.cu'

PLAN=r"""
// Only the host launch needs this thread-local pointer. Each captured CUDA
// node owns a by-value copy of the arguments. No host pointers reach the GPU.
struct VR6Mirror {
  int32_t *a{}, *b{}, *c{}, *d{};
  int bias{}, offset{};
};
"""
SCOPE=r"""
extern thread_local const VR6Mirror *vr6mirror;
struct VR6MirrorScope {
  const VR6Mirror *prev;
  explicit VR6MirrorScope(const VR6Mirror* now):prev(vr6mirror){vr6mirror=now;}
  ~VR6MirrorScope(){vr6mirror=prev;}
};
"""
COPY=r"""
  if constexpr (Mirror && sizeof(word)==4 && log_degree==16) {
    int limb = y_idx + plan.offset;
    int j = limb + plan.bias;
    auto *out=j<24 ? (j<12?plan.a:plan.b) : (j<36?plan.c:plan.d);
    MOVE(out + (limb << 16) + (x_idx << kStageMerging), local);
  }
"""
LAUNCH=r"""
    if constexpr (sizeof(word)==4 && decltype(j)::value==16) {
      if(vr6mirror) {
        kernel::INTTPhase1<word, j, true><<<grid_dim, block_dim, shared_mem_size, gpu::stream()>>>(
            dst_ptr, primes, inv_primes, tw_ptr, tw_msb_ptr, main_left,
            num_q_primes, src_ptr_list, *vr6mirror);
        return;
      }
    }
"""
PRE=r"""
  static const int vr6Policy = [](){
    const auto *v=std::getenv("VR6_MIRROR");
    int p=v?std::atoi(v):2;
    if(p<0 || p>3)std::abort();
    return p;
  }();
  // This particular packing has at most four 12-prime digits.
  const int policy = sizeof(word)==4 && degree==65536 && num_aux_==12 &&
      beta_>=1 && beta_<=4 && prime_offset>=0 && padded_num_q_primes<=12*beta_
      ?vr6Policy:0;
  const bool fuse = policy==1 || policy==2;
  const bool merge = policy==2 || policy==3;
  VR6Mirror plan{};
  if (fuse) {
    plan.bias=prime_offset;
    int32_t** dest[4]={&plan.a,&plan.b,&plan.c,&plan.d};
    for(int d=0;d<beta_;++d){
      if((d+1)*12<=prime_offset || d*12>=padded_num_q_primes) continue;
      auto &out=dst.at(d);
      AssertTrue(out.QSize()==degree*num_q_primes && out.AuxSize()==degree*num_aux_,
                 "VR6Mirror incompatible destination");
      *dest[d]=reinterpret_cast<int32_t*>(out.data());
    }
  }
  // The worker fork follows this parent-stream launch. Original Q residues
  // land outside the region written by each subsequent BConv and NTT.
  if(merge){
    auto view=src_intt.View();
    VR6MirrorScope scope(fuse?&plan:nullptr);
    ntt_handler_.INTTAndMultConst(view,np,src,mod_up1_.ConstView(),true,0,num_q_primes);
  }
"""
DIGIT=r"""
    if(!merge){
      auto view=src_intt.View();
      VR6Mirror local=plan;
      local.offset=prime_index_start;
      VR6MirrorScope scope(fuse?&local:nullptr);
      ntt_handler_.INTTAndMultConst(view,np,src,mod_up1_.ConstView(),true,
                                   prime_index_start,prime_index_end);
    }
    if(!fuse)
"""
OLD=r"""    auto view = src_intt.View();
    ntt_handler_.INTTAndMultConst(view, np, src, mod_up1_.ConstView(), true,
                                 prime_index_start, prime_index_end);
"""
def replace(s,a,b):
    if s.count(a)!=1:raise ValueError('Unexpected input around '+a[:60])
    return s.replace(a,b)
def transform(ntt,mod,undo=False):
    def swap(s,a,b):return replace(s,b,a) if undo else replace(s,a,b)
    ns='namespace cheddar {\n'
    ntt=swap(ntt,ns,ns+PLAN+'thread_local const VR6Mirror *vr6mirror=nullptr;\n')
    orig='template <typename word, int log_degree>\n__global__ void INTTPhase1('
    ntt=swap(ntt,orig,orig.replace('log_degree>','log_degree, bool Mirror=false>'))
    orig='const InputPtrList<make_signed_t<word>, 1> src) {\n  // Shared memory initialization'
    a=ntt.index('__global__ void INTTPhase1(')
    b=ntt.index('  // INTT main',a)
    section=swap(ntt[a:b],orig,orig.replace('src) {','src, VR6Mirror plan = {}) {'))
    ntt=ntt[:a]+section+ntt[b:]
    move='vr6Write<signed_word,kPerThreadElems,log_degree>' if 'void vr6Write(' in ntt else 'basic::VectorizedMove<signed_word,kPerThreadElems>'
    ntt=swap(ntt,'  // INTT main\n',COPY.replace('MOVE',move)+'  // INTT main\n')
    a=ntt.index('void NTTHandler<word>::INTTAndMultConst(')
    b=ntt.index('void NTTHandler<word>::NTTForModUp(',a)
    orig='    kernel::INTTPhase1<word, j><<<'
    section=swap(ntt[a:b],orig,LAUNCH+orig)
    ntt=ntt[:a]+section+ntt[b:]
    mod=swap(mod,ns,'#include <cstdlib>\n'+ns+PLAN+SCOPE)
    orig='  gpu::parallel_for(beta_, [&](int i) {'
    mod=swap(mod,orig,PRE+orig)
    mod=swap(mod,OLD+'    cudaMemcpyAsync(',DIGIT+'      cudaMemcpyAsync(')
    return ntt,mod
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unknown Cheddar code')
    files=[a.root/NTT,a.root/MOD]
    before=tuple(f.read_text() for f in files)
    after=transform(*before,a.restore)
    if transform(*after,not a.restore)!=before:raise SystemExit('Source roundtrip failed')
    for f,t in zip(files,after):f.write_text(t)
    print('VR6Mirror', 'removed' if a.restore else 'installed')
if __name__=='__main__':main()
