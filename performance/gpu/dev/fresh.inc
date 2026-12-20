  // Local full round trip. No socket or remote transport. Keys and graph
  // already exist. Different ciphertext randomness on every public encryption.
  if(getenv("VR_FRESH")){
    auto sm=decode(gold[0]);auto ln=decode(gold[1]);
    rotate(sm.begin(),sm.end()-4*slots,sm.end());
    rotate(ln.begin(),ln.end()-4*slots,ln.end());
    double worst=0;
    extra<<",\"fresh_ms\":[";
    for(int k=0;k<cycles;k++){
      double b=now();auto fresh=sealInputs();double c=now();
      eval.replace(inputs,fresh);ok(cuCtxSynchronize());
      ok(cuGraphLaunch(engine.graphs[0],engine.stream));engine.replay(1);
      auto a0=eval.results(outputs[0]),a1=eval.results(outputs[1]);double d=now();
      auto v=decode(a0),w=decode(a1);double end=now();
      for(size_t j=0;j<v.size();j++){
        check(isfinite(v[j])&&isfinite(w[j]));
        worst=max({worst,abs(v[j]-sm[j]),abs(w[j]-ln[j])});
      }
      if(k==0||k==cycles-1){
        compare(worker.run(fresh,coeff,true),a0,0);
        compare(worker.run(fresh,coeff,false),a1,1);
      }
      extra<<(k?",[":"[")<<1000*(c-b)<<","<<1000*(d-c)<<","<<1000*(end-d)<<"]";
    }
    extra<<"],\"fresh_vs_first_max\":"<<worst;
    check(worst<1e-6);
  }
