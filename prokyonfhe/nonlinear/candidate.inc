#include <immintrin.h>
#include "bothntt.hpp"
#include <memory>
#include <cstring>
#include <hexl/hexl.hpp>
#include <hexl/hexl.hpp>
#include <hexl/hexl.hpp>
#include <hexl/hexl.hpp>
#include <map>
// Four-feature CKKS activation benchmark. Only the owner holds a secret key.
// Columns and row tiles are independent. No rotations or bootstrapping.
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <sched.h>
#include <seal/seal.h>
#include <stdexcept>
#include <sys/resource.h>
using namespace seal;
using namespace std;
using C = Ciphertext;
using V = vector<C>;
using D = vector<double>;
constexpr size_t degree=16384,slots=degree/2;
constexpr int bits=46,depth=7,top=50,aux=50;
constexpr double S=double(1ULL<<bits);
void check(bool ok) {
  if (!ok)
    throw runtime_error("activation contract violated");
}
double now() {
  return chrono::duration<double>(
             chrono::steady_clock::now().time_since_epoch())
      .count();
}
D read_vec(string p, size_t n) {
  D x(n);
  ifstream f(p, ios::binary);
  check(bool(f.read((char *)x.data(), 8 * n)) && f.peek() == EOF);
  return x;
}
void write_vec(string p, const D &x) {
  ofstream f(p, ios::binary);
  check(bool(f.write((const char *)x.data(), 8 * x.size())));
  f.close();
  check(bool(f));
}
#include <atomic>
struct Compute {
  std::atomic<int> switches{0};
  // Optional interoperability path for this benchmark's locally created
  // CKKS data. Keep SEAL's keys, context and NTT tables. Visit the auxiliary
  // prime first so the per-modulus products never need a full output slab.

#if defined(__AVX512IFMA__) && defined(__AVX512DQ__)
  struct PublicLimb52 {
    uint64_t inverse=0;
    std::vector<uint64_t> table;
  };
  std::vector<PublicLimb52> dual52;
  // Public table for multiplication in radix R=2^52. Fold R into the offline
  // copies of the two key rows. No change to the serialized keys.
  void init_dual52() {
    check(keys.has_key(2) && keys.parms_id()==ctx.key_parms_id());
    const auto &rk=keys.key(2);
    const auto &mods=ctx.key_context_data()->parms().coeff_modulus();
    check(mods.size()>=2 && rk.size()+1==mods.size());
    for(const auto &k:rk)
      check(k.data().size()==2 && k.data().is_ntt_form() &&
            k.parms_id()==ctx.key_parms_id() && is_metadata_valid_for(k,ctx) &&
            k.data().poly_modulus_degree()==degree &&
            k.data().coeff_modulus_size()==mods.size() && is_buffer_valid(k));
    dual52.resize(mods.size());
    constexpr uint64_t R=uint64_t(1)<<52;
    for(size_t i=0;i<mods.size();++i) {
      auto &p=dual52[i];
      const uint64_t q=mods[i].value();
      if((q>=(R>>2) && (q>>52)!=3) || (q&1)==0)continue;
      uint64_t inv=1;
      for(unsigned k=0;k<6;++k)inv*=2-q*inv;
      p.inverse=inv&(R-1);
      check(((q*p.inverse)&(R-1))==1);
      p.table.resize(rk.size()*2*degree);
      for(size_t j=0;j<rk.size();++j)for(size_t k=0;k<2;++k)
         intel::hexl::EltwiseFMAMod(p.table.data()+(j*2+k)*degree,
             rk[j].data().data(k)+i*degree,R%q,nullptr,degree,q,1);
    }
  }
  // a is a canonical NTT residue, b=(key*R) mod q, q<R/4. Set u=ab/q mod R
  // using q's inverse modulo R. ab and uq have equal low 52 bits, so the
  // difference of their high parts is exactly (ab-uq)/R in (-q,q/4).
  // Starting from m*q, after m<=8 additions both sums are in (0,10q).
  // No overflow or borrow wraps. Reduce once after the last contribution.
  template<bool initial,bool finish,bool wide> static void dual_step(
      uint64_t *__restrict z0, uint64_t *__restrict z1,
      const uint64_t *__restrict src, const uint64_t *__restrict ks,
      const uint64_t q, const uint64_t inv, const size_t m, const uint64_t *__restrict prev) {
    const auto zero=_mm512_setzero_si512();
    const auto vq=_mm512_set1_epi64(q),vi=_mm512_set1_epi64(inv);
    const auto bias=_mm512_set1_epi64(q*m);
    const auto mask52=_mm512_set1_epi64((1ULL<<52)-1);
    auto madd=[&](auto a,auto b,auto acc){
      auto lo=_mm512_madd52lo_epu64(zero,a,b);
      auto u=_mm512_madd52lo_epu64(zero,lo,vi);
      auto hi=_mm512_madd52hi_epu64(acc,a,b);
      auto diff=_mm512_madd52hi_epu64(zero,u,vq);
      if constexpr(wide){
        // The two 54-bit primes have q=3R+q0. Include the contributions
        // high(a*b)=high(a0*b0)+a1*b+a0*b1 and high(u*q)=high(u*q0)+3u.
        // Each signed update is in (-q,4q), the biased sum in (0,40q).
        auto ah=_mm512_srli_epi64(a,52),bh=_mm512_srli_epi64(b,52);
        auto al=_mm512_and_si512(a,mask52);
        hi=_mm512_add_epi64(hi,_mm512_mullo_epi64(ah,b));
        hi=_mm512_add_epi64(hi,_mm512_mullo_epi64(al,bh));
        diff=_mm512_add_epi64(diff,_mm512_add_epi64(u,_mm512_add_epi64(u,u)));
      }
      auto sum=_mm512_sub_epi64(hi,diff);
      return sum;
    };
    auto finish_sum=[&](auto sum){
      if constexpr(finish){
        if constexpr(wide)for(int k:{32,16}){
          auto reduced=_mm512_sub_epi64(sum,_mm512_set1_epi64(k*q));
          sum=_mm512_mask_min_epu64(sum,0xff,sum,reduced);
        }
        for(int k:{8,4,2,1}){
          auto reduced=_mm512_sub_epi64(sum,_mm512_set1_epi64(k*q));
          sum=_mm512_mask_min_epu64(sum,0xff,sum,reduced);
        }
      }
      return sum;
    };
    #pragma GCC unroll 4
    for(size_t l=0;l<degree;l+=8) {
       auto a=_mm512_loadu_si512(src+l);
       auto b=_mm512_loadu_si512(ks+l);
       auto c=_mm512_loadu_si512(ks+l+degree);
       auto x=madd(a,b,initial?bias:_mm512_loadu_si512(z0+l));
       auto y=madd(a,c,initial?bias:_mm512_loadu_si512(z1+l));
       if(prev){
         auto p=_mm512_loadu_si512(prev+l);
         auto l0=_mm512_loadu_si512(ks-2*degree+l);
         auto l1=_mm512_loadu_si512(ks-degree+l);
         x=madd(p,l0,x);
         y=madd(p,l1,y);
       }
       _mm512_storeu_si512(z0+l,finish_sum(x));
       _mm512_storeu_si512(z1+l,finish_sum(y));
    }
  }
#else
  void init_dual52() {}
#endif
  void relin_public(C &x) {
    const char *pflag=std::getenv("VR_ROWS");
    const int width=pflag?std::atoi(pflag):1;
    check(width>=1 && width<=8);
    auto context=ctx.get_context_data(x.parms_id());
    auto keycontext=ctx.key_context_data();
    check(context && keycontext && context->parms().scheme()==scheme_type::ckks &&
          context->parms().poly_modulus_degree()==degree &&
          x.is_ntt_form() && x.size()==3 && is_metadata_valid_for(x,ctx) && is_buffer_valid(x) &&
          ctx.using_keyswitching() && keys.has_key(2) && keys.parms_id()==ctx.key_parms_id());
    const auto &q=keycontext->parms().coeff_modulus();
    const auto &key=keys.key(2);
    const size_t n=degree,m=x.coeff_modulus_size(),aux_idx=q.size()-1;
    check(m && m<=aux_idx && key.size()==aux_idx && q.size()<=depth+2);
    for(const auto &mod:q)check(mod.bit_count()>=40 && mod.bit_count()<=54);
    for(size_t j=0;j<m;j++)check(key[j].data().size()==2 && key[j].data().is_ntt_form() &&
                         key[j].parms_id()==ctx.key_parms_id() && is_metadata_valid_for(key[j],ctx) &&
                         is_buffer_valid(key[j]));

    const auto factors=keycontext->rns_tool()->inv_q_last_mod_q();
    const size_t lanes=std::min(m,size_t(width));
    auto storage=seal::util::allocate<uint64_t>((m+2+4*lanes)*n,scratch());
    uint64_t *digits=storage.get(),*aux0=digits+m*n,*aux1=aux0+n;
    for(size_t j=0;j<m;j++)
      plans[j]->ComputeInverse(digits+j*n,x.data(2)+j*n,2,1);
    auto one=[&](size_t i,size_t lane){
      uint64_t *scratch_ntt=aux1+n+lane*4*n,*prod=scratch_ntt+n,*z0=prod+n,*z1=z0+n;
      auto convert=[&](const uint64_t *input,size_t from,size_t to){
      const uint64_t dst=q[to].value();
      if(q[from].value()<=dst)std::copy_n(input,n,scratch_ntt);
      else intel::hexl::EltwiseReduceMod(scratch_ntt,input,n,dst,dst,1);
    };
      const uint64_t qi=q[i].value();
      [[maybe_unused]] const uint64_t *pending=nullptr;
      for(size_t j=0;j<m;j++){
        const uint64_t *target=x.data(2)+j*n;
        if(i!=j){
          // The public transform accepts any representative in [0,4q).
          // Otherwise first reduce to the canonical interval.
          const uint64_t *operand=digits+j*n;
          if(q[j].value()>4*qi){
            convert(operand,j,i);
            operand=scratch_ntt;
          }
          forward4(i,scratch_ntt,operand);
          target=scratch_ntt;
        }
#if defined(__AVX512IFMA__) && defined(__AVX512DQ__)
        if (!dual52[i].table.empty() && m<=8) {
          if(!pending && j+1<m){
            // Keep the first target intact while transforming the second
            // into the old product scratch buffer.
            pending=target;
            std::swap(scratch_ntt,prod);
            continue;
          }
          const auto &d=dual52[i];
          auto *ptr=d.table.data()+2*j*n;
          const bool first_pair=pending?j==1:j==0;
          if(qi>>52){
          if(first_pair) {
            if(j+1==m)dual_step<true,true,true>(z0,z1,target,ptr,qi,d.inverse,m,pending);
            else dual_step<true,false,true>(z0,z1,target,ptr,qi,d.inverse,m,pending);
          }else{
            if(j+1==m)dual_step<false,true,true>(z0,z1,target,ptr,qi,d.inverse,m,pending);
            else dual_step<false,false,true>(z0,z1,target,ptr,qi,d.inverse,m,pending);
          }
          }else{
          if(first_pair) {
            if(j+1==m)dual_step<true,true,false>(z0,z1,target,ptr,qi,d.inverse,m,pending);
            else dual_step<true,false,false>(z0,z1,target,ptr,qi,d.inverse,m,pending);
          }else{
            if(j+1==m)dual_step<false,true,false>(z0,z1,target,ptr,qi,d.inverse,m,pending);
            else dual_step<false,false,false>(z0,z1,target,ptr,qi,d.inverse,m,pending);
          }
          }
          pending=nullptr;
          continue;
        }
#endif
        for(size_t k=0;k<2;k++){
          auto *dst=k?z1:z0;
          intel::hexl::EltwiseMultMod(j?prod:dst,target,key[j].data().data(k)+i*n,n,qi,1);
          if(j)intel::hexl::EltwiseAddMod(dst,dst,prod,n,qi);
        }
      }
      const uint64_t half=q[aux_idx].value()>>1;
      for(size_t k=0;k<2;k++){
        uint64_t *z=k?z1:z0,*correction=k?aux1:aux0;
        if(i==aux_idx){
          plans[i]->ComputeInverse(z,z,2,1);
          intel::hexl::EltwiseAddMod(correction,z,half,n,qi);
        }else{
          convert(correction,aux_idx,i);
          intel::hexl::EltwiseSubMod(scratch_ntt,scratch_ntt,half%qi,n,qi);
          forward4(i,scratch_ntt,scratch_ntt);
          intel::hexl::EltwiseSubMod(z,z,scratch_ntt,n,qi);
          auto *dst=x.data(k)+i*n;
          intel::hexl::EltwiseFMAMod(dst,z,factors[i].operand,dst,n,qi,1);
        }
      }
    };
    // The source high component, common inverse rows and auxiliary correction
    // are read-only during the fork. Retained output ranges are disjoint.
    one(aux_idx,0);
    if(lanes==1)for(size_t i=0;i<m;i++)one(i,0);
    else {
#pragma omp taskgroup
      {
        for(size_t lane=1;lane<lanes;lane++){
#pragma omp task shared(one) firstprivate(lane)
          for(size_t i=lane;i<m;i+=lanes)one(i,lane);
        }
        for(size_t i=0;i<m;i+=lanes)one(i,0);
      }
    }
    x.resize(ctx,x.parms_id(),2);
  }
  void reduce(C &x) {
    const char *flag=std::getenv("VR_RELIN");
    if(!flag || !*flag || *flag=='0')ev.relinearize_inplace(x,keys,scratch());
    else{
      check(std::string(flag)=="1" || std::string(flag)=="verify");
      const bool compare=std::string(flag)=="verify";
      C reference;
      if(compare){reference=x;ev.relinearize_inplace(reference,keys,scratch());}
      relin_public(x);
      if(compare){
        check(x.parms_id()==reference.parms_id() && x.size()==reference.size() &&
              x.scale()==reference.scale() && x.correction_factor()==reference.correction_factor() &&
              x.is_ntt_form()==reference.is_ntt_form() &&
              std::equal(x.data(),x.data()+degree*x.coeff_modulus_size()*x.size(),reference.data()));
      }
    }
    switches.fetch_add(1,std::memory_order_relaxed);
  }
  const SEALContext &ctx;
  const RelinKeys &keys;
  Evaluator ev;
  CKKSEncoder enc;
  // Same roots, moduli and kernel as SEAL 4.1.2 with HEXL enabled.
  // Build the public plan once per modulus at worker initialization.
  std::vector<std::unique_ptr<intel::hexl::NTT>> plans;
  std::vector<r4both::Forward> transforms;
  void forward4(size_t i,uint64_t *out,const uint64_t *in){
    if(transforms[i].tw.empty()){plans[i]->ComputeForward(out,in,4,1);return;}
    transforms[i](out,in);
  }

  Compute(const SEALContext &c, const RelinKeys &r)
      : ctx(c), keys(r), ev(ctx), enc(ctx) {init_dual52();
    auto ctxt=ctx.key_context_data();
    const auto& q=ctxt->parms().coeff_modulus();
    const auto* tables=ctxt->small_ntt_tables();
    check(ctxt->parms().poly_modulus_degree()==degree);
    for(size_t i=0;i<q.size();i++){
      uint64_t p=q[i].value(), root=tables[i].get_root();
      plans.emplace_back(new intel::hexl::NTT(degree,p,root));
      transforms.emplace_back(*plans.back());
    }
  }
  static MemoryPoolHandle scratch() { return MemoryPoolHandle::ThreadLocal(); }
  double prime(const C &x) {
    return double(ctx.get_context_data(x.parms_id())
                      ->parms()
                      .coeff_modulus()
                      .back()
                      .value());
  }
  C shift(C x, double a) {
    Plaintext p(scratch());
    enc.encode(a, x.parms_id(), x.scale(), p, scratch());
    ev.add_plain_inplace(x, p);
    return x;
  }
  C sum(const V &x, int offset = 0) {
    C r = x.at(offset);
    for (int i = 1; i < 4; i++)
      ev.add_inplace(r, x.at(i + offset));
    return r;
  }
  C raw_square(const C &x) {
    C y;
    vr_square(x, y, MemoryPoolHandle::ThreadLocal());
    return y;
  }
  C weighted(C x, double a, double scale) {
    Plaintext p(scratch());
    enc.encode(a, x.parms_id(), scale / x.scale(), p, scratch());
    ev.multiply_plain_inplace(x, p, scratch());
    check(abs(x.scale() / scale - 1) < 1e-12);
    x.scale() = scale;
    return x;
  }
  C final_product(C x, const C &y) {
    // Terminal decode consumes the product directly. No further multiply.
    ev.mod_switch_to_inplace(x, y.parms_id(), scratch());
    vr_multiply(x, y, MemoryPoolHandle::ThreadLocal());
    return x; // terminal ciphertext size varies by mode
  }
  // Four real columns per tile. The compiled coefficients are public.
  V layernorm(const V &in) {
    // Degree-12 weighted minimax approximation of 1/sqrt(t+.625).
    // For y=t^2+h*t, share y^2 across three monic quartics and
    // add a quadratic residual. See fit.py for the public coefficient search.
    static constexpr double a[] = {-0.089398370605108787,243.51428339381988,0.1862467953350958,0.17120975791858856,-0.0093831739018591306,-0.40333105695119903,0.0094698150437927744,0.20425522191050546,-0.0022841250309268884,-0.24752533465039403,-0.060789430767385445,0.015764456051251263,-0.0013270520969373945,0.0050778956812460689};
    // Local to LayerNorm. Optional cross-checks compare every retained word
    // with the unmodified library. Scalars are public, compile-time weights.
    const bool verify_ln=std::getenv("VR_VERIFY_LN")!=nullptr;
    auto same_ln=[](const C &x,const C &y){
       check(x.parms_id()==y.parms_id() && x.size()==y.size() && x.scale()==y.scale() &&
             x.is_ntt_form()==y.is_ntt_form() && x.correction_factor()==y.correction_factor());
       check(std::equal(x.data(),x.data()+x.size()*degree*x.coeff_modulus_size(),y.data()));
    };
    auto level_ln=[&](const C &x,parms_id_type id){
       auto dst=ctx.get_context_data(id);
       auto src=ctx.get_context_data(x.parms_id());
       check(dst && src && dst->parms().scheme()==scheme_type::ckks &&
             src->chain_index()>=dst->chain_index() && x.is_ntt_form() &&
             x.poly_modulus_degree()==degree && x.scale()>0 &&
             log2(x.scale())<dst->total_coeff_modulus_bit_count());
       C ret;
       ret.resize(ctx,id,x.size());
       ret.scale()=x.scale();
       ret.is_ntt_form()=true;
       ret.correction_factor()=x.correction_factor();
       for(size_t i=0;i<x.size();i++)
          std::copy_n(x.data(i),degree*ret.coeff_modulus_size(),ret.data(i));
       if(verify_ln){
          C ref;
          ev.mod_switch_to(x,id,ref,scratch());
          same_ln(ret,ref);
       }
       return ret;
    };
    auto scalar_ln=[&](const C &x,double coeff,double scale){
       using A=std::array<uint64_t,depth+1>;
       using Key=std::tuple<parms_id_type,double,double>;
       static thread_local std::map<Key,A> stored;
       check(x.is_ntt_form() && x.coeff_modulus_size()<=depth+1 && x.poly_modulus_degree()==degree);
       const Key k(x.parms_id(),coeff,scale);
       auto it=stored.find(k);
       if(it!=stored.end())return it->second;
       Plaintext p(scratch());
       enc.encode(coeff,x.parms_id(),scale,p,scratch());
       A ret{};
       for(size_t j=0;j<x.coeff_modulus_size();j++){
           ret[j]=p[degree*j];
           if(verify_ln)for(size_t l=1;l<degree;l++)check(p[degree*j+l]==ret[j]);
       }
       if(stored.size()<96)stored.emplace(k,ret);
       return ret;
    };
    auto shift_ln=[&](C x,double c){
       C ref;
       if(verify_ln)ref=shift(x,c);
       auto w=scalar_ln(x,c,x.scale());
       auto &q=ctx.get_context_data(x.parms_id())->parms().coeff_modulus();
       for(size_t j=0;j<x.coeff_modulus_size();j++){
         auto p=x.data()+j*degree;
         intel::hexl::EltwiseAddMod(p,p,w[j],degree,q[j].value());
       }
       if(verify_ln)same_ln(x,ref);
       return x;
    };
    auto accumulate_ln=[&](C &y,const C &x,double c){
       check(&y!=&x && x.size()<=y.size() && x.coeff_modulus_size()>=y.coeff_modulus_size()
             && x.is_ntt_form() && x.poly_modulus_degree()==degree);
       C ref;
       if(verify_ln){
         ref=y;
         C in=x;
         ev.mod_switch_to_inplace(in,ref.parms_id(),scratch());
         ev.add_inplace(ref,weighted(move(in),c,ref.scale()));
       }
       auto w=scalar_ln(y,c,y.scale()/x.scale());
       auto &q=ctx.get_context_data(y.parms_id())->parms().coeff_modulus();
       for(size_t i=0;i<x.size();i++)for(size_t j=0;j<y.coeff_modulus_size();j++){
          auto yp=y.data(i)+degree*j;
          intel::hexl::EltwiseFMAMod(yp,x.data(i)+degree*j,w[j],yp,degree,q[j].value(),1);
       }
       if(verify_ln)same_ln(ref,y);
    };
    const int tiles = static_cast<int>(in.size()) / 4;
    auto start = ctx.first_context_data();
    // Parallelize independent contrasts and quartic terms across tiles.
    start=start->next_context_data()->next_context_data();
    V out(in.size()),cols(in.size()),w(3*tiles),sq(tiles),t(tiles),leaves(3*tiles),group(3*tiles);
    check(tiles==4 && in.size()==16);
    auto contrasts=[&](int tile){
      auto base=cols.data()+4*tile;
      auto contrast=w.data()+3*tile;
      // Each task exclusively owns four retained columns. Validate metadata,
      // then write the exact three contrasts back to the first three buffers.
      C ref4[3];
      if(verify_ln){
      C ab,cd,x,y;
      ev.add(base[0],base[1],ab);ev.sub(base[0],base[1],x);
      ev.add(base[2],base[3],cd);ev.sub(base[2],base[3],y);
      ev.sub(ab,cd,ref4[0]);
      ev.add(x,y,ref4[1]);ev.sub(x,y,ref4[2]);
      }
      const auto id4=base[0].parms_id();
      const auto &q4=ctx.get_context_data(id4)->parms().coeff_modulus();
      // Read only retained rows of the four untouched input columns.
      const auto *src4=in.data()+4*tile;
      check(start && start->parms_id()==id4 &&
            start->parms().scheme()==scheme_type::ckks &&
            src4[0].scale()>0 && log2(src4[0].scale())<start->total_coeff_modulus_bit_count());
      for(int i=0;i<4;i++)check(src4[i].is_ntt_form() && src4[i].size()==2 &&
            src4[i].parms_id()==ctx.first_parms_id() && src4[i].scale()==src4[0].scale() &&
            src4[i].correction_factor()==1 && is_metadata_valid_for(src4[i],ctx) &&
            src4[i].poly_modulus_degree()==degree && is_buffer_valid(src4[i]));
      for(int k4=0;k4<2;k4++)for(size_t j4=0;j4<q4.size();j4++){
        const uint64_t q=q4[j4].value();
        check(q<(uint64_t(1)<<61));
        auto *a4=base[0].data(k4)+j4*degree,*b4=base[1].data(k4)+j4*degree;
        auto *c4=base[2].data(k4)+j4*degree;
        auto u4=src4[0].data(k4)+j4*degree,v4=src4[1].data(k4)+j4*degree;
        auto x4=src4[2].data(k4)+j4*degree,y4=src4[3].data(k4)+j4*degree;
        auto canonical4=[q](uint64_t z){
           z=z>=2*q?z-2*q:z; return z>=q?z-q:z;
        };
#pragma omp simd
        for(int i4=0;i4<int(degree);i4++){
          const uint64_t a=u4[i4],b=v4[i4],c=x4[i4],d=y4[i4];
          a4[i4]=canonical4(a+b+2*q-c-d);
          b4[i4]=canonical4(a+c+2*q-b-d);
          c4[i4]=canonical4(a+d+2*q-b-c);
        }
      }
      for(int i=0;i<3;i++){
        if(verify_ln) same_ln(base[i],ref4[i]);
        contrast[i]=move(base[i]);
      }
    };
    auto square_contrast=[&](int i){
      auto &u=w[i];u.scale()*=4;
      group[i]=raw_square(u);
    };
    auto quartic=[&](int j){
      C v=move(group[3*j]);
      ev.add_inplace(v,group[3*j+1]);ev.add_inplace(v,group[3*j+2]);
      reduce(v);
      ev.add_inplace(v,v);
      ev.add_inplace(v,v);
      v.scale()*=4;
      vr_rescale(v,scratch());
      t[j]=shift_ln(move(v),1e-5-.625);
      C y=raw_square(t[j]);
      accumulate_ln(y,t[j],a[0]);
      reduce(y);
      vr_rescale(y,scratch());
      trim_rows(t[j],y.parms_id());
      sq[j]=move(y);
      group[3*j]=raw_square(sq[j]);reduce(group[3*j]);
    };
    auto leaf=[&](int i){
      int j=i/3, k=2+3*(i%3);
      C x=group[3*j];
      accumulate_ln(x,sq[j],a[k]);
      accumulate_ln(x,t[j],a[k+1]);
      // Keep the unamplified output contrast. Allocate the extra
      // precision to the quartic factors most sensitive to rounding.
      if(i%3==0) {
        C twice;
        ev.add(x,x,twice);
        ev.add_inplace(x,twice);
      }
      if(i%3==2)ev.add_inplace(x,x);
      ev.add_inplace(x,x);x.scale()*=2.;
      vr_rescale(x,scratch());
      if(i%3==0)x.scale()*=3.;
      if(i%3==2)x.scale()*=2.;
      leaves[i]=shift_ln(move(x),a[k+2]);
    };
    auto product=[&](int tile){
      auto &last=leaves[3*tile+2];
      auto &left=leaves[3*tile];
      vr_multiply(left,leaves[3*tile+1],scratch());
      reduce(left);

      vr_multiply(last,left,scratch());
      accumulate_ln(last,sq[tile],a[11]);
      accumulate_ln(last,t[tile],a[12]);
      last=shift_ln(move(last),a[13]);
      vr_rescale(last,scratch());
      last.scale()/=a[1];
    };
    auto close=[&](int i){auto &z=leaves[3*(i/3)+2];trim_rows(w[i],z.parms_id());vr_multiply(w[i],z,scratch());};
    auto last=[&](int tile){
      auto terms=w.data()+3*tile;
      // All three terminal products are dead after this point.
      // Compute the four outputs in one read pass over their limbs.
      auto *dest4=out.data()+4*tile;
      C ref4[4];
      if(verify_ln){
        C bmc4,bc4;
        ev.sub(terms[1],terms[2],bmc4);
        ev.add(terms[1],terms[2],bc4);
        ev.add(terms[0],bc4,ref4[0]);ev.sub(terms[0],bc4,ref4[1]);
        ev.sub(bmc4,terms[0],ref4[2]);ev.add(terms[0],bmc4,ref4[3]);
        ev.negate_inplace(ref4[3]);
      }
      const auto id4=terms[0].parms_id();
      const auto &q4=ctx.get_context_data(id4)->parms().coeff_modulus();
      for(int i=0;i<3;i++)check(terms[i].is_ntt_form() && terms[i].size()==terms[0].size() &&
            terms[i].parms_id()==id4 && terms[i].scale()==terms[0].scale() &&
            terms[i].correction_factor()==1 && is_metadata_valid_for(terms[i],ctx) &&
            is_buffer_valid(terms[i]));
      const auto n4=terms[0].size();
      for(int i=0;i<3;i++)dest4[i]=move(terms[i]);
      dest4[3].resize(ctx,id4,n4);
      dest4[3].scale()=dest4[0].scale();
      dest4[3].is_ntt_form()=true;
      dest4[3].correction_factor()=1;
      for(size_t k4=0;k4<n4;k4++)for(size_t j4=0;j4<q4.size();j4++){
        const uint64_t q=q4[j4].value();
        check(q<(uint64_t(1)<<61));
        auto *a4=dest4[0].data(k4)+j4*degree,*b4=dest4[1].data(k4)+j4*degree;
        auto *c4=dest4[2].data(k4)+j4*degree,*d4=dest4[3].data(k4)+j4*degree;
        auto canonical4=[q](uint64_t z){
           z=z>=2*q?z-2*q:z; return z>=q?z-q:z;
        };
#pragma omp simd
        for(int i4=0;i4<int(degree);i4++){
          const uint64_t a=a4[i4],b=b4[i4],c=c4[i4];
          a4[i4]=canonical4(a+b+c);
          b4[i4]=canonical4(a+2*q-b-c);
          c4[i4]=canonical4(b+2*q-a-c);
          d4[i4]=canonical4(c+2*q-a-b);
        }
      }
      if(verify_ln)for(int i=0;i<4;i++)same_ln(dest4[i],ref4[i]);
    };
    [[maybe_unused]] char c[16],u[4],v[12],g[4],l[12],p[4],done[12];
#pragma omp parallel
    {
#pragma omp single
      {
        for(int i=0;i<16;i++) {
#pragma omp task firstprivate(i) depend(out:c[i])
          {
             if(verify_ln) cols[i]=level_ln(in[i],start->parms_id());
             else if(i%4!=3){
               cols[i].resize(ctx,start->parms_id(),in[i].size());
               cols[i].is_ntt_form()=true;
               cols[i].scale()=in[i].scale();
               cols[i].correction_factor()=1;
             }
          }
        }
        for(int j=0;j<4;j++){
          int b=4*j, q=3*j;
#pragma omp task firstprivate(j) depend(in:c[b],c[b+1],c[b+2],c[b+3]) depend(out:u[j])
          { contrasts(j); }
          for(int i=q;i<q+3;i++){
#pragma omp task firstprivate(i) depend(in:u[j]) depend(out:v[i])
            { square_contrast(i); }
          }
#pragma omp task firstprivate(j) depend(in:v[q],v[q+1],v[q+2]) depend(out:g[j])
          { quartic(j); }
          for(int i=q;i<q+3;i++){
#pragma omp task firstprivate(i) depend(in:g[j]) depend(out:l[i])
            { leaf(i); }
          }
#pragma omp task firstprivate(j) depend(in:l[q],l[q+1],l[q+2]) depend(out:p[j])
          { product(j); }
          for(int i=q;i<q+3;i++){
#pragma omp task firstprivate(i) depend(in:p[j]) depend(out:done[i])
            { close(i); }
          }
#pragma omp task firstprivate(j) depend(in:done[q],done[q+1],done[q+2])
          { last(j); }
        }
      }
    }
    return out;
  }


  // Form y=(x+r)^2+s and two monic quartics. The residual is constant.

  // The coefficients depend exclusively on the public schedule. Use
  // SEAL's real scalar encoder once, then reuse broadcast residues.
  using ScalarRows=std::array<uint64_t,depth+1>;
  static bool cross_scalar(){
    return std::getenv("VR_VERIFY_LN")!=nullptr;
  }
  ScalarRows scalar_rows(const C &x,double coeff,double scale){
    using Key=std::tuple<parms_id_type,double,double>;
    static thread_local std::map<Key,ScalarRows> stored;
    check(x.is_ntt_form() && x.coeff_modulus_size()<=depth+1 &&
          x.poly_modulus_degree()==degree && std::isfinite(coeff) &&
          std::isfinite(scale) && scale>0);
    Key k(x.parms_id(),coeff,scale);
    auto it=stored.find(k);
    if(it!=stored.end())return it->second;
    Plaintext p(scratch());
    enc.encode(coeff,x.parms_id(),scale,p,scratch());
    ScalarRows rows{};
    for(size_t j=0;j<x.coeff_modulus_size();j++){
      rows[j]=p[degree*j];
      if(cross_scalar())for(size_t l=1;l<degree;l++)check(p[degree*j+l]==rows[j]);
    }
    if(stored.size()<128)stored.emplace(k,rows);
    return rows;
  }
  C shift_rows(C x,double c){
    C ref;
    if(cross_scalar())ref=shift(x,c);
    auto rows=scalar_rows(x,c,x.scale());
    const auto &q=ctx.get_context_data(x.parms_id())->parms().coeff_modulus();
    for(size_t j=0;j<x.coeff_modulus_size();j++){
      auto dest=x.data()+j*degree;
      intel::hexl::EltwiseAddMod(dest,dest,rows[j],degree,q[j].value());
    }
    if(cross_scalar())vr_same_product(x,ref);
    return x;
  }
  // Exact fused multiply-add. If add is false, y is the input.
  void weight_rows(C &y,const C &x,double c,double scale,bool add){
    check((add?&x!=&y:&x==&y) && x.size()<=y.size() &&
       x.parms_id()==y.parms_id() && y.is_ntt_form() &&
       (!add || scale==y.scale()));
    C ref;
    if(cross_scalar()){
      ref=weighted(x,c,scale);
      if(add){C old=y;ev.add_inplace(old,ref);ref=std::move(old);}
    }
    auto rows=scalar_rows(x,c,scale/x.scale());
    const auto &q=ctx.get_context_data(x.parms_id())->parms().coeff_modulus();
    for(size_t i=0;i<x.size();i++)for(size_t j=0;j<x.coeff_modulus_size();j++){
      auto dest=y.data(i)+j*degree;
      intel::hexl::EltwiseFMAMod(dest,x.data(i)+j*degree,rows[j],
                                add?dest:nullptr,degree,q[j].value(),1);
    }
    y.scale()=scale;
    if(cross_scalar())vr_same_product(y,ref);
  }
  // CKKS level drop only. The retained first component is already in
  // place. Drop unused suffix rows by compacting ascending components.
  void trim_rows(C &x,parms_id_type id){
    auto dst=ctx.get_context_data(id);
    auto src=ctx.get_context_data(x.parms_id());
    check(dst && src && dst->parms().scheme()==scheme_type::ckks &&
          src->chain_index()>=dst->chain_index() && x.is_ntt_form() &&
          x.poly_modulus_degree()==degree && x.scale()>0 &&
          log2(x.scale())<dst->total_coeff_modulus_bit_count());
    if(x.parms_id()==id)return;
    C ref;
    if(cross_scalar())ev.mod_switch_to(x,id,ref,scratch());
    const size_t count=dst->parms().coeff_modulus().size()*degree;
    for(size_t j=1;j<x.size();j++)
        std::memmove(x.data()+j*count,x.data(j),count*sizeof(uint64_t));
    x.resize(ctx,id,x.size());
    if(cross_scalar())vr_same_product(x,ref);
  }
  C shifted_pair(C x, const double *a){
    // Use the owned, centered input as temporary storage for the shift.
    // Undo the exact same public residues before consuming the original.
    C old_x;
    if(cross_scalar())old_x=x;
    x=shift_rows(move(x),a[0]);
    C u=raw_square(x);
    auto correction=scalar_rows(x,a[0],x.scale());
    const auto &moduli4=ctx.get_context_data(x.parms_id())->parms().coeff_modulus();
    for(size_t j=0;j<moduli4.size();j++){
      auto *z4=x.data()+degree*j;
      intel::hexl::EltwiseSubMod(z4,z4,correction[j],degree,moduli4[j].value());
    }
    if(cross_scalar())vr_same_product(x,old_x);
    vr_rescale(u,scratch());
    reduce(u);
    u=shift_rows(move(u),a[1]);
    C z=move(x);
    trim_rows(z,u.parms_id());
    // First form the left quartic without its constant. It contains
    // the only component that needs relinearizing. Rescale it first,
    // so all 16 second reductions run at six primes instead of seven.
    C l=raw_square(u);
    double high=l.scale();
    weight_rows(l,z,a[2],high,true);
    vr_rescale(l,scratch());
    reduce(l);
    // The right quartic can share the reduced left one. Evaluate
    // only the linear difference, preserving exactly two rescales.
    weight_rows(z,z,a[4]-a[2],high,false);
    C r=move(z);
    weight_rows(r,u,a[5],high,true);
    vr_rescale(r,scratch());
    ev.add_inplace(r,l);
    l=shift_rows(move(l),a[3]);
    r=shift_rows(move(r),a[6]);
    vr_multiply(l,r,scratch());
    vr_rescale(l,scratch());
    l=shift_rows(move(l),a[7]);
    l.scale()/=a[10];
    return l;
  }
  C reciprocal_quartic(const C &x, const double *a) {
    C u=raw_square(x);
    vr_rescale(u,scratch());
    reduce(u);
    C v=raw_square(u);
    weight_rows(v,u,2*a[2]-a[1]*a[1],v.scale(),true);
    // Raise the ciphertext and its scale together before rounding Q4.
    // Two doublings preserve the represented values.
    for(int i=0;i<2;i++){ ev.add_inplace(v,v);v.scale()*=2.; }
    vr_rescale(v,scratch());
    // Keep Q4 unrelinearized for the final encrypted product.
    v=shift_rows(move(v),a[2]*a[2]);
    ev.negate_inplace(v);
    v.scale()/=-a[5];
    return v;
  }
  // Form exactly 4*x - total on the retained limbs, using the negative
  // total prepared once per four-column input group. HEXL supports the
  // in-place second projection. New output and source are otherwise disjoint.
  void centered_four(C &out,const C &x,const C &negative,bool lower){
    const bool verify=std::getenv("VR_VERIFY_LN")!=nullptr;
    check(x.parms_id()==negative.parms_id() && x.is_ntt_form() && negative.is_ntt_form()
          && x.size()>=negative.size() && x.correction_factor()==1 && negative.correction_factor()==1
          && x.poly_modulus_degree()==degree && negative.poly_modulus_degree()==degree);
    auto at=ctx.get_context_data(x.parms_id());
    if(lower)at=at->next_context_data();
    const auto &q=at->parms().coeff_modulus();
    const double scale=x.scale()*4.;
    check(scale>0 && log2(scale)<at->total_coeff_modulus_bit_count());
    C ref;
    if(verify){
       ref=x;
       ev.add_inplace(ref,ref);
       ev.add_inplace(ref,ref);
       if(!lower)ref.scale()*=4.;
       C original=negative;
       ev.negate_inplace(original);
       ev.sub_inplace(ref,original);
       if(lower){
          ref.scale()*=4.;
          ev.mod_switch_to_inplace(ref,at->parms_id(),scratch());
       }
    }
    if(lower){
       check(&out!=&x && x.scale()==negative.scale());
       out.resize(ctx,at->parms_id(),x.size());
       out.is_ntt_form()=true;
       out.correction_factor()=1;
    } else check(&out==&x && scale==negative.scale());
    for(size_t k=0;k<x.size();k++)for(size_t j=0;j<q.size();j++){
       const uint64_t *add=k<negative.size()?negative.data(k)+j*degree:nullptr;
       intel::hexl::EltwiseFMAMod(out.data(k)+j*degree,x.data(k)+j*degree,4,add,degree,q[j].value(),1);
    }
    out.scale()=scale;
    if(verify)vr_same_product(out,ref);
  }
  V run(const V &in,const D &coef,bool soft){
    if (!soft)
      return layernorm(in);
    int n = int(in.size());
    V h(n), inv(n / 4), out(n);
    V total(n/4),means(n/4),linear(n/4);
    const auto lower=ctx.first_context_data()->next_context_data();
    const int layers=lower->parms().coeff_modulus().size();
    const auto& primes=lower->parms().coeff_modulus();
    check(n==16 && layers==7);
    for(const C& input:in)check(input.size()==2 && input.is_ntt_form() &&
        input.parms_id()==ctx.first_parms_id() && input.scale()==in[0].scale() && input.correction_factor()==1);

    // Keep the parallel SIMD projection. Treat each following ciphertext
    // or tile as an independent work item, releasing only direct consumers.
    auto exp4=[&](int i){
        if(cross_scalar()){
           auto z=sum(in,4*(i/4));ev.negate_inplace(z);
           C ref;centered_four(ref,in[i],z,true);vr_same_product(ref,h[i]);
        }
        h[i]=shifted_pair(move(h[i]),coef.data());
    };
    auto mean4=[&](int j){
        // Only the first three columns are consumed as numerators.
        C refsum4;
        if(cross_scalar())refsum4=sum(h,4*j);
        means[j]=move(h[4*j+3]);
        for(int i4=0;i4<3;i4++)ev.add_inplace(means[j],h[4*j+i4]);
        if(cross_scalar())vr_same_product(means[j],refsum4);
        reduce(means[j]);
        means[j].scale()*=4.;
    };
    auto linear4=[&](int j){
        ev.negate(means[j],total[j]);
        // P5(t) = a5 (t+a0) Q4(t). Scale the linear factor by
        // 128 in both the ciphertext and its scale to retain precision
        // through rounding the four-component numerator. Value is unchanged.
        linear[j]=shift_rows(means[j],-1.33775+coef[11]);
        {
          C &column=linear[j];
          C reference;
          if(cross_scalar()){
            reference=column;
            for(int k=0;k<7;k++){
              ev.add_inplace(reference,reference);
              reference.scale()*=2.;
            }
          }
          const auto &q=ctx.get_context_data(column.parms_id())->parms().coeff_modulus();
          for(size_t k=0;k<column.size();k++)for(size_t l=0;l<q.size();l++){
            auto *p=column.data(k)+l*degree;
            intel::hexl::EltwiseFMAMod(p,p,128,nullptr,degree,q[l].value(),1);
          }
          column.scale()*=128.;
          if(cross_scalar())vr_same_product(column,reference);
        }
    };
    auto recip4=[&](int j){
        inv[j]=reciprocal_quartic(shift_rows(means[j],-1.33775),coef.data()+11);
    };
    auto numerator4=[&](int j,int k){
          auto& v=h[k];
          centered_four(v,v,total[j],false);
          vr_multiply(v,linear[j],scratch());
          vr_rescale(v,scratch());
    };
    auto finish4=[&](int j,int i){
        trim_rows(h[i],inv[j].parms_id());
        vr_multiply(h[i],inv[j],scratch());
        out[i]=shift_rows(move(h[i]),.25);
    };
    auto fourth4=[&](int j){
        C fourth=out[4*j];
        ev.add_inplace(fourth,out[4*j+1]);
        ev.add_inplace(fourth,out[4*j+2]);
        ev.negate_inplace(fourth);
        out[4*j+3]=shift_rows(move(fourth),1.);
    };
    [[maybe_unused]] char cols4[16],avg4[4],den4[4],lin4[4],num4[16],end4[16];
#pragma omp parallel
    {
#pragma omp for schedule(static)
      for(int i=0;i<n;i++){
         h[i].resize(ctx,lower->parms_id(),2);
         h[i].scale()=4.*in[i].scale();h[i].is_ntt_form()=true;h[i].correction_factor()=1;
      }
#pragma omp for schedule(static)
      for(int slot=0;slot<8*layers;slot++){
        const int b=4*(slot/(2*layers)),k=(slot/layers)%2,j=slot%layers;
        const uint64_t q=primes[j].value();
        auto src=in.data()+b;auto dst=h.data()+b;
        const auto a=src[0].data(k)+j*degree,b1=src[1].data(k)+j*degree;
        const auto c=src[2].data(k)+j*degree,d=src[3].data(k)+j*degree;
        auto oa=dst[0].data(k)+j*degree,ob=dst[1].data(k)+j*degree;
        auto oc=dst[2].data(k)+j*degree,od=dst[3].data(k)+j*degree;
        auto canonical=[q](uint64_t t){
           t=t>=4*q?t-4*q:t; t=t>=2*q?t-2*q:t; return t>=q?t-q:t;
        };
#pragma omp simd
        for(int l=0;l<int(degree);l++){
           const auto neg=4*q-(a[l]+b1[l]+c[l]+d[l]);
           oa[l]=canonical(4*a[l]+neg);ob[l]=canonical(4*b1[l]+neg);
           oc[l]=canonical(4*c[l]+neg);od[l]=canonical(4*d[l]+neg);
        }
      }
#pragma omp single
      {
        for(int i=0;i<n;i++) {
#pragma omp task firstprivate(i) depend(out:cols4[i])
          { exp4(i); }
        }
        for(int j=0;j<n/4;j++){
          int b=4*j;
#pragma omp task firstprivate(j) depend(in:cols4[b],cols4[b+1],cols4[b+2],cols4[b+3]) depend(out:avg4[j])
          { mean4(j); }
#pragma omp task firstprivate(j) depend(in:avg4[j]) depend(out:den4[j])
          { recip4(j); }
#pragma omp task firstprivate(j) depend(in:avg4[j]) depend(out:lin4[j])
          { linear4(j); }
          for(int i=b;i<b+3;i++){
#pragma omp task firstprivate(j,i) depend(in:lin4[j]) depend(out:num4[i])
            { numerator4(j,i); }
#pragma omp task firstprivate(j,i) depend(in:den4[j],num4[i]) depend(out:end4[i])
            { finish4(j,i); }
          }
#pragma omp task firstprivate(j) depend(in:end4[b],end4[b+1],end4[b+2])
          { fourth4(j); }
        }
      }
    }
    return out;
  }
  V affine(const V &in) {
    V y(in.size());
#pragma omp parallel for schedule(static)
    for (int i = 0; i < int(in.size()); i++) {
      auto v = weighted(in[i], .5, S * prime(in[i]));
      vr_rescale(v, scratch());
      y[i] = shift(move(v), -.125);
    }
    return y;
  }
  // Benchmark-only acceleration of SEAL CKKS rescale-to-next for the same
  // locally generated inputs, NTT tables, scale and prime chain. Write each
  // retained limb in final order, with no temporary whole ciphertext.
  void vr_rescale(C &x, MemoryPoolHandle pool){
    const char *flag=std::getenv("VR_RESCALE");
    if(!flag || !*flag || *flag=='0'){
      ev.rescale_to_next_inplace(x,pool);
      return;
    }
    check(std::string(flag)=="1" || std::string(flag)=="verify");
    const bool compare=std::string(flag)=="verify";
    C ref;
    if(compare){ref=x;ev.rescale_to_next_inplace(ref,pool);}
    auto context=ctx.get_context_data(x.parms_id());
    check(context && context->parms().scheme()==scheme_type::ckks &&
          context->parms().poly_modulus_degree()==degree && x.is_ntt_form() &&
          x.size()>=2 && is_metadata_valid_for(x,ctx) && is_buffer_valid(x));
    auto next=context->next_context_data();
    check(bool(next));
    const size_t n=degree, lim=x.coeff_modulus_size()-1;
    const auto &q=context->parms().coeff_modulus();
    check(q.size()==lim+1 && next->parms().coeff_modulus().size()==lim);
    for(const auto &mod:q)check(mod.bit_count()>=40 && mod.bit_count()<=54);
    const uint64_t last=q.back().value(),half=last>>1;

    const auto factors=context->rns_tool()->inv_q_last_mod_q();
    const double scale=x.scale()/static_cast<double>(last);
    check(scale>0 && log2(scale)<next->total_coeff_modulus_bit_count());
    auto storage=seal::util::allocate<uint64_t>(n,pool);
    uint64_t *tmp=storage.get();
    for(size_t k=0;k<x.size();k++){
      auto *tail=x.data(k)+lim*n;
      plans[lim]->ComputeInverse(tail,tail,2,1);
      intel::hexl::EltwiseAddMod(tail,tail,half,n,last);
      for(size_t i=0;i<lim;i++){
        const uint64_t qi=q[i].value();
        if(last>qi){
          intel::hexl::EltwiseReduceMod(tmp,tail,n,qi,qi,1);
          intel::hexl::EltwiseSubMod(tmp,tmp,half%qi,n,qi);
        }else intel::hexl::EltwiseSubMod(tmp,tail,half,n,qi);
        forward4(i,tmp,tmp);
        auto *dst=x.data()+(k*lim+i)*n;
        const auto *src=x.data(k)+i*n;
        // dst==src for k==0. Otherwise this writes whole limbs before src.
        intel::hexl::EltwiseSubMod(dst,src,tmp,n,qi);
        intel::hexl::EltwiseFMAMod(dst,dst,factors[i].operand,nullptr,n,qi,1);
      }
    }
    x.resize(ctx,next->parms_id(),x.size());
    x.scale()=scale;
    if(compare){
      check(x.parms_id()==ref.parms_id() && x.size()==ref.size() &&
            x.scale()==ref.scale() && x.is_ntt_form()==ref.is_ntt_form() &&
            x.correction_factor()==ref.correction_factor() &&
            std::equal(x.data(),x.data()+n*lim*x.size(),ref.data()));
    }
  }

  // Exact ciphertext convolution on the harness's short NTT-form operands.
  // Use one modulus and a full contiguous row per HEXL call. The original
  // input buffers stay available until the output has been checked.
  C vr_product(const C &x,const C &y,MemoryPoolHandle pool,bool square){
    auto context=ctx.get_context_data(x.parms_id());
    check(context && y.parms_id()==x.parms_id() && x.is_ntt_form() && y.is_ntt_form() &&
          context->parms().scheme()==scheme_type::ckks && x.poly_modulus_degree()==degree &&
          is_metadata_valid_for(x,ctx) && is_metadata_valid_for(y,ctx) &&
          is_buffer_valid(x) && is_buffer_valid(y) && (!square||&x==&y));
    const auto &q=context->parms().coeff_modulus();
    size_t sx=x.size(),sy=y.size(),sz=sx+sy-1;
    C z;
    z.resize(ctx,x.parms_id(),sz);
    z.scale()=x.scale()*y.scale();
    z.is_ntt_form()=true;
    check(z.scale()>0 && log2(z.scale())<context->total_coeff_modulus_bit_count());
    const size_t n=degree;
    auto tmp=seal::util::allocate<uint64_t>(n,pool);
    for(size_t i=0;i<q.size();i++){
      const uint64_t mod=q[i].value();
      const size_t l=i*n;
      for(size_t k=0;k<sz;k++){
        auto *out=z.data(k)+l;
        const size_t a=k<sy?0:k+1-sy,b=std::min(sx,k+1);
        for(size_t j=a;j<b;j++){
          if(square && 2*j>k)break;
          auto *v=j==a?out:tmp.get();
          intel::hexl::EltwiseMultMod(v,x.data(j)+l,y.data(k-j)+l,n,mod,1);
          if(square && 2*j!=k)intel::hexl::EltwiseAddMod(v,v,v,n,mod);
          if(j!=a)intel::hexl::EltwiseAddMod(out,out,v,n,mod);
        }
      }
    }
    return z;
  }
  void vr_same_product(const C &actual,const C &reference){
     check(actual.parms_id()==reference.parms_id() && actual.is_ntt_form()==reference.is_ntt_form() &&
        actual.correction_factor()==reference.correction_factor() && actual.size()==reference.size() &&
        actual.scale()==reference.scale() &&
        std::equal(actual.data(),actual.data()+degree*actual.coeff_modulus_size()*actual.size(),reference.data()));
  }
  void vr_multiply(C &x,const C &y,MemoryPoolHandle pool){
    const char *flag=std::getenv("VR_DYAD");
    if(!flag || !*flag || *flag=='0'){ev.multiply_inplace(x,y,pool);return;}
    check(std::string(flag)=="1" || std::string(flag)=="verify");
    C z=vr_product(x,y,pool,false);
    if(std::string(flag)=="verify"){
      C ref=x;
      ev.multiply_inplace(ref,y,pool);
      vr_same_product(z,ref);
    }
    x=std::move(z);
  }
  void vr_square(const C &x,C &y,MemoryPoolHandle pool){
    const char *flag=std::getenv("VR_DYAD");
    if(!flag || !*flag || *flag=='0'){ev.square(x,y,pool);return;}
    check(std::string(flag)=="1" || std::string(flag)=="verify");
    C z=vr_product(x,x,pool,true);
    if(std::string(flag)=="verify"){
      C ref;
      ev.square(x,ref,pool);
      vr_same_product(z,ref);
    }
    y=std::move(z);
  }

};
