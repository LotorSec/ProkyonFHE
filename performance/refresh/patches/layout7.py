"""One private evaluation-key slab per captured synthetic benchmark graph.

Apply after fastrot.py and scratch5.py, with VR5_SCRATCH=2.
VR7_LAYOUT selects 1 four digits, 2 one digit, 3 both. Add 4 for
grouped accumulation on packed tiles. 0 keeps the original graph path.
"""
from pathlib import Path
import subprocess,argparse
from patch5 import REV,sub
import flat6,fastrot

KEY=fastrot.KEY
GRAPH='src/core/CudaGraph.cpp'
EXTRA='#include <chrono>\n#include <vector>\n#include <cstdio>\n#include <cstddef>\n'
DATA=r"""
struct VR7PackTask {
  uint32_t *dst;
  const uint32_t *a[4],*b[4];
  uint32_t gf;
  int count,num_q,extra,digits;
};
// Each transform uses the same evaluation key on every replay. Gather only
// these constants once after capture. ModUp and pseudo_b use fresh input
// ciphertexts and remain fully inside the replay path.
template<int D>
__global__ void VR7PrepareKey(VR7PackTask task) {
  const int i=blockIdx.x*blockDim.x+threadIdx.x;
  const int l=i>>16;
  const uint32_t z=basic::BitReverse(i&65535,17)+1;
  const int src=(l<<16)+basic::BitReverse(z*task.gf-1,17);
  const int ki=src+(l<task.num_q ? 0 : task.extra);
  if constexpr(D==1) {
    task.dst[2*i]=task.a[0][ki];
    task.dst[2*i+1]=task.b[0][ki];
  } else {
#pragma unroll
    for(int d=0;d<4;d++){
      task.dst[4*i+d]=task.a[d][ki];
      task.dst[4*(task.count+i)+d]=task.b[d][ki];
    }
  }
}
template<int N>
__device__ __forceinline__ void vr7ReadKey(uint32_t *v,const uint32_t *p) {
#if defined(__CUDA_ARCH__)
  if constexpr(N==4)
    asm("ld.global.cs.v4.u32 {%0,%1,%2,%3},[%4];":"=r"(v[0]),"=r"(v[1]),"=r"(v[2]),"=r"(v[3]):"l"(p));
  else
    asm("ld.global.cs.v2.u32 {%0,%1},[%2];":"=r"(v[0]),"=r"(v[1]):"l"(p));
#else
  for(int k=0;k<N;k++)v[k]=p[k];
#endif
}
"""
READ=r"""
        W key_a[D],key_b[D];
        if constexpr(D==4) {
          vr7ReadKey<4>(key_a,p.key_a[b*kFusedMaxKM]+4*i);
          vr7ReadKey<4>(key_b,p.key_b[b*kFusedMaxKM]+4*i);
        } else {
          W pair[2];
          vr7ReadKey<2>(pair,p.key_a[b*kFusedMaxKM]+2*i);
          key_a[0]=pair[0];key_b[0]=pair[1];
        }
"""
def body():
    s=sub(flat6.BODY,'VR6Straight(','VR7Layout(')
    s=sub(s,'        const int ki=src+(main?0:p.key_extra[b]);',READ)
    s=sub(s,'''          const int j=b*kFusedMaxKM+d;
          const W ka=basic::StreamingLoad(p.key_a[j]+ki);
          const W kb=basic::StreamingLoad(p.key_b[j]+ki);''','''          const W ka=key_a[d],kb=key_b[d];''')
    return DATA+s
BODY=body()

OWNER=r"""
struct VR7Storage {
  static constexpr std::size_t capacity=std::size_t(7)<<30;
  uint32_t *base=nullptr;
  std::size_t used=0;
  std::vector<VR7PackTask> jobs;
  int mask=0;
  double alloc_us=0;
  ~VR7Storage(){if(base)cudaFree(base);}
};
static thread_local VR7Storage *vr7active=nullptr;
void *VR7LayoutOpen() {
  const char *s=std::getenv("VR7_LAYOUT");
  int mask=s?std::atoi(s):0;
  if(mask==0)return nullptr;
  AssertTrue((mask&3)!=0 && mask>0 && mask<8 && !vr7active,"invalid VR7_LAYOUT mode or nested capture");
  auto start=std::chrono::steady_clock::now();
  auto *state=new VR7Storage;
  state->mask=mask;
  const auto err=cudaMalloc(reinterpret_cast<void**>(&state->base),state->capacity);
  if(err!=cudaSuccess){delete state;AssertTrue(false,"VR7_LAYOUT allocation failure");return nullptr;}
  state->alloc_us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
  return state;
}
void VR7LayoutSelect(void *owner) {vr7active=static_cast<VR7Storage*>(owner);}
void VR7LayoutClose(void *owner) noexcept {delete static_cast<VR7Storage*>(owner);}
void VR7LayoutFill(void *owner) {
  VR7Storage *state=static_cast<VR7Storage*>(owner);
  if(!state)return;
  auto start=std::chrono::steady_clock::now();
  for(const auto &j:state->jobs){
    if(j.digits==4)VR7PrepareKey<4><<<j.count/256,256>>>(j);
    else VR7PrepareKey<1><<<j.count/256,256>>>(j);
    AssertTrue(cudaGetLastError()==cudaSuccess,"VR7_LAYOUT preparation launch failed");
  }
  AssertTrue(cudaDeviceSynchronize()==cudaSuccess,"VR7_LAYOUT key packing failed");
  const auto fill_us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
  std::fprintf(stderr,"VR7_LAYOUT mask=%d keys=%zu bytes=%zu reserved=%zu alloc_us=%.3f fill_us=%.3f\n",
      state->mask,state->jobs.size(),state->used,state->capacity,state->alloc_us,fill_us);
  state->jobs.clear();
}
template<int B,int D>
inline void VR7Reserve(BSGSPointers<uint32_t> &p,int count,int num_q) {
  auto &s=*vr7active;
  const std::size_t bytes=std::size_t(count)*2*D*sizeof(uint32_t);
  AssertTrue(count>0 && !(count&65535) && count<=128*65536 && num_q>0 &&
             num_q<=count/65536 && bytes*(B-1)<=s.capacity-s.used,
             "VR7_LAYOUT data size out of range");
  for(int b=1;b<B;b++){
    VR7PackTask job{};
    job.dst=s.base+s.used/sizeof(uint32_t);
    s.used+=bytes;
    job.count=count;job.num_q=num_q;job.extra=p.key_extra[b];
    job.gf=p.galois[b];job.digits=D;
    for(int d=0;d<D;d++){
      const int j=b*kFusedMaxKM+d;
      AssertTrue(p.key_a[j] && p.key_b[j],"VR7_LAYOUT key pointer missing");
      job.a[d]=p.key_a[j];job.b[d]=p.key_b[j];
    }
    s.jobs.push_back(job);
    p.key_a[b*kFusedMaxKM]=job.dst;
    p.key_b[b*kFusedMaxKM]=D==4 ? job.dst+4*count : nullptr;
  }
}
"""
LAUNCH=r"""
    if(dense && vr7active && (vr7active->mask&(D==4?1:2))) {
      VR7Reserve<B,D>(p,blocks*threads,num_q);
      const bool grouped=(vr7active->mask&4)!=0;
      if(local) {
        if(grouped)VR7Layout<B,G,D,true,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
        else VR7Layout<B,G,D,true,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
      } else {
        if(grouped)VR7Layout<B,G,D,false,true><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
        else VR7Layout<B,G,D,false,false><<<blocks,threads,0,gpu::stream()>>>(p,primes,inv,num_q,pseudo,zero);
      }
      return;
    }
"""
API=r"""
namespace cheddar::kernel {
void *VR7LayoutOpen();
void VR7LayoutSelect(void*);
void VR7LayoutClose(void*) noexcept;
void VR7LayoutFill(void*);
}
"""
def graph(s,undo=False):
    def x(k,v):return sub(s,v,k) if undo else sub(s,k,v)
    k='namespace cheddar::gpu {'
    s=x(k,API+k)
    k='  ~VR5Scratch() override { if(base_) cudaFree(base_); }'
    s=x(k,'''  void *vr7layout=nullptr;
  ~VR5Scratch() override { ::cheddar::kernel::VR7LayoutClose(vr7layout);if(base_) cudaFree(base_); }''')
    k='    scratch=owned.get();'
    s=x(k,k+'\n    scratch->vr7layout=::cheddar::kernel::VR7LayoutOpen();')
    k='  std::exception_ptr error;'
    s=x(k,k+'\n  if(scratch)::cheddar::kernel::VR7LayoutSelect(scratch->vr7layout);')
    k='  rmm::mr::set_current_device_resource(previous_resource);'
    s=x(k,'  if(scratch)::cheddar::kernel::VR7LayoutSelect(nullptr);\n'+k)
    k='  if(scratch) scratch->verify(graph_);'
    return x(k,k+'\n  if(scratch)::cheddar::kernel::VR7LayoutFill(scratch->vr7layout);')
def apply(src,restore=False):
    def add(s,at,content):
        return sub(s,content+at,at) if restore else sub(s,at,content+at)
    if restore:
        if not src.startswith(EXTRA):raise ValueError('Unexpected prefix')
        src=src[len(EXTRA):]
    else:src=EXTRA+src
    src=add(src,'template<int B,int G,int D>\ninline void VR6RotateLaunch(',BODY+OWNER)
    return add(src,'    const char* setting=std::getenv("VR7_ROT");',LAUNCH)
if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--root',type=Path,default=Path('cheddar'))
    parser.add_argument('--restore',action='store_true')
    a=parser.parse_args()
    if subprocess.check_output(['git','-C',str(a.root),'rev-parse','HEAD']).decode().strip()!=REV:raise ValueError('Unexpected revision')
    edits=[]
    for key,fn in ((GRAPH,graph),(KEY,apply)):
        f=a.root/key
        before=f.read_text()
        if not a.restore and 'VR7LayoutOpen' in before:raise ValueError('Already installed')
        after=fn(before,a.restore)
        if fn(after,not a.restore)!=before:raise ValueError('Round trip mismatch')
        edits.append((f,after))
    for f,after in edits:f.write_text(after)
