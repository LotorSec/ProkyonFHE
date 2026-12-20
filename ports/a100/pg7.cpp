#include <seal/seal.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <iomanip>
#include <random>
#include <stdexcept>
#include <vector>
#include "pg7.cu"
#ifdef VR_CUDA
#include <cuda.h>
void ck(CUresult r){if(r!=CUDA_SUCCESS){const char *s=nullptr;cuGetErrorName(r,&s);throw std::runtime_error(s?s:"CUDA failed");}}
#endif
using namespace std;
using namespace seal;
using Stamp=chrono::steady_clock;
double us(Stamp::time_point start){return chrono::duration<double,micro>(Stamp::now()-start).count();}
void need(bool x){if(!x)throw runtime_error("BGV worker check failed");}
constexpr size_t ni=8*In,no=8*Out;
struct Selector{
    Word *input,*output;
    Prime a,b;
    string device="CPU functional model";
#ifdef VR_CUDA
    CUcontext ctx;
    CUdevice dev;
    CUmodule mod;
    CUfunction fn;
    CUstream stream;
    CUdeviceptr x,y;
#endif
    Selector(Prime lo,Prime hi):a(lo),b(hi){
#ifdef VR_CUDA
        ck(cuInit(0));ck(cuDeviceGet(&dev,0));ck(cuDevicePrimaryCtxRetain(&ctx,dev));ck(cuCtxSetCurrent(ctx));
        char name[128]={};ck(cuDeviceGetName(name,sizeof(name),dev));device=name;
        ck(cuModuleLoad(&mod,"pg7.cubin"));ck(cuModuleGetFunction(&fn,mod,"pg7_select"));
        ck(cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING));ck(cuMemAlloc(&x,ni));ck(cuMemAlloc(&y,no));
        ck(cuMemAllocHost((void**)&input,ni));ck(cuMemAllocHost((void**)&output,no));
#else
        input=new Word[In];output=new Word[Out];
#endif
    }
    void send(){
#ifdef VR_CUDA
        ck(cuMemcpyHtoDAsync(x,input,ni,stream));
#endif
    }
    void launch(){
#ifdef VR_CUDA
        void* args[]={&x,&y,&a,&b};
        ck(cuLaunchKernel(fn,Limbs/128,1,1,128,1,1,0,stream,args,nullptr));
#else
        for(int i=0;i<Limbs;i++)select_lane(input,output,a,b,i);
#endif
    }
    void receive(){
#ifdef VR_CUDA
        ck(cuMemcpyDtoHAsync(output,y,no,stream));
#endif
    }
    void sync(){
#ifdef VR_CUDA
        ck(cuStreamSynchronize(stream));
#endif
    }
    ~Selector(){
#ifdef VR_CUDA
        cuStreamDestroy(stream);cuMemFreeHost(input);cuMemFreeHost(output);
        cuMemFree(x);cuMemFree(y);cuModuleUnload(mod);cuDevicePrimaryCtxRelease(dev);
#else
        delete[] input;delete[] output;
#endif
    }
};
int main()try{
    constexpr parms_id_type profile={5946744716145037824ULL,17664627374079235316ULL,3292574313583339886ULL,12425408003209267489ULL};
    EncryptionParameters p(scheme_type::bgv);p.set_poly_modulus_degree(Slots);
    p.set_coeff_modulus(CoeffModulus::BFVDefault(Slots,sec_level_type::tc128));p.set_plain_modulus(65537);
    need(p.parms_id()==profile);SEALContext ctx(p,true,sec_level_type::tc128);need(ctx.parameters_set());
    const auto &mods=ctx.first_context_data()->parms().coeff_modulus();need(mods.size()==2);
    auto prime=[&](int i){auto &m=mods[i];return Prime{m.value(),m.const_ratio()[0],m.const_ratio()[1]};};
    Selector s(prime(0),prime(1));
    mt19937_64 gen(20261219);
    vector<double> resident,transfer,cpu,full;
    constexpr int keys=3,warm=12,reps=101;
    for(int key=0;key<keys;key++){
        KeyGenerator kg(ctx);PublicKey pk;kg.create_public_key(pk);Encryptor enc(ctx,pk);
        Decryptor dec(ctx,kg.secret_key());BatchEncoder codec(ctx);Evaluator ev(ctx);
        array<Ciphertext,3> c;
        array<vector<uint64_t>,3> raw;
        for(auto &v:raw)v.resize(Slots);
        for(int rnd=-warm;rnd<reps;rnd++){
            for(int i=0;i<Slots;i++){
                raw[0][i]=gen()&65535;raw[1][i]=gen()&65535;raw[2][i]=gen()&1;
                if(i<4){raw[0][i]=i<2?65535:0;raw[1][i]=65535-raw[0][i];raw[2][i]=i%2;}
            }
            auto begin=Stamp::now();
            Plaintext plain;
            for(int j=0;j<3;j++){
                codec.encode(raw[j],plain);enc.encrypt(plain,c[j]);
                need(c[j].size()==2&&c[j].is_ntt_form()&&c[j].correction_factor()==1&&c[j].parms_id()==ctx.first_parms_id());
                memcpy(s.input+2*Limbs*j,c[j].data(),ni/3);
            }
            auto start=Stamp::now();
            s.send();s.launch();s.receive();s.sync();
            double copy_us=us(start);
            auto before=Stamp::now();
            Ciphertext ref;ev.sub(c[0],c[1],ref);ev.multiply_inplace(ref,c[2]);ev.add_inplace(ref,c[1]);
            double cpu_us=us(before);
            need(ref.size()==3&&ref.is_ntt_form()&&ref.correction_factor()==1&&ref.parms_id()==ctx.first_parms_id());
            need(!memcmp(s.output,ref.data(),no));
            // Only decrypt the independent, locally recomputed SEAL result after exact agreement.
            dec.decrypt(ref,plain);vector<uint64_t> values;codec.decode(plain,values);need(values.size()==Slots);
            for(int i=0;i<Slots;i++)need(values[i]<65536&&values[i]==raw[1-raw[2][i]][i]);
            double full_us=us(begin);
            // Separate launch including host synchronization, data already on the GPU.
            auto t=Stamp::now();s.launch();s.sync();double hot=us(t);
            s.receive();s.sync();need(!memcmp(s.output,ref.data(),no));
            if(rnd>=0){resident.push_back(hot);transfer.push_back(copy_us);cpu.push_back(cpu_us);full.push_back(full_us);}
        }
    }
    cout<<setprecision(10)<<"{\"device\":\""<<s.device<<"\",\"scheme\":\"BGV wide tc128\",\"slots\":"<<Slots
        <<",\"plain_modulus\":65537,\"keys\":"<<keys<<",\"warmup_per_key\":"<<warm<<",\"timed_per_key\":"<<reps
        <<",\"timed_slots\":"<<keys*reps*Slots<<",\"checked_words_per_reply\":"<<Out<<",\"input_bytes\":"<<ni<<",\"output_bytes\":"<<no;
    auto report=[](const char* label,vector<double> v){
        sort(v.begin(),v.end());double m=v[v.size()/2];
        cout<<",\""<<label<<"\":{\"median_us\":"<<m<<",\"p95_us\":"<<v[(v.size()*95+99)/100-1]
            <<",\"million_slots_per_s_at_median\":"<<Slots/m<<"}";
    };
    report("resident_sync",resident);report("pinned_roundtrip",transfer);report("stock_seal_eval",cpu);
    report("serial_local_owner_and_worker",full);cout<<",\"passed\":true}"<<endl;return 0;
}catch(const exception& e){cerr<<e.what()<<endl;return 1;}
