#pragma once
// Host conversion only. No CUDA or ciphertext arithmetic changes.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#if (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__)
#include <immintrin.h>
#define VRHOST7_AVX __attribute__((target("avx512f,avx512dq")))
#define VRHOST7_X86
#else
#define VRHOST7_AVX
#endif
namespace vrhost7 {
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using C = std::complex<double>;
inline bool supported() {
#ifdef VRHOST7_X86
  return __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq");
#else
  return false;
#endif
}
inline bool enabled() {
  const char *key=std::getenv("CHEDDAR_HOST7");
  return key && std::strcmp(key,"1")==0 && supported();
}
struct Reducer {
  u32 p=0, w=0, sh=0;
  Reducer() = default;
  Reducer(u32 m, u32 a):p(m),w(a),sh((u64(a)<<32)/m){}
};
struct Modulus {
  u64 p=0, weight=0, inv=0, capacity=0, offset=0;
};
struct Plan {
  std::vector<Modulus> mod;
  int i=-1, j=-1;
  Reducer first, second, delta;
  u64 pair=0;
  template<class Word> bool setup(const std::vector<Word>& primes) {
    if (sizeof(Word)!=4 || primes.size()<2 || !supported()) return false;
    int a=-1,b=-1;
    for (int k=0;k<int(primes.size());++k) {
      const u64 p=primes[k];
      if (p<3 || (p&1)==0 || p>0x7fffffffU) return false;
      if (b<0 || p>primes[b]) {a=b;b=k;}
      else if (a<0 || p>primes[a]) a=k;
    }
    if (a<0 || b<0 || primes[a]==primes[b]) return false;
    mod.resize(primes.size());
    // All constants come from the public parameters. W_j is the product
    // of all other primes reduced modulo the j-th prime.
    for(int k=0;k<int(primes.size());++k) {
      u64 p=primes[k], mult=1;
      for(int m=0;m<int(primes.size());++m) if(m!=k) mult=mult*primes[m]%p;
      if(mult==0)return false;
      u64 inv=1;
      for(int r=0;r<6;r++) inv*=2-p*inv;
      u64 off=((u64(1)<<61)/p+1)*p;
      mod[k]={p,mult,inv,UINT64_MAX/p,off};
    }
    i=a;j=b;
    u64 t=1, base=primes[a], p=primes[b];
    for (u64 e=p-2;e;e>>=1) {
      if (e&1) t=t*base%p;
      base=base*base%p;
    }
    if (t*primes[a]%p!=1) return false;
    pair=p*primes[a];
    first=Reducer(primes[a],mod[a].weight);
    second=Reducer(primes[b],mod[b].weight);
    delta=Reducer(primes[b],u32(t));
    return true;
  }
};
#ifdef VRHOST7_X86
using V=__m512i;
VRHOST7_AVX inline V fill(u64 x) {return _mm512_set1_epi64(static_cast<long long>(x));}
VRHOST7_AVX inline V load8(const u32 *p) {
  return _mm512_cvtepu32_epi64(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)));
}
// x fits in 32 bits and w<p. The quotient estimate is at most one low.
VRHOST7_AVX inline V reduce(V x, const Reducer& r) {
  V q=_mm512_srli_epi64(_mm512_mul_epu32(x,fill(r.sh)),32);
  V y=_mm512_sub_epi64(_mm512_mul_epu32(x,fill(r.w)),_mm512_mul_epu32(q,fill(r.p)));
  return _mm512_min_epu64(y,_mm512_sub_epi64(y,fill(r.p)));
}
VRHOST7_AVX inline V propose(const Plan& plan,const u32* input,size_t degree) {
  V ra=reduce(load8(input+plan.i*degree),plan.first);
  V rb=reduce(load8(input+plan.j*degree),plan.second);
  V h=reduce(_mm512_sub_epi64(_mm512_add_epi64(rb,fill(plan.second.p)),ra),plan.delta);
  V x=_mm512_add_epi64(ra,_mm512_mul_epu32(h,fill(plan.first.p)));
  return _mm512_mask_sub_epi64(x,_mm512_cmpgt_epi64_mask(x,fill(plan.pair>>1)),x,fill(plan.pair));
}
VRHOST7_AVX inline bool block(const Plan& z,const u32* src,size_t degree,int off,int limit,C* dst,double scale) {
  // Real and imaginary halves share the same public table. Interleave
  // independent accumulators to hide the integer multiply latency.
  const int half=degree/2;
  const int B=32;
  static const int K=B/8;
  const __m512d denom=_mm512_set1_pd(scale);
  for(int i=off;i<limit;i+=B) {
    V x[K],y[K]; V bad=_mm512_setzero_si512();
    for(int h=0;h<K;++h) {
      x[h]=propose(z,src+i+h*8,degree);
      y[h]=propose(z,src+i+half+h*8,degree);
    }
    // Every other row must independently agree with the proposal.
    // X=a_j*W_j+offset-x is nonnegative and <2^64. Its product by
    // p_j^{-1} modulo 2^64 is <=floor((2^64-1)/p_j) iff p_j divides X.
    // The offset is a multiple of p_j greater than |x|. The proposed
    // value is centered modulo two factors and thus centered modulo P.
    for(int j=0;j<int(z.mod.size());++j) {
      if(j==z.i || j==z.j) continue;
      const auto& p=z.mod[j]; const u32 *in=src+degree*j+i;
      V w=fill(p.weight),bias=fill(p.offset),inv=fill(p.inv);
      V maxq=_mm512_setzero_si512();
      for(int h=0;h<K;++h) {
        V m=_mm512_add_epi64(_mm512_mul_epu32(load8(in+8*h),w),_mm512_sub_epi64(bias,x[h]));
        V n=_mm512_add_epi64(_mm512_mul_epu32(load8(in+8*h+half),w),_mm512_sub_epi64(bias,y[h]));
        V q=_mm512_max_epu64(_mm512_mullo_epi64(m,inv),_mm512_mullo_epi64(n,inv));
        maxq=_mm512_max_epu64(maxq,q);
      }
      bad=_mm512_or_si512(bad,_mm512_sub_epi64(maxq,_mm512_min_epu64(maxq,fill(p.capacity))));
    }
    if (_mm512_test_epi64_mask(bad,bad)) return false;
    for(int h=0;h<K;++h) {
      // GMP mpz_get_d truncates toward zero. Match that direction even
      // for coefficients with more than 53 significant bits.
      constexpr int rz=_MM_FROUND_TO_ZERO|_MM_FROUND_NO_EXC;
      __m512d u=_mm512_div_pd(_mm512_cvt_roundepi64_pd(x[h],rz),denom);
      __m512d v=_mm512_div_pd(_mm512_cvt_roundepi64_pd(y[h],rz),denom);
      auto *o=reinterpret_cast<double*>(dst+i+h*8);
      _mm512_storeu_pd(o,_mm512_permutex2var_pd(u,_mm512_setr_epi64(0,8,1,9,2,10,3,11),v));
      _mm512_storeu_pd(o+8,_mm512_permutex2var_pd(u,_mm512_setr_epi64(4,12,5,13,6,14,7,15),v));
    }
  }
  return true;
}
VRHOST7_AVX inline V residue(V a,const Reducer& lo,const Reducer& hi) {
  V v=_mm512_abs_epi64(a);
  V y=_mm512_add_epi64(reduce(v,lo),reduce(_mm512_srli_epi64(v,32),hi));
  V p=fill(lo.p);
  y=_mm512_min_epu64(y,_mm512_sub_epi64(y,p));
  auto negate=_mm512_cmpgt_epi64_mask(_mm512_setzero_si512(),a)&_mm512_test_epi64_mask(y,y);
  return _mm512_mask_sub_epi64(y,negate,p,y);
}
VRHOST7_AVX inline bool encode(u32 *dst, const u32* primes, int n, int degree, const C* data,double scale) {
  // Keep the stock GMP path if any scaled coefficient is outside int64.
  // Process one tile at a time so all moduli share one double conversion.
  for (int j=0;j<n;++j) if(primes[j]<3 || primes[j]>0x7fffffffU) return false;
  alignas(64) V a[32],b[32];
  std::vector<Reducer> lo(n),hi(n);
  for(int j=0;j<n;++j) {
    u32 p=primes[j];lo[j]=Reducer(p,1);hi[j]=Reducer(p,(u64(1)<<32)%p);
  }
  const int count=degree/2;
  const __m512d scale8=_mm512_set1_pd(scale),bound=_mm512_set1_pd(0x1p63);
  for(int i=0;i<count;i+=256) {
    for(int h=0;h<32;++h) {
      auto *source=reinterpret_cast<const double*>(data+i+8*h);
      auto x=_mm512_mul_pd(_mm512_loadu_pd(source),scale8);
      auto y=_mm512_mul_pd(_mm512_loadu_pd(source+8),scale8);
      if (_mm512_cmp_pd_mask(_mm512_abs_pd(x),bound,_CMP_NLT_UQ) ||
          _mm512_cmp_pd_mask(_mm512_abs_pd(y),bound,_CMP_NLT_UQ)) return false;
      V u=_mm512_cvttpd_epi64(x),v=_mm512_cvttpd_epi64(y);
      a[h]=_mm512_permutex2var_epi64(u,_mm512_setr_epi64(0,2,4,6,8,10,12,14),v);
      b[h]=_mm512_permutex2var_epi64(u,_mm512_setr_epi64(1,3,5,7,9,11,13,15),v);
    }
    for(int j=0;j<n;++j) {
      for(int h=0;h<32;++h) {
        u32* target=dst+degree*j+i+8*h;
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(target),_mm512_cvtepi64_epi32(residue(a[h],lo[j],hi[j])));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(target+count),_mm512_cvtepi64_epi32(residue(b[h],lo[j],hi[j])));
      }
    }
  }
  return true;
}
#else
inline bool block(const Plan&,const u32*,size_t,int,int,C*,double) {return false;}
inline bool encode(u32*, const u32*,int,int,const C*,double) {return false;}
#endif
} // namespace vrhost7
#undef VRHOST7_AVX
#ifdef VRHOST7_X86
#undef VRHOST7_X86
#endif
