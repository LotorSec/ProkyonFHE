#include "compare_read.cpp"
#include <iostream>
#include <vector>
#include <array>
using namespace seal;
int main() {
 EncryptionParameters p(scheme_type::bgv);
 p.set_poly_modulus_degree(4096);
 p.set_coeff_modulus(CoeffModulus::BFVDefault(4096,sec_level_type::tc128));
 p.set_plain_modulus(65537);
 vector<uint64_t> left(4096*3),right(left.size());
 size_t words=0,tail=0;
 for(int k=0;k<96;k++){
    prng_seed_type seed{};
    // Deterministic synthetic stream exclusively in this comparison binary.
    for(size_t i=0;i<seed.size();i++)seed[i]=271828ULL*k+i;
    auto a=make_shared<Blake2xbPRNG>(seed), b=make_shared<Blake2xbPRNG>(seed);
    for(int j=0;j<4;j++){
       array<seal_byte,8192> prefix{},check{};
       size_t n=(size_t(k)*743+j*1139)%8192;
       a->generate(n,prefix.data());b->generate(n,check.data());
       if(prefix!=check)return 1;
       if(j==0||j==2){
          util::sample_poly_ternary(a,p,left.data());
          util::compare_sample_poly_ternary(b,p,right.data());
       }else{
          util::sample_poly_cbd(a,p,left.data());
          util::compare_sample_poly_cbd(b,p,right.data());
       }
       if(left!=right)return 2;
       words+=left.size();
       a->generate(8192,prefix.data());b->generate(8192,check.data());
       if(prefix!=check)return 3;
       tail+=8192;
    }
 }
 cout<<"PASS "<<words<<" coefficient words and "<<tail<<" subsequent output bytes matched stock SEAL\n";
}
