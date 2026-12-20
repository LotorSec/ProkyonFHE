#!/usr/bin/env python3
"""Controlled CUDA-only variants of Cheddar. Use a disposable source clone."""
import argparse,os,re,subprocess
from pathlib import Path
REV='ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a'
def sub(src,target,repl,n=1):
    if src.count(target)!=n:raise RuntimeError(f'Unexpected upstream count for {target[:64]}')
    return src.replace(target,repl)

def patch(src,variant):
    # Enable DPX for exact uint32_t normalization on Hopper or later.
    # If v<0 and -q<=v, u=uint32_t(v) wraps on addition to q. Then
    # u+q = q+v < u. Otherwise u+q>=u since 0<=v<q<2^31.
    if 'dpx' in variant:
        k='include/common/Basic.cuh'
        key='#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ > 900'
        s=sub(src[k],key,'''#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 900
  if constexpr (std::is_same_v<word, uint32_t>) {
    const unsigned u = static_cast<unsigned>(value);
    value = static_cast<int32_t>(__viaddmin_u32(u, q, u));
    return;
  }
#endif
'''+key)
        src[k]=sub(s,'  if (res >= q) res -= q;', '''#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 900
  if constexpr (std::is_same_v<word, uint32_t>) {
    // Unsigned decrement wraps iff res < q.
    return __viaddmin_u32(res, 0u - q, res);
  }
#endif
  if (res >= q) res -= q;''')
    if 'ntt32' in variant:
        # For degree 65536 each block handles 32 independent columns in the
        # slow-stride phase. Keep each address, twiddle and transform unchanged.
        k='include/core/NTTUtils.cuh'
        src[k]=sub(src[k], 'if (log_degree == 16) return 4;\n    }\n    // else\n    return 0;', 'if (log_degree == 16) return 5;\n    }\n    // else\n    return 0;')
    if 'tune' in variant:
        k='src/core/Execution.cpp'
        src[k]='#include <cstdlib>\n'+sub(src[k], '  const auto worker_count = std::min(task_count, pool.streams.size());','''  static const std::size_t vr_workers = [] {
    auto env = std::getenv("VR5_STREAMS");
    int n = env ? std::atoi(env) : kStreamCount;
    if (n < 1 || n > kStreamCount) Fail("VR5_STREAMS must be 1 through 4");
    return static_cast<std::size_t>(n);
  }();
  const auto worker_count = std::min(task_count, vr_workers);''')
        k='src/extension/HoistKernels.cuh'
        src[k]='#include <cstdlib>\n'+sub(src[k],'constexpr int kHoistBlockSize = 256;', '''static const int kHoistBlockSize = [] {
  const char *env = std::getenv("VR5_HOIST");
  int n = env ? std::atoi(env) : 256;
  if (n != 64 && n != 128 && n != 256) std::abort();
  return n;
}();''')
        k='src/core/ElementWise.cu'
        s=src[k].replace('kernel_block_dim_', 'vr5ElemThreads')
        src[k]='''#include <cstdlib>
namespace {
const int vr5ElemThreads = [] {
  const char *env = std::getenv("VR5_ELEM");
  int n = env ? std::atoi(env) : 256;
  if (n != 64 && n != 128 && n != 256) std::abort();
  return n;
}();
}
''' + s
    if 'tiles' in variant:
        # Each variant computes all outputs with the same exact accumulation
        # order and existing reduction checks. Only grid and tile shape change.
        k='src/core/ModSwitchKernels.cuh'
        s=sub(src[k], 'template <typename word, bool reduce_intermediate>', '''template<int X, int Batch> struct VR5Tile : BConvConfig {
  static constexpr int kNumThreadsX = X;
  static constexpr int kLimbBatching = Batch;
};

template <typename word, bool reduce_intermediate, typename C>''')
        s=sub(s,'  using C = BConvConfig;', '',2)
        key='template <typename word>\ninline void LaunchModSwitchMatrixMult('
        s=sub(s,key, 'template <typename word, typename C>\ninline void VR5LaunchTile(')
        for b in ['true','false']:s=sub(s,f'ModSwitchMatrixMult<word, {b}>',f'ModSwitchMatrixMult<word, {b}, C>')
        sig=src[k].split(key)[1].split(') {')[0]
        cases=''
        for keyval,x,limb in [(0,64,3),(1,32,3),(2,32,2),(3,64,2),(4,32,4),(5,64,4)]:
            cases+=f'''    case {keyval}: return VR5LaunchTile<word, VR5Tile<{x}, {limb}>>(dst, primes, inv_primes, degree, src_len, dst_len, skip_start, skip_end, src, table, skip_reduction);
'''
        dispatch=key+sig+''') {
  static const int tile = [] {
    const char *env = std::getenv("VR5_TILE");
    return env ? std::atoi(env) : 0;
  }();
  // 6 and 7 avoid empty rows in the last tile for short conversions.
  int choice = tile;
  if (choice == 6) choice = dst_len <= 8 ? 2 : (dst_len <= 12 ? 1 : 4);
  if (choice == 7) choice = dst_len <= 8 ? 3 : (dst_len <= 12 ? 0 : 5);
  switch (choice) {
'''+cases+'''    default: std::abort();
  }
}

'''
        src[k]='#include <cstdlib>\n'+sub(s,'}  // namespace kernel',dispatch+'}  // namespace kernel')
    return src

NAMES=['include/common/Basic.cuh','include/core/NTTUtils.cuh','src/core/Execution.cpp','src/extension/HoistKernels.cuh','src/core/ElementWise.cu','src/core/ModSwitchKernels.cuh']
OPTIONS=['dpx','ntt32','tune','tiles']
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',default='cheddar',type=Path)
    p.add_argument('variants',nargs='+',choices=['stock',*OPTIONS])
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar commit')
    files={k:git('show','HEAD:'+k)for k in NAMES}
    if 'stock'in a.variants and len(a.variants)>1:raise SystemExit('stock must stand alone')
    final=patch(files.copy(),a.variants)
    known=patch(files.copy(),OPTIONS)
    changes=[]
    for k,src in final.items():
        f=a.root/k
        old=f.read_text()
        if old not in (files[k],known[k]):raise SystemExit(f'Unexpected local modification in {f}')
        if old!=src:changes.append((f,src))
    for f,src in changes:f.write_text(src)
    print('Variants',a.variants,'changed',*[str(f) for f,_ in changes])
if __name__=='__main__':main()
