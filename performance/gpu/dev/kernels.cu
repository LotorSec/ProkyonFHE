// ProkyonFHE Phase 3. Evaluator only. No secret-key input.
// Same functions compile as a CPU functional model or independent CUDA kernels.
#ifdef __CUDACC__
#define VI __device__ __forceinline__
#define K(name,...) extern "C" __global__ void name(unsigned count,__VA_ARGS__){unsigned i=blockIdx.x*blockDim.x+threadIdx.x;if(i>=count)return;
#else
#define VI inline
#define K(name,...) inline void name(unsigned i,__VA_ARGS__){
#endif
using W=unsigned long long;
constexpr unsigned N=16384, P=8, KQ=9;
struct Pair{W v,r;};
struct Info{W q,lo,hi;Pair invN,drop[KQ];};
struct Scalar{Pair k[P];};
VI W hi64(W a,W b){
#ifdef __CUDACC__
    return __umul64hi(a,b);
#else
    return (W)(((unsigned __int128)a*b)>>64);
#endif
}
VI W once(W x,W q){return x>=q ? x-q:x;}
VI W addm(W a,W b,W q){return once(a+b,q);}
VI W subm(W a,W b,W q){return once(a+q-b,q);}
VI W small(W a,const Info&m){return once(a-hi64(a,m.hi)*m.q,m.q);}
VI W fixmul(W a,Pair b,W q){return once(a*b.v-hi64(a,b.r)*q,q);}
VI W timesm(W a,W b,const Info&m){
    W lo=a*b,hi=hi64(a,b);
    W t=lo*m.hi,u=t+hi64(lo,m.lo),v=u+hi*m.lo;
    W quo=hi*m.hi+hi64(lo,m.hi)+(u<t)+hi64(hi,m.lo)+(v<u);
    return once(lo-quo*m.q,m.q);
}
// Storage order for ciphertexts is [tile][component][active prime][coefficient].
K(vr_add,W* out,const W* a,const W* b,const Info* m,int l,int ca,int cb,int sub)
    int j=i/(N*l),t=j/(ca>cb?ca:cb),c=j%(ca>cb?ca:cb);
    int off=i%(N*l);
    W x=c<ca?a[(t*ca+c)*N*l+off]:0;
    W y=c<cb?b[(t*cb+c)*N*l+off]:0;
    W q=m[off/N].q;out[i]=sub?subm(x,y,q):addm(x,y,q);
}
K(vr_scalar,W*out,const W*a,const Info*m,int l,int c,int mode,Scalar k)
    int r=i/N%l;W q=m[r].q,x=a[i];
    if(mode==0)out[i]=((i/N/l)%c==0)?addm(x,k.k[r].v,q):x;
    if(mode==1)out[i]=fixmul(x,k.k[r],q);
    if(mode==2)out[i]=x?q-x:0;
}
K(vr_mul,W*out,const W*a,const W*b,const Info*m,int l,int ca,int cb)
    int width=N*l,j=i/width,t=j/(ca+cb-1),c=j%(ca+cb-1),p=i%width;
    const Info&q=m[p/N]; W v=0;
    for(int h=0;h<ca;h++)if(c>=h && c-h<cb)
        v=addm(v,timesm(a[(t*ca+h)*width+p],b[(t*cb+c-h)*width+p],q),q.q);
    out[i]=v;
}
K(vr_prefix,W*out,const W*a,int from,int to)
    out[i]=a[(i/(N*to))*N*from+i%(N*to)];
}
// A stage covers disjoint pairs. The next launch on this stream is the barrier.
// single>=0 for a fixed modulus, otherwise 'every' consecutive polys per prime.
// The last prime in a key switch is always P, including at lower levels.
K(vr_stage,W*x,const Info*m,const Pair*tw,int shift,int inv,int single,int period,int every,int special)
    int poly=i/(N/2),j=i%(N/2),group=j>>shift,d=1<<shift;
    int r=single>=0?single:(poly/every)%period;
    if(r==special)r=P;
    W q=m[r].q;
    int a=poly*N+j+group*d, b=a+d;
    int base=inv ? N+1-(N>>shift) : (N>>(shift+1));
    Pair w=tw[(r*2+inv)*N+base+group];
    W u=x[a],v=x[b];
    if(inv){
        W sum=addm(u,v,q),diff=fixmul(subm(u,v,q),w,q);
        if(shift==13){sum=fixmul(sum,m[r].invN,q);diff=fixmul(diff,m[r].invN,q);}
        x[a]=sum;x[b]=diff;
    } else {
        v=fixmul(v,w,q);x[a]=addm(u,v,q);x[b]=subm(u,v,q);
    }
}
K(vr_last,W*out,const W*src,int l)
    out[i]=src[(i/N*l+l-1)*N+i%N];
}
K(vr_digits,W*out,const W*src,int l)
    out[i]=src[((i/(N*l))*3+2)*N*l+i%(N*l)];
}
// Lift canonical coefficients of each digit to the destination primes.
K(vr_lift,W*out,const W*coeff,const Info*m,int l)
    int a=i/N,d=a%l,r=a/l%(l+1),tile=a/l/(l+1);
    out[i]=small(coeff[(tile*l+d)*N+i%N],m[r==l?P:r]);
}
K(vr_switch,W*out,const W*raised,const W*ek,const Info*m,int l)
    int a=i/N,r=a%(l+1),c=a/(l+1)%2,tile=a/(l+1)/2,k=r==l?P:r;
    const Info&q=m[k];W sum=0;
    for(int j=0;j<l;j++){
        W x=raised[((tile*(l+1)+r)*l+j)*N+i%N];
        W y=ek[((j*2+c)*KQ+k)*N+i%N];
        sum=addm(sum,timesm(x,y,q),q.q);
    }
    out[i]=sum;
}
// Rounded division for both SEAL rescaling and switching back from the key base.
K(vr_center,W*out,const W*tail,const Info*m,int keep,int drop)
    int j=i/N%keep;W q=m[j].q,d=m[drop].q;
    W u=tail[(i/N/keep)*N+i%N];
    out[i]=u>d/2 ? subm(0,small(d-u,m[j]),q) : small(u,m[j]);
}
K(vr_finish,W*out,const W*src,const W*correction,const W*orig,const Info*m,int keep,int drop)
    int r=i/N%keep;W q=m[r].q;
    int j=i/(keep*N),p=i%(keep*N);
    W a=src[j*(keep+1)*N+p];
    W z=fixmul(subm(a,correction[i],q),m[r].drop[drop],q);
    if(drop==P)z=addm(z,orig[(j/2*3+j%2)*keep*N+p],q);
    out[i]=z;
}
#include "point_kernels.inc"
#include "switch_pair.inc"
#undef K
#undef VI
// Each block processes 1,024 residues of one polynomial. The high pass
// gathers sixteen adjacent columns across the 64 rows. The low pass
// covers four contiguous rows. A launch boundary separates the passes.
#ifdef __CUDACC__
// Fuse coefficient gathering, lifting and centering into the first pass.
// kind=1 last limb, 2 third component, 3 digit lift, 4 center residue.
template<int kind>
__device__ __forceinline__ W gather(const W*src,const Info*m,int poly,int offset,int l,int drop,int r){
    if constexpr(kind==1)return src[(poly*(l+1)+l)*N+offset];
    if constexpr(kind==2)return src[(poly/l*3*l+2*l+poly%l)*N+offset];
    if constexpr(kind==3)return small(src[(poly/l/(drop==-2?l:l+1)*l+poly%l)*N+offset],m[r]);
    if constexpr(kind==4){
        W u=src[poly/l*N+offset],d=m[drop].q;
        return u>d/2 ? subm(0,small(d-u,m[r]),m[r].q) : small(u,m[r]);
    }
    return 0;
}
#if VR_RADIX4
extern "C" { __device__ unsigned prokyon_radix=4; }
// Two adjacent radix-2 stages per register group.  A 256-thread CTA
// processes the same 1,024 coefficients as the 512-thread fallback.
// x and src have aligned polynomial boundaries (16,384 64-bit words).
struct Quad { W a,b,c,d; };

__device__ __forceinline__ Pair read_root(const Pair* ptr) {
    ulonglong2 w=__ldg(reinterpret_cast<const ulonglong2*>(ptr));
    return {w.x,w.y};
}
__device__ __forceinline__ Quad read_four(const W* p) {
    const ulonglong2* v=reinterpret_cast<const ulonglong2*>(p);
    ulonglong2 a=v[0],b=v[1];
    return {a.x,a.y,b.x,b.y};
}
__device__ __forceinline__ void write_four(W* p,Quad x) {
    ulonglong2* v=reinterpret_cast<ulonglong2*>(p);
    v[0]={x.a,x.b};v[1]={x.c,x.d};
}

// All prime moduli in this SEAL profile are below 2^60.  With a < 4q
// the Shoup product below lies in [0,2q).  The congruent representative
// stays bounded between butterflies.  Each pass stores canonical residues.
__device__ __forceinline__ W shoup_loose(W a,Pair b,W q) {
    return a*b.v-hi64(a,b.r)*q;
}
template<bool inv>
__device__ __forceinline__ void butterfly(W& a,W& b,Pair root,W q) {
    W q2=q+q;
    if constexpr(inv){
        W t=shoup_loose(a+q2-b,root,q);
        a=once(a+b,q2);
        b=t;
    }else{
        W u=once(a,q2),v=shoup_loose(b,root,q);
        a=u+v;
        b=u+q2-v;
    }
}
template<bool inv, bool high>
__device__ __forceinline__ W canonical(W x,W q,const Info *m,int r) {
    if constexpr(inv&&high)return fixmul(x,m[r].invN,q);
    if constexpr(!inv)x=once(x,q+q);
    return once(x,q);
}
// Permute the bank mapping for the stride-4 stage.  Inputs and outputs
// of each thread always occupy the same four addresses within one round.
__device__ __forceinline__ int permute4(int a) { return a^((a>>2)&12); }

template<bool high,bool inv,int kind=0>
__device__ __forceinline__ void pass1024(W*x,const Info*m,const Pair*tw,int single,int period,int every,int special,const W*src=nullptr,int l=0,int drop=0,W*dst=nullptr,const W*original=nullptr){
    __shared__ __align__(16) W scratch[1024];
    int poly=blockIdx.x/16,part=blockIdx.x%16,t=threadIdx.x;
    int r=single>=0?single:(poly/every)%period;
    if(r==special || (special==-2 && r==poly%every)) r=P;
    W q=m[r].q;
    const Pair *roots=tw+(r*2+int(inv))*N;
    constexpr int rounds=high?3:4;
#pragma unroll
    for(int z=0;z<rounds;++z){
        int shift=(high?8:0)+2*(inv?z:rounds-z-1);
        int local=high?shift-4:shift;
        int d=1<<local;
        int group=high?(t>>local):((part*256+t)>>local);
        int a=t+3*((t>>local)<<local);
        int base0=inv ? N+1-(N>>(shift+1)) : (N>>(shift+2));
        int base1=inv ? N+1-(N>>shift)     : (N>>(shift+1));
        Pair first=read_root(roots+base0+group);
        Pair left=read_root(roots+base1+2*group);
        Pair right=read_root(roots+base1+2*group+1);
        Quad v;
        if(z==0){
            if constexpr(inv && !high){
                int j=poly;
                if constexpr(kind==1)j=poly*(l+1)+l;
                if constexpr(kind==2)j=poly/l*3*l+2*l+poly%l;
                v=read_four((kind?src:x)+j*N+part*1024+a);
            }else{
                int pos=high ? part*16+(a&15)+(a>>4)*256 : part*1024+a;
                int step=high ? d*16:d;
                if constexpr(!kind||kind==5){
                    const W* p=x+poly*N+pos;
                    v={p[0],p[step],p[2*step],p[3*step]};
                }else{
                    v={gather<kind>(src,m,poly,pos,l,drop,r),
                       gather<kind>(src,m,poly,pos+step,l,drop,r),
                       gather<kind>(src,m,poly,pos+2*step,l,drop,r),
                       gather<kind>(src,m,poly,pos+3*step,l,drop,r)};
                }
            }
        }else if(d==1){
            v=read_four(scratch+permute4(a));
        }else{
            v={scratch[permute4(a)],scratch[permute4(a+d)],
               scratch[permute4(a+2*d)],scratch[permute4(a+3*d)]};
        }
        if constexpr(inv){
            butterfly<true>(v.a,v.b,left,q);
            butterfly<true>(v.c,v.d,right,q);
            butterfly<true>(v.a,v.c,first,q);
            butterfly<true>(v.b,v.d,first,q);
        }else{
            butterfly<false>(v.a,v.c,first,q);
            butterfly<false>(v.b,v.d,first,q);
            butterfly<false>(v.a,v.b,left,q);
            butterfly<false>(v.c,v.d,right,q);
        }
        if(z==rounds-1){
            v={canonical<inv,high>(v.a,q,m,r),canonical<inv,high>(v.b,q,m,r),
               canonical<inv,high>(v.c,q,m,r),canonical<inv,high>(v.d,q,m,r)};
            if constexpr(!high && !inv){
                const unsigned j=poly*N+part*1024+a;
                if constexpr(kind==5){
                    const unsigned c=poly/l;
                    const Pair scale=m[r].drop[drop];
                    Quad b=read_four(src+j+c*N);
                    v={fixmul(subm(b.a,v.a,q),scale,q),fixmul(subm(b.b,v.b,q),scale,q),
                       fixmul(subm(b.c,v.c,q),scale,q),fixmul(subm(b.d,v.d,q),scale,q)};
                    if(drop==P){
                        Quad h=read_four(original+j+(c/2)*l*N);
                        v={addm(v.a,h.a,q),addm(v.b,h.b,q),addm(v.c,h.c,q),addm(v.d,h.d,q)};
                    }
                    write_four(dst+j,v);
                }else write_four(x+j,v);
            }else{
                int pos=high ? part*16+(a&15)+(a>>4)*256 : part*1024+a;
                int step=high ? d*16:d;
                W* p=x+poly*N+pos;
                p[0]=v.a;p[step]=v.b;p[2*step]=v.c;p[3*step]=v.d;
            }
        }else{
            if(d==1)write_four(scratch+permute4(a),v);
            else{
                scratch[permute4(a)]=v.a;scratch[permute4(a+d)]=v.b;
                scratch[permute4(a+2*d)]=v.c;scratch[permute4(a+3*d)]=v.d;
            }
            __syncthreads();
        }
    }
}
#else
template<bool high,bool inv,int kind=0>
__device__ __forceinline__ void pass1024(W*x,const Info*m,const Pair*tw,int single,int period,int every,int special,const W*src=nullptr,int l=0,int drop=0){
    __shared__ W scratch[1024];
    int poly=blockIdx.x/16,part=blockIdx.x%16,t=threadIdx.x;
    int r=single>=0?single:(poly/every)%period;
    if(r==special || (special==-2 && r==poly%every)) r=P;
    W q=m[r].q;
    const Pair *roots=tw+(r*2+int(inv))*N;
    const int first=high?(part*16+(t&15)+(t>>4)*256):part*1024+t;
    const int delta=high?8192:512;
    W *p=x+poly*N+first;
    if constexpr(kind==0){scratch[t]=*p;scratch[t+512]=p[delta];}
    else {
        scratch[t]=gather<kind>(src,m,poly,first,l,drop,r);
        scratch[t+512]=gather<kind>(src,m,poly,first+delta,l,drop,r);
    }
    __syncthreads();
    constexpr int rounds=high?6:8;
#pragma unroll
    for(int z=0;z<rounds;++z){
        int shift=(high?8:0)+(inv?z:rounds-z-1);
        int local=high?shift-4:shift;
        int group=high?(t>>local):((part*512+t)>>local);
        int a=t+((t>>local)<<local),b=a+(1<<local);
        int base=inv?N+1-(N>>shift):(N>>(shift+1));
        Pair w=roots[base+group];
        W u=scratch[a],v=scratch[b];
        if(inv){
            W sum=addm(u,v,q),diff=fixmul(subm(u,v,q),w,q);
            if(shift==13){sum=fixmul(sum,m[r].invN,q);diff=fixmul(diff,m[r].invN,q);}
            scratch[a]=sum;scratch[b]=diff;
        }else{
            v=fixmul(v,w,q);scratch[a]=addm(u,v,q);scratch[b]=subm(u,v,q);
        }
        __syncthreads();
    }
    *p=scratch[t];p[delta]=scratch[t+512];
}
#endif
#if VR_RADIX4
extern "C" __global__ void vr_fend(unsigned count,W*x,const Info*m,const Pair*tw,int l,int drop,const W*src,W*dst,const W*original){
    pass1024<false,false,5>(x,m,tw,-1,l,1,-1,src,l,drop,dst,original);
}
#endif
#define PASS(name,high,inv) extern "C" __global__ void name(unsigned count,W*x,const Info*m,const Pair*tw,int single,int period,int every,int special){pass1024<high,inv>(x,m,tw,single,period,every,special);}
PASS(vr_flo,false,false)
PASS(vr_fhi,true,false)
PASS(vr_ilo,false,true)
PASS(vr_ihi,true,true)
#undef PASS
#define GATHER(name,high,inv,kind) extern "C" __global__ void name(unsigned count,W*x,const Info*m,const Pair*tw,int single,int period,int every,int special,const W*src,int l,int drop){pass1024<high,inv,kind>(x,m,tw,single,period,every,special,src,l,drop);}
GATHER(vr_g1,false,true,1)
GATHER(vr_g2,false,true,2)
GATHER(vr_g3,true,false,3)
GATHER(vr_g4,true,false,4)
#undef GATHER
#else
inline void vr_fend(unsigned,W*,const Info*,const Pair*,int,int,const W*,W*,const W*){}
#define STUB(name) inline void name(unsigned,W*,const Info*,const Pair*,int,int,int,int){}
STUB(vr_g1) STUB(vr_g2) STUB(vr_g3) STUB(vr_g4)
STUB(vr_flo) STUB(vr_fhi) STUB(vr_ilo) STUB(vr_ihi)
#undef STUB
#endif
