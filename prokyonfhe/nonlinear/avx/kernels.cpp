// FP64, row-major, four contiguous features. The transpose is inside the timed call.
// This translation unit is built separately at each vector width.
#include <immintrin.h>
#include <omp.h>
#include <cstdlib>
#if WIDTH == 512
using Vec=__m512d;
constexpr int lanes=8;
extern "C" Vec _ZGVeN8v_exp(Vec);
static inline Vec exponential(Vec x){return _ZGVeN8v_exp(x);}
#define VEC(op) _mm512_##op
#define KERNEL(op) avx512_##op
#elif WIDTH == 256
using Vec=__m256d;
constexpr int lanes=4;
extern "C" Vec _ZGVdN4v_exp(Vec);
static inline Vec exponential(Vec x){return _ZGVdN4v_exp(x);}
#define VEC(op) _mm256_##op
#define KERNEL(op) avx2_##op
#else
#error "WIDTH must be 256 or 512"
#endif
struct Columns {Vec a,b,c,d;};
static inline Columns load_cols(const double* x){
    const Vec x0=VEC(loadu_pd)(x), x1=VEC(loadu_pd)(x+lanes);
    const Vec x2=VEC(loadu_pd)(x+2*lanes), x3=VEC(loadu_pd)(x+3*lanes);
    const Vec a=VEC(unpacklo_pd)(x0,x1), b=VEC(unpackhi_pd)(x0,x1);
    const Vec c=VEC(unpacklo_pd)(x2,x3), d=VEC(unpackhi_pd)(x2,x3);
#if WIDTH == 512
    return {_mm512_shuffle_f64x2(a,c,0x88),_mm512_shuffle_f64x2(b,d,0x88),
            _mm512_shuffle_f64x2(a,c,0xdd),_mm512_shuffle_f64x2(b,d,0xdd)};
#else
    return {_mm256_permute2f128_pd(a,c,0x20),_mm256_permute2f128_pd(b,d,0x20),
            _mm256_permute2f128_pd(a,c,0x31),_mm256_permute2f128_pd(b,d,0x31)};
#endif
}
static inline void store_cols(double* x, const Columns& z) {
    const Vec a=VEC(unpacklo_pd)(z.a,z.b), b=VEC(unpackhi_pd)(z.a,z.b);
    const Vec c=VEC(unpacklo_pd)(z.c,z.d), d=VEC(unpackhi_pd)(z.c,z.d);
#if WIDTH == 512
    const auto lo=_mm512_setr_epi64(0,1,8,9,2,3,10,11);
    const auto hi=_mm512_setr_epi64(4,5,12,13,6,7,14,15);
    _mm512_storeu_pd(x,_mm512_permutex2var_pd(a,lo,c));
    _mm512_storeu_pd(x+8,_mm512_permutex2var_pd(b,lo,d));
    _mm512_storeu_pd(x+16,_mm512_permutex2var_pd(a,hi,c));
    _mm512_storeu_pd(x+24,_mm512_permutex2var_pd(b,hi,d));
#else
    _mm256_storeu_pd(x,_mm256_permute2f128_pd(a,c,0x20));
    _mm256_storeu_pd(x+4,_mm256_permute2f128_pd(b,d,0x20));
    _mm256_storeu_pd(x+8,_mm256_permute2f128_pd(a,c,0x31));
    _mm256_storeu_pd(x+12,_mm256_permute2f128_pd(b,d,0x31));
#endif
}
static inline Columns soft(Columns z) {
    const Vec m=VEC(max_pd)(VEC(max_pd)(z.a,z.b),VEC(max_pd)(z.c,z.d));
    z={exponential(z.a-m),exponential(z.b-m),exponential(z.c-m),exponential(z.d-m)};
    const Vec inv=VEC(set1_pd)(1.)/((z.a+z.b)+(z.c+z.d));
    return {z.a*inv,z.b*inv,z.c*inv,z.d*inv};
}
static inline Columns norm(Columns z) {
    const Vec q=VEC(set1_pd)(0.25), m=((z.a+z.b)+(z.c+z.d))*q;
    z={z.a-m,z.b-m,z.c-m,z.d-m};
    const Vec s=VEC(fmadd_pd)(z.a,z.a,z.b*z.b)+VEC(fmadd_pd)(z.c,z.c,z.d*z.d);
    const Vec inv=VEC(set1_pd)(1.)/VEC(sqrt_pd)(VEC(fmadd_pd)(s,q,VEC(set1_pd)(1.e-5)));
    return {z.a*inv,z.b*inv,z.c*inv,z.d*inv};
}
// Only the fixed-size benchmark and other multiples of 'lanes' are supported.
template<bool is_soft>
static inline void evaluate(const double* __restrict x,double* __restrict y,int rows,int threads) {
    if(rows<=0 || rows%lanes || threads<1) std::abort();
#pragma omp parallel for num_threads(threads) schedule(static)
    for(int i=0;i<rows;i+=lanes){
        const Columns z=load_cols(x+4*i);
        store_cols(y+4*i,is_soft ? soft(z) : norm(z));
    }
}
void KERNEL(softmax)(const double*x,double*y,int n,int t){evaluate<true>(x,y,n,t);}
void KERNEL(layernorm)(const double*x,double*y,int n,int t){evaluate<false>(x,y,n,t);}
