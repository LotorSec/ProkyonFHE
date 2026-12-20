"""Low-risk Phase 6B graph reservation adjustment for the exact combo configuration."""
EDIT={
'src/extension/Hoist.cu':('capacity=std::size_t(7)<<30;', 'capacity=std::size_t(5)<<30;','bytes*(B-1)<=s.capacity-s.used'),
'src/core/CudaGraph.cpp':('capacity_=std::size_t{6}<<30;', 'capacity_=std::size_t{1}<<30;','if(need>capacity_-used_) throw std::bad_alloc();')}
def modify(path,s):
    old,new,guard=EDIT[path]
    if s.count(old)!=1 or new in s or guard not in s:raise ValueError('unexpected source or missing bounds check: '+path)
    return s.replace(old,new)
def run(root):
    updates={root/path:modify(path,(root/path).read_text())for path in EDIT}
    for f,t in updates.items():f.write_text(t)
