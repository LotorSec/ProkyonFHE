// Standalone GPU identity check for ProkyonFHE's two exact uint32_t fast paths.
#include <cuda_runtime.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { cudaError_t e=(x); if(e!=cudaSuccess){std::fprintf(stderr, "%s\n",cudaGetErrorString(e));std::exit(2);} } while(0)
__global__ void test(unsigned *err){
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    uint32_t q = (i * 329106149u + 104729u) & 0x7fffffff;
    q |= 1u;
    uint32_t x = (i*2654435761u+97u)%q;
    uint32_t a[8]={0u, q-1, q, q+x, x, 2*q-1, 1, 2*q-2};
    unsigned mismatch=0;
    for(unsigned j=0;j<8;j++){
        const unsigned sum=a[j];
        const unsigned expect=sum>=q ? sum-q : sum;
        const unsigned normal=__viaddmin_u32(sum,0u-q,sum);
        // sum-q in [-q,q), expected corrected value identical.
        const unsigned u=sum-q;
        const unsigned fixed=__viaddmin_u32(u,q,u);
        if(expect!=normal || expect!=fixed)mismatch++;
    }
    if(mismatch)atomicAdd(err,mismatch);
}
int main(){
    unsigned *d=nullptr, count=0;
    CHECK(cudaMalloc(&d,sizeof(unsigned)));
    CHECK(cudaMemset(d,0,sizeof(unsigned)));
    test<<<65536,256>>>(d);
    CHECK(cudaGetLastError());
    CHECK(cudaMemcpy(&count,d,sizeof(unsigned),cudaMemcpyDeviceToHost));
    CHECK(cudaFree(d));
    std::printf("DPX5 tested=%u pairs mismatches=%u\n",65536u*256u*8u,count);
    return count!=0;
}
