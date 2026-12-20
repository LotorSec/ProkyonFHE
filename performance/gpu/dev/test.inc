  const int cycles=stoi(argv[4]);check(cycles>=1&&cycles<=1000);
  const double t3=now();
  gpu::Engine engine(argv[3]);
  gpu::Eval eval(engine,ctx,r);
  gpu::Worker model(eval);
  auto inputs=eval.inputs(in);
  gpu::V outputs[2];size_t nodes[2];
  for(int op=0;op<2;op++){
    if(op==1)engine.nextArena();
    size_t before=engine.launches;
    engine.begin();outputs[op]=model.run(inputs,coeff,op==0);engine.finish(op);
    nodes[op]=engine.launches-before;
  }
  double t4=now();
  size_t verified=0,once_count=0;
  auto compare=[&](const V& a,const V& b,int op){
    check(a.size()==b.size()&&a.size()==16);
    for(size_t j=0;j<a.size();++j){
      const auto &x=a[j],&y=b[j];
      check(x.parms_id()==y.parms_id()&&x.scale()==y.scale()&&x.size()==y.size()&&
          x.is_ntt_form()==y.is_ntt_form()&&x.poly_modulus_degree()==y.poly_modulus_degree()&&
          x.coeff_modulus_size()==y.coeff_modulus_size());
      size_t n=x.size()*x.poly_modulus_degree()*x.coeff_modulus_size();
      if(memcmp(x.data(),y.data(),8*n)){
        size_t k=0;while(k<n&&x.data()[k]==y.data()[k])++k;
        cerr<<"coefficient mismatch op "<<op<<" tile/column "<<j<<" index "<<k<<" verified so far "<<verified<<endl;
        throw runtime_error("stock SEAL mismatch");
      }
      verified+=n;
    }
  };
  V gold[2];
  for(int op=0;op<2;op++){
#ifdef VR_CUDA
    engine.replay(op);
#endif
    auto got=eval.results(outputs[op]);
    gold[op]=worker.run(in,coeff,op==0);
    compare(gold[op],got,op);
    write_vec(dir+(op==0?"softmax":"layernorm"),decode(got));
  }
  check((unsigned)worker.switches==eval.switches);
  once_count=verified;
  using Times=vector<array<double,2>>;
  Times cpu,gpu_times;
  D transfers;
  ostringstream extra;extra<<setprecision(12);
#ifdef VR_CUDA
  for(int j=0;j<12;j++){engine.replay(j%2);engine.replay((j+1)%2);}
  for(int j=0;j<2;j++)compare(gold[j],eval.results(outputs[j]),j);
  for(int k=0;k<cycles;k++){
    array<double,2> elapsed;
    for(int j=0;j<2;j++){
      int op=(k+j)%2;
      auto start=now();engine.replay(op);elapsed[op]=1000*(now()-start);
    }
    gpu_times.push_back(elapsed);
    for(int j=0;j<2;j++)compare(gold[j],eval.results(outputs[j]),j);
  }
#include "screen.inc"
#include "paired.inc"
  // Change all tile positions to check that the cached graph reads new inputs.
  rotate(in.begin(),in.begin()+4,in.end());
  for(int k=0;k<cycles;k++){
    double start=now();
    eval.replace(inputs,in);ok(cuCtxSynchronize());
    engine.replay(0);engine.replay(1);
    auto a=eval.results(outputs[0]);auto b=eval.results(outputs[1]);
    transfers.push_back(1000*(now()-start));
    if(!k)for(auto &v:gold)rotate(v.begin(),v.begin()+4,v.end());
    compare(gold[0],a,0);compare(gold[1],b,1);
  }
#include "pinned.inc"
#include "fresh.inc"
#endif
  for(int k=0;k<cycles;k++){
    array<double,2> elapsed;
    for(int j=0;j<2;j++){
      int op=(k+j)%2;
      auto start=now();auto got=worker.run(in,coeff,op==0);elapsed[op]=1000*(now()-start);
      compare(gold[op],got,op);
    }
    cpu.push_back(elapsed);
  }
  auto matrix=[](const Times& t){
    cout<<"[";for(size_t i=0;i<t.size();++i)cout<<(i?",":"")<<"["<<t[i][0]<<","<<t[i][1]<<"]";cout<<"]";
  };
  cout<<setprecision(12)<<"{\"device\":\""<<engine.device<<"\",\"arch\":"<<engine.arch
      <<",\"threads\":"<<team.size()<<",\"setup_ms\":"<<1000*(t1-t0)<<",\"encrypt_ms\":"<<1000*(t2-t1)
      <<",\"backend_init_ms\":"<<1000*(t4-t3)<<",\"switches\":"<<eval.switches
      <<",\"nodes\":["<<nodes[0]<<","<<nodes[1]<<"],\"arena_high_bytes\":"<<engine.high*8
      <<",\"words_per_pair\":"<<once_count<<",\"words_compared\":"<<verified<<",\"cpu_ms\":";
  matrix(cpu);cout<<",\"gpu_ms\":";matrix(gpu_times);cout<<",\"with_transfer_ms\":[";
  for(size_t i=0;i<transfers.size();i++)cout<<(i?",":"")<<transfers[i];
  cout<<"]"<<extra.str()<<"}"<<endl;
  return 0;
} catch(const exception& e){cerr<<e.what()<<endl;return 1;}
