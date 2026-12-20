"""Optional 4-row by 8-column basis conversion + NTT phase 1.
Apply after join7 and before fastntt. VR7_JOIN=3 includes long rows only,
4 also enables every short-row conversion from mode 2.
"""
from pathlib import Path
import argparse,subprocess
import join7
from patch5 import sub,REV
KERNEL=r"""
// Group four destination rows in one block. Each thread multiplies four
// strided coefficients by four row constants, then exchanges the outputs
// through shared memory. The same 128-point transform follows as in VR7Join.
__device__ __forceinline__ int vr7Slot(int a,int column) {
  return ((a^((a>>4)&3))<<3)+column;
}
template<int L,bool Reduce>
__global__ void VR7Long(int32_t *dst,const uint32_t *primes,const int32_t *inv,
    const uint32_t *twiddle_factors,int tw_y_extra,int num_q_primes,
    int skip_start,int skip_end,VR7JoinInfo v,int rows) {
  extern __shared__ char shared_mem[];
  auto temp=reinterpret_cast<int32_t*>(shared_mem);
  const int t=threadIdx.x;
  const int col=t&7, j=(blockIdx.x<<3)+col;
  const int first=blockIdx.y*4;
  {
    uint32_t q[4]; int32_t qi[4]; int row[4];
#pragma unroll
    for(int r=0;r<4;++r){
      row[r]=first+r<rows?first+r:first;
      int d=row[r]+(row[r]>=skip_start?skip_end-skip_start:0);
      q[r]=basic::StreamingLoadConst(primes+d);
      qi[r]=basic::StreamingLoadConst(inv+d);
    }
    int64_t acc[4][4]{};
#pragma unroll
    for(int l=0;l<L;++l){
      int32_t x[4];
#pragma unroll
      for(int k=0;k<4;k++)
        x[k]=v.source[(l<<16)+j+(((t>>3)+(k<<5))<<9)];
#pragma unroll
      for(int r=0;r<4;++r){
        int32_t c=basic::StreamingLoadConst(v.coeff+row[r]*L+l);
#pragma unroll
        for(int k=0;k<4;++k){
          acc[r][k]+=basic::detail::__mult_wide(x[k],c);
          if((Reduce && (l&3)==3) || l==L-1)VR7Center(acc[r][k],q[r]);
        }
      }
    }
#pragma unroll
    for(int r=0;r<4;++r){
#pragma unroll
      for(int k=0;k<4;++k){
        temp[(r<<10)+vr7Slot((t>>3)+(k<<5),col)]=
           basic::ReduceMontgomery(acc[r][k],q[r],qi[r]);
      }
    }
  }
  __syncthreads();
  const int r=t>>6;
  const int g=(t>>3)&7;
  const int row=first+r<rows?first+r:first;
  const int d=row+(row>=skip_start?skip_end-skip_start:0);
  const uint32_t q=basic::StreamingLoadConst(primes+d);
  const int32_t qi=basic::StreamingLoadConst(inv+d);
  const auto *w=twiddle_factors+((d+(d>=num_q_primes?tw_y_extra:0))<<16);
  temp+=(r<<10);
  int32_t local[16];
#pragma unroll
  for(int i=0;i<16;i++)local[i]=temp[vr7Slot(g+(i<<3),col)];
  MultiRadixNTTFirst<uint32_t,16,3>(local,1,w,q,qi);
  // Each lane rewrites only its own 16 elements, so no barrier is needed
  // until all lanes are ready to read the transposed tile.
#pragma unroll
  for(int i=0;i<16;i++)temp[vr7Slot(g+(i<<3),col)]=local[i];
  __syncthreads();
#pragma unroll
  for(int i=0;i<16;i++)local[i]=temp[vr7Slot((g<<4)+i,col)];
  MultiRadixNTT<uint32_t,16,4>(local,8+g,w,q,qi);
  if(first+r<rows){
#pragma unroll
    for(int i=0;i<16;i++)dst[(d<<16)+j+(((g<<4)+i)<<9)]=local[i];
  }
}
"""
def call(up):
    skip='skip_start,skip_end' if up else '0,0'
    s=''
    for l in [12,14]:
        s+=f'          case {l}:\n'
        for mode,prefix in [(False,'if(v.skip)'),(True,'else ')]:
            s+=f'''            {prefix}kernel::VR7Long<{l},{str(mode).lower()}><<<dim3(64,(num_total_primes+3)/4),256,16384,gpu::stream()>>>(
                dst_ptr,primes,inv_primes,tw_ptr,main_left,num_q_primes,{skip},v,num_total_primes);
'''
        s+='            break;\n'
    return s
DESC=join7.DESC.replace('int count;','int count; bool skip;')
SCOPE=join7.SCOPE.replace('m>2','m>4').replace('const void *c):','const void *c,bool skip):').replace('*>(c),n}', '*>(c),n,skip}').replace('enabled && n>=1 && n<=4 && (mode==2 || (mode==1 && down && n==2))','enabled && (((n==12 || n==14) && mode>=3) || (n>=1 && n<=4 && (mode==2 || mode==4 || (mode==1 && down && n==2))))')
def transform(mod,ntt,undo=False):
    def swap(s,a,b):return sub(s,b,a) if undo else sub(s,a,b)
    for old,new in [(join7.DESC,DESC),(join7.SCOPE,SCOPE),
                    (join7.UP,join7.UP.replace('at(i).data());','at(i).data(),mod_up_skip_reduction_.at(i));')),
                    (join7.DOWN,join7.DOWN.replace('bconv_table);','bconv_table,skip_reduction);'))]:
        mod=swap(mod,old,new)
    ntt=swap(ntt,join7.DESC,DESC)
    marker='}  // namespace kernel\n'
    ntt=swap(ntt,marker,KERNEL+marker)
    for up in [True,False]:
        original=join7.call(up)
        ntt=swap(ntt,original,original.replace('          default:',call(up)+'          default:'))
    return mod,ntt
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:
        raise SystemExit('Unexpected Cheddar revision')
    files=[a.root/k for k in join7.PATHS[:2]]
    before=tuple(k.read_text() for k in files)
    after=transform(*before,a.restore)
    if transform(*after,not a.restore)!=before:raise SystemExit('Source roundtrip failed')
    for file,s in zip(files,after):file.write_text(s)
    print('VR7_JOIN long rows', 'removed' if a.restore else 'installed')
