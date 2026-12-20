"""Vectorized double complex butterflies on the fixed benchmark path. No change to twiddles."""
def patch(s):
    head='''#include <immintrin.h>
#include <complex>
#include <vector>
#include <cstring>
#include <stdexcept>
namespace v11 {
using C=std::complex<double>;
// Use separate products and a rounded sum to match the scalar library exactly.
__attribute__((target("avx512f,avx512dq"),optimize("O3","fp-contract=off"),noinline))
static void stage(C* pd,const C* tw,int s,int n,bool inv) {
 for(int i=0; i<n; i+=2*s) {
   int j=0;
   for(; j+4<=s;j+=4) {
      double* l=reinterpret_cast<double*>(pd+i+j);
      double* r=reinterpret_cast<double*>(pd+i+j+s);
      auto x=_mm512_loadu_pd(l);
      auto y=_mm512_loadu_pd(r);
      auto t=_mm512_loadu_pd(reinterpret_cast<const double*>(tw+j));
      auto b=inv?_mm512_sub_pd(x,y):y;
      auto u=_mm512_mul_pd(b,_mm512_movedup_pd(t));
      auto v=_mm512_mul_pd(_mm512_permute_pd(b,0x55),_mm512_permute_pd(t,0xff));
      auto m=_mm512_mask_sub_pd(_mm512_add_pd(u,v),0x55,u,v);
      _mm512_storeu_pd(l,_mm512_add_pd(x,inv?y:m));
      _mm512_storeu_pd(r,inv?m:_mm512_sub_pd(x,m));
   }
   for(;j<s;j++) {
      C x=pd[i+j],y=pd[i+j+s],m=(inv?x-y:y)*tw[j];
      pd[i+j]=x+(inv?y:m); pd[i+j+s]=inv?m:x-m;
   }
 }
}
}
'''
    for name in ['SpecialIFFT','SpecialFFT']:
        start=s.index('auto faster=',s.index('::'+name+'('))
        pos=s.index('    for (int i = 0; i < num_slots; i += stride_group_size) {',start)
        assert pos<s.index('const char* mode9',start)
        s=s[:pos]+'''    if (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq")) {
        v11::stage(data.data(),stage.data(),stride,num_slots,'''+('true' if name=='SpecialIFFT' else 'false')+''');
        continue;
    }
'''+s[pos:]
    return head+s.replace('EXACT9 ','EXACT11 ')
