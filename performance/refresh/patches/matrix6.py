"""One-barrier specialization of Cheddar's 12/14-limb basis conversions.
Apply after patch5.py tiles. VR6_MATRIX=1,2,3 select alternate tiles.
"""
from pathlib import Path
import argparse,subprocess
from patch5 import REV,sub,patch
KEY='src/core/ModSwitchKernels.cuh'
SHAPES=((2,4),(2,2),(3,2))
BODY=r"""
// A complete 12/14-limb panel and its row constants fit in shared memory.
// Load once and reuse for every four-term accumulator correction group.
template<int L,int B,int V,bool Reduce>
__global__ void VR6Panel(uint32_t *dst,const uint32_t *primes,
                         const int32_t *inv,int dst_len,int start,int end,
                         const int32_t *src,const int32_t *table) {
  constexpr int X=32,Y=4,N=65536;
  __shared__ __align__(16) int32_t poly[L][X*V];
  __shared__ int32_t coeff[B*Y][L];
  const int x=threadIdx.x, y=threadIdx.y;
  const int j=(blockIdx.x*X+x)*V;
  const int row0=blockIdx.y*B*Y;
  for(int t=y*X+x;t<B*Y*L;t+=X*Y) {
    const int rel=t/L;
    const int col=t%L;
    if(row0+rel<dst_len) coeff[rel][col]=table[row0*L+t];
  }
#pragma unroll
  for(int l=y;l<L;l+=Y) {
    basic::VectorizedMove<int32_t,V>(poly[l]+x*V,src+N*l+j);
  }
  __syncthreads();

  const int base=row0+y*B;
  if(base>=dst_len)return;
  uint32_t q[B]; int32_t qi[B]; int dest[B];
  int64_t acc[B][V]={};
#pragma unroll
  for(int r=0;r<B;r++) {
    // For a partial final row, duplicate the first valid row in registers
    // and suppress that duplicate store. Never read outside the matrix.
    const int row=base+r<dst_len?base+r:base;
    dest[r]=row+(row>=start?end-start:0);
    q[r]=basic::StreamingLoadConst(primes+dest[r]);
    qi[r]=basic::StreamingLoadConst(inv+dest[r]);
  }
#pragma unroll
  for(int l=0;l<L;l++) {
    int32_t v[V];
    basic::VectorizedMove<int32_t,V>(v,poly[l]+x*V);
#pragma unroll
    for(int r=0;r<B;r++) {
      const int local=y*B+(base+r<dst_len?r:0);
      const int32_t c=coeff[local][l];
#pragma unroll
      for(int k=0;k<V;k++) {
        acc[r][k]+=basic::detail::__mult_wide(v[k],c);
        if ((Reduce && (l&3)==3) || l==L-1)
          CenterBConvAccumulator(acc[r][k],q[r]);
      }
    }
  }
#pragma unroll
  for(int r=0;r<B;r++) {
    if(base+r>=dst_len)continue;
    uint32_t out[V];
#pragma unroll
    for(int k=0;k<V;k++)out[k]=basic::ReduceMontgomery(acc[r][k],q[r],qi[r]);
    basic::VectorizedMove<uint32_t,V>(dst+dest[r]*N+j,out);
  }
}
"""
LAUNCH=r"""
template<int L,int B,int V>
inline void VR6LaunchPanel(uint32_t *dst,const uint32_t *primes,
                           const int32_t *inv,int dst_len,int start,int end,
                           const int32_t *src,const int32_t *table,bool skip) {
  dim3 grid(65536/(32*V),(dst_len+4*B-1)/(4*B));
  dim3 block(32,4);
  if(skip)VR6Panel<L,B,V,false><<<grid,block,0,gpu::stream()>>>(
      dst,primes,inv,dst_len,start,end,src,table);
  else VR6Panel<L,B,V,true><<<grid,block,0,gpu::stream()>>>(
      dst,primes,inv,dst_len,start,end,src,table);
}
"""
def apply(header):
    tag='template <typename word>\ninline void LaunchModSwitchMatrixMult('
    head,rest=header.split(tag)
    options=''
    for l in [12,14]:
        for mode,(b,v) in enumerate(SHAPES,1):
            options+=f'''      if(src_len=={l} && mode=={mode})
        return VR6LaunchPanel<{l},{b},{v}>(dst,primes,inv_primes,dst_len,skip_start,skip_end,src,table,skip_reduction);
'''
    sig,tail=rest.split('bool skip_reduction) {',1)
    select=r"""
  if constexpr(std::is_same_v<word,uint32_t>) {
    static const int mode=[]{
      auto p=std::getenv("VR6_MATRIX");
      int m=p?std::atoi(p):0;
      if(m<0||m>3)std::abort();
      return m;
    }();
    if(mode && degree==65536 && dst_len>0) {
"""+options+'    }\n  }\n'
    return head+BODY+LAUNCH+tag+sig+'bool skip_reduction) {'+select+tail
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    tuned=patch({KEY:git('show','HEAD:'+KEY)},['tiles'])[KEY]
    result=apply(tuned)
    dest=a.root/KEY
    if dest.read_text() not in (tuned,result):raise SystemExit('Expected patch5.py tiles first')
    dest.write_text(tuned if a.restore else result)
