"""Install the optional host-only conversion patch on a pinned Cheddar source."""
import client5
BEGIN='  std::vector<BigInt> big_primes;'
END='  ptxt.ModifyNP(np);'
ENC='''  bool host7_encoded=false;
  if constexpr(sizeof(word)==4) {
    if (vrhost7::enabled() && degree == 65536 && gap == 1 && num_slots == 32768)
      host7_encoded=vrhost7::encode(reinterpret_cast<uint32_t*>(mx.data()),
          reinterpret_cast<const uint32_t*>(primes.data()),num_total_primes,degree,data.data(),scale);
  }
  if(!host7_encoded) {
'''
PLAN='''    vrhost7::Plan plan7;
    const bool ready7 = sizeof(word)==4 && gap==1 && degree==65536 && num_slots==32768 &&
        vrhost7::enabled() && plan7.setup(primes);
'''
DEC='''      const int start7=tid*num_slots/nt5;
      if(ready7 && (start7%32)==0 && (stop%32)==0 &&
          vrhost7::block(plan7,reinterpret_cast<const uint32_t*>(input5.data()),
                         degree,start7,stop,out5.data(),scale)) return;
'''
PREFIX='#include "VRHost7.h"\n'
def once(s,a,b):
 if s.count(a)!=1:raise ValueError('expected one anchor '+a)
 return s.replace(a,b)
def modify(s,restore=False):
 if restore:
  if not s.startswith(PREFIX):raise ValueError('missing patch')
  s=once(once(once(once(s[len(PREFIX):],PLAN,''),DEC,''),ENC,''),'  } // vrhost7 fallback\n','')
  return client5.transform(s)
 s=client5.transform(s)
 i=s.index(BEGIN,s.index('void Encoder<word>::ComplexVectorToPlaintext('))
 j=s.index(END,i)
 s=s[:i]+ENC+s[i:j]+'  } // vrhost7 fallback\n'+s[j:]
 for tag,block in [('    auto worker5 =',PLAN),('      for (int i = tid * num_slots / nt5;',DEC)]:
  s=once(s,tag,block+tag)
 return PREFIX+s
