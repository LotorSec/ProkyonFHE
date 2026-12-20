#pragma once
#include "kernels.cu"
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <limits>
#include <cstring>
#include <stdexcept>
#include <iostream>
#include <seal/seal.h>
#include <seal/util/ntt.h>
#include <seal/util/rns.h>
#ifdef VR_CUDA
#include <cuda.h>
inline void ok(CUresult status){
    if(status==CUDA_SUCCESS)return;
    const char* name=nullptr;
    cuGetErrorName(status,&name);
    throw std::runtime_error(name?name:"CUDA operation failed");
}
#endif
namespace gpu {
using namespace seal;
using namespace std;
inline void insist(bool v,const char* message){if(!v)throw runtime_error(message);}
static_assert(sizeof(W)==8 && sizeof(Info)==184 && sizeof(Scalar)==128);
constexpr int tiles=4;
// One stream, one scratch arena. The graphs must be run serially on this stream.
struct Engine {
    static constexpr size_t capacity=512ull<<20;
    W* base=nullptr;
    map<size_t,size_t> freeList;
    size_t live=0,high=0,launches=0;
    string device="CPU functional model";
    int arch=0;
    bool radix=false,fast=false;
    bool concurrent=false;
#ifdef VR_CUDA
    CUdevice ordinal{};
    CUcontext context{};
    CUmodule module{};
    CUstream stream{},peer{};
    CUgraphExec graphs[2]{};
    map<string,CUfunction> functions;
    explicit Engine(const char* image){
        ok(cuInit(0));ok(cuDeviceGet(&ordinal,0));ok(cuDevicePrimaryCtxRetain(&context,ordinal));ok(cuCtxSetCurrent(context));
        char buf[128]={};ok(cuDeviceGetName(buf,sizeof(buf),ordinal));device=buf;
        int a,b;ok(cuDeviceGetAttribute(&a,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR,ordinal));
        ok(cuDeviceGetAttribute(&b,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR,ordinal));arch=10*a+b;
        ok(cuModuleLoad(&module,image));ok(cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING));
        ok(cuStreamCreate(&peer,CU_STREAM_NON_BLOCKING));
        CUdeviceptr flag{};size_t flag_size{};
        CUresult status=cuModuleGetGlobal(&flag,&flag_size,module,"prokyon_radix");
        if(status!=CUDA_ERROR_NOT_FOUND){
            ok(status);
            unsigned mode=0;
            insist(flag_size==sizeof(mode),"bad transform descriptor");
            ok(cuMemcpyDtoH(&mode,flag,sizeof(mode)));
            insist(mode==4,"unknown transform");
            radix=true;
            ok(cuModuleGetFunction(&functions["vr_fend"],module,"vr_fend"));
            ok(cuModuleGetFunction(&functions["vr_switch_pair"],module,"vr_switch_pair"));
            fast=!std::getenv("VR_UNFUSED")&&!std::getenv("VR_SEPARATE")&&!std::getenv("VR_STAGED");
            concurrent=fast && std::getenv("VR_CONCURRENT") && !strcmp(std::getenv("VR_CONCURRENT"),"1");
        }
        CUdeviceptr memory;ok(cuMemAlloc(&memory,capacity));base=reinterpret_cast<W*>(memory);
        for(auto k:{"vr_g1","vr_g2","vr_g3","vr_g4","vr_flo","vr_fhi","vr_ilo","vr_ihi","vr_add","vr_scalar","vr_mul","vr_prefix","vr_stage","vr_last","vr_digits","vr_lift","vr_switch","vr_center","vr_finish"})
            ok(cuModuleGetFunction(&functions[k],module,k));
        for(auto k:{"vr_pt_sq","vr_pt_mul","vr_pt_scalar","vr_pt_affine","vr_pt_four","vr_pt_low","vr_pt_fourth","vr_pt_contrast","vr_pt_end"})
            ok(cuModuleGetFunction(&functions[k],module,k));
        freeList[0]=capacity/8;
    }
    ~Engine(){
        cuStreamSynchronize(stream);
        for(auto g:graphs)if(g)cuGraphExecDestroy(g);
        cuStreamDestroy(peer);cuStreamDestroy(stream);cuMemFree(reinterpret_cast<CUdeviceptr>(base));
        cuModuleUnload(module);cuDevicePrimaryCtxRelease(ordinal);
    }
    void begin(){ok(cuCtxSynchronize());ok(cuStreamBeginCapture(stream,CU_STREAM_CAPTURE_MODE_THREAD_LOCAL));}
    void finish(int op){
        CUgraph g;ok(cuStreamEndCapture(stream,&g));
        ok(cuGraphInstantiateWithFlags(&graphs[op],g,0));ok(cuGraphDestroy(g));
    }
    void replay(int op){ok(cuGraphLaunch(graphs[op],stream));ok(cuStreamSynchronize(stream));}
    void upload(void*d,const void*h,size_t n){ok(cuMemcpyHtoD((CUdeviceptr)d,h,n));}
    void read(void*h,const void*d,size_t n){ok(cuMemcpyDtoH(h,(CUdeviceptr)d,n));}
#else
    explicit Engine(const char*){base=new W[capacity/8];freeList[0]=capacity/8;}
    ~Engine(){delete[] base;}
    void begin(){}
    void finish(int){}
    void upload(void*d,const void*h,size_t n){memcpy(d,h,n);}
    void read(void*h,const void*d,size_t n){memcpy(h,d,n);}
#endif
    template<class Fn,class...Args> void execute(unsigned n,const char* name,Fn fn,Args...args){
        ++launches;
#ifdef VR_CUDA
        void* params[]={&n,static_cast<void*>(&args)...};
        unsigned block=(!strcmp(name,"vr_fend")||!strncmp(name,"vr_g",4)||!strcmp(name,"vr_flo")||!strcmp(name,"vr_fhi")||!strcmp(name,"vr_ilo")||!strcmp(name,"vr_ihi"))?512:256;
        ok(cuLaunchKernel(functions.at(name),(n+block-1)/block,1,1,radix?256:block,1,1,0,stream,params,nullptr));
#else
        (void)name;
#pragma omp parallel for schedule(static)
        for(unsigned i=0;i<n;++i)fn(i,args...);
#endif
    }
    // Captured graph nodes retain scratch addresses even after host handles
    // expire. Pin the first half for the first graph, keeping the entire
    // scratch and output range disjoint from the second graph.
    void nextArena(){
        size_t mid=capacity/16;
        if(freeList.empty()||freeList.rbegin()->first>mid||
           freeList.rbegin()->first+freeList.rbegin()->second!=2*mid)
           throw runtime_error("graph one exceeded reserved address range");
        freeList.clear();freeList[mid]=mid;
    }
    shared_ptr<W> alloc(size_t n){
        n=(n+31)&~size_t(31);
        for(auto it=freeList.begin();it!=freeList.end();++it)if(it->second>=n){
            const auto start=it->first,len=it->second;
            freeList.erase(it);
            if(len>n)freeList[start+n]=len-n;
            live+=n;high=max(high,live);
            return shared_ptr<W>(base+start,[this,start,n](W*){
                live-=n;
                auto l=start,s=n;
                auto right=freeList.lower_bound(start);
                if(right!=freeList.end()&&right->first==start+n){s+=right->second;freeList.erase(right);}
                auto left=freeList.lower_bound(start);
                if(left!=freeList.begin()){
                    --left;
                    if(left->first+left->second==start){l=left->first;s+=left->second;freeList.erase(left);}
                }
                freeList[l]=s;
            });
        }
        throw runtime_error("device workspace full");
    }
    template<typename T> shared_ptr<W> send(const vector<T>& x){
        auto p=alloc((x.size()*sizeof(T)+7)/8);
        upload(p.get(),x.data(),x.size()*sizeof(T));return p;
    }
};
struct C {
    shared_ptr<W> buf;
    unsigned l=0,c=0;
    double value=0;
    parms_id_type id=parms_id_zero;
    double& scale(){return value;}
    double scale()const{return value;}
    const parms_id_type& parms_id()const{return id;}
    W* data()const{return buf.get();}
    unsigned count()const{return tiles*l*c*N;}
};
using V=vector<C>;using D=vector<double>;
#define CALL(name,size,...) e.execute((size),#name,name,__VA_ARGS__)
struct Eval {
    Engine& e;
    const SEALContext& ctx;
    shared_ptr<W> mods,roots,ek;
    Info* m;Pair* tw;
    vector<Info> info;
    parms_id_type levels[KQ]{};
    unsigned switches=0;
#include "point_eval.inc"
    static Pair pairOf(seal::util::MultiplyUIntModOperand a){return {a.operand,a.quotient};}
    Eval(Engine& engine,const SEALContext& context,const RelinKeys& rk):e(engine),ctx(context),info(KQ){
        auto key=ctx.key_context_data();
        auto &q=key->parms().coeff_modulus();
        insist(q.size()==KQ&&key->parms().poly_modulus_degree()==N,"unsupported context");
        insist(is_valid_for(rk,ctx)&&rk.has_key(2),"invalid evaluation key");
        vector<Pair> twiddles(KQ*2*N);
        for(unsigned j=0;j<KQ;j++){
            auto& tab=key->small_ntt_tables()[j];
            auto& dst=info[j];
            dst.q=q[j].value();dst.lo=q[j].const_ratio()[0];dst.hi=q[j].const_ratio()[1];dst.invN=pairOf(tab.inv_degree_modulo());
            for(unsigned k=1;k<N;k++){
                twiddles[2*j*N+k]=pairOf(tab.get_from_root_powers(k));
                twiddles[(2*j+1)*N+k]=pairOf(tab.get_from_inv_root_powers(k));
            }
        }
        for(auto node=key;node;node=node->next_context_data()){
            unsigned last=node->parms().coeff_modulus().size()-1;
            if(last<P)levels[last+1]=node->parms_id();
            for(unsigned j=0;j<last;j++)info[j].drop[last]=pairOf(node->rns_tool()->inv_q_last_mod_q()[j]);
        }
        mods=e.send(info);roots=e.send(twiddles);m=(Info*)mods.get();tw=(Pair*)roots.get();
        ek=e.alloc(P*2*KQ*N);
        auto& keys=rk.key(2);insist(keys.size()==P,"bad digit count");
        for(unsigned j=0;j<P;j++){
            const auto &keyct=keys[j].data();
            insist(keyct.size()==2&&keyct.is_ntt_form()&&keyct.coeff_modulus_size()==KQ,"bad key geometry");
            e.upload(ek.get()+j*2*KQ*N,keyct.data(),2*KQ*N*8);
        }
    }
    C make(unsigned l,unsigned c,double s){
        insist(l>0&&l<=P&&c>=2&&c<=5&&isfinite(s)&&s>0,"bad ciphertext geometry");
        return {e.alloc(tiles*l*c*N),l,c,s,levels[l]};
    }
    V inputs(const vector<Ciphertext>& in) {
        insist(in.size()==4*tiles,"expected 16 ciphertexts");
        V v;
        for(unsigned i=0;i<4;i++)v.push_back(make(P,2,in[0].scale()));
        replace(v,in);
        return v;
    }
    void replace(const V& v,const vector<Ciphertext>& in){
        insist(in.size()==4*tiles,"batch mismatch");
        for(unsigned i=0;i<in.size();i++){
            auto &x=in[i];auto &a=v.at(i%4);
            insist(is_valid_for(x,ctx)&&x.parms_id()==a.id&&x.scale()==a.value&&x.size()==2&&x.is_ntt_form(),"invalid ciphertext input");
            e.upload(a.data()+(i/4)*2*P*N,x.data(),2*P*N*8);
        }
    }
    vector<Ciphertext> results(const V& v) {
        vector<Ciphertext> out(4*tiles);
        for(unsigned i=0;i<out.size();i++){
            const C& a=v.at(i%4);auto& x=out[i];
            x.resize(ctx,a.id,a.c);x.is_ntt_form()=true;x.scale()=a.value;
            e.read(x.data(),a.data()+(i/4)*a.c*a.l*N,a.c*a.l*N*8);
        }
        return out;
    }
    void transform(W* p,unsigned polys,int inverse,int single,int period,int every,int special=-1){
#ifdef VR_CUDA
        if(!std::getenv("VR_STAGED")){
            if(inverse){
                CALL(vr_ilo,polys*(N/2),p,m,tw,single,period,every,special);
                CALL(vr_ihi,polys*(N/2),p,m,tw,single,period,every,special);
            }else{
                CALL(vr_fhi,polys*(N/2),p,m,tw,single,period,every,special);
                CALL(vr_flo,polys*(N/2),p,m,tw,single,period,every,special);
            }
            return;
        }
#endif
        for(int step=0;step<14;step++){
            int shift=inverse?step:13-step;
            CALL(vr_stage,polys*(N/2),p,m,tw,shift,inverse,single,period,every,special);
        }
    }
    bool use_gather()const{
#ifdef VR_CUDA
        return !std::getenv("VR_STAGED")&&!std::getenv("VR_SEPARATE");
#else
        return false;
#endif
    }
    C rounded(const W* input,unsigned keep,unsigned components,int drop,double scale,const W* orig){
        int polys=components*tiles;
        auto last=e.alloc(polys*N);
        auto corr=e.alloc(polys*keep*N);
#ifdef VR_CUDA
        if(use_gather()){
            CALL(vr_g1,polys*(N/2),last.get(),m,tw,drop,1,1,-1,input,keep,drop);
            CALL(vr_ihi,polys*(N/2),last.get(),m,tw,drop,1,1,-1);
            CALL(vr_g4,polys*keep*(N/2),corr.get(),m,tw,-1,keep,1,-1,last.get(),keep,drop);
            if(e.fast){
                C out=make(keep,components,scale);
                CALL(vr_fend,polys*keep*(N/2),corr.get(),m,tw,keep,drop,input,out.data(),orig);
                return out;
            }
            CALL(vr_flo,polys*keep*(N/2),corr.get(),m,tw,-1,keep,1,-1);
        }else
#endif
        {
            CALL(vr_last,polys*N,last.get(),input,keep+1);
            transform(last.get(),polys,1,drop,1,1);
            CALL(vr_center,polys*keep*N,corr.get(),last.get(),m,keep,drop);
            transform(corr.get(),polys*keep,0,-1,keep,1);
        }
        C out=make(keep,components,scale);
        CALL(vr_finish,out.count(),out.data(),input,corr.get(),orig,m,keep,drop);
        return out;
    }
    void reduce(C& x){
        unsigned l=x.l;
        insist(x.c==3,"expected three components before relinearization");
        auto dig=e.alloc(tiles*l*N);
        unsigned rows=e.fast?l:l+1;
        unsigned polys=tiles*l*rows;
        auto lift=e.alloc(polys*N);
#ifdef VR_CUDA
        if(use_gather()){
            CALL(vr_g2,tiles*l*(N/2),dig.get(),m,tw,-1,l,1,-1,x.data(),l,0);
            CALL(vr_ihi,tiles*l*(N/2),dig.get(),m,tw,-1,l,1,-1);
            int special=e.fast?-2:int(l);
            CALL(vr_g3,polys*(N/2),lift.get(),m,tw,-1,rows,l,special,dig.get(),l,special);
            CALL(vr_flo,polys*(N/2),lift.get(),m,tw,-1,rows,l,special);
        }else
#endif
        {
            CALL(vr_digits,tiles*l*N,dig.get(),x.data(),l);
            transform(dig.get(),tiles*l,1,-1,l,1);
            CALL(vr_lift,polys*N,lift.get(),dig.get(),m,l);
            transform(lift.get(),polys,0,-1,l+1,l,l);
        }
        auto z=e.alloc(tiles*2*(l+1)*N);
        if(e.fast){
            CALL(vr_switch_pair,tiles*(l+1)*N,z.get(),lift.get(),ek.get(),x.data(),m,l);
        }else CALL(vr_switch,tiles*2*(l+1)*N,z.get(),lift.get(),ek.get(),m,l);
        x=rounded(z.get(),l,2,P,x.value,x.data());
        switches+=tiles;
    }
    void rescale_to_next_inplace(C& x,int){
        insist(x.l>1,"chain exhausted");
        x=rounded(x.data(),x.l-1,x.c,x.l-1,x.value/double(info[x.l-1].q),x.data());
    }
    void mod_switch_to(const C& x,const parms_id_type& id,C& y,int){
        unsigned l=x.l;
        while(l && levels[l]!=id)--l;
        insist(l>0,"invalid downswitch");
        if(l==x.l){y=x;return;}
        auto z=make(l,x.c,x.value);
        CALL(vr_prefix,z.count(),z.data(),x.data(),x.l,l);y=move(z);
    }
    void mod_switch_to_inplace(C& x,const parms_id_type& id,int){mod_switch_to(x,id,x,0);}
    void combine(const C&a,const C&b,C&out,int sub){
        insist(a.id==b.id&&abs(a.value/b.value-1.)<1e-12,"add scale or level mismatch");
        auto z=make(a.l,max(a.c,b.c),a.value);
        CALL(vr_add,z.count(),z.data(),a.data(),b.data(),m,a.l,a.c,b.c,sub);
        out=move(z);
    }
    void add(const C&a,const C&b,C&out){combine(a,b,out,0);}
    void sub(const C&a,const C&b,C&out){combine(a,b,out,1);}
    void add_inplace(C&a,const C&b){combine(a,b,a,0);}
    void sub_inplace(C&a,const C&b){combine(a,b,a,1);}
    C product(const C&a,const C&b){
        insist(a.id==b.id,"multiply level mismatch");
        auto z=make(a.l,a.c+b.c-1,a.value*b.value);
        if(point && a.c<=3 && b.c<=3){
            if(a.c==2 && a.data()==b.data()) {
                CALL(vr_pt_sq,tiles*a.l*N,z.data(),a.data(),m,a.l);
            } else {
                const C &x=(a.c<=b.c?a:b), &y=(a.c<=b.c?b:a);
                CALL(vr_pt_mul,tiles*a.l*N,z.data(),x.data(),y.data(),m,a.l,x.c,y.c);
            }
            return z;
        }
        CALL(vr_mul,z.count(),z.data(),a.data(),b.data(),m,a.l,a.c,b.c);
        return z;
    }
    void multiply_inplace(C&a,const C&b,int){a=product(a,b);}
    C scalar(const C&a,double scale,int mode,Scalar k){
        auto z=make(a.l,a.c,scale);
        if(point) { CALL(vr_pt_scalar,z.count(),z.data(),a.data(),m,a.l,a.c,mode,k); }
        else CALL(vr_scalar,z.count(),z.data(),a.data(),m,a.l,a.c,mode,k);
        return z;
    }
    void negate_inplace(C&x){x=scalar(x,x.value,2,Scalar{});}
};
#undef CALL
struct Worker {
    Eval &ev;
    const SEALContext& ctx;
    CKKSEncoder enc;
    Worker(Eval&a):ev(a),ctx(a.ctx),enc(a.ctx){}
    static int scratch(){return 0;}
    static void check(bool condition){insist(condition,"circuit invariant");}
    void reduce(C& x){ev.reduce(x);}
    Scalar constant(const C& x,double a,double scale){
        Plaintext p;
        enc.encode(a,x.id,scale,p);
        Scalar s{};
        for(unsigned j=0;j<x.l;j++){
            W v=p[j*N];
            insist(p[(j+1)*N-1]==v,"unexpected scalar encoding");
            s.k[j]={v,W((static_cast<unsigned __int128>(v)<<64)/ev.info[j].q)};
        }
        return s;
    }
    C shift(const C&x,double a){return ev.scalar(x,x.value,0,constant(x,a,x.value));}
    C weighted(const C& x,double a,double scale){
        return ev.scalar(x,scale,1,constant(x,a,scale/x.value));
    }
    C raw_square(const C&x){return ev.product(x,x);}
    C sum(const V& x,int offset){C r=x.at(offset);for(int i=1;i<4;i++)ev.add_inplace(r,x.at(offset+i));return r;}
#include "circuit.inc"
};
}
