"""Try alternate baby-step counts. Keep the same 4/3 levels and FFT stages."""
import subprocess,sys
from pathlib import Path
import rotate6
from patch5 import sub,REV
def change(s):
    s='#include <cstdlib>\n'+s
    s=sub(s,'    constexpr int bs = 32;', '''    const int bs=std::getenv("VR5_ST") && std::atoi(std::getenv("VR5_ST"))==1 ?16:32;''')
    return sub(s,'  // this is somewhat heuristic','''  if(!is_stc && full_slot_ && boot_param_.stc_first_ && num_diag>16 &&
      std::getenv("VR5_BS") && std::atoi(std::getenv("VR5_BS"))==16)return {16,DivCeil(num_diag,16)};
  // this is somewhat heuristic''')
if __name__=='__main__':
    a=Path('cheddar')
    def git(*args):return subprocess.check_output(['git','-C',str(a),*args]).decode()
    assert git('rev-parse','HEAD').strip()==REV
    k='src/extension/EvalSpecialFFT.cpp'
    old=git('show','HEAD:'+k)
    f=a/k
    g=a/rotate6.KEY
    tag='      if(num_bs==8 && num_gs==2 && num_digits==4) {'
    extra=''
    for b,x,d in ((16,2,4),(16,2,1),(16,4,1)):
        extra+=f"""      if(num_bs=={b} && num_gs=={x} && num_digits=={d}) {{
        kernel::VR6RotateLaunch<{b},{x},{d}>(priority,ptrs,primes,inv_primes,num_q,
            pseudo_b.data(),zero_a.data(),vr6_blocks,vr6_threads);
        rotated=true;
      }}
"""
    if '--restore' in sys.argv:
        assert f.read_text()==change(old)
        ret=sub(g.read_text(),extra+tag,tag)
        f.write_text(old)
    else:
        assert f.read_text()==old
        ret=sub(g.read_text(),tag,extra+tag)
        f.write_text(change(old))
    g.write_text(ret)
