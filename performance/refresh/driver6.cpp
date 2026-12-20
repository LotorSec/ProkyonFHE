#include "Testbed.h"
#include "core/CudaGraph.h"
#include <random>
#include <cstdlib>
#include <stdexcept>
#include <string>
namespace fixtures {
constexpr int slots=16;
#include "vectors.inc"
}
namespace {
using Word=uint32_t;
using CT=Ciphertext<Word>;
using Clock=std::chrono::steady_clock;
int env5(const char *key, int d) { const char* v=std::getenv(key); return v?std::stoi(v):d; }
void valid5(bool ok,const char* msg){if(!ok) throw std::runtime_error(msg);}
void sync5(){auto r=cudaDeviceSynchronize(); valid5(r==cudaSuccess,cudaGetErrorString(r));}
}
TEST_P(Testbed32,ProkyonFHE) {
    auto cc=std::dynamic_pointer_cast<BootContext<Word>>(context_);
    const int slots=env5("SLOTS5",32768), count=env5("N5",12), start=env5("OFFSET5",0);
    const int first=cc->boot_param_.GetInputLevel(), input=env5("INPUT5",first);
    const int last=cc->boot_param_.GetEndLevel();
    const int warm=env5("WARM5",5), mode=env5("MODE5",2); // 0=basic 1=graph 2=both
    valid5(slots>=16&&slots<=32768&&!(slots&(slots-1))&&input>=first&&input+1<=default_encryption_level_&&last-first>=2,"setup");
    valid5(count>0 && count<=4096 && warm>0 && warm<=100 && start>=0 && start<=100000 && 0<=mode && mode<=2,"arguments");
    const bool profile_outputs=env5("TIMING5",1)!=0;
    const auto &ev=interface_->GetEvkMap();
    auto level=[&](const CT& x){return param_->NPToLevel(x.GetNP());};
    auto square=[&](CT& y,const CT& x){cc->HMult(y,x,x,interface_->GetMultiplicationKey(),true);};
    cc->PrepareEvalMod();
    cc->PrepareEvalSpecialFFT(slots);
    EvkRequest request;
    cc->AddRequiredRotations(request,slots);
    interface_->PrepareRotationKey(request);
    sync5();
    std::cout<<std::setprecision(13)<<"C5 "<<GetParam()<<" "<<slots<<" "<<input<<" "<<first<<" "<<last<<" "<<count<<" "<<start<<" "<<warm<<" "<<mode<<std::endl;
    std::vector<Complex> expected;
    CT in,basic,recorded;
    const bool complex5=true;
    valid5(mode==1 && profile_outputs && slots==32768,"cycle driver needs full slots, graph mode and profiling");
    valid5(!complex5 || env5("VR5_REAL_ONLY",0)==0,"real-only variant cannot process complex input");
    std::cout << "DOMAIN5 " << (complex5 ? "complex" : "real") << std::endl;
    Clock::time_point cycle_start;
    std::cout << "PROFILE6 full_complex computed_box direct_unit_circle" << std::endl;
    auto refill=[&](int idx,int kind){
        expected.clear();expected.reserve(slots);
        for(int j=0;j<slots/16;j++){
            auto v=fixtures::input_vector((idx*(slots/16))+j,true);
            if(complex5){
                auto q=fixtures::input_vector(500000000u+(idx*(slots/16))+j,true);
                for(size_t k=0;k<v.values.size();++k)expected.emplace_back(v.values[k]*.6875,q.values[k]*.6875);
            }else for(double r:v.values)expected.emplace_back(r,0.);
        }
        if(kind==1){
            std::mt19937_64 gen(20261219ULL + static_cast<unsigned>(idx));
            for(auto& z:expected)z=std::polar(1.,6.2831853071795864769*std::generate_canonical<double,53>(gen));
        }
        valid5(std::any_of(expected.begin(),expected.end(),[](Complex v){return std::abs(v.imag())>.05;}),"missing imaginary input");
        // Synthetic generation precedes wall timing. Begin at encoding.
        cycle_start=Clock::now();
        CT fresh;
        if(kind==0){
            CT original,product;
            EncodeAndEncrypt(original,expected,input+1);
            square(product,original);
            Constant<Word> c;
            EncodeConstant(c,.32,input);
            cc->Sub(fresh,product,c);
            for(auto& z:expected)z=z*z-.32;
        }else EncodeAndEncrypt(fresh,expected,input);
        cc->Copy(in,fresh);
        sync5();
        valid5(in.GetNumSlots()==slots && level(in)==input,"input mismatch");
    };
    refill(0,1);
    cc->Boot(basic,in,ev);
    cc->Copy(recorded,basic);
    sync5();
    gpu::Graph graph;
    const auto p0=in.BxView().data(), p1=in.AxView().data();
    const auto r0=recorded.BxView().data(),r1=recorded.AxView().data();
    if(mode!=0)graph.Capture([&]{
        CT tmp;
        cc->Boot(tmp,in,ev);
        cc->Copy(recorded,tmp);
    });
    auto run=[&](int which,int index,int kind,bool write){
        CT &result=which?recorded:basic;
        valid5(in.BxView().data()==p0 && in.AxView().data()==p1 &&
               recorded.BxView().data()==r0 && recorded.AxView().data()==r1,"unstable graph buffers");
        sync5();
        const auto begin=Clock::now();
        if(which)graph.Launch();else cc->Boot(result,in,ev);
        sync5();
        const auto end=Clock::now();
        double us=std::chrono::duration<double,std::micro>(end-begin).count();
        valid5(result.GetNumSlots()==slots && level(result)==last,"output mismatch");
        CT y2,y4;
        square(y2,result);
        square(y4,y2);
        sync5();
        valid5(level(y2)==last-1&&level(y4)==last-2,"level transition");
        double errors[3]={};double imaginary=0.;
        const auto post_square=Clock::now();
        Clock::time_point done4;
        double max_l2=0., max0=0., sum0=0.;
        int j=0;
        double timing[3][3]={};
        size_t d2h_bytes[3]={};
        auto duration=[](Clock::time_point t,Clock::time_point u){
            return std::chrono::duration<double,std::micro>(u-t).count();
        };
        // Return the final answer first, then perform both diagnostic checks.
        for(auto* v:{&y4,&result,&y2}){
            j=v==&result ? 0 : v==&y2 ? 1 : 2;
            std::vector<Complex> decoded;
            Clock::time_point check_start{};
            if(profile_outputs){
                const auto decrypt_start=Clock::now();
                Plaintext<Word> pt;
                interface_->Decrypt(pt,*v);
                sync5();
                const auto decode_start=Clock::now();
                context_->encoder_.Decode(decoded,pt);
                sync5();
                const auto decode_end=Clock::now();
                timing[j][0]=duration(decrypt_start,decode_start);
                timing[j][1]=duration(decode_start,decode_end);
                // Decode performs its own internal device-to-host copy after INTT.
                // Report the logical payload, not an independently measured time.
                d2h_bytes[j]=size_t(pt.ConstView().TotalSize())*sizeof(Word);
            }else DecryptAndDecode(decoded,*v);
            if(profile_outputs)check_start=Clock::now();
            valid5(decoded.size()==expected.size(),"decode size");
            for(size_t k=0;k<decoded.size();k++){
                auto ref=expected[k];
                if(j>=1)ref*=ref;
                if(j>=2)ref*=ref;
                const auto diff=decoded[k]-ref;
                if(j==0){sum0+=std::abs(diff);max0=std::max(max0,std::abs(diff));}
                max_l2=std::max(max_l2,std::abs(diff));
                valid5(std::isfinite(diff.real())&&std::isfinite(diff.imag()),"nonfinite");
                errors[j]=std::max(errors[j],std::abs(diff.real()));
                imaginary=std::max(imaginary,std::abs(diff.imag()));

            }
            if(profile_outputs)timing[j][2]=duration(check_start,Clock::now());
            if(j==2)done4=Clock::now();
        }
        const auto done_all=Clock::now();
        valid5(max_l2 < .001,"complex error rejected");
        if(write)std::cout<<"P6 "<<index<<" "<<kind<<" "<<max0<<" "<<sum0/slots<<std::endl;
        if(write)std::cout<<"W5 "<<index<<" "<<kind<<" "<<duration(cycle_start,begin)<<" "
            <<duration(end,post_square)<<" "<<duration(cycle_start,done4)<<" "<<duration(cycle_start,done_all)
            <<" "<<max_l2<<'\n';
        if(write && profile_outputs)for(int o=0;o<3;++o)
            std::cout<<"D5 "<<index<<" "<<kind<<" "<<which<<" "<<o<<" "<<timing[o][0]<<" "<<timing[o][1]<<" "<<timing[o][2]<<" "<<d2h_bytes[o]<<'\n';
        if(write)std::cout<<"R5 "<<index<<" "<<kind<<" "<<which<<" "<<us<<" "<<level(in)<<" "<<level(result)<<" "<<level(y2)<<" "<<level(y4)
                    <<" "<<errors[0]<<" "<<errors[1]<<" "<<errors[2]<<" "<<imaginary<<std::endl;
        valid5(*std::max_element(errors,errors+3)<.001&&imaginary<.001,"accuracy rejected");
    };
    for(int i=-warm;i<count*2;i++){
        const int idx=i<0?start+count+(-i-1):start+i/2, kind=i<0?(-i)%2:i%2;
        refill(idx,kind);
        if(mode==2){
            const int which=((i<0?-i:i)/2+kind)%2;
            run(which,idx,kind,i>=0);
            run(1-which,idx,kind,i>=0);
        }else run(mode,idx,kind,i>=0);
    }
    sync5();
    // Secondary replay throughput only. Same final direct input, ten launches,
    // one synchronization, validate the last output of the ten separately.
    for(int g=0;g<3;g++){
        sync5();const auto begin=Clock::now();
        for(int j=0;j<10;j++)graph.Launch();
        sync5();const auto end=Clock::now();
        const double us=std::chrono::duration<double,std::micro>(end-begin).count()/10.;
        std::vector<Complex> check;
        DecryptAndDecode(check,recorded);
        valid5(check.size()==expected.size() && level(recorded)==last,"replay output");
        double worst=0.,total=0.;
        for(size_t k=0;k<check.size();k++){
            const double e=std::abs(check[k]-expected[k]);
            valid5(std::isfinite(e) && e<.001,"replay error");worst=std::max(e,worst);total+=e;
        }
        std::cout<<"G6 "<<g<<" "<<us<<" "<<worst<<" "<<total/slots<<std::endl;
    }
    std::cout<<"END5"<<std::endl;
}
INSTANTIATE_TEST_SUITE_P(Cheddar,Testbed32,
    testing::Values("bootparam_30.json","bootparam_35.json","bootparam_40.json",
                    "bootparam_35_stc_first.json"),
    [](const testing::TestParamInfo<Testbed32::ParamType> &info){
        std::string name=info.param;
        std::replace(name.begin(),name.end(),'.','_');return name;
    });
