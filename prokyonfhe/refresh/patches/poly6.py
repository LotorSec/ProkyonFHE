"""Fuse existing Cheddar AXYPBZ pre-relin products and leaf constants.
Run after other Hoist.cu patches. Does not change the evaluation tree,
any coefficients, prescaling, relinearization, rescaling or key management.
VR6_POLY bits 1 product, 2 leaf, 4 vector pairs, default 3.
"""
from pathlib import Path
import argparse,subprocess
from patch5 import REV,sub
CPP='src/extension/EvalPoly.cpp'
CUDA='src/extension/Hoist.cu'
DESCRIPTOR=r"""
struct VR6PolyArgs {
  const uint32_t *primes{};
  const int32_t *inv{};
  const uint32_t *sa[3]{},*sb[3]{},*coeff[3]{};
  const uint32_t *constant{};
  uint32_t *oa{},*ob{},*orr{};
};
"""
PROTO=r"""
void VR6ProductLaunch(const VR6PolyArgs &,int,int,bool);
void VR6LeafLaunch(const VR6PolyArgs &,int,int,bool,int);
"""
KERNEL=r"""
namespace kernel {
template<int V,bool WithZ>
__global__ void VR6Product(VR6PolyArgs p) {
  using W=uint32_t;
  const int i=(blockIdx.x*blockDim.x+threadIdx.x)*V;
  const int l=i>>16;
  const W q=basic::StreamingLoadConst(p.primes+l);
  const int32_t qi=basic::StreamingLoadConst(p.inv+l);
  const W c=basic::StreamingLoadConst(p.coeff[0]+l);
  const W b=basic::StreamingLoadConst(p.constant+l);
  W xa[V],xb[V],ya[V],yb[V],za[V],zb[V],oa[V],ob[V],orr[V];
  basic::VectorizedMove<W,V>(xa,p.sa[0]+i);
  basic::VectorizedMove<W,V>(xb,p.sb[0]+i);
  if constexpr(WithZ) {
    basic::VectorizedMove<W,V>(ya,p.sa[1]+i);
    basic::VectorizedMove<W,V>(yb,p.sb[1]+i);
    basic::VectorizedMove<W,V>(za,p.sa[2]+i);
    basic::VectorizedMove<W,V>(zb,p.sb[2]+i);
  }
#pragma unroll
  for(int t=0;t<V;t++){
    // Repeat the same constant multiplication, tensor and add. In the
    // square path y aliases x, so the original x stays in registers.
    const W ax=basic::MultMontgomery(c,xa[t],q,qi);
    const W bx=basic::MultMontgomery(c,xb[t],q,qi);
    const W ay=WithZ?ya[t]:xa[t];
    const W by=WithZ?yb[t]:xb[t];
    const int32_t s1=(int32_t(bx)-int32_t(q))+int32_t(ax);
    const int32_t s2=(int32_t(by)-int32_t(q))+int32_t(ay);
    const W cross=basic::ReduceMontgomery(basic::detail::__mult_wide(s1,s2),q,qi);
    const W bb=basic::MultMontgomery(bx,by,q,qi);
    const W aa=basic::MultMontgomery(ax,ay,q,qi);
    const W ab=basic::Sub(basic::Sub(cross,bb,q),aa,q);
    if constexpr(WithZ) {
      oa[t]=basic::Add(ab,basic::MultMontgomery(b,za[t],q,qi),q);
      ob[t]=basic::Add(bb,basic::MultMontgomery(b,zb[t],q,qi),q);
    } else {
      oa[t]=ab;
      ob[t]=basic::Add(bb,b,q);
    }
    orr[t]=aa;
  }
  basic::VectorizedMove<W,V>(p.oa+i,oa);
  basic::VectorizedMove<W,V>(p.ob+i,ob);
  basic::VectorizedMove<W,V>(p.orr+i,orr);
}

template<int V,int D>
__global__ void VR6Leaf(VR6PolyArgs p,bool add) {
  using W=uint32_t;
  const int i=(blockIdx.x*blockDim.x+threadIdx.x)*V;
  const int l=i>>16;
  const W q=basic::StreamingLoadConst(p.primes+l);
  const int32_t qi=basic::StreamingLoadConst(p.inv+l);
  const W c=basic::StreamingLoadConst(p.constant+l);
  W a[V]{},b[V]{};
  if(add){
    basic::VectorizedMove<W,V>(a,p.oa+i);
    basic::VectorizedMove<W,V>(b,p.ob+i);
  }
#pragma unroll
  for(int d=0;d<D;d++){
    const W m=basic::StreamingLoadConst(p.coeff[d]+l);
    W va[V],vb[V];
    basic::VectorizedMove<W,V>(va,p.sa[d]+i);
    basic::VectorizedMove<W,V>(vb,p.sb[d]+i);
#pragma unroll
    for(int t=0;t<V;t++){
      a[t]=basic::Add(a[t],basic::MultMontgomery(m,va[t],q,qi),q);
      b[t]=basic::Add(b[t],basic::MultMontgomery(m,vb[t],q,qi),q);
    }
  }
#pragma unroll
  for(int t=0;t<V;t++)b[t]=basic::Add(b[t],c,q);
  basic::VectorizedMove<W,V>(p.oa+i,a);
  basic::VectorizedMove<W,V>(p.ob+i,b);
}
} // namespace kernel
"""
LAUNCH=r"""
void VR6ProductLaunch(const VR6PolyArgs &p,int size,int mode,bool with_z) {
  constexpr int t=128;
  if(mode&4){
    if(with_z)kernel::VR6Product<2,true><<<size/(2*t),t,0,gpu::stream()>>>(p);
    else kernel::VR6Product<2,false><<<size/(2*t),t,0,gpu::stream()>>>(p);
  } else {
    if(with_z)kernel::VR6Product<1,true><<<size/t,t,0,gpu::stream()>>>(p);
    else kernel::VR6Product<1,false><<<size/t,t,0,gpu::stream()>>>(p);
  }
}
void VR6LeafLaunch(const VR6PolyArgs &p,int size,int mode,bool add,int terms) {
  constexpr int t=128;
  if(mode&4) {
    if(terms==1)kernel::VR6Leaf<2,1><<<size/(2*t),t,0,gpu::stream()>>>(p,add);
    else if(terms==2)kernel::VR6Leaf<2,2><<<size/(2*t),t,0,gpu::stream()>>>(p,add);
    else kernel::VR6Leaf<2,3><<<size/(2*t),t,0,gpu::stream()>>>(p,add);
  } else {
    if(terms==1)kernel::VR6Leaf<1,1><<<size/t,t,0,gpu::stream()>>>(p,add);
    else if(terms==2)kernel::VR6Leaf<1,2><<<size/t,t,0,gpu::stream()>>>(p,add);
    else kernel::VR6Leaf<1,3><<<size/t,t,0,gpu::stream()>>>(p,add);
  }
}
"""
MODE=r"""
static int VR6PolyMode(){
  static const int poly_mode=[]{
    const char *s=std::getenv("VR6_POLY");
    const int k=s?std::atoi(s):3;
    if(k<0||k>7)std::abort();
    return k;
  }();
  return poly_mode;
}
"""
PRODUCT=r"""
  bool vr_product=false;
  if constexpr(std::is_same_v<word,uint32_t>) {
    const int mode=VR6PolyMode();
    const auto &param=context->param_;
    if((mode&1) && has_a_ && has_b_ && param.degree_==65536 &&
       x.GetNumSlots()==32768 && y.GetNumSlots()==32768 && VR6_CONDITION) {
      auto np=param.LevelToNP(int(final_level_)+1,0);
      AssertTrue(np.IsSubsetOf(x.GetNP()) && np.IsSubsetOf(y.GetNP()) &&
                 np==a_.GetNP() && np==b_.GetNP(), "VR6Product level mismatch");
      tmp1.ModifyNP(np);
      tmp1.PrepareRx();
      tmp1.SetNumSlots(x.GetNumSlots());
      tmp1.SetScale((x.GetScale()*a_.GetScale())*y.GetScale());
      VR6PolyArgs p;
      p.primes=param.GetPrimesPtr(np);
      p.inv=param.GetInvPrimesPtr(np);
      p.coeff[0]=a_.ConstView().data();
      p.constant=b_.ConstView().data();
      p.oa=tmp1.AxView().data();
      p.ob=tmp1.BxView().data();
      p.orr=tmp1.RxView().data();
      const int xo=x.GetNP().num_ter_-np.num_ter_;
      p.sa[0]=x.AxConstView(xo).data();
      p.sb[0]=x.BxConstView(xo).data();
      VR6_EXTRA
      VR6ProductLaunch(p,np.GetNumQ()*65536,mode,VR6_WITHZ);
      vr_product=true;
    }
  }
  if(!vr_product) {
"""
Z=r"""AssertTrue(np.IsSubsetOf(z.GetNP()),"VR6Product term level mismatch");
      const int yo=y.GetNP().num_ter_-np.num_ter_;
      const int zo=z.GetNP().num_ter_-np.num_ter_;
      p.sa[1]=y.AxConstView(yo).data();
      p.sb[1]=y.BxConstView(yo).data();
      p.sa[2]=z.AxConstView(zo).data();
      p.sb[2]=z.BxConstView(zo).data();"""
LEAF=r"""
  bool vr_leaf=false;
  if constexpr(std::is_same_v<word,uint32_t>) {
    const int mode=VR6PolyMode();
    const auto &param=context->param_;
    const int n=static_cast<int>(const_srcs.size());
    if((mode&2) && zero_const && n>=1 && n<=3 && param.degree_==65536 &&
       accum->GetNumSlots()==32768 && np.num_aux_==0) {
      const auto &constant=leaf_constants_.at(0);
      AssertTrue(np==constant.GetNP(),"VR6Leaf level mismatch");
      context->AssertSameScale(*accum,constant);
      VR6PolyArgs p;
      p.primes=param.GetPrimesPtr(np);
      p.inv=param.GetInvPrimesPtr(np);
      p.constant=constant.ConstView().data();
      p.ob=dst.at(0).data();
      p.oa=dst.at(1).data();
      for(int d=0;d<n;d++){
        p.sa[d]=ct_srcs.at(d).at(1).data();
        p.sb[d]=ct_srcs.at(d).at(0).data();
        p.coeff[d]=const_srcs.at(d).data();
      }
      VR6LeafLaunch(p,np.GetNumQ()*65536,mode,inplace,n);
      vr_leaf=true;
    }
  }
  if(!vr_leaf){
"""
def apply(src):
    s='#include <cstdint>\n#include <type_traits>\n#include <cstdlib>\n'+sub(src,'namespace cheddar {\n','namespace cheddar {\n'+DESCRIPTOR+PROTO+MODE)
    for with_z,tag in ((True,'  context->RelinearizeRescale(res, tmp1, mult_key);'),(False,'  if (fuse_relinearize_rescale_) {')):
        ptr=s.index('  Ct tmp1;',s.index('  AssertTrue(has_z_' if with_z else '  AssertTrue(!has_z_'))+len('  Ct tmp1;')
        end=s.index(tag,ptr)
        frag=PRODUCT.replace('VR6_CONDITION','z.GetNumSlots()==32768' if with_z else '&x==&y').replace('VR6_EXTRA',Z if with_z else 'context->AssertSameScale(tmp1,b_);').replace('VR6_WITHZ','true' if with_z else 'false')
        s=s[:ptr]+frag+s[ptr:end]+'  }\n'+s[end:]
    i=s.index('  context->elem_handler_.CAccum(dst, np, ct_srcs, const_srcs);')
    j=s.index('  if (do_rescale_)',i)
    return s[:i]+LEAF+s[i:j]+'  }\n'+s[j:]
APPEND='\nnamespace cheddar {\n'+DESCRIPTOR+KERNEL+LAUNCH+'\n}  // namespace cheddar\n'
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    cpp=a.root/CPP
    cu=a.root/CUDA
    src=git('show','HEAD:'+CPP)
    result=apply(src)
    if cpp.read_text() not in (src,result):raise SystemExit('Unexpected EvalPoly.cpp edit')
    current=cu.read_text()
    if current.endswith(APPEND):current=current[:-len(APPEND)]
    if 'VR6PolyArgs' in current:raise SystemExit('Unexpected Hoist.cu content')
    cpp.write_text(src if a.restore else result)
    cu.write_text(current if a.restore else current+APPEND)
