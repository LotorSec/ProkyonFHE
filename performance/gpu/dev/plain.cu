// Native FP64 reference. One thread handles one row of four column-major features.
// Inputs and both outputs remain on the GPU throughout each timed region.
#ifndef __CUDACC_RTC__
#include <cuda_runtime.h>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <vector>
#endif
constexpr int rows=32768, length=rows*4;
extern "C" __global__ void plain_pair(const double* __restrict__ src,double* __restrict__ dst) {
    const int i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=rows)return;
    double a=src[i],b=src[rows+i],c=src[2*rows+i],d=src[3*rows+i];
    double hi=fmax(fmax(a,b),fmax(c,d));
    double e=exp(a-hi),f=exp(b-hi),g=exp(c-hi),h=exp(d-hi);
    double inv=1./((e+f)+(g+h));
    double mu=.25*((a+b)+(c+d));
    a-=mu;b-=mu;c-=mu;d-=mu;
    double rs=1./sqrt(.25*((a*a+b*b)+(c*c+d*d))+1e-5);
    dst[i]=e*inv;dst[rows+i]=f*inv;dst[2*rows+i]=g*inv;dst[3*rows+i]=h*inv;
    dst[length+i]=a*rs;dst[length+rows+i]=b*rs;
    dst[length+2*rows+i]=c*rs;dst[length+3*rows+i]=d*rs;
}
#ifndef __CUDACC_RTC__
static void ck(cudaError_t v){
    if(v!=cudaSuccess){fprintf(stderr,"%s\n",cudaGetErrorString(v));exit(2);}
}
int main(){
    constexpr int ring=32, groups=11, n=256, reps=51;
    constexpr size_t bytes=length*sizeof(double);
    std::vector<double> h(2*length);
    if(fread(h.data(),bytes,1,stdin)!=1)return 3;
    double *x,*y;
    ck(cudaMalloc(&x,ring*bytes));ck(cudaMalloc(&y,2*ring*bytes));
    for(int i=0;i<ring;i++)ck(cudaMemcpy(x+i*length,h.data(),bytes,cudaMemcpyHostToDevice));
    cudaStream_t s;ck(cudaStreamCreateWithFlags(&s,cudaStreamNonBlocking));
    cudaEvent_t start,end;ck(cudaEventCreate(&start));ck(cudaEventCreate(&end));
    auto launch=[&](int idx){plain_pair<<<rows/128,128,0,s>>>(x+idx*length,y+idx*2*length);};
    for(int i=0;i<4096;i++)launch(i%ring);
    ck(cudaGetLastError());ck(cudaStreamSynchronize(s));
    for(int group=0;group<groups;group++){
        for(int count:{1,ring}){
            ck(cudaEventRecord(start,s));
            for(int i=0;i<n;i++)launch(i%count);
            ck(cudaEventRecord(end,s));ck(cudaEventSynchronize(end));
            float ms=0;ck(cudaEventElapsedTime(&ms,start,end));
            printf("%.6f ",1000.*ms/n);
        }
        double times[reps];
        for(auto& t:times){
            auto begin=std::chrono::steady_clock::now();
            launch(0);ck(cudaStreamSynchronize(s));
            t=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
        }
        std::sort(times,times+reps);
        printf("%.6f\n",times[reps/2]);
    }
    ck(cudaGetLastError());
    ck(cudaMemcpy(h.data(),y,2*bytes,cudaMemcpyDeviceToHost));
    if(fwrite(h.data(),2*bytes,1,stdout)!=1)return 4;
    ck(cudaEventDestroy(start));ck(cudaEventDestroy(end));ck(cudaStreamDestroy(s));
    ck(cudaFree(y));ck(cudaFree(x));
}
#endif
