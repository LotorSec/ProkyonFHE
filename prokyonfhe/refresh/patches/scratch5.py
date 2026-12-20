"""Keep a persistent scratch slab for the life of one CUDA graph."""
from pathlib import Path
import argparse,subprocess
from patch5 import REV,sub

HEADER="""#include <map>
#include <memory>
#include <mutex>
#include <cstdio>
#include <vector>
#include <utility>
#include <cstddef>
#include <cstdlib>
#include <new>
#include <rmm/mr/device/device_memory_resource.hpp>
"""
BODY=r"""
// Benchmark-only scratch memory. A recorded graph may run repeatedly, but
// cudaGraphExec_t serializes its own replays. Each graph owns its own slab.
// Temporary pointers never leave capture and reuse is limited to the same
// CUDA stream as the preceding deallocation. An exact mode requires a size
// match and best-fit allows using a larger, previously released segment.
class VR5Scratch final : public rmm::mr::device_memory_resource {
 public:
  explicit VR5Scratch(int policy): policy_(policy) { Check(cudaMalloc(&base_,capacity_)); }
  ~VR5Scratch() override { if(base_) cudaFree(base_); }
  bool supports_streams() const noexcept override { return true; }
  bool supports_get_mem_info() const noexcept override { return false; }
  void verify(cudaGraph_t graph) const {
    AssertTrue(live_.empty(),"VR5 scratch allocation escaped graph capture");
    size_t n=0;
    Check(cudaGraphGetNodes(graph,nullptr,&n));
    std::fprintf(stderr,"VR5_SCRATCH policy=%d bytes=%zu calls=%zu reuse=%zu nodes=%zu\n",
                 policy_,used_,calls_,reuses_,n);
  }
 private:
  int policy_;
  static constexpr std::size_t capacity_=std::size_t{6}<<30;
  void *base_=nullptr;
  std::size_t used_=0,calls_=0,reuses_=0;
  std::map<cudaStream_t,std::multimap<std::size_t,void*>> free_;
  std::map<void*,std::pair<std::size_t,std::size_t>> live_;
  std::pair<std::size_t,std::size_t> do_get_mem_info(rmm::cuda_stream_view) const override {
    return {0,0};
  }
  void* do_allocate(std::size_t bytes,rmm::cuda_stream_view stream) override {
    if(!bytes) return nullptr;
    if(bytes>capacity_) throw std::bad_alloc();
    auto need=(bytes+255)&~std::size_t{255};
    auto &f=free_[stream.value()];
    auto hit=f.lower_bound(need);
    void *p=nullptr;
    std::size_t actual=need;
    if(hit!=f.end() && (policy_==2 || hit->first==need)) {
      actual=hit->first;
      p=hit->second;
      f.erase(hit);
      ++reuses_;
    } else {
      if(need>capacity_-used_) throw std::bad_alloc();
      p=static_cast<unsigned char*>(base_)+used_;
      used_+=need;
    }
    ++calls_;
    if(!live_.emplace(p,std::make_pair(bytes,actual)).second) std::abort();
    return p;
  }
  void do_deallocate(void *ptr,std::size_t bytes,rmm::cuda_stream_view stream) override {
    if(!ptr && !bytes) return;
    auto it=live_.find(ptr);
    if(it==live_.end() || it->second.first!=bytes) std::abort();
    free_[stream.value()].emplace(it->second.second,ptr);
    live_.erase(it);
  }
};
// Keep the external Graph layout unchanged, preserving the stock driver ABI.
std::mutex vr5_lock;
std::map<const Graph*,std::unique_ptr<VR5Scratch>> vr5_pools;
"""
def apply(s):
    s=HEADER+sub(s,'}  // namespace\n',BODY+'\n}  // namespace\n')
    s=sub(s,'  auto *previous_resource =\n      rmm::mr::set_current_device_resource(&memory_resource);','''  const char *v=std::getenv("VR5_SCRATCH");
  int policy=v?std::atoi(v):0;
  AssertTrue(0<=policy && policy<=2, "invalid VR5_SCRATCH");
  VR5Scratch *scratch=nullptr;
  if(policy) {
    auto owned=std::make_unique<VR5Scratch>(policy);
    scratch=owned.get();
    std::lock_guard<std::mutex> lock(vr5_lock);
    vr5_pools[this]=std::move(owned);
  }
  rmm::mr::device_memory_resource *capture_resource=&memory_resource;
  if(scratch) capture_resource=scratch;
  auto *previous_resource=rmm::mr::set_current_device_resource(capture_resource);''')
    s=sub(s,'  Check(status);','  Check(status);\n  if(scratch) scratch->verify(graph_);')
    return sub(s,'  if (graph_) cudaGraphDestroy(graph_);','''  if (graph_) cudaGraphDestroy(graph_);
  {
    std::lock_guard<std::mutex> lock(vr5_lock);
    vr5_pools.erase(this);
  }''')
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',default='cheddar',type=Path)
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*arg):return subprocess.check_output(['git','-C',str(a.root),*arg]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    rel='src/core/CudaGraph.cpp'
    file=a.root/rel
    src=git('show','HEAD:'+rel)
    alt=apply(src)
    if file.read_text()not in (src,alt):raise SystemExit('Unexpected local edits.')
    file.write_text(src if a.restore else alt)
    # Emit an alternate runner with the additional switch admitted and recorded.
    trial=Path('cheddar_trials.py')
    if trial.exists():
        r=trial.read_text()
        if "'VR5_SCRATCH'" not in r:r=sub(r,'LIMITS={',"LIMITS={'VR5_SCRATCH':range(3),")
        Path('scratch_trials.py').write_text(r)
