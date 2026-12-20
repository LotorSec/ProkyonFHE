"""Opt-in scheduling and copy elimination on the final pinned Cheddar build."""
from pathlib import Path
import hashlib
def edit(path,sha,fn):
    f=Path("cheddar")/path
    text=f.read_text()
    if hashlib.sha256(text.encode()).hexdigest()!=sha:raise ValueError(path)
    return f,fn(text)
def once(s,old,new):
    if s.count(old)!=1:raise ValueError(old)
    return s.replace(old,new)
def dispatch(s):
    a=s.index('  mod_switcher.ModDown(res_bx_view, accum.BxConstView());')
    s=s[:a]+"""  if (sizeof(word)==4 && param_.degree_==65536 && (queue_flags() & 1)) {
    gpu::parallel(
      [&] {mod_switcher.ModDown(res_bx_view, accum.BxConstView());},
      [&] {mod_switcher.ModDown(res_ax_view, accum.AxConstView());});
    return;
  }
"""+s[a:]
    a=s.index('  mod_switch_handlers_.at(level).Rescale(res_bx_view, a.BxConstView());')
    s=s[:a]+"""  if (sizeof(word)==4 && param_.degree_==65536 && (queue_flags() & 2)) {
    // Allocate on the parent. Children write disjoint destination views.
    const auto &handler=mod_switch_handlers_.at(level);
    gpu::parallel_for(a.HasRx()?3:2,[&](std::size_t j) {
      if (j==0) handler.Rescale(res_bx_view,a.BxConstView());
      else if (j==1) handler.Rescale(res_ax_view,a.AxConstView());
      else {auto x=res.RxView();handler.Rescale(x,a.RxConstView());}
    });
    return;
  }
"""+s[a:]
    return once(s,'namespace cheddar {','''namespace cheddar {
static int queue_flags(){
  const auto *s=std::getenv("VR7_SURGE");
  return s?std::atoi(s):0;
}
''')
def header(s):
    i=s.rindex('  double PlainEvaluate(double input) const;')
    return s[:i]+'''  void EvaluateOwned(ConstContextPtr<word> context, Ct &res, Ct &&input,
                     const Evk &mult_key) const;
'''+s[i:]
def poly(s):
    a=s.index('template <typename word>\nvoid EvalPoly<word>::Evaluate(')
    b=s.index('\n}',a)+2
    fn=once(s[a:b],'::Evaluate(', '::EvaluateOwned(')
    fn=once(fn,'const Ct &input','Ct &&input')
    first=fn.index('  // To prevent problems')
    last=fn.index('  basis_map_.Evaluate',first)
    fn=fn[:first]+'''  AssertTrue(&input!=&res, "Owned basis needs distinct input storage");
  basis.try_emplace(1,std::move(input));

'''+fn[last:]
    return s[:b]+'\n\n'+fn+s[b:]
def mod(s):
    old='''  context->Add(res, input, initial_const_);
  mod_functions_[0].Evaluate(context, res, res, mult_key);'''
    return '#include <cstdlib>\n'+once(s,old,'''  const auto *mode=std::getenv("VR7_SURGE");
  if (sizeof(word)==4 && mode && (std::atoi(mode)&4)) {
    // Produce the first basis directly. The public output copy stays timed.
    Ct first;
    context->Add(first, input, initial_const_);
    mod_functions_[0].EvaluateOwned(context, res, std::move(first), mult_key);
  } else {
    context->Add(res, input, initial_const_);
    mod_functions_[0].Evaluate(context, res, res, mult_key);
  }''')
def updates():
    return [edit("src/core/Context.cpp","a41695378a4c81d45105a159dfa184e78e58d36feec2fbab7a8fb3b8505af9e5",dispatch),
        edit("include/extension/EvalPoly.h","a7b479cff4e815989ed99a695cc6e589d95a8d0996c92547905d85de68ee4947",header),
        edit("src/extension/EvalMod.cpp","d05fda415e181e63020ebf9d7fbfd25300fe289f2e2ea219722873da674f8b8d",mod),
        edit("src/extension/EvalPoly.cpp","8216ee80a064d9f8e4b3365ffa3c5a98672ec2dfdc67b1b3f18f670036f8ad1f",poly)]
if __name__=='__main__':
    for f,change in updates():f.write_text(change)
