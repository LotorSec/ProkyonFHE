"""Schedule the same 15 Fourier stages across the original full-slot levels."""
import argparse,subprocess
from pathlib import Path
from patch5 import REV,sub
def apply(s):
    s='#include <cstdlib>\n'+s
    s=sub(s,'    cts_stages_left -= num_stages;', '''    if (full_slot_ && log_num_slots==15 && boot_param_.stc_first_ && num_cts_phases==4) {
      const char *env = std::getenv("VR5_CT");
      const int c = env ? std::atoi(env) : 0;
      constexpr int plan[4][4] = {{4,3,4,4},{4,4,3,4},{4,4,4,3},{5,3,3,4}};
      AssertTrue(0 <= c && c <= 3, "unexpected CT schedule");
      num_stages = plan[c][i];
    }
    cts_stages_left -= num_stages;''')
    s=sub(s,'    stc_stages_left -= num_stages;', '''    if (full_slot_ && log_num_slots==15 && boot_param_.stc_first_ && num_stc_phases==3) {
      const char *env = std::getenv("VR5_ST");
      const int c = env ? std::atoi(env) : 0;
      constexpr int plan[3][3] = {{5,5,5},{4,5,6},{5,4,6}};
      AssertTrue(0 <= c && c <= 2, "unexpected ST schedule");
      num_stages = plan[c][i];
    }
    stc_stages_left -= num_stages;''')
    s=sub(s,'  // this is somewhat heuristic','''  if (!is_stc && full_slot_ && boot_param_.stc_first_ && num_diag>16) {
    const char *v = std::getenv("VR5_BS");
    if (v && std::atoi(v)==16) return {16,DivCeil(num_diag,16)};
  }
  // this is somewhat heuristic''')
    return s
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',default='cheddar',type=Path)
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected revision')
    path='src/extension/EvalSpecialFFT.cpp'
    src=git('show','HEAD:'+path)
    alt=apply(src);f=a.root/path
    if f.read_text() not in (src,alt):raise SystemExit('Unexpected edits')
    f.write_text(src if a.restore else alt)
