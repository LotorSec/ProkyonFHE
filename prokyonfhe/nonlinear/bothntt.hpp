#pragma once
#include <immintrin.h>
#include <hexl/hexl.hpp>
#include <vector>
#include <cstdint>
#include <stdexcept>
namespace r4both {
using u=uint64_t;
using z=__m512i;
inline z splat(u a){return _mm512_set1_epi64(a);}
inline z load(const u *p){return _mm512_loadu_si512(p);}
inline void put(u *p,z a){_mm512_storeu_si512(p,a);}
inline z small(z a,z q){return _mm512_min_epu64(a,_mm512_sub_epi64(a,q));}
struct Forward {
 static constexpr int N=16384;
 std::vector<u> tw,pre;
 u mod;
 explicit Forward(const intel::hexl::NTT &p):mod(p.GetModulus()){
  if(p.GetDegree()!=N)throw std::invalid_argument("degree");
  if(mod>=(1ull<<54))return;
  const auto &src=p.GetRootOfUnityPowers();
  tw.resize(N*2);pre.resize(N*2);
  for(int i=1;i<2048;i++)tw[i]=src[i];
  // Tail tables let one pair of 8-lane registers traverse four stages.
  for(int i=0;i<N/16;i++)for(int t=8;t;t/=2){
   if(t==8)tw[1024+i]=src[1024+i];
   else for(int j=0;j<8;j++)tw[2048+24*i+(t==4?0:t==2?8:16)+j]=src[N/(2*t)+8*i/t+j/t];
  }
  for(int i=0;i<26624;i++)pre[i]=static_cast<u>((static_cast<unsigned __int128>(tw[i])<<(mod<(1ull<<50)?52:56))/mod);
 }
 // Each x and y is below 4q, w<q, h=floor(w 2^52/q).
 // The approximate quotient misses by at most one. Each result is below 4q.
 template<bool wide> static __attribute__((always_inline)) inline void bf(z &x,z &y,z w,z h,z neg,z q2){
    z b;
    if constexpr(wide){
      // h=floor(w 2^56/q), y<4q<2^56. Recover floor(y h / 2^56)
      // from three pieces. The sum before the final shift is <2^60.
      z yl=_mm512_and_si512(y,splat((1ull<<52)-1));
      z low=_mm512_madd52hi_epu64(splat(0),h,y);
      z p1=_mm512_mullo_epi64(_mm512_srli_epi64(y,52),h);
      z p2=_mm512_mullo_epi64(yl,_mm512_srli_epi64(h,52));
      z qh=_mm512_srli_epi64(_mm512_add_epi64(low,_mm512_add_epi64(p1,p2)),4);
      // Modular 64-bit products are exact here since the difference is <2q.
      b=_mm512_add_epi64(_mm512_mullo_epi64(w,y),_mm512_mullo_epi64(qh,neg));
    }else{
    z qh=_mm512_madd52hi_epu64(splat(0),h,y);
    z a=_mm512_madd52lo_epu64(splat(0),w,y);
    b=_mm512_and_si512(_mm512_madd52lo_epu64(a,qh,neg),splat((1ull<<52)-1));
    }
    z l=small(x,q2);
    x=_mm512_add_epi64(l,b);
    y=_mm512_add_epi64(l,_mm512_sub_epi64(q2,b));
 }
 static __attribute__((always_inline)) inline void rearrange(z& a,z& b,z ix,z iy){
    auto s=_mm512_permutex2var_epi64(a,ix,b);
    b=_mm512_permutex2var_epi64(a,iy,b);a=s;
 }
 inline void operator()(u* dst,const u* src) const {
    if(mod<(1ull<<50))apply<false>(dst,src);else apply<true>(dst,src);
 }
 template<bool wide> void apply(u* dst,const u* src) const {
   const z neg=splat(-mod),q2=splat(2*mod),q=splat(mod);
   const auto* t=tw.data();const auto* p=pre.data();
   for(int m=1,d=N/2;d>=32;m*=4,d/=4){
     for(int i=0;i<m;i++){
       const u *in=src+i*2*d;
       u *out=dst+i*2*d;
       int k=m+i;
       z a=splat(t[k]),b=splat(t[2*k]),c=splat(t[2*k+1]);
       z aa=splat(p[k]),bb=splat(p[2*k]),cc=splat(p[2*k+1]);
       #pragma GCC unroll 2
       for(int j=0;j<d/2;j+=8){
          z x=load(in+j),y=load(in+j+d/2),v=load(in+j+d),w=load(in+j+d+d/2);
          bf<wide>(x,v,a,aa,neg,q2);bf<wide>(y,w,a,aa,neg,q2);
          bf<wide>(x,y,b,bb,neg,q2);bf<wide>(v,w,c,cc,neg,q2);
          put(out+j,x);put(out+j+d/2,y);put(out+j+d,v);put(out+j+d+d/2,w);
       }
     }
     src=dst;
   }
   for(int i=0;i<N/16;i++){
      u* in=dst+i*16;
      z a=load(in),b=load(in+8);
      bf<wide>(a,b,splat(t[1024+i]),splat(p[1024+i]),neg,q2);
      int idx=2048+24*i;
      rearrange(a,b,_mm512_setr_epi64(0,1,2,3,8,9,10,11),_mm512_setr_epi64(4,5,6,7,12,13,14,15));
      bf<wide>(a,b,load(t+idx),load(p+idx),neg,q2);
      rearrange(a,b,_mm512_setr_epi64(0,1,8,9,4,5,12,13),_mm512_setr_epi64(2,3,10,11,6,7,14,15));
      bf<wide>(a,b,load(t+idx+8),load(p+idx+8),neg,q2);
      rearrange(a,b,_mm512_setr_epi64(0,8,2,10,4,12,6,14),_mm512_setr_epi64(1,9,3,11,5,13,7,15));
      bf<wide>(a,b,load(t+idx+16),load(p+idx+16),neg,q2);
      a=small(small(a,q2),q);b=small(small(b,q2),q);
      rearrange(a,b,_mm512_setr_epi64(0,8,1,9,2,10,3,11),_mm512_setr_epi64(4,12,5,13,6,14,7,15));
      put(in,a);put(in+8,b);
   }
 }
};
}
