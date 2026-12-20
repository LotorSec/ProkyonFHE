"""New 16-column forward variant and bounded inverse variants.
VR7_HIGH bit 1 forward width 16, bit 2 bounded inverse, bit 4 inverse width
16 instead of 32. Apply after fastntt and any optional row overlay.
"""
from pathlib import Path
from ntt6 import PATH,REV
from patch5 import sub
import argparse,subprocess,re

HELP=r"""
template<bool Half>
__device__ __forceinline__ int vr7HiSlot(int i,int j,int logstep){
  int p=i+(j<<logstep);
  if constexpr (Half) return p^((p>>4)&16);
  return p;
}
"""
FINISH=r"""signed_word t=vr7Product<word>(local[j],signed_word(src_const_value),prime,inv_prime);
    basic::AddIfNegative<word>(t,prime);
    if constexpr (Normalize) {
      if(t>signed_word(prime>>1))t-=signed_word(prime);
    }
    local[j]=t;"""
def kernels(s):
    ans=HELP
    for k in ['INTTPhase2','NTTPhase1']:
        start=s.index('__global__ void VR7'+k+'(')
        a=s.rindex('template <bool narrow, typename word, int log_degree',0,start)
        end=s.index('\n}',start)+2
        part=s[a:end]
        part=sub(part,'__global__ void VR7'+k+'(', '__global__ void __launch_bounds__(256,8) VR7Hi'+k+'(')
        part=part.replace('vr7Col<narrow>', 'vr7HiSlot<narrow>')
        part=sub(part,'narrow ? 3 : 5','narrow ? 4 : 5')
        if k=='INTTPhase2':
            part=sub(part,'elem_func_t<word> elem_func = NopFunc<word>', 'bool Normalize=false')
            part=sub(part,'elem_func(local[j], local[j], src_const_value, prime, inv_prime);',FINISH)
        ans+=part+'\n'
    return ans

def apply(s):
    if 'VR7HiSlot' in s:raise ValueError('Already applied')
    tag='}  // namespace kernel'
    head,tail=s.split(tag)
    p=r'(?m)^([ \t]*)(if\(mask & ([12])\) \{\s*if\(mask & 8\).*?\} else \{\s*)(kernel::VR7(IN?TTPhase[12]|NTTPhase1)<false, word, j[^;]+?\);)'
    p=p.replace('.*?', '[^}]*?')
    def change(m):
        spaces,_,bit,orig,k=m.groups()
        full=orig.replace('kernel::VR7','kernel::VR7Hi').replace('kernel::MultConst<word>', 'false').replace('kernel::MultConstNormalize<word>', 'true')
        half=sub(sub(full,'<false, word, j','<true, word, j'),'<<<grid_dim, block_dim, shared_mem_size,','<<<dim3(grid_dim.x*2,grid_dim.y),128,8192,')
        fire=half if bit=='1' else ('if(high_mode&4) { '+half+' } else { '+full+' }')
        insert=f"""const char* high_flag=std::getenv("VR7_HIGH");
const int high_mode=high_flag?std::atoi(high_flag):0;
if(grid_dim.x==16 && (high_mode&{bit})) {{
  {fire}
  return;
}}
"""
        return spaces+insert.replace('\n','\n'+spaces)+m.group()[len(spaces):]
    tail,count=re.subn(p,change,tail)
    if count!=9:raise ValueError(count)
    return head+kernels(head)+tag+tail
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root',type=Path,default=Path('cheddar'))
    p.add_argument('--restore',action='store_true')
    a=p.parse_args()
    assert subprocess.check_output(['git','-C',a.root,'rev-parse','HEAD'],text=True).strip()==REV
    f=a.root/PATH
    base=a.root/'vr7hi.orig'
    if a.restore:
        if apply(base.read_text())!=f.read_text():raise ValueError('Unexpected changes')
        f.write_text(base.read_text())
        base.unlink()
    else:
        if base.exists():raise ValueError('Already installed')
        before=f.read_text()
        after=apply(before)
        base.write_text(before)
        f.write_text(after)
    print('Restored' if a.restore else 'Installed','VR7_HIGH')
