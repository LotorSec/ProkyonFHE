"""Local CUDA transform and output scheduling only, applied after Phase 5.
Save each built shared object separately. None of these modes changes the public
parameters, butterfly arithmetic, application messages, key format or depth.
"""
from pathlib import Path
import argparse,subprocess
REV='ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a'
PATH='src/core/NTT.cu'
MODES=['base','direct','bank','table','both','all','banktable','directtable','split','splittable']
INDEX=r"""// Permute the 512-word shared tile before every shared access. For
// strides 1,8,64 the low five bits of t^(t>>3) are unique in a warp.
template<class Word,int DegreeLog>
__device__ __forceinline__ int vr6Address(unsigned t) {
  if constexpr(sizeof(Word)==4 && DegreeLog==16) return int(t ^ (t >> 3));
  return int(t);
}

"""
DIRECT=r"""  // The thread already owns the final eight values, consecutively.
  // Keep them in registers through ModDown instead of reordering in shared
  // memory, synchronizing and then reloading them with different owners.
  if constexpr (sizeof(word)==4 && log_degree==16) {
    constexpr int width = kPerThreadElems;
    const int first = x_idx * width;
    signed_word other[width] = {};
    const bool present = y_idx >= src2_start && y_idx < src2_end;
    if (present) {
      const int source_limb = y_idx - src2_start;
      basic::VectorizedMove<signed_word,width>(
          other, src2 + (source_limb << log_degree) + first);
      if (src2_padding) {
        const signed_word factor = basic::StreamingLoadConst(src2_padding + source_limb);
#pragma unroll
        for(int i=0;i<width;i++) {
          other[i]=basic::detail::__mult_montgomery_lazy<word>(other[i],factor,prime,inv_prime);
          basic::AddIfNegative<word>(other[i],prime);
        }
      }
    }
    const signed_word factor = basic::StreamingLoadConst(inv_p_prod + y_idx);
#pragma unroll
    for(int i=0;i<width;i++) {
      signed_word r = other[i] - local[i];
      r = basic::detail::__mult_montgomery_lazy<word>(r,factor,prime,inv_prime);
      basic::AddIfNegative<word>(r,prime);
      local[i] = r;
    }
    basic::VectorizedMove<signed_word,width>(dst_limb+first,local);
    return;
  }

"""
BAL=r"""
// Split the existing 16 stages evenly. This permits two radix-16
// passes on each side. All other degrees and word widths are unchanged.
template<class W,int L,NTTType T,Phase P> struct VR6Launch
    : NTTLaunchConfig<L,T,P> {};
template<NTTType T,Phase P> struct VR6Launch<uint32_t,16,T,P>
    : NTTLaunchConfig<16,T,P> {
  static constexpr bool large_stride=(T==NTTType::NTT && P==Phase::Phase1)
      || (T==NTTType::INTT && P==Phase::Phase2);
  __host__ __device__ static constexpr int RadixStages(){return 8;}
  __host__ __device__ static constexpr int StageMerging(){return 4;}
  __host__ __device__ static constexpr int LogWarpBatching(){return large_stride?5:3;}
  __host__ __device__ static constexpr int BlockDim(){return large_stride?512:128;}
};
"""
def apply(src,mode):
    if mode not in MODES:raise ValueError(mode)
    if mode in ['split','splittable']:
        s=apply(src,'both' if mode=='split' else 'all')
        # The 256-element row holds sixteen threads. Interleave two rows
        # per warp by flipping shared-memory bank bit 4 for odd rows.
        s=s.replace('t ^ (t >> 3)','t ^ (t >> 4) ^ (threadIdx.x & 16)')
        s=s.replace('Permute the 512-word shared tile before every shared access. For','Permute the 256-word shared tile before every shared access. For').replace('strides 1,8,64 the low five bits of t^(t>>3) are unique in a warp.', 'strides 1 and 16 interleave two rows per warp.')
        assert s.count('NTTLaunchConfig<')==15
        s=s.replace('NTTLaunchConfig<','VR6Launch<word,')
        return s.replace('namespace cheddar {','namespace cheddar {'+BAL,1)
    direct=mode in ('direct','both','all','directtable')
    table=mode in ('table','all','banktable','directtable')
    bank=mode in ('bank','both','all','banktable')
    if mode=='base':return src
    seg1=src.index('template <typename word, int log_degree,')
    seg2=src.index('__global__ void NTTPhase2(')
    seg3=src.index('}  // namespace kernel')
    a,b,c,d=src[:seg1],src[seg1:seg2],src[seg2:seg3],src[seg3:]
    if table:
        for part,n in [(a,1),(c,2)]:assert part.count('= Config::OFTwiddle();')==n
        def tab(p):
            return p.replace('= Config::OFTwiddle();','= Config::OFTwiddle() && !(sizeof(word)==4 && log_degree==16);')
        a,c=tab(a),tab(c)
    if bank:
        import re
        def sw(p,n):
            z,k=re.subn(r'temp\[((?:sm_idx|batch_idx) \+ \(j << sm_log_stride\))\]',r'temp[vr6Address<word,log_degree>(\1)]',p)
            if k!=n:raise ValueError('shared memory source mismatch')
            return z
        a,c=sw(a,2),sw(c,6)
        a=a.replace('namespace kernel {\n','namespace kernel {\n'+INDEX,1)
    key='  // SSA steps\n'
    assert c.count(key)==1
    if direct:c=c.replace(key,DIRECT+key)
    elif bank:
        # The old SSA path writes rows with the original layout. Finish all reads
        # of the permuted shared tile before resetting the mapping.
        c=c.replace(key,'  if constexpr(sizeof(word)==4 && log_degree==16) __syncthreads();\n'+key)
    return a+b+c+d
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=MODES)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unknown Cheddar code')
    src=git('show','HEAD:'+PATH)
    f=a.root/PATH
    if f.read_text() not in [apply(src,i) for i in MODES]:raise SystemExit('Unexpected local changes to NTT.cu')
    dest=apply(src,a.mode)
    if f.read_text()!=dest:f.write_text(dest)
    print('Local transform mode',a.mode)
