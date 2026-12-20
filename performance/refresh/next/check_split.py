"""Run the actual split kernel body with host arithmetic and mock CUDA indices."""
import os
from pathlib import Path
import subprocess
import tempfile
from split import KERNEL

PRELUDE = r"""
#include <cstdint>
#include <iostream>
#include <random>
#include <type_traits>
#include <vector>
using Wide = unsigned __int128;
template<class T> using make_signed_t = std::make_signed_t<T>;
template<class T,int n> struct OutputPtrList { T *ptrs_[n]; };
template<class T,int n> struct InputPtrList { const T *ptrs_[n]; };
struct Dim {int x;};
Dim blockIdx, blockDim{256}, threadIdx;
constexpr int cm_log_degree(){return 16;}
namespace basic {
template<class T> T StreamingLoad(const T*p){return *p;}
template<class T> T StreamingLoadConst(const T*p){return *p;}
template<class T> T Add(T a,T b,T q){T s=a+b;return s>=q?s-q:s;}
template<class T> T Sub(T a,T b,T q){return a>=b?a-b:a+q-b;}
template<class T> T MultMontgomery(T a,T b,T q,make_signed_t<T> inv){
    // Signed Montgomery reduction, expressed with a wider host integer.
    using S=make_signed_t<T>;
    Wide z=Wide(a)*b;
    S t=S(T(z)*T(inv));
    __int128 m=(__int128(z)-__int128(t)*q)>> (8*sizeof(T));
    return T(m<0?m+q:m);
}
}
"""
TEST = r"""
template<class W> int run(){
    using S=make_signed_t<W>;
    constexpr int n=1<<cm_log_degree(), size=n*2;
    W p[2]={65537, W(sizeof(W)==4?2013265921ULL:4179340454199820289ULL)};
    W psi[2]={65281,W(sizeof(W)==4?1728404513ULL:3360066027580426122ULL)};
    S inv[2];
    std::vector<W> unit(size),main(2*size),imag(2*size),real(2*size);
    for(int k=0;k<2;++k){
        W q=p[k], m=1;
        for(int j=0;j<6;j++)m*=W(2)-q*m;
        inv[k]=S(m);
        if(W(m*q)!=1 || Wide(psi[k])*psi[k]%q!=q-1)return 2;
        unit[k*n]=W((Wide(psi[k])<<(8*sizeof(W)))%q);
    }
    std::mt19937_64 gen(981011);
    for(int j=0;j<size*2;++j){
        W q=p[j/n%2];
        main[j]=j%5 ? W(gen()%q):0;
        imag[j]=j%7 ? W(gen()%q):q-1;
    }
    const auto conj=imag;
    for(int i=0;i<size;++i){
        blockIdx.x=i/blockDim.x;threadIdx.x=i%blockDim.x;
        kernel::ProkyonSplit<W>({{real.data(),real.data()+size}},
               {{imag.data(),imag.data()+size}},{{main.data(),main.data()+size}},p,inv,unit.data());
    }
    for(int j=0;j<size*2;++j){
        int k=j/n%2;
        W q=p[k],x=main[j],y=conj[j],root=(j&(n/2))?q-psi[k]:psi[k];
        if(real[j]!=(x+y)%q || imag[j]!=Wide((y+q-x)%q)*root%q)return 1;
    }
    std::cout<<sizeof(W)*8<<"-bit host model passed "<<2*size<<" residue pairs\n";
    return 0;
}
int main(){return run<uint32_t>() || run<uint64_t>();}
"""
if __name__ == "__main__":
    body = KERNEL.split("} // namespace kernel")[0].replace("__global__", "") + "}\n"
    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / "split-test"
        subprocess.run([os.getenv("CXX", "c++"), "-O2", "-std=c++17", "-x", "c++",
                        "-", "-o", exe], input=PRELUDE + body + TEST, text=True, check=True)
        subprocess.run([exe], check=True)
