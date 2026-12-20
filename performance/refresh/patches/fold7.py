"""Experimental unpaired fused-row transform overlay. Apply after fastntt.
Mode 1 uses narrow local source indexing and vr7Product butterflies.
Mode 2 visits the preserved row last to keep the other digits branch-free.
Mode 3 also reuses the transform constants explicitly.
Instrumented per-operation GPU scheduling only. No ciphertexts are combined.
"""
import subprocess,argparse
from pathlib import Path
from patch5 import sub, REV
import digit6, reduce6
BODY=r"""
template<int D, int Mode>
__global__ void __launch_bounds__(64, Mode==1 ? 16 : Mode==2 ? 10 : D==3 ? 13 : 11) VR7Fold(
    VR6RelinPack p, VR6FuseInfo info, const uint32_t *rx, int bias) {
  using W=uint32_t;
  using S=int32_t;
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
  const int mid=((lane>>3)<<6)+(lane&7);
  const int saved=main?(limb+bias)/12:-1;
  W aa[8]{}, bb[8]{};
  W table[3][7];
  if constexpr(Mode==3) {
#pragma unroll
    for(int j=0;j<3;j++){
      const int tid=tw>>(6-3*j);
      vr6Tw<W,1>(table[j],w+tid);
      vr6Tw<W,2>(table[j]+1,w+2*tid);
      vr6Tw<W,4>(table[j]+3,w+4*tid);
    }
  }
#pragma unroll
  for(int d=0;d<D;d++){
    // On main limbs, swap the retained row with the final row. All inputs
    // are paired with their original key pointers. Modular add is exact.
    const bool keep=Mode==1 ? d==saved : d==D-1 && main;
    const int k=Mode==1 ? d : keep?saved:(d==saved?D-1:d);
    S x[8];
    if(keep) {
      vr6Read<S,8,16>(x,reinterpret_cast<const S*>(rx)+pos);
    } else {
      const auto *src=reinterpret_cast<const S*>((k==0?p.up[0]:k==1?p.up[1]:k==2?p.up[2]:p.up[3]))+row+lane;
#pragma unroll
      for(int j=0;j<8;j++)x[j]=basic::StreamingLoad(src+(j<<6));
#pragma unroll
      for(int stage=0;stage<3;stage++){
        if constexpr(Mode==3) {
#pragma unroll
          for(int r=0;r<3;r++){
            const int step=4>>r;
#pragma unroll
            for(int j=0;j<4;j++){
              const int i=(j/step)*step*2+j%step;
              const W v=table[stage][(1<<r)-1+j/step];
              VR7ButterflyNTT(x[i],x[i+step],v,q,qi);
            }
          }
        } else {
          VR7MultiRadixNTT<W,8,3>(x,tw>>(6-3*stage),w,q,qi);
        }
        if(stage==0){
          if(d!=0)__syncthreads();
#pragma unroll
          for(int j=0;j<8;j++)tmp[vr7Row(lane,j,6)]=x[j];
          __syncthreads();
#pragma unroll
          for(int j=0;j<8;j++)x[j]=tmp[vr7Row(mid,j,3)];
        } else if(stage==1){
#pragma unroll
          for(int j=0;j<8;j++)tmp[vr7Row(mid,j,3)]=x[j];
          __syncthreads();
#pragma unroll
          for(int j=0;j<8;j++)x[j]=tmp[vr7Row(lane<<3,j,0)];
        }
      }
#pragma unroll
      for(int j=0;j<8;j++)basic::AddIfNegative<W>(x[j],q);
    }
    W keys[8];
    vr6Read<W,8,16>(keys,(k==0?p.ka[0]:k==1?p.ka[1]:k==2?p.ka[2]:p.ka[3])+kp);
#pragma unroll
    for(int j=0;j<8;j++)
      aa[j]=basic::Add(aa[j],basic::MultMontgomery(W(x[j]),keys[j],q,qi),q);
    vr6Read<W,8,16>(keys,(k==0?p.kb[0]:k==1?p.kb[1]:k==2?p.kb[2]:p.kb[3])+kp);
#pragma unroll
    for(int j=0;j<8;j++)
      bb[j]=basic::Add(bb[j],basic::MultMontgomery(W(x[j]),keys[j],q,qi),q);
  }
  if(main) {
    const W c=basic::StreamingLoadConst(p.prod+limb);
    W y[8];
    vr6Read<W,8,16>(y,p.src_a+pos);
#pragma unroll
    for(int j=0;j<8;j++)aa[j]=basic::Add(aa[j],basic::MultMontgomery(y[j],c,q,qi),q);
    vr6Read<W,8,16>(y,p.src_b+pos);
#pragma unroll
    for(int j=0;j<8;j++)bb[j]=basic::Add(bb[j],basic::MultMontgomery(y[j],c,q,qi),q);
  }
  vr6Write<W,8,16>(p.dst_a+pos,aa);
  vr6Write<W,8,16>(p.dst_b+pos,bb);
}
"""
SELECT=r"""
  const char* vf=std::getenv("VR7_FOLD");
  const char* vt=std::getenv("VR7_TWIN");
  const int fold=vf?std::atoi(vf):0;
  if(fold && mode==1 && digits>=3 && (!vt || std::atoi(vt)==0)) {
    AssertTrue(fold>=1 && fold<=3,"VR7_FOLD requires 0 through 3");
"""
for digits in [3,4]:
    for mode in [1,2,3]:
        SELECT+=f'    if(digits=={digits} && fold=={mode}) kernel::VR7Fold<{digits},{mode}><<<grid,64,2048,gpu::stream()>>>(p,info,rx,bias);\n'
SELECT+='    return;\n  }\n'
def apply(s,undo=False):
    if 'VR7MultiRadixNTT(' not in s or 'vr7Row(' not in s:raise ValueError('Apply fastntt first')
    def before(s,tag,extra):
        return sub(s,tag+extra,tag) if undo else sub(s,tag,tag+extra)
    tag='}  // namespace kernel\n'
    s=sub(s,BODY+tag,tag) if undo else sub(s,tag,BODY+tag)
    return before(s,'  const dim3 grid(128,limbs);\n',SELECT)
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    assert subprocess.check_output(['git','-C',a.root,'rev-parse','HEAD'],text=True).strip()==REV
    path=a.root/'src/core/NTT.cu'
    old=path.read_text()
    if ('void VR7Fold(' in old)!=a.restore:raise ValueError('Unexpected patch state')
    new=apply(old,a.restore)
    assert apply(new,not a.restore)==old
    path.write_text(new)
    print('VR7_FOLD','removed' if a.restore else 'enabled')
