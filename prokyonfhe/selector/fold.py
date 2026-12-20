from pathlib import Path
s=Path('bin/decode.cpp').read_text()
a=s.index('            SEAL_ALLOCATE_ZERO_GET_COEFF_ITER(neg_c_last_mod_t,',s.index('void RNSTool::mod_t_and_divide_q_last_ntt_inplace'))
b=s.index('\n        }\n\n        void RNSTool::decrypt_modt(',a)
p=r"""
            // Pinned standard SEAL profile only. Preserve every input limb,
            // the same NTTs, the same output range and the library fallbacks.
            constexpr uint64_t q0=68719403009, q1=68719230977, q2=137438822401, t=65537, neginv=61792;
            static_assert(((q2%t)*neginv)%t==t-1);
            static_assert((t-1)*(q2%q0)+q2<3*q0 && (t-1)*(q2%q1)+q2<3*q1);
            const bool fold=coeff_count_==4096 && modulus_size==3 && curr_modulus[0].value()==q0 &&
                 curr_modulus[1].value()==q1 && last_modulus_value==q2 && plain_modulus.value()==t &&
                 inv_q_last_mod_t_==t-neginv;
#ifdef VR_CROSSCHECK
            SEAL_ALLOCATE_GET_COEFF_ITER(saved, 3*coeff_count_, pool);
#endif
            if(fold){
#ifdef VR_CROSSCHECK
                for(size_t i=0;i<3;i++)std::copy_n(&input[i][0],4096,&saved[i*4096]);
#endif
                SEAL_ALLOCATE_GET_COEFF_ITER(sub0, 4096, pool);
                SEAL_ALLOCATE_GET_COEFF_ITER(sub1, 4096, pool);
                inverse_ntt_negacyclic_harvey(input[2], rns_ntt_tables[2]);
                const uint64_t* __restrict last=&input[2][0];
                uint64_t* __restrict a=&sub0[0];
                uint64_t* __restrict b=&sub1[0];
                // x < 2^53. 2^32 = 1 and 2^16 = -1 in the plain modulus.
                // Fold once at each boundary. Each reduction input is below 3m.
                auto reduce3=[](uint64_t v,uint64_t m) {
                     v=(v>=m?v-m:v); return v>=m?v-m:v;
                };
                for(size_t k=0;k<4096;k++) {
                    uint64_t x=last[k]*neginv;
                    uint64_t y=(x&0xffffffffULL)+(x>>32);
                    uint64_t h=reduce3(2*t+(y&65535ULL)-(y>>16),t);
                    a[k]=reduce3(last[k]+h*(q2%q0),q0);
                    b[k]=reduce3(last[k]+h*(q2%q1),q1);
                }
                for(size_t i=0;i<2;i++) {
                    auto tmp=i?sub1:sub0;
                    ntt_negacyclic_harvey(tmp,rns_ntt_tables[i]);
                    sub_poly_coeffmod(input[i],tmp,4096,curr_modulus[i],input[i]);
                    multiply_poly_scalar_coeffmod(input[i],4096,inv_q_last_mod_q_[i],curr_modulus[i],input[i]);
                }
#ifdef VR_CROSSCHECK
                for(size_t i=0;i<3;i++)std::swap_ranges(&input[i][0],&input[i][0]+4096,&saved[i*4096]);
#else
                return;
#endif
            }
"""
q=r"""
#ifdef VR_CROSSCHECK
            if(fold){
                for(size_t i=0;i<3;i++)if(!std::equal(&input[i][0],&input[i][0]+4096,&saved[i*4096]))
                    throw std::logic_error("limb check mismatch");
                static std::atomic<size_t> calls{0};
                if(calls.fetch_add(1,std::memory_order_relaxed)%6==5)
                    std::cerr<<"six_folds_checked=73728"<<std::endl;
            }
#endif
"""
Path('bin/fold.cpp').write_text('#include <atomic>\n'+s[:a]+p+s[a:b]+q+s[b:])
