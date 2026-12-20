"""Optional NTT-local cache and CTA layout changes for all + v8 after post6.
Restore with the same mode and --restore before switching candidates.
"""
from pathlib import Path
import subprocess,argparse
REV='ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a'
MODES=('keep','stream','hot','half','halfhot','halfkeep')
NTT='src/core/NTT.cu'
UTIL='include/core/NTTUtils.cuh'
ALT='src/core/VR6Cache.cuh'
KEEP=r"""
// The twiddle tables are immutable throughout evaluation. Read them on the
// read-only path, giving reused entries a last-eviction hint in L1. The input
// and output residues never use the noncoherent path.
template<class W,int N>
__device__ __forceinline__ void vr6Tw(W* out,const W* p) {
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 900
  if constexpr(sizeof(W)==4 && N<=8) {
    if constexpr(N==1)
      asm("ld.global.nc.L1::evict_last.u32 %0,[%1];":"=r"(out[0]):"l"(p));
    if constexpr(N==2)
      asm("ld.global.nc.L1::evict_last.v2.u32 {%0,%1},[%2];":"=r"(out[0]),"=r"(out[1]):"l"(p));
    if constexpr(N>=4) {
#pragma unroll
      for(int i=0;i<N;i+=4)
        asm("ld.global.nc.L1::evict_last.v4.u32 {%0,%1,%2,%3},[%4];"
            :"=r"(out[i]),"=r"(out[i+1]),"=r"(out[i+2]),"=r"(out[i+3]):"l"(p+i));
    }
    return;
  }
#endif
  basic::VectorizedMove<W,N>(out,p);
}
"""
STREAM=r"""
template<class W>
__device__ __forceinline__ W vr6Once(const W* p) {
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 900
  if constexpr(sizeof(W)==4) {
    W y;
    asm("ld.global.cg.u32 %0,[%1];":"=r"(y):"l"(p):"memory");
    return y;
  }
#endif
  return basic::StreamingLoad(p);
}
"""
HALF=r"""
// Retain the 7+9 stage split. With sixteen columns in the large-stride
// pass, 128 threads cover a block. Its warp holds two 16-column groups.
template<class W,int L,NTTType T,Phase P> struct VR6Width
    :NTTLaunchConfig<L,T,P>{};
template<NTTType T,Phase P> struct VR6Width<uint32_t,16,T,P>
    :NTTLaunchConfig<16,T,P>{
  static constexpr bool high=(T==NTTType::NTT && P==Phase::Phase1) ||
                             (T==NTTType::INTT && P==Phase::Phase2);
  __host__ __device__ static constexpr int LogWarpBatching(){return high?4:0;}
  __host__ __device__ static constexpr int BlockDim(){return high?128:64;}
};
template<class W,int L>
__device__ __forceinline__ int vr6HalfAddr(int i) {
  if constexpr(sizeof(W)==4 && L==16)return i^((i>>4)&16);
  return i;
}
"""
def sub(s,k,v,n=1):
    if s.count(k)!=n:raise ValueError('unexpected source at '+k[:48])
    return s.replace(k,v)
def apply(s,mode,orig_include,restore=False):
    def swap(s,a,b,n=1):return sub(s,b,a,n) if restore else sub(s,a,b,n)
    s=swap(s,orig_include,'#include "VR6Cache.cuh"')
    if mode in ('stream','hot','halfhot'):
        s=swap(s,'basic::StreamingLoad(load_ptr','vr6Once(load_ptr',3)
        s=swap(s,'basic::StreamingLoad<signed_word>(', 'vr6Once<signed_word>(')
    if mode.startswith('half'):
        s=swap(s,'NTTLaunchConfig<','VR6Width<word,',15)
        a=s.index('__global__ void INTTPhase2(')
        b=s.index('__global__ void NTTPhase2(',a)
        z=s[a:b]
        for t,count in [('sm_idx',4),('threadIdx.x',1)]:
            ix=t+' + (j << sm_log_stride)'
            z=swap(z,'temp['+ix+']','temp[vr6HalfAddr<word,log_degree>('+ix+')]',count)
        s=s[:a]+z+s[b:]
    return s
def private_header(u,mode):
    helpers=''
    if mode in ('keep','hot','halfkeep','halfhot'):
        u=sub(u,'basic::VectorizedMove<word, num_tw>','vr6Tw<word,num_tw>',4)
        helpers+=KEEP
    if mode in ('stream','hot','halfhot'):helpers+=STREAM
    if helpers:u=sub(u,'namespace kernel {\n','namespace kernel {\n'+helpers)
    if mode.startswith('half'):
        u=sub(u,'}  // namespace cheddar',HALF+'}  // namespace cheddar')
    return u
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=MODES)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unexpected Cheddar revision')
    ntt=a.root/NTT
    tmp=a.root/ALT
    opt=ntt.with_name('VR6NTT.cuh')
    base=opt if opt.exists() else a.root/UTIL
    inc='#include "VR6NTT.cuh"' if opt.exists() else '#include "core/NTTUtils.cuh"'
    orig=ntt.read_text()
    new=apply(orig,a.mode,inc,a.restore)
    out=private_header(base.read_text(),a.mode)
    if apply(new,a.mode,inc,not a.restore)!=orig:raise ValueError('NTT source roundtrip failed')
    if a.restore:
        if tmp.read_text()!=out:raise ValueError('Private header differs')
        ntt.write_text(new)
        tmp.unlink()
    else:
        if tmp.exists():raise ValueError('Restore the previous mode first')
        tmp.write_text(out)
        ntt.write_text(new)
    print('Restored' if a.restore else 'Installed',a.mode)
if __name__=='__main__':main()
