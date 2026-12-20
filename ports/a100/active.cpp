// A single public GPU worker starts before the owner creates a secret key.
// One bounded shared-memory slot per owner lane. No variable-length messages.
#include <atomic>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <omp.h>
#include <immintrin.h>
#define main isolated_worker_microbenchmark
#include "pg7.cpp"
#undef main
constexpr int maxlanes=32;
struct alignas(64) Slot{
    alignas(64) atomic<int> state{0};
    alignas(64) Word input[In],output[Out];
};
struct Bus{
    atomic<int> ready{0};
    Slot slots[maxlanes];
};
static_assert(atomic<int>::is_always_lock_free);
#ifdef VR_CUDA
void serve(Bus *bus,int lanes,Prime lo,Prime hi,int rounds){
    Selector s(lo,hi);
    ck(cuMemFreeHost(s.input));ck(cuMemFreeHost(s.output));ck(cuMemFree(s.x));ck(cuMemFree(s.y));
    ck(cuMemAllocHost((void**)&s.input,lanes*ni));ck(cuMemAllocHost((void**)&s.output,lanes*no));
    ck(cuMemAlloc(&s.x,lanes*ni));ck(cuMemAlloc(&s.y,lanes*no));
    ck(cuModuleGetFunction(&s.fn,s.mod,"pg7_batch"));
    bus->ready.store(1);
    int todo=lanes*rounds;
    int list[maxlanes];
    while(todo){
        int n=0;
        for(int i=0;i<lanes;i++){
            auto &slot=bus->slots[i];
            if(slot.state.load(memory_order_acquire)==1){
                list[n]=i;
                memcpy(s.input+n*In,slot.input,ni);
                ++n;
            }
        }
        if(!n){_mm_pause();continue;}
        ck(cuMemcpyHtoDAsync(s.x,s.input,n*ni,s.stream));
        void *args[]={&s.x,&s.y,&s.a,&s.b};
        ck(cuLaunchKernel(s.fn,Limbs/128,n,1,128,1,1,0,s.stream,args,nullptr));
        ck(cuMemcpyDtoHAsync(s.output,s.y,n*no,s.stream));s.sync();
        for(int j=0;j<n;++j){
            auto& slot=bus->slots[list[j]];
            memcpy(slot.output,s.output+j*Out,no);
            slot.state.store(2,memory_order_release);
        }
        todo-=n;
    }
}
#endif
#include "control.inc"
int main(int argc,char**argv)try{
    need(argc==3);
    const char* mode=getenv("VR_CPU_WORKER");
    if(mode && strcmp(mode,"0") && strcmp(mode,"1"))
        throw runtime_error("VR_CPU_WORKER must be 0 for GPU or 1 for CPU");
    const bool use_cpu=mode && !strcmp(mode,"1");
#ifndef VR_CUDA
    if(!use_cpu)
        throw runtime_error("CPU-only build requires VR_CPU_WORKER=1");
#endif
    int lanes=stoi(argv[1]),reps=stoi(argv[2]);need(lanes>=1&&lanes<=maxlanes&&reps>=4&&reps<=4096);
    constexpr int warm=6;
    void* map=mmap(nullptr,sizeof(Bus),PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_SHARED,-1,0);
    need(map!=MAP_FAILED);auto bus=new(map)Bus;
    EncryptionParameters p(scheme_type::bgv);p.set_poly_modulus_degree(Slots);
    p.set_coeff_modulus(CoeffModulus::BFVDefault(Slots,sec_level_type::tc128));p.set_plain_modulus(65537);
    SEALContext ctx(p,true,sec_level_type::tc128);need(ctx.parameters_set());
    auto &mods=ctx.first_context_data()->parms().coeff_modulus();need(mods.size()==2);
    auto prime=[&](int i){auto &q=mods[i];return Prime{q.value(),q.const_ratio()[0],q.const_ratio()[1]};};
    pid_t pid=fork();need(pid>=0);
    if(!pid){
        try{
            alarm(120);
#ifdef VR_CUDA
            if (!use_cpu) serve(bus,lanes,prime(0),prime(1),warm+reps);
            else
#endif
                serveCPU(bus,lanes,ctx,warm+reps);
            _exit(0);
        }catch(const exception& e){cerr<<e.what()<<endl;bus->ready.store(-1);_exit(1);}
    }
    alarm(120);
    while(!bus->ready.load())usleep(1000);
    need(bus->ready.load()==1);
    KeyGenerator kg(ctx);PublicKey pk;kg.create_public_key(pk);
    vector<double> timings(lanes*reps);
    Stamp::time_point begin,end;
    omp_set_dynamic(0);
#pragma omp parallel num_threads(lanes)
    {
        int lane=omp_get_thread_num();need(omp_get_num_threads()==lanes);
        auto &slot=bus->slots[lane];
        mt19937_64 rng(20261220+lane);
        auto pool=MemoryPoolHandle::ThreadLocal();
        Encryptor enc(ctx,pk);Decryptor dec(ctx,kg.secret_key());BatchEncoder codec(ctx);Evaluator ev(ctx);
        Ciphertext a(pool),b(pool),f(pool),ref(pool);
        array<Ciphertext*,3> c={&a,&b,&f};Plaintext pt(pool);
        vector<uint64_t> values(Slots),raw[3];for(auto& v:raw)v.resize(Slots);
        for(int k=-warm;k<reps;++k){
            if(k==0){
#pragma omp barrier
#pragma omp single
                begin=Stamp::now();
            }
            auto start=Stamp::now();
            for(int i=0;i<Slots;i++){
                raw[0][i]=rng()&65535;raw[1][i]=rng()&65535;raw[2][i]=rng()&1;
            }
            for(int j=0;j<3;j++){
                codec.encode(raw[j],pt);enc.encrypt(pt,*c[j],pool);
                need(c[j]->size()==2&&c[j]->is_ntt_form()&&c[j]->parms_id()==ctx.first_parms_id()&&c[j]->correction_factor()==1);
                memcpy(slot.input+j*2*Limbs,c[j]->data(),ni/3);
            }
            slot.state.store(1,memory_order_release);
            ev.sub(a,b,ref);ev.multiply_inplace(ref,f,pool);ev.add_inplace(ref,b);
            while(slot.state.load(memory_order_acquire)!=2){_mm_pause();need(bus->ready.load()!=-1);}
            need(ref.size()==3&&ref.correction_factor()==1&&!memcmp(slot.output,ref.data(),no));
            dec.decrypt(ref,pt);codec.decode(pt,values,pool);
            for(int i=0;i<Slots;i++)need(values[i]==raw[1-raw[2][i]][i]);
            if(k>=0)timings[lane*reps+k]=us(start);
        }
#pragma omp barrier
#pragma omp single
        end=Stamp::now();
    }
    int status=0;need(waitpid(pid,&status,0)==pid&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
    alarm(0);munmap(map,sizeof(Bus));
    double sec=chrono::duration<double>(end-begin).count();
    sort(timings.begin(),timings.end());
    cout<<setprecision(12)<<"{\"backend\":\""<<(use_cpu?"cpu":"gpu")<<"\",\"lanes\":"<<lanes<<",\"per_lane\":"<<reps<<",\"warmups_per_lane\":"<<warm
        <<",\"seconds\":"<<sec<<",\"selections\":"<<1LL*lanes*reps*Slots
        <<",\"slots_per_second\":"<<lanes*reps*double(Slots)/sec
        <<",\"p50_us\":"<<timings[timings.size()/2]<<",\"p95_us\":"<<timings[(timings.size()*95+99)/100-1]
        <<",\"passed\":true}"<<endl;return 0;
}catch(const exception& e){cerr<<e.what()<<endl;return 1;}
