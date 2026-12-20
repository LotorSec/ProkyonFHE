"""Experimental real-only StC-first benchmark library for known-real synthetic input.
No runtime detection of the contents of a ciphertext is possible. Never deploy
this binary as a general-purpose backend. The patch does not modify any preset.
"""
from pathlib import Path
import argparse,subprocess
from pair5 import apply as pair
from patch5 import sub,REV
PATH='src/extension/BootContext.cpp'
def apply(src):
    # Once StC and CtS have both finished the two branches represent the
    # real and imaginary components of the requested output. On real test
    # fixtures only the former is requested. Reuse the stock HConjAdd path.
    return sub(src,'  if (separate_real_imag) {','''  // ProkyonFHE synthetic *real-only* benchmark, guarded against accidental use.
  AssertTrue(stc_first && input_num_slots == half_degree && num_slots == half_degree &&
             sizeof(word) == 4 && boot_variant_.at(num_slots) == BootVariant::kNormal,
             "real benchmark requires a full StC-first preset");
  const char* declared_real = std::getenv("VR5_REAL_ONLY");
  AssertTrue(declared_real && std::string(declared_real) == "1",
             "real-only benchmark requires explicit known-real input");
  if (stc_first) {
    this->HConjAdd(res, main_ct, main_ct, evk_map.GetConjugationKey());
    EvaluateMod(res, res, evk_map.GetMultiplicationKey());
  } else if (separate_real_imag) {''')
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',default='cheddar',type=Path)
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*arg):return subprocess.check_output(['git','-C',str(a.root),*arg]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    src=pair(git('show','HEAD:'+PATH))
    alt=apply(src);f=a.root/PATH
    if f.read_text() not in (src,alt):raise SystemExit('Apply pair5.py before real5.py.')
    f.write_text(src if a.restore else alt)
