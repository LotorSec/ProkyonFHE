"""Regroup consecutive SpecialFFT stages. No stage, branch or depth changes.
Apply after plan6.py. Regenerate the keys and graph for every VR7_SPLIT value.
The plaintext blocks, their rounding and the requested rotations may differ.
"""
import argparse,subprocess
from pathlib import Path
from patch5 import REV,sub
KEY='src/extension/EvalSpecialFFT.cpp'
CTS=((4,3,4,4),(4,4,3,4),(4,4,4,3))
STC=((5,5,5),(4,5,6),(5,4,6))
def rows(seq):
    return ','.join('{'+','.join(map(str,row))+'}' for row in seq)
DATA='''
  // VR7_SPLIT = CtS schedule + 3 * StC schedule. Each sums to 15 stages.
  const char *vr7flag=std::getenv("VR7_SPLIT");
  const int vr7split=vr7flag ? std::atoi(vr7flag) : 0;
  AssertTrue(vr7split>=0 && vr7split<=8, "VR7_SPLIT must be 0 through 8");
  const bool vr7eligible=vr7split>0 && sizeof(word)==4 && full_slot_ &&
      log_num_slots==15 && num_cts_phases==4 && num_stc_phases==3 &&
      boot_param_.stc_first_;
  static constexpr int vr7cts[3][4]={'''+rows(CTS)+'''};
  static constexpr int vr7stc[3][3]={'''+rows(STC)+'''};
'''
def apply(s,undo=False):
    if 'std::getenv("VR5_BS")' not in s: raise ValueError('Apply after plan6')
    def inject(s,before,after):
        return sub(s,after,before) if undo else sub(s,before,after)
    key='  int log_num_slots = Log2Ceil(num_slots_);'
    s=inject(s,key,key+'\n'+DATA)
    for phase,idx in [('cts','%3'),('stc','/3')]:
        key=f'    {phase}_stages_left -= num_stages;'
        s=inject(s,key,f'    if(vr7eligible) num_stages=vr7{phase}[vr7split{idx}][i];\n'+key)
    key='    auto [bs, gs] = BSGSSplit(num_eff_diag, /*is_stc=*/true);'
    return inject(s,key,key+'''
    if(vr7eligible && num_stages==4) {
      bs=16;
      gs=DivCeil(num_eff_diag,bs);
    }''')
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    assert subprocess.check_output(['git','-C',a.root,'rev-parse','HEAD'],text=True).strip()==REV
    f=a.root/KEY
    s=f.read_text()
    if ('VR7_SPLIT' in s)!=a.restore: raise ValueError('Unexpected prior edit')
    new=apply(s,a.restore)
    assert apply(new,not a.restore)==s
    f.write_text(new)
