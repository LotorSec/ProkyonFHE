"""Optional full-complex paired transform/key product overlay after digit6 and nest7.
VR7_TWIN=1 shares a key load across two components in one CTA.
VR7_TWIN=2 interleaves component CTAs to encourage L2 reuse.
Only the paired two-stream captured path with per-stream scratch is eligible.
"""
from pathlib import Path
import argparse, subprocess
from patch5 import REV, sub
import reduce6,digit6

TWIN=r"""
// Each CTA owns 512 coefficients of both components. The twiddle and key
// pointers match across the two components. Source, product and output
// addresses are always passed independently.
template<int D>
__global__ void __launch_bounds__(64,9) VR7Twin(
    VR6RelinPack p, VR6RelinPack r, VR6FuseInfo info,
    const uint32_t *rx, const uint32_t *ry, int bias) {
  using W=uint32_t;
  using S=int32_t;
  extern __shared__ char shared_mem[];
  auto *tmp=reinterpret_cast<S*>(shared_mem);
  const int lane=threadIdx.x;
  const int limb=blockIdx.y;
  const bool main=limb<p.num_q;
  const W q=basic::StreamingLoadConst(p.primes+limb);
  const S qi=basic::StreamingLoadConst(p.inv+limb);
  const int row=(limb<<16)+(blockIdx.x<<9);
  const int pos=row+(lane<<3);
  const int kp=pos+(main?0:p.extra);
  const W *w=info.tw+((limb+(main?0:info.tw_extra))<<16);
  const int tw=8192+(blockIdx.x<<6)+lane;
  W aa[8]{},bb[8]{},cc[8]{},dd[8]{};
  const int preserved=main?(limb+bias)/12:-1;
#pragma unroll
  for(int d=0;d<D;d++){
    S x[8],y[8];
    if(d==preserved) {
      vr6Read<S,8,16>(x,reinterpret_cast<const S*>(rx)+pos);
      vr6Read<S,8,16>(y,reinterpret_cast<const S*>(ry)+pos);
    } else {
      const auto *sx=reinterpret_cast<const S*>(p.up[d])+row+lane;
      const auto *sy=reinterpret_cast<const S*>(r.up[d])+row+lane;
#pragma unroll
      for(int j=0;j<8;j++){
        x[j]=basic::StreamingLoad(sx+(j<<6));
        y[j]=basic::StreamingLoad(sy+(j<<6));
      }
      MultiRadixNTTFirst<W,8,3>(x,tw>>6,w,q,qi);
      MultiRadixNTTFirst<W,8,3>(y,tw>>6,w,q,qi);
      if(d!=0)__syncthreads();
#pragma unroll
      for(int j=0;j<8;j++){
        const int at=vr6Address<W,16>(lane+(j<<6));
        tmp[at]=x[j]; tmp[512+at]=y[j];
      }
      __syncthreads();
      const int mid=((lane>>3)<<6)+(lane&7);
#pragma unroll
      for(int j=0;j<8;j++){
        const int at=vr6Address<W,16>(mid+(j<<3));
        x[j]=tmp[at]; y[j]=tmp[512+at];
      }
      MultiRadixNTT<W,8,3>(x,tw>>3,w,q,qi);
      MultiRadixNTT<W,8,3>(y,tw>>3,w,q,qi);
#pragma unroll
      for(int j=0;j<8;j++){
        const int at=vr6Address<W,16>(mid+(j<<3));
        tmp[at]=x[j]; tmp[512+at]=y[j];
      }
      __syncthreads();
#pragma unroll
      for(int j=0;j<8;j++){
        const int at=vr6Address<W,16>((lane<<3)+j);
        x[j]=tmp[at]; y[j]=tmp[512+at];
      }
      MultiRadixNTT<W,8,3>(x,tw,w,q,qi);
      MultiRadixNTT<W,8,3>(y,tw,w,q,qi);
#pragma unroll
      for(int j=0;j<8;j++){
        basic::AddIfNegative<W>(x[j],q);
        basic::AddIfNegative<W>(y[j],q);
      }
    }
    W keys[8];
    vr6Read<W,8,16>(keys,p.ka[d]+kp);
#pragma unroll
    for(int j=0;j<8;j++){
      aa[j]=basic::Add(aa[j],basic::MultMontgomery(W(x[j]),keys[j],q,qi),q);
      cc[j]=basic::Add(cc[j],basic::MultMontgomery(W(y[j]),keys[j],q,qi),q);
    }
    vr6Read<W,8,16>(keys,p.kb[d]+kp);
#pragma unroll
    for(int j=0;j<8;j++){
      bb[j]=basic::Add(bb[j],basic::MultMontgomery(W(x[j]),keys[j],q,qi),q);
      dd[j]=basic::Add(dd[j],basic::MultMontgomery(W(y[j]),keys[j],q,qi),q);
    }
  }
  if(main) {
    const W c=basic::StreamingLoadConst(p.prod+limb);
    const W v=basic::StreamingLoadConst(r.prod+limb);
    W a[8];
#pragma unroll
    for(int k=0;k<4;k++){
      const W *src=k==0?p.src_a:k==1?p.src_b:k==2?r.src_a:r.src_b;
      W *dst=k==0?aa:k==1?bb:k==2?cc:dd;
      vr6Read<W,8,16>(a,src+pos);
#pragma unroll
      for(int j=0;j<8;j++)
        dst[j]=basic::Add(dst[j],basic::MultMontgomery(a[j],k<2?c:v,q,qi),q);
    }
  }
  vr6Write<W,8,16>(p.dst_a+pos,aa);
  vr6Write<W,8,16>(p.dst_b+pos,bb);
  vr6Write<W,8,16>(r.dst_a+pos,cc);
  vr6Write<W,8,16>(r.dst_b+pos,dd);
}
"""
def interleave():
    s=reduce6.CUDA
    s=s[s.index('  using W=uint32_t;',s.index(' VR6Fuse(')):]
    s=s.replace('blockIdx.x','(blockIdx.x>>1)').replace('p.','(second?r:p).').replace('(rx)','(second?ry:rx)')
    s=s.replace('  using W=uint32_t;', '''  constexpr bool Grouped=false;
  const bool second=blockIdx.x&1;
  using W=uint32_t;''')
    s=sub(s,'#pragma unroll 1\n  for(int d=0;d<digits;d++){','#pragma unroll\n  for(int d=0;d<D;d++){')
    return TWIN[TWIN.index('template<int D>'):TWIN.index('  using W=uint32_t;')].replace('VR7Twin(', 'VR7Interleave(').replace('(64,9)','(64,16)')+s
INTER=interleave()
HELPERS=r"""
namespace {
struct VR7Saved {
  VR6RelinPack p;
  VR6FuseInfo info;
  const uint32_t* rx;
  int bias,digits;
  cudaGraphNode_t node;
  cudaGraph_t graph;
  cudaStream_t stream;
};
struct VR7Queue {
  int which=-1, next=0, count=0, mode=0;
  VR7Saved saved[32]{};
};
thread_local VR7Queue vr7queue;
template<class F>
cudaError_t VR7Capture(F fn,cudaStream_t stream,cudaStreamCaptureStatus* status,
                       cudaGraph_t* graph,const cudaGraphNode_t** nodes,size_t* n){
  if constexpr(std::is_invocable_v<F,cudaStream_t,cudaStreamCaptureStatus*,unsigned long long*,cudaGraph_t*,const cudaGraphNode_t**,size_t*>)
    return fn(stream,status,nullptr,graph,nodes,n);
  else return fn(stream,status,nullptr,graph,nodes,nullptr,n);
}
template<class F>
cudaError_t VR7Edge(F fn,cudaGraph_t graph,cudaGraphNode_t* from,cudaGraphNode_t* to) {
  if constexpr(std::is_invocable_v<F,cudaGraph_t,cudaGraphNode_t*,cudaGraphNode_t*,size_t>)
    return fn(graph,from,to,1);
  else return fn(graph,from,to,nullptr,1);
}
template<class F>
cudaError_t VR7Advance(F fn,cudaStream_t stream,cudaGraphNode_t* node) {
  if constexpr(std::is_invocable_v<F,cudaStream_t,cudaGraphNode_t*,size_t,unsigned int>)
    return fn(stream,node,1,cudaStreamAddCaptureDependencies);
  else return fn(stream,node,nullptr,1,cudaStreamAddCaptureDependencies);
}
void VR7Check(cudaError_t status) {
  if(status!=cudaSuccess)Fail(std::string("VR7Twin graph capture ")+cudaGetErrorString(status));
}
bool VR7Try(VR6RelinPack p, VR6FuseInfo info, const uint32_t* rx,
            int bias,int digits,int limbs,int mode,bool after) {
  auto& q=vr7queue;
  if(!q.mode || q.which!=(after?0:1) || mode!=1 || digits<3 || digits>4)return false;
  const auto stream=gpu::stream();
  if(stream==cudaStreamLegacy)return false;
  cudaStreamCaptureStatus state{};
  cudaGraph_t graph{};
  const cudaGraphNode_t* deps=nullptr;
  size_t count=0;
  VR7Check(VR7Capture(cudaStreamGetCaptureInfo,stream,&state,&graph,&deps,&count));
  if(state!=cudaStreamCaptureStatusActive)return false;
  if(after) {
    AssertTrue(q.count<32 && count==1,"VR7Twin expected one preceding kernel");
    q.saved[q.count++]={p,info,rx,bias,digits,deps[0],graph,stream};
    return false;
  }
  AssertTrue(q.next<q.count && count>=1,"VR7Twin missing first branch");
  auto& x=q.saved[q.next++];
  AssertTrue(x.graph==graph && x.stream!=stream && x.bias==bias && x.digits==digits &&
             x.p.num_q==p.num_q && x.p.extra==p.extra && x.p.primes==p.primes &&
             x.p.inv==p.inv && x.info.tw==info.tw && x.info.tw_extra==info.tw_extra &&
             x.p.dst_a!=p.dst_a && x.p.dst_b!=p.dst_b,"VR7Twin layout or stream mismatch");
  for(int d=0;d<digits;++d)
    AssertTrue(x.p.ka[d]==p.ka[d] && x.p.kb[d]==p.kb[d],"VR7Twin keys differ");
  // The first captured kernel depends on all of its branch's upstream
  // transforms. Add the other branch's current frontier to its predecessors
  // before dispatching a two-component kernel in its place. The second
  // branch then also waits for that kernel before consuming its outputs.
  for(size_t i=0;i<count;++i){
    auto src=deps[i];
    VR7Check(VR7Edge(cudaGraphAddDependencies,graph,&src,&x.node));
  }
  void* args[]={&x.p,&p,&info,&x.rx,&rx,&bias};
  cudaKernelNodeParams params{};
  const bool paired=q.mode==1;
  if(paired) params.func=digits==3?reinterpret_cast<void*>(kernel::VR7Twin<3>):
                                  reinterpret_cast<void*>(kernel::VR7Twin<4>);
  else params.func=digits==3?reinterpret_cast<void*>(kernel::VR7Interleave<3>):
                             reinterpret_cast<void*>(kernel::VR7Interleave<4>);
  params.gridDim=dim3(paired?128:256,limbs);
  params.blockDim=dim3(64);
  params.sharedMemBytes=paired?4096:2048;
  params.kernelParams=args;
  VR7Check(cudaGraphKernelNodeSetParams(x.node,&params));
  VR7Check(VR7Advance(cudaStreamUpdateCaptureDependencies,stream,&x.node));
  return true;
}
} // anonymous namespace
void VR7TwinMark(int which) {
  auto& q=vr7queue;
  if(which==0) {
    q.count=q.next=0;
    auto get=[](const char* name,int d) {
      const char *v=std::getenv(name);return v?std::atoi(v):d;
    };
    q.mode=get("VR7_TWIN",0);
    if(q.mode)
      AssertTrue((q.mode==1 || q.mode==2) && get("VR5_STREAMS",4)>=2 &&
                 get("VR5_SCRATCH",0)==2 && get("VR6_FUSE",0)==1,
                 "VR7Twin requires two streams, scratch policy 2 and fusion mode 1");
  }
  if(which<0 && q.which==1 && q.mode){
    AssertTrue(q.count==q.next,"VR7Twin capture count mismatch");
    if(q.next)std::fprintf(stderr,"VR7_TWIN mode=%d pairs=%d\n",q.mode,q.next);
  }
  q.which=which;
}
"""
HOOK1='  if(VR7Try(p,info,rx,bias,digits,limbs,mode,false))return;\n'
HOOK2='\n  VR7Try(p,info,rx,bias,digits,limbs,mode,true);'
HEAD='#include <string>\n#include <cstdlib>\n#include <cstdio>\n'
def ntt(s,undo=False):
    def swap(s,a,b):
        return sub(s,b,a) if undo else sub(s,a,b)
    tag='}  // namespace kernel\n'
    s=swap(s,tag,TWIN+INTER+tag+HELPERS)
    s=swap(s,digit6.NEW,HOOK1+digit6.NEW+HOOK2)
    if undo:
        assert s.startswith(HEAD)
        return s[len(HEAD):]
    return HEAD+s
def boot(s,undo=False):
    def swap(s,a,b):
        return sub(s,b,a) if undo else sub(s,a,b)
    tag='namespace cheddar {\n'
    s=swap(s,tag,tag+'void VR7TwinMark(int);\n')
    s=swap(s,'[&] { EvaluateMod(res, res, key); },','[&] { VR7TwinMark(0); EvaluateMod(res, res, key); VR7TwinMark(-1); },')
    tag='            EvaluateMod(tmp, ct_conj, key);'
    return swap(s,tag,'            VR7TwinMark(1);\n'+tag+'\n            VR7TwinMark(-1);')
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    assert subprocess.check_output(['git','-C',a.root,'rev-parse','HEAD'],text=True).strip()==REV
    updates=[]
    for name,fn in [('src/core/NTT.cu',ntt),('src/extension/BootContext.cpp',boot)]:
        path=a.root/name
        old=path.read_text()
        if ('VR7TwinMark' in old)!=a.restore:raise ValueError('Unexpected patch state')
        new=fn(old,a.restore)
        assert fn(new,not a.restore)==old
        updates.append((path,new))
    for path,new in updates:path.write_text(new)
    print('VR7_TWIN','removed' if a.restore else 'enabled')
