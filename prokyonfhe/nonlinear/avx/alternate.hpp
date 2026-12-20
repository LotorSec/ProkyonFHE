#pragma once
#include <immintrin.h>
#include <stdexcept>
namespace prokyon_alt {
using V=__m512d;
inline V set(double x){return _mm512_set1_pd(x);}
inline V madd(V x,V y,V z){return _mm512_fmadd_pd(x,y,z);}
// Two Newton steps refine the reciprocal and inverse-square-root seeds.
inline V inv(V x){
    V z=_mm512_rcp14_pd(x);
    for (int step=0;step<2;++step) z=madd(z,_mm512_fnmadd_pd(z,x,set(1)),z);
    return z;
}
inline V rsqrt(V x){
    V z=_mm512_rsqrt14_pd(x);
    for(int step=0;step<2;++step) z=madd(z*set(0.5),_mm512_fnmadd_pd(z*z,x,set(1)),z);
    return z;
}
inline V ex(V x) {
    // Degree-14 interpolant to exp on [-1,1]. Coefficients correspond to
    // reversed(mpmath.chebyfit(mpmath.exp,[-1,1],15)), dps=70.
    constexpr double a[]={1.0, 1.0000000000000007, 0.5, 0.16666666666664018, 0.04166666666666501, 0.008333333333619441, 0.001388888888906744, 0.0001984126970508644, 2.480158721659556e-05, 2.755735248896913e-06, 2.75573399862625e-07, 2.5047759358949104e-08, 2.087404215993104e-09, 1.6348196890603138e-10, 1.1651299989655133e-11};
    // Evaluate the even and odd powers in independent chains.
    V x2=x*x;
    V e=set(a[14]),o=set(a[13]);
    for(int i=12;i>=2;i-=2){
        e=madd(x2,e,set(a[i]));
        o=madd(x2,o,set(a[i-1]));
    }
    return madd(x,madd(x,e,o),set(1));
}
}
// Contiguous four-feature rows with finite values in [-1,1].
// Direct exponentiation stays between exp(-1) and exp(1) on this domain.
// Use a max-shifted kernel for unrestricted logits.
__attribute__((noinline))
void alt_softmax(const double *x,double *out,int rows,int threads){
    using namespace prokyon_alt;
    if(rows<0 || rows%8!=0 || threads<=0) throw std::invalid_argument("expected groups of 8 rows and positive thread count");
#pragma omp parallel for num_threads(threads) schedule(static)
    for(int i=0;i<rows;i+=8){
        const double *p=x+4*i;
        double *q=out+4*i;
        V u=ex(_mm512_loadu_pd(p)),v=ex(_mm512_loadu_pd(p+8)),w=ex(_mm512_loadu_pd(p+16)),z=ex(_mm512_loadu_pd(p+24));
        // Pair adjacent terms, then pack 8 row sums into a single vector.
        V a=_mm512_unpacklo_pd(u,v)+_mm512_unpackhi_pd(u,v);
        V b=_mm512_unpacklo_pd(w,z)+_mm512_unpackhi_pd(w,z);
        V t=_mm512_shuffle_f64x2(a,b,0x88)+_mm512_shuffle_f64x2(a,b,0xdd);
        V r=inv(t);
        V r0=_mm512_shuffle_f64x2(r,r,0x50),r1=_mm512_shuffle_f64x2(r,r,0xfa);
        _mm512_storeu_pd(q,u*_mm512_permute_pd(r0,0));
        _mm512_storeu_pd(q+8,v*_mm512_permute_pd(r0,255));
        _mm512_storeu_pd(q+16,w*_mm512_permute_pd(r1,0));
        _mm512_storeu_pd(q+24,z*_mm512_permute_pd(r1,255));
    }
}
__attribute__((noinline))
void alt_layernorm(const double *x,double *out,int rows,int threads){
    using namespace prokyon_alt;
    if(rows<0 || rows%8!=0 || threads<=0) throw std::invalid_argument("expected groups of 8 rows and positive thread count");
#pragma omp parallel for num_threads(threads) schedule(static)
    for(int i=0;i<rows;i+=8){
        const double *p=x+4*i;
        double *q=out+4*i;
        V u=_mm512_loadu_pd(p),v=_mm512_loadu_pd(p+8),w=_mm512_loadu_pd(p+16),z=_mm512_loadu_pd(p+24);
        // Transpose a tile of eight rows inside registers.
        V f=_mm512_unpacklo_pd(u,v),g=_mm512_unpackhi_pd(u,v);
        V h=_mm512_unpacklo_pd(w,z),j=_mm512_unpackhi_pd(w,z);
        V a=_mm512_shuffle_f64x2(f,h,0x88),b=_mm512_shuffle_f64x2(g,j,0x88);
        V c=_mm512_shuffle_f64x2(f,h,0xdd),d=_mm512_shuffle_f64x2(g,j,0xdd);
        V mu=((a+b)+(c+d))*set(.25);
        a-=mu;b-=mu;c-=mu;d-=mu;
        V ss=madd(a,a,b*b)+madd(c,c,d*d);
        V r=rsqrt(madd(ss,set(.25),set(1e-5)));
        a*=r;b*=r;c*=r;d*=r;
        f=_mm512_permutex2var_pd(a,_mm512_setr_epi64(0,1,8,9,2,3,10,11),c);
        g=_mm512_permutex2var_pd(b,_mm512_setr_epi64(0,1,8,9,2,3,10,11),d);
        h=_mm512_permutex2var_pd(a,_mm512_setr_epi64(4,5,12,13,6,7,14,15),c);
        j=_mm512_permutex2var_pd(b,_mm512_setr_epi64(4,5,12,13,6,7,14,15),d);
        _mm512_storeu_pd(q,_mm512_unpacklo_pd(f,g));
        _mm512_storeu_pd(q+8,_mm512_unpackhi_pd(f,g));
        _mm512_storeu_pd(q+16,_mm512_unpacklo_pd(h,j));
        _mm512_storeu_pd(q+24,_mm512_unpackhi_pd(h,j));
    }
}
