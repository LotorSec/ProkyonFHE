"""Launch the ModUp output NTT over all converted rows after BConv.

Apply on top of mirror6.py. Restore this patch before restoring mirror6.py.
VR6_POST=1 (default) groups the forward NTT when VR6_MIRROR is 1 or 2 and
the row layout is supported. VR6_POST=0 leaves forward NTT per digit.
"""
import argparse,subprocess
from pathlib import Path
from mirror6 import REV, NTT, MOD, replace

SETUP=r"""
  static const bool enablePost=[](){
    const auto *v=std::getenv("VR6_POST");
    return !v || std::atoi(v)==1;
  }();
  const bool post=enablePost && fuse && kFuseMontgomery && beta_>=2 &&
      prime_offset<12 && padded_num_q_primes>12*(beta_-1);
"""
FINISH=r"""
    if(!post) ntt_handler_.NTTForModUp(dst_i, output_np, prime_index_start,
                                       prime_index_end, dst_i);
  });
  if(post){
    // All digit BConv writes are visible after the worker join. The plan's
    // offset field now stores the digit count. Every converted row gets one
    // grid-y coordinate. Source and destination are the same digit view.
    plan.offset=beta_;
    VR6MirrorScope scope(&plan);
    ntt_handler_.NTTForModUp(dst.at(0),output_np,0,12-prime_offset,dst.at(0));
  }
"""
OLD=r"""
    ntt_handler_.NTTForModUp(dst_i, output_np, prime_index_start,
                             prime_index_end, dst_i);
  });
"""
INDEX=r"""
  const signed_word *vrinput=src.ptrs_[0];
  if constexpr (Batched && sizeof(word)==4 && log_degree==16) {
    // Rows per digit are Q+bias, Q for any interior digits, then 12*D-bias.
    // Select only the digits actually present. A long final row is allowed.
    const int Q=num_q_primes;
    const int d=(y_idx<Q+plan.bias)?0:
        ((plan.offset<3 || y_idx<2*Q+plan.bias)?1:
        ((plan.offset<4 || y_idx<3*Q+plan.bias)?2:3));
    if(d!=0)y_idx-=d*Q+plan.bias;
    skip_start=d==0 ? 0 : d*12-plan.bias;
    skip_end=d==plan.offset-1 ? Q : (d+1)*12-plan.bias;
    dst=d<2?(d==0?plan.a:plan.b):(d==2?plan.c:plan.d);
    vrinput=dst;
  }
"""
L1=r"""
    if constexpr (sizeof(word)==4 && decltype(j)::value==16) {
      if(vr6mirror) {
        kernel::NTTPhase1<word, j, true><<<grid_dim, block_dim, shared_mem_size, gpu::stream()>>>(
            dst_ptr, primes, inv_primes, tw_ptr, main_left, num_q_primes,
            skip_start, skip_end, src_ptr_list, InputPtrList<word,1>(), *vr6mirror);
        return;
      }
    }
"""
L2=r"""
    if constexpr (sizeof(word)==4 && decltype(j)::value==16) {
      if(vr6mirror) {
        kernel::NTTPhase2<word, j, true><<<grid_dim, block_dim, shared_mem_size, gpu::stream()>>>(
            dst_ptr, primes, inv_primes, tw_ptr, tw_msb_ptr, main_left,
            num_q_primes, skip_start, skip_end, src_ptr_list, *vr6mirror);
        return;
      }
    }
"""
def transform(ntt,mod,undo=False):
    if 'struct VR6Mirror' not in ntt or 'struct VR6Mirror' not in mod:
        raise ValueError('Apply mirror6.py first')
    def swap(s,a,b):return replace(s,b,a) if undo else replace(s,a,b)
    fork='  gpu::parallel_for(beta_, [&](int i) {'
    mod=swap(mod,fork,SETUP+fork)
    mod=swap(mod,OLD,FINISH)
    for phase in (1,2):
        p=f'__global__ void NTTPhase{phase}('
        key='template <typename word, int log_degree>\n'+p
        ntt=swap(ntt,key,key.replace('log_degree>','log_degree, bool Batched=false>'))
        a=ntt.index(p)
        b=ntt.index('\n}',a)
        sec=ntt[a:b]
        marker=') {\n  // Shared memory initialization'
        sec=swap(sec,marker,', VR6Mirror plan = {}'+marker)
        marker='  int y_idx = blockIdx.y;\n'
        sec=swap(sec,marker,marker+INDEX)
        sec=swap(sec,'src_limb = src.ptrs_[0] +','src_limb = vrinput +')
        ntt=ntt[:a]+sec+ntt[b:]
    a=ntt.index('void NTTHandler<word>::NTTForModUp(')
    b=ntt.index('void NTTHandler<word>::NTTForModDown(',a)
    sec=ntt[a:b]
    key='  num_total_primes -= (skip_end - skip_start);\n'
    sec=swap(sec,key,key+'  if(vr6mirror) num_total_primes=np.GetNumTotal()*vr6mirror->offset-num_q_primes;\n')
    key='    // montgomery_conversion is always false\n'
    sec=swap(sec,key,L1+key)
    key='    kernel::NTTPhase2<word, j><<<'
    sec=swap(sec,key,L2+key)
    return ntt[:a]+sec+ntt[b:],mod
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
    print('VR6 post merged transforms', 'removed' if a.restore else 'installed')
if __name__=='__main__':main()
