"""Phase 6 optional GPU overlays for the pick0 library after digit6, before fastntt.
VR7_JOIN=1 fuses two-row ModDown BConv with Phase1, 2 extends it to 1..4
rows for ModDown and nonbatched ModUp. VR7_PANEL=1 uses read-only row
constants and direct source loads, 2 keeps the shared panel with a high-word
correction. All settings default to zero. Remove later overlays before undo.
"""
import argparse, subprocess
from pathlib import Path
from patch5 import REV,sub
import matrix6

PATHS=('src/core/ModSwitch.cu','src/core/NTT.cu',matrix6.KEY)
DESC=r"""
struct VR7JoinInfo {
  const int32_t *source, *coeff;
  int count;
};
extern thread_local const VR7JoinInfo *vr7JoinPtr;
"""
SCOPE=r"""
struct VR7JoinGuard {
  const VR7JoinInfo *old;
  VR7JoinInfo info;
  VR7JoinGuard(bool enabled,bool down,int n,const void *s,const void *c):
    old(vr7JoinPtr),info{static_cast<const int32_t*>(s),static_cast<const int32_t*>(c),n} {
    const int mode=[](){
      auto v=std::getenv("VR7_JOIN");
      int m=v?std::atoi(v):0;
      if(m<0||m>2)std::abort();
      return m;
    }();
    bool valid=enabled && n>=1 && n<=4 && (mode==2 || (mode==1 && down && n==2));
    vr7JoinPtr=valid?&info:nullptr;
  }
  ~VR7JoinGuard(){vr7JoinPtr=old;}
};
"""
UP=r"""    VR7JoinGuard vr7guard(sizeof(word)==4 && kFuseMontgomery && !post && degree==65536,
                   false,src_len,src_ptr,mod_up2_.at(i).data());
    if(!vr7JoinPtr)
  """
DOWN=r"""  VR7JoinGuard vr7guard(sizeof(word)==4 && kFuseMontgomery && kFuseModDownEpilogue && degree==65536,
                 true,src_len,src_ptr,bconv_table);
  if(!vr7JoinPtr)
  """
CORRECT=r"""
// Same pair of corrections as CenterBConvAccumulator. Adding or subtracting
// q*2^32 never changes the low word. Compare both words to q*2^31 exactly.
__device__ __forceinline__ void VR7Center(int64_t &acc,uint32_t q) {
  uint32_t lo=uint32_t(acc);
  int32_t hi=int32_t(uint64_t(acc)>>32);
  if(hi<0)hi+=int32_t(q);
  int32_t cut=int32_t(q>>1)+int32_t((q&1) && (lo<0x80000000u));
  if(hi>=cut)hi-=int32_t(q);
  acc=int64_t((uint64_t(uint32_t(hi))<<32) | lo);
}
"""
KERNEL=r"""
// Reuse the exact seven forward stages from the pinned library. Converted
// rows go straight to local registers. One thread owns 16 input values.
template<int L>
__global__ void VR7Join(int32_t *dst,const uint32_t *primes,const int32_t *inv,
    const uint32_t *twiddle_factors,int tw_y_extra,int num_q_primes,
    int skip_start,int skip_end,VR7JoinInfo v) {
  using word=uint32_t;
  using signed_word=int32_t;
  constexpr int log_degree=16,kNumStages=7,kStageMerging=4,kTailStages=3;
  constexpr int kPerThreadElems=16,kLogWarpBatching=5;
  extern __shared__ char shared_mem[];
  signed_word* temp=reinterpret_cast<signed_word*>(shared_mem);
  int y_idx=blockIdx.y;
  if(y_idx>=skip_start)y_idx+=skip_end-skip_start;
  word prime=basic::StreamingLoadConst(primes+y_idx);
  signed_word inv_prime=basic::StreamingLoadConst(inv+y_idx);
  const word *w=twiddle_factors+((y_idx+(y_idx>=num_q_primes?tw_y_extra:0))<<16);
  signed_word *dst_limb=dst+(y_idx<<16);
  const int stage_group_idx=threadIdx.x>>5;
  const int batch_idx=threadIdx.x&31;
  const int j=(blockIdx.x<<5)+batch_idx+(stage_group_idx<<9);
  signed_word local[kPerThreadElems];
  int32_t coeff[L];
#pragma unroll
  for(int l=0;l<L;++l)coeff[l]=basic::StreamingLoadConst(v.coeff+blockIdx.y*L+l);
#pragma unroll 4
  for(int i=0;i<kPerThreadElems;i++){
    int64_t acc=0;
#pragma unroll
    for(int l=0;l<L;l++)acc+=basic::detail::__mult_wide(v.source[(l<<16)+j+(i<<12)],coeff[l]);
    VR7Center(acc,prime);
    local[i]=basic::ReduceMontgomery(acc,prime,inv_prime);
  }
"""
LAUNCH=r"""
    if constexpr (sizeof(word)==4 && decltype(j)::value==16) {
      if(vr7JoinPtr) {
        const auto &v=*vr7JoinPtr;
        const dim3 shape(16,num_total_primes);
        switch(v.count) {
CASES
          default: AssertTrue(false,"VR7Join input length");
        }
        return;
      }
    }
"""
def call(up):
    cases=''
    skip='skip_start,skip_end' if up else '0,0'
    for i in range(1,5):
        cases+=f'''          case {i}: kernel::VR7Join<{i}><<<shape,256,16384,gpu::stream()>>>(
              dst_ptr,primes,inv_primes,tw_ptr,main_left,num_q_primes,{skip},v); break;
'''
    return LAUNCH.replace('CASES',cases)
def panel():
    body=matrix6.BODY
    a=body.index('  __shared__')
    b=body.index('  const int base=')
    direct=body[:a]+'''  const int x=threadIdx.x, y=threadIdx.y;
  const int j=(blockIdx.x*X+x)*V;
  const int row0=blockIdx.y*B*Y;
'''+body[b:]
    direct=sub(direct,'v,poly[l]+x*V','v,src+N*l+j')
    direct=sub(direct,'const int32_t c=coeff[local][l];','const int32_t c=basic::StreamingLoadConst(table+(row0+local)*L+l);')
    direct=direct[direct.index('template<int L'):]
    shared=body[body.index('template<int L'):]
    return CORRECT+direct.replace('VR6Panel','VR7Direct').replace('CenterBConvAccumulator','VR7Center')+shared.replace('VR6Panel','VR7Shared').replace('CenterBConvAccumulator','VR7Center')
SELECT=r"""
  if constexpr((L==12 || L==14) && B==2 && V==4) {
    const int vr7panel=[](){
      auto v=std::getenv("VR7_PANEL");
      int m=v?std::atoi(v):0;
      if(m<0||m>2)std::abort();
      return m;
    }();
    if(vr7panel==1){
      if(skip)VR7Direct<L,B,V,false><<<grid,block,0,gpu::stream()>>>(dst,primes,inv,dst_len,start,end,src,table);
      else VR7Direct<L,B,V,true><<<grid,block,0,gpu::stream()>>>(dst,primes,inv,dst_len,start,end,src,table);
      return;
    }
    if(vr7panel==2){
      if(skip)VR7Shared<L,B,V,false><<<grid,block,0,gpu::stream()>>>(dst,primes,inv,dst_len,start,end,src,table);
      else VR7Shared<L,B,V,true><<<grid,block,0,gpu::stream()>>>(dst,primes,inv,dst_len,start,end,src,table);
      return;
    }
  }
"""
def device(ntt):
    p=ntt.index('__global__ void NTTPhase1(')
    q=ntt.index('  int final_tw_idx = ',p)
    tail=ntt[q:ntt.index('\n}',q)+2]
    if 'MultiRadixNTTFirst' not in tail or 'dst_limb[dst_idx' not in tail:
        raise ValueError('Unexpected Phase1 loop')
    return CORRECT+KERNEL+tail+'\n'
def transform(mod,ntt,header,undo=False):
    def swap(s,old,new):return sub(s,new,old) if undo else sub(s,old,new)
    tag='namespace cheddar {\n'
    mod=swap(mod,tag,tag+DESC+SCOPE)
    for key,extra in [('    kernel::LaunchModSwitchMatrixMult<word>(\n        dst_i.data()',UP),('  kernel::LaunchModSwitchMatrixMult<word>(\n      dst.data()',DOWN)]:
        mod=swap(mod,key,extra+key)
    ntt=swap(ntt,tag,tag+DESC+'thread_local const VR7JoinInfo *vr7JoinPtr=nullptr;\n')
    tag='}  // namespace kernel\n'
    ntt=swap(ntt,tag,device(ntt)+tag)
    for kind in ['Up','Down']:
        start=ntt.index('void NTTHandler<word>::NTTForMod'+kind+'(')
        end=ntt.index('  // Phase 2',start)
        part=ntt[start:end]
        tag='    // montgomery_conversion is always false\n'
        ntt=ntt[:start]+swap(part,tag,call(kind=='Up')+tag)+ntt[end:]
    tag=matrix6.LAUNCH
    header=swap(header,tag,panel()+tag.replace('  if(skip)VR6Panel',SELECT+'  if(skip)VR6Panel'))
    return mod,ntt,header
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unexpected Cheddar revision')
    files=[a.root/k for k in PATHS]
    before=tuple(k.read_text() for k in files)
    after=transform(*before,a.restore)
    if transform(*after,not a.restore)!=before:raise SystemExit('Source roundtrip failed')
    for file,s in zip(files,after):file.write_text(s)
    print('VR7_JOIN and VR7_PANEL', 'removed' if a.restore else 'installed')
