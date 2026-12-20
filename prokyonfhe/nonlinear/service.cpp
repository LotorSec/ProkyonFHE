// One owner and a separate synthetic SEAL worker. No private parameters cross the channel.
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#include <numeric>
#ifndef COMPUTE_FILE
#define COMPUTE_FILE "base.inc"
#endif
#include COMPUTE_FILE
#include "frames.hpp"
using frames::capacity;
using frames::transfer;
using U=uint64_t;
constexpr size_t rows=32768,elts=4*rows;
struct Control{
 U seq=0,mode=0,a=0,b=0;
 double unpack=0,soft=0,norm=0,pack=0;
 U rs=0,rl=0;
};
struct Pipe{
 int fd;
 unsigned char* data;
 void give(const Control &c){
  check(send(fd,&c,sizeof(c),MSG_NOSIGNAL)==sizeof(c));
 }
 Control take(){
  Control c;check(recv(fd,&c,sizeof(c),MSG_TRUNC)==sizeof(c));return c;
 }
};
SEALContext context(){
  vector<int> mods(depth,bits);mods.insert(mods.begin(),top);mods.push_back(aux);
  mods[1]=top;mods[2]=top;mods[0]=54;mods.back()=54;
  EncryptionParameters p(scheme_type::ckks);
  p.set_poly_modulus_degree(degree);p.set_coeff_modulus(CoeffModulus::Create(degree,mods));
  SEALContext ctx(p,true,sec_level_type::tc128);check(ctx.parameters_set());return ctx;
}
void worker(Pipe ch){
  auto ctx=context();
  auto first=ch.take();
  check(first.seq==0&&first.mode==10&&first.a>0&&first.a+17*8<capacity);
  RelinKeys rel;
  check(size_t(rel.load(ctx,(const seal::seal_byte*)ch.data,first.a))==first.a);
  D coeff(17);memcpy(coeff.data(),ch.data+first.a,17*8);
  Compute engine(ctx,rel);ch.give(first);
  V in;
  for(U seq=1;;++seq){
    auto r=ch.take();check(r.seq==seq);
    if(r.mode==100)break;
    check(r.mode<=2 && r.a<=capacity);
    double t=now();
    transfer<false>(ch.data,r.a,in,ctx,seq,1,r.mode!=0);
    r.unpack=now()-t;
    V a,b;
    auto calc=[&](bool sm){
      engine.switches=0;double begin=now();
      (sm?a:b)=engine.run(in,coeff,sm);
      auto elapsed=now()-begin;
      (sm?r.soft:r.norm)=elapsed;
      (sm?r.rs:r.rl)=engine.switches;
    };
    bool rev=((seq-1)%4>=2);
    calc(!rev);calc(rev);
    t=now();
    r.a=transfer<true>(ch.data,capacity,a,ctx,seq,2,r.mode);
    r.b=transfer<true>(ch.data+r.a,capacity-r.a,b,ctx,seq,3,r.mode);
    r.pack=now()-t;
    ch.give(r);
  }
}
void prepare(const D &input,double scale,V& in,CKKSEncoder &codec,Encryptor &encrypt,double &encode,double &enc){
  vector<Plaintext> u(16);
  double t=now();
#pragma omp parallel for schedule(static)
  for(int k=0;k<16;k++){
    D vals(slots);
    for(size_t i=0;i<slots;i++)vals[i]=input[((k/4)*slots+i)*4+k%4];
    codec.encode(vals,scale,u[k],MemoryPoolHandle::ThreadLocal());
  }
  encode=now()-t;
  t=now();
#pragma omp parallel for schedule(static)
  for(int k=0;k<16;k++)encrypt.encrypt(u[k],in[k],MemoryPoolHandle::ThreadLocal());
  enc=now()-t;
}
void decode_pair(const V& a,const V& b, D& out,CKKSEncoder &codec,Decryptor &decrypt) {
#pragma omp parallel for schedule(static)
  for(int k=0;k<32;k++){
    const int j=k%16;
    Plaintext u(MemoryPoolHandle::ThreadLocal());
    decrypt.decrypt(k<16?a[j]:b[j],u);
    D all;codec.decode(u,all,MemoryPoolHandle::ThreadLocal());
    for(size_t i=0;i<slots;i++)out[(k/16)*elts+(j/4*slots+i)*4+j%4]=all[i];
  }
}
void validate(const D &result,const D &truth,double &sm,double &ln,double &mass){
  sm=ln=mass=0;
  for(size_t i=0;i<elts;i++){
    check(isfinite(result[i])&&isfinite(result[elts+i])&&isfinite(truth[i])&&isfinite(truth[elts+i]));
    sm=max(sm,abs(result[i]-truth[i]));
    ln=max(ln,abs(result[elts+i]-truth[elts+i]));
    if(!(i%4))mass=max(mass,abs((result[i]+result[i+1]+result[i+2]+result[i+3])-1));
  }
  if(max({sm,ln,mass})>=1e-6){cerr<<"max errors "<<sm<<" "<<ln<<" "<<mass<<endl;throw runtime_error("accuracy");}
}
void owner(Pipe ch,int pairs,int flip){
  auto input=read_vec("input",elts),truth=read_vec("truth",2*elts),coeff=read_vec("coefs",17);
  auto ctx=context();KeyGenerator key(ctx);PublicKey pub;key.create_public_key(pub);
  Encryptor encrypt(ctx,pub);Decryptor decrypt(ctx,key.secret_key());CKKSEncoder codec(ctx);
  auto rel=key.create_relin_keys();
  U key_bytes=rel.save((seal::seal_byte *)ch.data,capacity,compr_mode_type::none);
  memcpy(ch.data+key_bytes,coeff.data(),17*8);
  ch.give(Control{0,10,key_bytes});check(ch.take().a==key_bytes);
  const auto &primes = ctx.first_context_data()->parms().coeff_modulus();
  const size_t nprimes = primes.size();
  const double log_centered_scale =
      (log2(S / 4) + log2(coeff[10]) +
       4 * log2(double(primes[nprimes - 1].value())) +
       2 * log2(double(primes[nprimes - 2].value())) +
       log2(double(primes[nprimes - 3].value()))) / 8;
  double scale=exp2(log_centered_scale)/4;
  V in(16),s,l;D output(2*elts);
  U prev=0;
  bool triples=getenv("VR_TRIPLES")!=nullptr;
  cout<<"seq,pair,packed,key_bytes,request_bytes,reply_bytes,frame_control_bytes,expansion,encode_ms,encrypt_ms,pack_ms,load_ms,soft_ms,norm_ms,both_ms,reply_pack_ms,reply_load_ms,decrypt_decode_ms,cycle_ms,checked_ms,sm_err,ln_err,sum_err,sm_relin,ln_relin,input_crc"<<endl;
  for(int i=0;i<2*(pairs+1);i++){
    U seq=i+1;
    bool packed=bool((i%2)^((i/2)%2)^flip);
    double te,tx,sm,ln,mass;
    double t0=now();prepare(input,scale,in,codec,encrypt,te,tx);
    double t1=now();auto n=transfer<true>(ch.data,capacity,in,ctx,seq,1,packed);
    double t2=now();
    frames::Header h;memcpy(&h,ch.data,sizeof(h));
    U wire=packed&&triples?2:packed;ch.give(Control{seq,wire,n});
    auto r=ch.take();
    check(r.seq==seq&&r.mode==wire&&r.a<capacity&&r.b<=capacity-r.a);
    double t3=now();
    transfer<false>(ch.data,r.a,s,ctx,seq,2,wire);
    transfer<false>(ch.data+r.a,r.b,l,ctx,seq,3,wire);
    double t4=now();
    decode_pair(s,l,output,codec,decrypt);
    double end=now();validate(output,truth,sm,ln,mass);
    double checked=now();
    check(h.crc[0]!=prev);prev=h.crc[0];
    auto ctrl=2*sizeof(Control);
    cout<<setprecision(14)<<seq<<","<<i/2-1<<","<<wire<<","<<key_bytes<<","<<n<<","<<r.a+r.b<<","<<ctrl<<","<<double(n+r.a+r.b+ctrl)/(elts*24)<<","
      <<te*1e3<<","<<tx*1e3<<","<<(t2-t1)*1e3<<","<<r.unpack*1e3<<","<<r.soft*1e3<<","<<r.norm*1e3<<","<<(r.soft+r.norm)*1e3<<","<<r.pack*1e3<<","<<(t4-t3)*1e3<<","<<(end-t4)*1e3<<","<<(end-t0)*1e3<<","<<(checked-t0)*1e3<<","<<sm<<","<<ln<<","<<mass<<","<<r.rs<<","<<r.rl<<","<<prev<<endl;
    if(!i){
      frames::test(ch.data,in,ctx,1);frames::test(ch.data,s,ctx,2);frames::test(ch.data,l,ctx,3);
      cerr<<"PASS 128 exact ciphertext roundtrips and 56 rejected corrupt or misrouted frames"<<endl;
    }
  }
  ch.give(Control{U(2*(pairs+1)+1),100});
}
int main(int argc,char **argv) try {
  check(argc==3);int pairs=stoi(argv[1]),flip=stoi(argv[2]);check(pairs>=1&&pairs<=128&&(flip==0||flip==1));
  auto mem=(unsigned char*)mmap(nullptr,capacity,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_SHARED,-1,0);
  check(mem!=MAP_FAILED);
  int fd[2];check(socketpair(AF_UNIX,SOCK_SEQPACKET,0,fd)==0);
  auto pid=fork();check(pid>=0);
  if(pid==0){
    close(fd[0]);try{worker({fd[1],mem});}catch(const exception&e){cerr<<"worker "<<e.what()<<endl;_exit(2);}
    close(fd[1]);_exit(0);
  }
  close(fd[1]);
  try{owner({fd[0],mem},pairs,flip);}
  catch(...){close(fd[0]);waitpid(pid,nullptr,0);throw;}
  int status=0;check(waitpid(pid,&status,0)==pid&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
  close(fd[0]);munmap(mem,capacity);return 0;
} catch(const exception&e){cerr<<e.what()<<endl;return 1;}
