"""Make CUDA's discarded 64-bit specialization well-formed in a generic lambda.
The two original 32-bit-only guards remain in force.
"""
from pathlib import Path
p=Path('cheddar/src/core/NTT.cu')
s=p.read_text()
old='dst_ptr,primes,inv_primes,tw_ptr,main_left,num_q_primes,'
new='reinterpret_cast<int32_t*>(dst_ptr),reinterpret_cast<const uint32_t*>(primes),reinterpret_cast<const int32_t*>(inv_primes),reinterpret_cast<const uint32_t*>(tw_ptr),main_left,num_q_primes,'
assert s.count('if(vr7JoinPtr) {')==2
for kind in ('Up','Down'):
 a=s.index('if(vr7JoinPtr) {',s.index('void NTTHandler<word>::NTTForMod'+kind+'('))
 assert 'sizeof(word)==4 && decltype(j)::value==16' in s[a-100:a]
 b=s.index('default: AssertTrue(false,"VR7Join input length")',a)
 part=s[a:b]
 assert part.count(old)==8
 s=s[:a]+part.replace(old,new)+s[b:]
p.write_text(s)
