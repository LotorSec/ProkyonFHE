"""Use one 32-lane producer group per warp instead of two 16-lane groups."""
import argparse,subprocess
from pathlib import Path
from patch5 import REV,sub,patch
KEY='src/extension/HoistKernels.cuh'
def apply(src):
    s='#include <cstdlib>\n'+sub(src, 'template <typename word, int GSPerLane>', 'template <typename word, int GSPerLane, bool Direct = false>',2)
    s=sub(s,'  const HoistWarpTile tile(log_lanes);','  const HoistWarpTile tile(Direct ? 5 : log_lanes);',2)
    s=sub(s,'''    result_b = tile.Broadcast(result_b);
    result_a = tile.Broadcast(result_a);''','''    if constexpr (!Direct) {
      result_b = tile.Broadcast(result_b);
      result_a = tile.Broadcast(result_a);
    }''')
    # Each lane now handles one coefficient and all giant steps.
    key='  const int log_lanes = num_gs > 2 ? 4 : 5;'
    parts=s.split(key)
    if len(parts)!=3: raise ValueError('Unexpected launcher count')
    for i,kernel,args in [(1,'GSFusedKernel','ptrs, num_bs, num_gs, accumulate, primes, inv_primes, 5'),
                          (2,'BSGSFusedKernel','ptrs, num_bs, num_gs, num_digits, primes, inv_primes, num_q, pseudo_b, zero_a, 5')]:
        code='''  static const int vr_mode = [] {
    const auto *v = std::getenv("VR5_GS");
    const int m = v ? std::atoi(v) : 0;
    if (m < 0 || m > 3) std::abort();
    return m;
  }();
  if (vr_mode && (num_gs <= (1 << vr_mode))) {
    const int workers = num_gs <= 4 ? kHoistBlockSize : 128;
    const int blocks = total_size / workers;
'''
        for j,k in enumerate((2,4,8)):
            code+='    '+('else ' if j else '')+f'''if (num_gs <= {k}) {{
      {kernel}<word,{k},true><<<blocks,workers,0,gpu::stream()>>>(
          {args});
      return;
    }}
'''
        parts[i-1]+=code+'  }\n'
    return key.join(parts)
if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--root',default='cheddar',type=Path)
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    def git(*args):return subprocess.check_output(['git','-C',str(a.root),*args]).decode()
    if git('rev-parse','HEAD').strip()!=REV:raise SystemExit('Unexpected Cheddar revision')
    root=a.root/KEY
    src=git('show','HEAD:'+KEY)
    proposals=[src,patch({k:git('show','HEAD:'+k)for k in [KEY,'src/core/Execution.cpp','src/core/ElementWise.cu']},['tune'])[KEY]]
    for base in proposals:
        alt=apply(base)
        if root.read_text()in (base,alt):
            root.write_text(base if a.restore else alt)
            break
    else:raise SystemExit('Unexpected prior edits. Apply this after patch5.py.')
