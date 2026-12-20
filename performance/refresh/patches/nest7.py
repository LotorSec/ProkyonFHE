"""Allow both complex components and their independent digit loops to fan out.
Apply after pair5 and patch5. VR5_PAIR=1 together with VR7_NEST=2,3,4
selects the number of streams per branch, including that branch's own stream.
CUDA stream creation must occur during initialization, before graph capture.
"""
from pathlib import Path
import argparse, subprocess
from patch5 import sub, REV
EXEC='src/core/Execution.cpp'
BOOT='src/extension/BootContext.cpp'

GLOBALS=r"""
// Private child streams keep each EvalMod component's fork and join disjoint.
// A nested task cannot recursively borrow the other branch's stream or pool.
thread_local std::array<std::unique_ptr<StreamPool>,2> nest_pool;
thread_local int nest_branch=-1;
int NestWidth() {
  const char* v=std::getenv("VR7_NEST");
  const int n=v?std::atoi(v):0;
  if(n<0 || n>4) Fail("VR7_NEST must be 0 through 4");
  return n;
}
"""
INIT=r"""
  if(NestWidth()>1) {
    for(auto& p:nest_pool) if(!p) p=std::make_unique<StreamPool>();
  }
"""
PAIR=r"""
void vr7parallel(const std::function<void()>& real, const std::function<void()>& imag) {
  // As before, submit from a single host thread. Only the outer real/imag
  // pair is eligible for two-level scheduling. Preserve nesting on exceptions.
  auto submit=[&](int i,const std::function<void()>& branch) {
    const auto saved=nest_branch;
    nest_branch=i;
    try { branch(); }
    catch(...) { nest_branch=saved; throw; }
    nest_branch=saved;
  };
  parallel([&]{submit(0,real);},[&]{submit(1,imag);});
}
"""
NEST=r"""
  const int nested_width=in_parallel && nest_branch>=0 ? NestWidth() : 0;
  if(task_count>1 && nested_width>1) {
    const int branch=nest_branch;
    AssertTrue(bool(nest_pool[branch]),"Set VR7_NEST before stream initialization");
    auto &children=*nest_pool[branch];
    const auto primary=current_stream;
    const auto n=std::min(task_count,static_cast<std::size_t>(nested_width));
    Check(cudaEventRecord(children.fork,primary));
    for(std::size_t k=1;k<n;++k)
      Check(cudaStreamWaitEvent(children.streams[k],children.fork,0));
    std::exception_ptr issue;
    nest_branch=-1;
    try {
      for(std::size_t k=0;k<task_count;++k) {
        const auto id=k%n;
        current_stream=id?children.streams[id]:primary;
        function(k);
      }
    } catch(...) {
      issue=std::current_exception();
    }
    current_stream=primary;
    nest_branch=branch;
    for(std::size_t k=1;k<n;++k) {
      Check(cudaEventRecord(children.done[k],children.streams[k]));
      Check(cudaStreamWaitEvent(primary,children.done[k],0));
    }
    if(issue) std::rethrow_exception(issue);
    return;
  }
"""
def execution(s,undo=False):
    def inject(s,where,extra):
        return sub(s,where+extra,where) if undo else sub(s,where,where+extra)
    s=inject(s,'thread_local bool in_parallel = false;\n',GLOBALS)
    s=inject(s,'  if (!stream_pool) stream_pool = std::make_unique<StreamPool>();\n',INIT)
    s=inject(s,'}  // namespace detail\n',PAIR)
    return inject(s,'const std::function<void(std::size_t)> &function) {\n',NEST)
def boot(s,undo=False):
    def change(s,before,after):
        return sub(s,after,before) if undo else sub(s,before,after)
    s=change(s,'namespace cheddar {\n','namespace cheddar {\nnamespace gpu { void vr7parallel(const std::function<void()>&, const std::function<void()>&); }\n')
    return change(s,'      gpu::parallel(\n          [&] { EvaluateMod(res, res, key); },', '      gpu::vr7parallel(\n          [&] { EvaluateMod(res, res, key); },')
if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--root',type=Path,default=Path('cheddar'))
    ap.add_argument('--restore',action='store_true')
    args=ap.parse_args()
    assert subprocess.check_output(['git','-C',args.root,'rev-parse','HEAD'],text=True).strip()==REV
    changes=[]
    for name,fn in [(EXEC,execution),(BOOT,boot)]:
        f=args.root/name
        old=f.read_text()
        if ('vr7parallel' in old)!=args.restore: raise ValueError(f'unexpected state in {f}')
        new=fn(old,args.restore)
        assert fn(new,not args.restore)==old
        changes.append((f,new))
    for f,new in changes:f.write_text(new)
