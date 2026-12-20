"""Group the existing three-limb loops and use HEXL's integer multiply-add.
The input is the generated selector from ProkyonFHE. No edits to the library.
"""
from pathlib import Path
import sys
source=Path(sys.argv[1])
s=(source/"width.cpp").read_text()
def sub(a,b):
    global s
    if s.count(a)!=1: raise ValueError(a)
    s=s.replace(a,b)
s='#include <immintrin.h>\n#include <hexl/eltwise/eltwise-fma-mod.hpp>\n'+s
m='            uniform_int_distribution<uint64_t> dist(0, 2);'
sub(m,m+"""
            // Same distribution, order and number of consumed bytes. Fixing the
            // number of modulus arrays lets the compiler combine the stores.
            if(coeff_count==4096 && coeff_modulus_size==3) {
                const auto q0=coeff_modulus[0].value(),q1=coeff_modulus[1].value(),q2=coeff_modulus[2].value();
                for(size_t i=0;i<4096;++i) {
                    uint64_t x=dist(engine);
                    uint64_t mask=0ULL-uint64_t(x==0);
                    destination[i]=x+(q0&mask)-1;
                    destination[4096+i]=x+(q1&mask)-1;
                    destination[8192+i]=x+(q2&mask)-1;
                }
                if(engine.consumed()!=engine.size())throw logic_error("Unexpected ternary consumption");
                return;
            }
""")
m='            auto cbd = [&]() {'
sub(m,"""
#if defined(__AVX512VBMI__) && defined(__AVX512VPOPCNTDQ__) && defined(__AVX512BW__)
            if(coeff_count==4096 && coeff_modulus_size==3) {
                // Eight consecutive groups of six bytes. Masked loads also
                // handle the last group without reading beyond the buffer.
                const __m512i index=_mm512_set_epi64(
                  0x00002f2e2d2c2b2aLL,0x0000292827262524LL,
                  0x0000232221201f1eLL,0x00001d1c1b1a1918LL,
                  0x0000171615141312LL,0x000011100f0e0d0cLL,
                  0x00000b0a09080706LL,0x0000050403020100LL);
                const __m512i keep=_mm512_set1_epi64(0x1fffff);
                for(size_t i=0;i<4096;i+=8) {
                    auto bytes48=_mm512_maskz_loadu_epi8(0xffffffffffffULL,bytes.data+6*i);
                    auto words=_mm512_permutexvar_epi8(index,bytes48);
                    auto low=_mm512_popcnt_epi64(_mm512_and_si512(words,keep));
                    auto high=_mm512_popcnt_epi64(_mm512_and_si512(_mm512_srli_epi64(words,24),keep));
                    auto delta=_mm512_sub_epi64(low,high);
                    const auto neg=_mm512_movepi64_mask(delta);
                    for(size_t r=0;r<3;++r) {
                        auto q=_mm512_set1_epi64(coeff_modulus[r].value());
                        _mm512_storeu_si512(destination+4096*r+i,_mm512_mask_add_epi64(delta,neg,delta,q));
                    }
                }
                return;
            }
#endif
"""+m)
m='''                SEAL_NOISE_SAMPLER(prng, parms, u.get());
                RNSIter gaussian_iter(u.get(), coeff_count);'''
sub(m,m+"""
                if(type==scheme_type::bgv && is_ntt_form && coeff_count==4096 &&
                   coeff_modulus_size==3 && plain_modulus.value()==65537 &&
                   coeff_modulus[0].value()==68719403009ULL &&
                   coeff_modulus[1].value()==68719230977ULL &&
                   coeff_modulus[2].value()==137438822401ULL) {
                    for(size_t l=0;l<3;++l) {
                        auto src=u.get()+4096*l;
                        auto dst=destination.data(j)+4096*l;
                        ntt_negacyclic_harvey_lazy(src,ntt_tables[l]);
                        intel::hexl::EltwiseFMAMod(dst,src,plain_modulus.value(),dst,
                                                  4096,coeff_modulus[l].value(),4);
                    }
                    continue;
                }
""")
Path('bin/grouped.cpp').write_text(s)
test=s[:s.index('        void sample_poly_uniform(')]+'\n    }\n}\n'
Path('bin/groupedcheck.cpp').write_text(test.replace('void sample_poly_','void compare_sample_poly_'))
Path('bin/check.cpp').write_text((source/'compare_width.cpp').read_text().replace('widthcheck.cpp','groupedcheck.cpp'))
