// Fused SEAL BGV wide selector at level one, two data primes, NTT form.
// Only public moduli and the three ciphertexts enter this function.
using Word = unsigned long long;
constexpr int Slots=4096, Limbs=2*Slots, In=6*Limbs, Out=3*Limbs;
struct Prime { Word q,lo,hi; };
#ifdef __CUDACC__
#define DEV __device__ __forceinline__
#else
#define DEV inline
#endif
DEV Word upper(Word a,Word b){
#ifdef __CUDACC__
    return __umul64hi(a,b);
#else
    return Word((static_cast<unsigned __int128>(a)*b)>>64);
#endif
}
DEV Word canonical(Word a,Word q){return a>=q?a-q:a;}
DEV Word multiply(Word a,Word b,Prime p){
    Word l=a*b,h=upper(a,b);
    Word v=l*p.hi,w=v+upper(l,p.lo),z=w+h*p.lo;
    Word quotient=h*p.hi+upper(l,p.hi)+(w<v)+upper(h,p.lo)+(z<w);
    return canonical(l-quotient*p.q,p.q);
}
DEV void select_lane(const Word* a,Word* o,Prime lo,Prime hi,int i){
    Prime p=i<Slots?lo:hi;
    Word b0=a[2*Limbs+i],b1=a[3*Limbs+i],f0=a[4*Limbs+i],f1=a[5*Limbs+i];
    Word d0=canonical(a[i]+p.q-b0,p.q),d1=canonical(a[Limbs+i]+p.q-b1,p.q);
    o[i]=canonical(b0+multiply(d0,f0,p),p.q);
    Word cross=canonical(multiply(d0,f1,p)+multiply(d1,f0,p),p.q);
    o[Limbs+i]=canonical(b1+cross,p.q);
    o[2*Limbs+i]=multiply(d1,f1,p);
}
#ifdef __CUDACC__
extern "C" __global__ void pg7_select(const Word* a,Word* o,Prime lo,Prime hi){
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    select_lane(a,o,lo,hi,i);
}
#endif
#undef DEV
#ifdef __CUDACC__
extern "C" __global__ void pg7_batch(const Word* a,Word* o,Prime lo,Prime hi){
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    select_lane(a+blockIdx.y*In,o+blockIdx.y*Out,lo,hi,i);
}
#endif
