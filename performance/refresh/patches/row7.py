"""Two 512-coefficient rows per block, one independent warp per row.
Apply after fastntt. VR7_ROW lower flags select INTT rows, NTT rows,
ModDown rows. Bit 8 adds a lane exchange for the outer butterfly.
"""
from pathlib import Path
import argparse,re,subprocess
from ntt6 import PATH,REV
from patch5 import sub

BITS={'INTTPhase1':1,'NTTPhase2':2,'NTTPhase2ForModDown':4}
CODE=r"""
// Register layout [16][32] for the first pass. Exchange lanes differing
// by 16 so the next four stages act on [2][16][16]. Each lane hands
// exactly half its values to its paired lane.
template<class S,bool inverse>
__device__ __forceinline__ void vr7Outer(S *v,int lane) {
  const bool upper=lane&16;
  S res[16];
#pragma unroll
  for(int j=0;j<8;j++){
    const S a=v[inverse?2*j:j];
    const S b=v[inverse?2*j+1:j+8];
    const S t=__shfl_xor_sync(0xffffffffu,upper?a:b,16);
    res[inverse?j:2*j]=upper?t:a;
    res[inverse?j+8:2*j+1]=upper?b:t;
  }
#pragma unroll
  for(int j=0;j<16;j++)v[j]=res[j];
}
// Spread all three transpositions across the 32 shared-memory banks.
// The three index layouts place lane bits at {0..4}, {0..3,8} or {4..8}.
__device__ __forceinline__ unsigned vr7Index16(unsigned i) {
  return i^(i>>4);
}
"""
FORWARD=r"""
  const int lane=batch_idx;
  const int middle=((lane&16)<<4)+(lane&15);
  VR7MultiRadixNTTFirst<word,16,1>(local,final_tw_idx>>5,w,prime,inv_prime);
  if constexpr(Exchange) {
    vr7Outer<signed_word,false>(local,lane);
  } else {
#pragma unroll
    for(int j=0;j<16;j++)temp[vr7Index16(lane+(j<<5))]=local[j];
    __syncwarp();
#pragma unroll
    for(int j=0;j<16;j++)local[j]=temp[vr7Index16(middle+(j<<4))];
  }
  VR7MultiRadixNTT<word,16,4>(local,final_tw_idx>>4,w,prime,inv_prime);
#pragma unroll
  for(int j=0;j<16;j++)temp[vr7Index16(middle+(j<<4))]=local[j];
  __syncwarp();
#pragma unroll
  for(int j=0;j<16;j++)local[j]=temp[vr7Index16((lane<<4)+j)];
  VR7MultiRadixNTT<word,16,4>(local,final_tw_idx,w,prime,inv_prime);

"""
INVERSE=r"""
  const int lane=batch_idx;
  const int middle=((lane&16)<<4)+(lane&15);
  const int final_tw_idx=4096+x_idx;
  VR7MultiRadixINTT<word,16,4>(local,final_tw_idx,w,prime,inv_prime);
#pragma unroll
  for(int j=0;j<16;j++)temp[vr7Index16((lane<<4)+j)]=local[j];
  __syncwarp();
#pragma unroll
  for(int j=0;j<16;j++)local[j]=temp[vr7Index16(middle+(j<<4))];
  VR7MultiRadixINTT<word,16,4>(local,final_tw_idx>>4,w,prime,inv_prime);
  if constexpr(Exchange) {
    vr7Outer<signed_word,true>(local,lane);
  } else {
#pragma unroll
    for(int j=0;j<16;j++)temp[vr7Index16(middle+(j<<4))]=local[j];
    __syncwarp();
#pragma unroll
    for(int j=0;j<16;j++)local[j]=temp[vr7Index16(lane+(j<<5))];
  }
  VR7MultiRadixINTTLast<word,16,1>(local,final_tw_idx>>5,w,prime,inv_prime);

"""
def kernel(s,key):
    b=s.index('__global__ void VR7'+key+'(')
    a=s.rindex('template <typename word, int log_degree',0,b)
    f=s[a:s.index('\n}',b)+2]
    f=sub(f,'template <typename word,','template <bool Exchange, typename word,')
    f=sub(f,'__global__ void VR7'+key+'(','__global__ void VR7Wide'+key+'(')
    f=sub(f,'constexpr int kStageMerging = Config::StageMerging();','constexpr int kStageMerging = 4;')
    f=sub(f,'constexpr int kLogWarpBatching = Config::LogWarpBatching();','constexpr int kLogWarpBatching = 1;')
    if key=='INTTPhase1':
        f=f[:f.index('  // INTT main')]+INVERSE+f[f.index('  int dst_idx = batch_idx'):]
    else:
        f=f[:f.index('  int tw_idx = final_tw_idx')]+FORWARD+f[f.index('  // Lazy normalization'):]
    if key=='NTTPhase2ForModDown':
        f=f[:f.index('  // SSA steps')]+'}'
        f=sub(f,'the final eight values','the final sixteen values')
        f=f.replace('basic::detail::__mult_montgomery_lazy<word>', 'vr7Product<word>')
    return f

def kernels(s):
    return CODE+'\n'.join(kernel(s,k) for k in BITS)+'\n'

def apply(src):
    if 'VR7Wide' in src:raise ValueError('Already applied')
    marker='}  // namespace kernel'
    core,host=src.split(marker)
    def add(m):
        indent,full,k=m.groups()
        def launch(v):return full.replace('kernel::VR7'+k+'<','kernel::VR7Wide'+k+'<'+v+', ').replace('<<<grid_dim, block_dim, shared_mem_size,','<<<dim3(grid_dim.x/2,grid_dim.y),64,4096,')
        if 'grid_dim.x/2' not in launch('true'):raise ValueError(full)
        x=f"""const char* row_flag=std::getenv("VR7_ROW");
const int row_mask=row_flag?std::atoi(row_flag):0;
if(grid_dim.x==128 && (row_mask&{BITS[k]})) {{
  if(row_mask&8) {{ {launch('true')} }}
  else {{ {launch('false')} }}
  return;
}}
"""
        return indent+x.replace('\n','\n'+indent)+'if(mask & 4) {'+m.group().split('if(mask & 4) {',1)[1]
    pattern=r'(?m)^([ \t]*)if\(mask & 4\) \{\s*(kernel::VR7('+'|'.join(BITS)+r')<word, j[^;]*?\);)'
    host,n=re.subn(pattern,add,host)
    if n!=9:raise ValueError(f'Expected 9 launch sites, found {n}')
    return core+kernels(core)+marker+host
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    assert subprocess.check_output(['git','-C',a.root,'rev-parse','HEAD'],text=True).strip()==REV
    f=a.root/PATH
    base=a.root/'vr7row.orig'
    if a.restore:
        if apply(base.read_text())!=f.read_text():raise ValueError('Unexpected changes')
        f.write_text(base.read_text())
        base.unlink()
    else:
        if base.exists():raise ValueError('Already installed')
        before=f.read_text()
        after=apply(before)
        base.write_text(before)
        f.write_text(after)
    print('Restored' if a.restore else 'Installed','VR7_ROW')
