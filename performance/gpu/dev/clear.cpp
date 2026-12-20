// g++ -std=c++17 -O3 -march=native -fopenmp clear.cpp -o clear
// Matched one-worker, one-slot/lane service for 4096 unsigned 16-bit decisions.
// Timed fresh inputs follow active.cpp exactly. Prepared inputs repeat its
// first 128 timed requests per lane, with distinct warmup requests.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <immintrin.h>
#include <iostream>
#include <new>
#include <omp.h>
#include <random>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
using namespace std;
using Stamp=chrono::steady_clock;
constexpr int Slots=4096,maxlanes=32,warm=6,bank=128;
void need(bool v){if(!v)throw runtime_error("plaintext service check failed");}
struct alignas(64) Input{
    uint16_t left[Slots],right[Slots];
    uint8_t flag[Slots];
    void generate(mt19937_64 &rng){
        for(int i=0;i<Slots;i++){
            left[i]=rng()&65535;right[i]=rng()&65535;flag[i]=rng()&1;
        }
    }
};
struct alignas(64) Slot{
    alignas(64) atomic<int> state{0};
    alignas(64) Input input;
    alignas(64) uint16_t output[Slots];
};
struct Bus{atomic<int> ready{0};Slot slots[maxlanes];};
static_assert(atomic<int>::is_always_lock_free&&sizeof(Input)==5*Slots);
void service(Bus *bus,int lanes,int rounds){
    bus->ready.store(1);
    int todo=lanes*rounds;
    while(todo){
        bool found=false;
        for(int i=0;i<lanes;i++){
            auto &s=bus->slots[i];
            if(s.state.load(memory_order_acquire)!=1)continue;
            const auto &x=s.input;
#pragma omp simd
            for(int j=0;j<Slots;j++){
                uint16_t mask=uint16_t(0u-x.flag[j]);
                s.output[j]=x.right[j]^((x.left[j]^x.right[j])&mask);
            }
            s.state.store(2,memory_order_release);
            --todo;found=true;
        }
        if(!found)_mm_pause();
    }
}
struct Stats{double sec,p50,p95;};
Stats run(Bus* bus,int lanes,int reps,bool prepared){
    vector<double> timings(lanes*reps);
    Stamp::time_point begin,end;
#pragma omp parallel num_threads(lanes)
    {
        int lane=omp_get_thread_num();need(omp_get_num_threads()==lanes);
        auto &slot=bus->slots[lane];
        mt19937_64 rng(20261220+lane);
        vector<Input> data(prepared?bank+warm:1);
        if(prepared)for(auto &x:data)x.generate(rng);
        for(int k=-warm;k<reps;k++){
            if(k==0){
#pragma omp barrier
#pragma omp single
                begin=Stamp::now();
            }
            auto start=Stamp::now();
            auto &x=data[prepared?(warm+k%bank):0];
            if(!prepared)x.generate(rng);
            memcpy(&slot.input,&x,sizeof x);
            slot.state.store(1,memory_order_release);
            while(slot.state.load(memory_order_acquire)!=2)_mm_pause();
            // The local private input is independent of the worker's copy.
            unsigned wrong=0;
#pragma omp simd reduction(|:wrong)
            for(int j=0;j<Slots;j++)
                wrong|=unsigned(slot.output[j]^(x.flag[j]?x.left[j]:x.right[j]));
            need(!wrong);
            if(k>=0)timings[lane*reps+k]=chrono::duration<double,micro>(Stamp::now()-start).count();
        }
#pragma omp barrier
#pragma omp single
        end=Stamp::now();
    }
    sort(timings.begin(),timings.end());
    return {chrono::duration<double>(end-begin).count(),timings[timings.size()/2],timings[(timings.size()*95+99)/100-1]};
}
int main(int argc,char**argv)try{
    need(argc==3);
    int lanes=stoi(argv[1]),reps=stoi(argv[2]);need(lanes>=1&&lanes<=maxlanes&&reps>=4&&reps<=4096);
    void* map=mmap(nullptr,sizeof(Bus),PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_SHARED,-1,0);
    need(map!=MAP_FAILED);auto bus=new(map)Bus;
    pid_t pid=fork();need(pid>=0);
    if(!pid){alarm(120);service(bus,lanes,2*(warm+reps));_exit(0);}
    alarm(120);while(!bus->ready.load())usleep(1000);
    omp_set_dynamic(0);
    auto fresh=run(bus,lanes,reps,false);
    auto prepared=run(bus,lanes,reps,true);
    int status=0;need(waitpid(pid,&status,0)==pid&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
    alarm(0);munmap(map,sizeof(Bus));
    auto report=[&](const char *name,const Stats& s){
        cout<<",\""<<name<<"\":{\"seconds\":"<<s.sec<<",\"selections\":"<<1LL*lanes*reps*Slots
            <<",\"slots_per_second\":"<<lanes*reps*double(Slots)/s.sec
            <<",\"p50_us\":"<<s.p50<<",\"p95_us\":"<<s.p95<<",\"passed\":true}";
    };
    cout<<setprecision(12)<<"{\"lanes\":"<<lanes<<",\"per_lane\":"<<reps<<",\"warmups_per_lane\":"<<warm
        <<",\"prepared_packs_per_lane\":"<<bank<<",\"input_bytes\":"<<sizeof(Input)<<",\"output_bytes\":"<<2*Slots;
    report("generated",fresh);report("prepared",prepared);cout<<",\"passed\":true}"<<endl;return 0;
}catch(const exception& e){cerr<<e.what()<<endl;return 1;}
