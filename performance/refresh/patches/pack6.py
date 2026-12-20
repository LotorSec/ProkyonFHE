"""Fuse two PseudoModUp calls and their zero extensions for full-slot BSGS.
Run after other Hoist.cu patch scripts. VR6_PACK=0 baseline, default 3.
"""
from pathlib import Path
from patch5 import sub,REV
import argparse,subprocess
KEY='src/extension/Hoist.cu'
BODY=r"""
template<int V>
__global__ void VR6Pack(uint32_t *out_a,uint32_t *out_b,const uint32_t *a,
                       const uint32_t *b,const uint32_t *prod,const uint32_t *primes,
                       const int32_t *inv,int num_q) {
  using W=uint32_t;
  const int i=(blockIdx.x*blockDim.x+threadIdx.x)*V;
  const int l=i>>16;
  W va[V]{},vb[V]{};
  if(l<num_q) {
    const W q=basic::StreamingLoadConst(primes+l);
    const int32_t qi=basic::StreamingLoadConst(inv+l);
    const W c=basic::StreamingLoadConst(prod+l);
    basic::VectorizedMove<W,V>(va,a+i);
    basic::VectorizedMove<W,V>(vb,b+i);
#pragma unroll
    for(int t=0;t<V;t++) {
      va[t]=basic::MultMontgomery(c,va[t],q,qi);
      vb[t]=basic::MultMontgomery(c,vb[t],q,qi);
    }
  }
  basic::VectorizedMove<W,V>(out_a+i,va);
  basic::VectorizedMove<W,V>(out_b+i,vb);
}
"""
PRE='''  Dv pseudo_b(num_q * degree);
  auto pseudo_b_view = pseudo_b.View();
  mod_switcher.PseudoModUp(pseudo_b_view, input.BxConstView(), p_prod);
  pseudo_b.ZeroExtend(num_p * degree);
  Dv zero_a;
  if (bs_indices_.count(0)) {
    zero_a.resize(num_q * degree);
    auto zero_a_view = zero_a.View();
    mod_switcher.PseudoModUp(zero_a_view, input.AxConstView(), p_prod);
    zero_a.ZeroExtend(num_p * degree);
  }'''
LAUNCH=r"""  Dv pseudo_b,zero_a;
  bool packed_inputs=false;
  if constexpr(std::is_same_v<word,uint32_t>){
    static const int pack_mode=[]{
      const char *s=std::getenv("VR6_PACK");
      const int k=s?std::atoi(s):3;
      if(k<0||k>3)std::abort();
      return k;
    }();
    if(pack_mode && degree==65536 && input.GetNumSlots()==32768 && bs_indices_.count(0)) {
      const int size=np.GetNumTotal()*degree;
      zero_a.resize(size);
      pseudo_b.resize(size);
      constexpr int t=128;
      const auto *a=input.AxConstView().data();
      const auto *b=input.BxConstView().data();
      const auto *q=param.GetPrimesPtr(np);
      const auto *qi=param.GetInvPrimesPtr(np);
      auto *u=zero_a.data();
      auto *v=pseudo_b.data();
      switch(pack_mode) {
        case 1:kernel::VR6Pack<1><<<size/t,t,0,gpu::stream()>>>(u,v,a,b,p_prod.data(),q,qi,num_q);break;
        case 2:kernel::VR6Pack<2><<<size/(2*t),t,0,gpu::stream()>>>(u,v,a,b,p_prod.data(),q,qi,num_q);break;
        case 3:kernel::VR6Pack<4><<<size/(4*t),t,0,gpu::stream()>>>(u,v,a,b,p_prod.data(),q,qi,num_q);break;
      }
      packed_inputs=true;
    }
  }
  if(!packed_inputs) {
"""+PRE.replace('Dv pseudo_b(num_q * degree);','pseudo_b.resize(num_q * degree);').replace('  Dv zero_a;\n','')+'\n  }'
def apply(s,restore=False):
    k='static int VR6Flags() {'
    if restore:return sub(sub(s,BODY+k,k),LAUNCH,PRE)
    return sub(sub(s,k,BODY+k),PRE,LAUNCH)
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    path=a.root/KEY
    s=path.read_text()
    dest=apply(s,a.restore)
    if apply(dest,not a.restore)!=s:raise SystemExit('Roundtrip failure')
    path.write_text(dest)
