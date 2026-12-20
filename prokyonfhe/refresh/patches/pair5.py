"""Optional disjoint CUDA stream scheduling of EvalMod's real/imaginary legs."""
import argparse,subprocess
from pathlib import Path
from patch5 import REV,sub
def apply(src):
    key='''    EvaluateMod(res, res, evk_map.GetMultiplicationKey());
    EvaluateMod(ct_conj, ct_conj, evk_map.GetMultiplicationKey());
    this->MultImaginaryUnit(ct_conj, ct_conj);'''
    new='''    static const bool paired = [] {
      auto flag = std::getenv("VR5_PAIR");
      return flag && std::atoi(flag) == 1;
    }();
    if (paired) {
      // Independent components. The auxiliary buffer is constructed and
      // destroyed on its worker stream. Explicit join before recombination.
      const auto& key = evk_map.GetMultiplicationKey();
      gpu::parallel(
          [&] { EvaluateMod(res, res, key); },
          [&] {
            Ct tmp;
            EvaluateMod(tmp, ct_conj, key);
            AssertTrue(tmp.GetNP().GetNumTotal() <= ct_conj.GetNP().GetNumTotal(),
                       "imaginary branch would require output reallocation");
            this->MultImaginaryUnit(ct_conj, tmp);
          });
    } else {
      EvaluateMod(res, res, evk_map.GetMultiplicationKey());
      EvaluateMod(ct_conj, ct_conj, evk_map.GetMultiplicationKey());
      this->MultImaginaryUnit(ct_conj, ct_conj);
    }'''
    return '#include <cstdlib>\n#include "core/Execution.h"\n'+sub(src,key,new)
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',default='cheddar',type=Path)
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*arg):return subprocess.check_output(['git','-C',str(a.root),*arg]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    rel='src/extension/BootContext.cpp'
    file=a.root/rel
    src=git('show','HEAD:'+rel)
    alt=apply(src)
    if file.read_text()not in (src,alt):raise SystemExit('Unexpected local edits.')
    file.write_text(src if a.restore else alt)
