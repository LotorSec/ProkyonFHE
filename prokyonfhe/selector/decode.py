"""SEAL 4.1.2 owner-only BGV conversion for the pinned two-limb data level."""
import sys,hashlib
from pathlib import Path
s=Path(sys.argv[1]).read_text()
assert hashlib.sha256(s.encode()).hexdigest()=='a01c930b43bd9b6bacd673dd264cc8e1f1bdf6472c407c28200f1b59a04ea952'
a=s.index('            // Note that the stride size is ibase_size',s.index('void BaseConverter::exact_convert_array'))
b=s.index('\n        }\n\n        void BaseConverter::initialize()',a)
pre="""
            // Restrict the fast path to this exact public BGV data profile.
            constexpr uint64_t q0=0xffffee001ULL,q1=0xffffc4001ULL,p36=65537;
            const bool eligible=count==4096 && ibase_size==2 && ibase_.base()[0].value()==q0 &&
                ibase_.base()[1].value()==q1 && obase_.base()[0].value()==p36;
#ifdef VR_CROSSCHECK
            SEAL_ALLOCATE_GET_COEFF_ITER(control, count, pool);
#endif
            if(eligible) {
                SEAL_ALLOCATE_GET_COEFF_ITER(tmp0, count, pool);
                SEAL_ALLOCATE_GET_COEFF_ITER(tmp1, count, pool);
                auto factors=ibase_.inv_punctured_prod_mod_base_array();
                multiply_poly_scalar_coeffmod(in[0],count,factors[0],ibase_.base()[0],tmp0);
                multiply_poly_scalar_coeffmod(in[1],count,factors[1],ibase_.base()[1],tmp1);
                const uint64_t m0=base_change_matrix_[0].get()[0];
                const uint64_t m1=base_change_matrix_[0].get()[1];
                const uint64_t qp=modulo_uint(ibase_.base_prod(),2,obase_.base()[0]);
                // Both terms fit in 53 bits together, and the existing
                // rounded correction is 0, 1 or 2. Two copies of p prevent
                // unsigned underflow without changing any residue.
                const uint64_t * __restrict x=&tmp0[0], * __restrict y=&tmp1[0];
#ifdef VR_CROSSCHECK
                uint64_t* __restrict result=&control[0];
#else
                uint64_t* __restrict result=&out[0];
#endif
                for(size_t i=0;i<4096;++i) {
                    double_t z0=double_t(x[i])/double_t(q0);
                    double_t z1=double_t(y[i])/double_t(q1);
                    auto correction=uint64_t((z0+z1)+0.5);
                    result[i]=(x[i]*m0+y[i]*m1+2*p36-correction*qp)%p36;
                }
#ifndef VR_CROSSCHECK
                return;
#endif
            }
"""
post="""
#ifdef VR_CROSSCHECK
            if(eligible){
              for(size_t i=0;i<count;i++)if(control[i]!=out[i])throw logic_error("owner check mismatch");
              static thread_local bool logged=false;
              if(!logged){ std::cerr<<"owner_conversion_checked=4096"<<std::endl; logged=true;}
            }
#endif
"""
Path('bin/decode.cpp').write_text('#include <iostream>\n'+s[:a]+pre+s[a:b]+post+s[b:])
