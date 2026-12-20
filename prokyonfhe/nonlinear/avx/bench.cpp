// This driver records every measured pair, including synchronization and dispatch.
#include <omp.h>
#include <sched.h>
#include <array>
#include <cmath>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <string>
#include <limits>
#include "alternate.hpp"

#define OP(n) void n(const double*,double*,int,int)
OP(avx2_softmax); OP(avx2_layernorm); OP(avx512_softmax); OP(avx512_layernorm);
using Kernel = void (*)(const double*,double*,int,int);
struct Method {const char* label; Kernel ops[2];};
constexpr Method variants[]={
    {"avx2",{avx2_softmax,avx2_layernorm}},
    {"avx512",{avx512_softmax,avx512_layernorm}},
    {"bounded",{alt_softmax,alt_layernorm}}
};
constexpr int rows=32768, size=rows*4, bytes=size*sizeof(double);
using Buffer=std::vector<double>;
using Time=std::chrono::steady_clock;
struct Sample {int slot,block,rep,reverse; long long soft_ns,norm_ns;};
void require(bool ok,const char *m) {if(!ok)throw std::runtime_error(m);}
void save(const std::string& path,const Buffer& y) {
    std::ofstream f(path,std::ios::binary);
    f.write(reinterpret_cast<const char*>(y.data()),bytes);
    f.close();
    require(f.good(),"write output");
}
int main(int argc,char **argv) try {
    require(argc==5,"usage: bench input output_directory threads order");
    const int threads=std::stoi(argv[3]),order=std::stoi(argv[4]);
    require((threads==8 || threads==1) && order>=0 && order<12,"threads/order");
    const std::string dest=std::string(argv[2])+"/";
    Buffer x(size),y[2]={Buffer(size),Buffer(size)};
    std::ifstream stream(argv[1],std::ios::binary);
    stream.read(reinterpret_cast<char*>(x.data()),bytes);
    require(stream.good() && stream.peek()==EOF,"input length");
    for(double d:x)require(std::isfinite(d) && std::abs(d)<=1.0,"invalid fixture");
    omp_set_dynamic(0);
    int observed=0;
    std::vector<int> cpu(threads,-1);
#pragma omp parallel num_threads(threads)
    {
#pragma omp single
        observed=omp_get_num_threads();
        cpu[omp_get_thread_num()]=sched_getcpu();
    }
    require(observed==threads,"team size");
    for(int i=0;i<threads;++i){
        require(cpu[i]==i,"unexpected CPU assignment");
        std::cout<<cpu[i]<<' ';
    }
    std::cout<<'\n';
    std::vector<Sample> samples;
    samples.reserve(3*6*32);
    for(int j=0;j<3;j++) {
        const int id=(order%3+(order/3%2?2:1)*j)%3;
        const auto &m=variants[id];
        Buffer expected[2];
        for(int op=0;op<2;op++){
            std::fill(y[op].begin(),y[op].end(),std::numeric_limits<double>::quiet_NaN());
            m.ops[op](x.data(),y[op].data(),rows,threads);
            for(auto v:y[op])require(std::isfinite(v),"unwritten or nonfinite output");
            expected[op]=y[op];
        }
        // Alternate the leading operation by block and keep both outputs alive.
        // The untimed block primes the worker threads, code and buffers.
        for(int block=-1;block<6;++block) {
            const int rev=(order/6+block+2)%2;
            for(int rep=0;rep<32;++rep) {
                const auto start=Time::now();
                m.ops[rev](x.data(),y[rev].data(),rows,threads);
                asm volatile("" ::: "memory");
                const auto middle=Time::now();
                m.ops[1-rev](x.data(),y[1-rev].data(),rows,threads);
                asm volatile("" ::: "memory");
                const auto end=Time::now();
                const auto a=std::chrono::duration_cast<std::chrono::nanoseconds>(middle-start).count();
                const auto b=std::chrono::duration_cast<std::chrono::nanoseconds>(end-middle).count();
                require(a>0 && b>0,"nonpositive time");
                if(block>=0)samples.push_back({id,block,rep,rev,rev?b:a,rev?a:b});
            }
            for(int op=0;op<2;op++)
                require(std::memcmp(expected[op].data(),y[op].data(),bytes)==0,"repeat mismatch");
        }
        save(dest+m.label+"-softmax",y[0]);
        save(dest+m.label+"-layernorm",y[1]);
    }
    std::ofstream out(dest+"timing.csv");
    out<<"method,block,rep,norm_first,softmax_ns,layernorm_ns\n";
    for(const auto &s:samples)
        out<<variants[s.slot].label<<','<<s.block<<','<<s.rep<<','<<s.reverse<<','<<s.soft_ns<<','<<s.norm_ns<<'\n';
    out.close();
    require(out.good(),"write timing");
    return 0;
} catch (const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
