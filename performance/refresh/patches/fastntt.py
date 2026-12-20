"""Candidate transform schedules after the Phase 6 pick0 source recipe.
VR7_NTT bits 1 forward columns, 2 inverse columns, 4 both row passes,
8 use 8 instead of 32 columns on enabled high-stride passes.
The setting is sampled on the host at each launch, including graph capture.
"""
import argparse, re, subprocess
from pathlib import Path
from ntt6 import PATH, REV

CONTROL=r"""
inline int vr7TransformMask() {
    const char* s=std::getenv("VR7_NTT");
    return s ? std::atoi(s) : 0;
}
"""
HELPER=r"""
// Keep the signed high product. The low product times qi is calculated
// modulo 2^32. All butterflies sharing a twiddle can reuse the same b*qi.
template<class W>
__device__ __forceinline__ make_signed_t<W> vr7Product(
  make_signed_t<W> a,make_signed_t<W> b,W q,make_signed_t<W> qi) {
#if defined(__CUDA_ARCH__)
  if constexpr(sizeof(W)==4){
    // The low word of a*b - t*q is zero for t=(a*b*qi) mod 2^32.
    // A single wide multiply-add therefore yields the original high-word
    // difference. A signed q below 2^31 makes both products fit in 64 bits.
    const unsigned scaled=unsigned(b)*unsigned(qi);
    int hi;
    asm("{ .reg .s64 prod; .reg .s32 lo;\n\t"
        "mul.wide.s32 prod,%1,%2;\n\t"
        "mul.lo.s32 lo,%1,%4;\n\t"
        "mad.wide.s32 prod,lo,%3,prod;\n\t"
        "mov.b64 {lo,%0},prod; }"
        :"=r"(hi):"r"(a),"r"(b),"r"(-int(q)),"r"(scaled));
    return hi;
  }
#endif
  return basic::detail::__mult_montgomery_lazy<W>(a,b,q,qi);
}
// Split index into a lane-dependent part and a per-instruction constant.
// The inserted register bits are zero in start, so XOR is exact.
__device__ __forceinline__ unsigned vr7Row(unsigned start,unsigned j,unsigned shift) {
  const unsigned offset=j<<shift;
  return (start^(start>>3))^(offset^(offset>>3));
}
template<bool narrow>
__device__ __forceinline__ unsigned vr7Col(unsigned start,unsigned j,unsigned shift) {
  const unsigned i=start+(j<<shift);
  // Narrow mode interleaves the four 8-column groups of each warp.
  if constexpr(narrow) return i ^ ((i>>4)&24u);
  return i;
}
"""
KEYS=('INTTPhase1','INTTPhase2','NTTPhase1','NTTPhase2','NTTPhase2ForModDown')
FLAGS=dict(zip(KEYS,(4,2,1,4,4)))

def helpers(u):
    # Reuse the pinned butterfly loops and L1 policy without touching headers.
    a=u.index('template <typename word>\n__device__ __inline__ void ButterflyNTT')
    z=u.index('template <typename word>\n__device__ __inline__ void NopFunc',a)
    body=u[a:z].replace('basic::detail::__mult_montgomery_lazy<word>', 'vr7Product<word>')
    return HELPER+re.sub(r'\b(Butterfly|MultiRadix)',r'VR7\1',body)

def copies(s):
    out=[]
    for k in KEYS:
        b=s.index('__global__ void '+k+'(')
        a=s.rindex('template <typename word, int log_degree',0,b)
        z=s.index('\n}',b)+2
        f=s[a:z].replace('void '+k+'(', 'void VR7'+k+'(')
        f=re.sub(r'\bMultiRadix',r'VR7MultiRadix',f)
        if FLAGS[k]!=4:
            f=f.replace('template <typename word, int log_degree','template <bool narrow, typename word, int log_degree')
            f=f.replace('int kLogWarpBatching = Config::LogWarpBatching();','int kLogWarpBatching = narrow ? 3 : 5;')
            f=f.replace('temp[sm_idx + (j << sm_log_stride)]','temp[vr7Col<narrow>(sm_idx,j,sm_log_stride)]')
            f=f.replace('temp[threadIdx.x + (j << sm_log_stride)]','temp[vr7Col<narrow>(threadIdx.x,j,sm_log_stride)]')
            if k=='NTTPhase1':
                # Only the launches with absent src_const use this clone.
                i=f.index('  if (src_const.ptrs_[0] != nullptr)')
                j=f.index('  int final_tw_idx',i)
                f=f[:i]+f[j:]
        else:
            f,n=re.subn(r'vr6Address<word,log_degree>\((sm_idx|batch_idx) \+ \(j << sm_log_stride\)\)',r'vr7Row(\1,j,sm_log_stride)',f)
            if n not in [2,3]:raise ValueError((k,n))
        out.append(f)
    return '\n\n'.join(out)

def wrap(s):
    pattern=r'(?m)^([ \t]*)(kernel::('+'|'.join(KEYS)+r')<word, j[^;]*?<<<grid_dim, block_dim, shared_mem_size, gpu::stream\(\)>>>\([^;]*?\);)'
    counts={k:0 for k in KEYS}
    def emit(m):
        spaces,original,k=m.groups()
        if k=='NTTPhase1' and 'src_const_ptr_list' in original:return m.group()
        counts[k]+=1
        call=original.replace('kernel::'+k+'<','kernel::VR7'+k+'<')
        if FLAGS[k]!=4:
            wide=call.replace('<word, j','<false, word, j')
            small=call.replace('<word, j','<true, word, j').replace('<<<grid_dim, block_dim, shared_mem_size,','<<<dim3(grid_dim.x*4,grid_dim.y), 64, 4096,')
            call='if(mask & 8) {\n'+spaces+'      '+small+'\n'+spaces+'    } else {\n'+spaces+'      '+wide+'\n'+spaces+'    }'
        return spaces+('{\n'+spaces+'  if constexpr (sizeof(word)==4 && decltype(j)::value==16) {\n'+spaces+
            '    const int mask=vr7TransformMask();\n'+spaces+'    if(mask & '+str(FLAGS[k])+') {\n'+spaces+
            '      '+call+'\n'+spaces+'      return;\n'+spaces+'    }\n'+spaces+'  }\n'+spaces+'  '+original+'\n'+spaces+'}')
    result=re.sub(pattern,emit,s)
    if min(counts.values())<1:raise ValueError(counts)
    return result

def transform(s,u):
    if 'vr7TransformMask' in s or '#include "VR6Cache.cuh"' not in s or 'vr6Tw<' not in u:
        raise ValueError('Use pick0 with the keep table overlay')
    k='}  // namespace kernel'
    if s.count(k)!=1:raise ValueError('Unexpected CUDA layout')
    head,tail=s.split(k)
    return '#include <cstdlib>\n'+head+'\n'+helpers(u)+'\n'+copies(head)+'\n'+k+'\n'+CONTROL+wrap(tail)

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',type=Path,default=Path('cheddar'))
    parser.add_argument('--restore',action='store_true')
    a=parser.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unexpected Cheddar revision')
    path=a.root/PATH
    backup=a.root/'vr7transform.orig'
    u=path.with_name('VR6Cache.cuh').read_text()
    if a.restore:
        orig=backup.read_text()
        if path.read_text()!=transform(orig,u):raise SystemExit('Unexpected local changes')
        path.write_text(orig)
        backup.unlink()
    else:
        if backup.exists():raise SystemExit('Restore first')
        orig=path.read_text()
        new=transform(orig,u)
        backup.write_text(orig)
        path.write_text(new)
    print('Restored NTT' if a.restore else 'VR7_NTT overlay enabled')
