"""Overlay Blackwell 32-byte global per-lane loads and stores on ntt6 modes.

Run from the directory containing ntt6.py. Select plain to restore the named
ntt6 mode before calling ntt6.py again. No arithmetic changes.
"""
import ntt6
from ntt6 import REV, PATH, MODES
from pathlib import Path
import argparse,subprocess

CODE=r"""
// Blackwell's 256-bit vector transfers use an entire 32-byte sector per
// lane. A contiguous 8-coefficient vector formerly touched each sector twice.
template<class T,int Width,int L>
__device__ __forceinline__ void vr6Read(T* dst,const T* src) {
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 1000 && (__CUDACC_VER_MAJOR__ > 12 || (__CUDACC_VER_MAJOR__==12 && __CUDACC_VER_MINOR__>=9))
  if constexpr(sizeof(T)==4 && Width%8==0 && L==16) {
    if ((reinterpret_cast<unsigned long long>(src)&31)==0) {
#pragma unroll
      for(int i=0;i<Width;i+=8){
        asm("ld.global.v8.u32 {%0,%1,%2,%3,%4,%5,%6,%7}, [%8];"
            : "=r"(dst[i]),"=r"(dst[i+1]),"=r"(dst[i+2]),"=r"(dst[i+3]),
              "=r"(dst[i+4]),"=r"(dst[i+5]),"=r"(dst[i+6]),"=r"(dst[i+7])
            : "l"(src+i) : "memory");
      }
      return;
    }
  }
#endif
  basic::VectorizedMove<T,Width>(dst,src);
}
template<class T,int Width,int L>
__device__ __forceinline__ void vr6Write(T* dst,const T* src) {
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 1000 && (__CUDACC_VER_MAJOR__ > 12 || (__CUDACC_VER_MAJOR__==12 && __CUDACC_VER_MINOR__>=9))
  if constexpr(sizeof(T)==4 && Width%8==0 && L==16) {
    if ((reinterpret_cast<unsigned long long>(dst)&31)==0) {
#pragma unroll
      for(int i=0;i<Width;i+=8){
        asm volatile("st.global.v8.u32 [%8], {%0,%1,%2,%3,%4,%5,%6,%7};"
            :: "r"(src[i]),"r"(src[i+1]),"r"(src[i+2]),"r"(src[i+3]),
               "r"(src[i+4]),"r"(src[i+5]),"r"(src[i+6]),"r"(src[i+7]),
               "l"(dst+i) : "memory");
      }
      return;
    }
  }
#endif
  basic::VectorizedMove<T,Width>(dst,src);
}

"""

def sub(s,k,v,n=1):
    if s.count(k)!=n:raise ValueError(f'unrecognized source at {k}')
    return s.replace(k,v)
def apply(source,mode,variant='v8'):
    s=ntt6.apply(source,mode)
    if variant=='plain': return s
    if 'v8' in variant:
        s=sub(s,'namespace kernel {\n','namespace kernel {\n'+CODE)
        s=sub(s,'basic::VectorizedMove<signed_word, kPerThreadElems>(local, load_ptr);','vr6Read<signed_word,kPerThreadElems,log_degree>(local, load_ptr);')
        s=sub(s,'basic::VectorizedMove<signed_word, kPerThreadElems>(dst_ptr, local);','vr6Write<signed_word,kPerThreadElems,log_degree>(dst_ptr, local);')
        if 'other[width]' in s:
            s=sub(s,'basic::VectorizedMove<signed_word,width>(\n','vr6Read<signed_word,width,log_degree>(\n')
            s=sub(s,'basic::VectorizedMove<signed_word,width>(dst_limb','vr6Write<signed_word,width,log_degree>(dst_limb')
    if 'warp' in variant:
        if not mode.startswith('split'):raise ValueError('warp needs split mode')
        # A local row uses just 16 consecutive lanes. Two disjoint rows per
        # warp allow independent synchronization at their single transpose.
        for key in ['INTTPhase1','NTTPhase2','NTTPhase2ForModDown']:
            a=s.index('__global__ void '+key+'(')
            b=s.index('\n}',a)
            section=s[a:b]
            section=section.replace('__syncthreads();','{ if constexpr (sizeof(word)==4 && log_degree==16) __syncwarp(); else __syncthreads(); }')
            s=s[:a]+section+s[b:]
    return s

def options(mode):
    return ['plain','v8']+(['warp','v8warp'] if mode.startswith('split') else [])

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=MODES)
    p.add_argument('variant',nargs='?',default='v8')
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    a=p.parse_args()
    if a.variant not in options(a.mode):p.error('Choose one of '+str(options(a.mode)))
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unknown Cheddar code')
    source=git('show','HEAD:'+PATH)
    f=a.root/PATH
    got=f.read_text()
    if not any(got==apply(source,m,v) for m in MODES for v in options(m)):
        raise SystemExit('Unknown NTT.cu changes')
    dest=apply(source,a.mode,a.variant)
    if got!=dest:f.write_text(dest)
    print('NTT mode',a.mode,a.variant)
if __name__=='__main__':main()
