// Each cycle has nested timings. The inner window starts with four staged
// columns and ends with both encrypted replies in page-locked host memory.
// The outer window also copies to and from reusable SEAL ciphertexts.
// Geometry, input validity and output metadata are fixed by the earlier
// rotated-input replay. No key material is present in this staging area.
{
  struct Segment {
    CUdeviceptr gpu;
    size_t offset, length;
  };
  size_t total=0;
  auto reserve_segment=[&](const gpu::C& v){
    Segment s{reinterpret_cast<CUdeviceptr>(v.data()),total,sizeof(W)*v.count()};
    total+=s.length;
    return s;
  };
  Segment send[4],recv[8];
  for(int i=0;i<4;i++)send[i]=reserve_segment(inputs.at(i));
  const size_t sent=total;
  V packed[2]={V(16),V(16)};
  for(int op=0;op<2;op++)for(int i=0;i<4;i++){
    const auto& v=outputs[op].at(i);
    recv[op*4+i]=reserve_segment(v);
    for(int t=0;t<4;t++){
      auto& x=packed[op][4*t+i];
      x.resize(ctx,v.id,v.c);x.is_ntt_form()=true;x.scale()=v.value;
    }
  }
  auto nbytes=[](const Ciphertext& x){
    return sizeof(W)*x.size()*x.coeff_modulus_size()*x.poly_modulus_degree();
  };
  for(int i=0;i<16;i++){
    check(4*nbytes(in.at(i))==send[i%4].length);
    for(int op=0;op<2;op++)check(4*nbytes(packed[op][i])==recv[op*4+i%4].length);
  }
  check(total-sent==sizeof(W)*once_count);
  void* raw=nullptr;
  ok(cuMemHostAlloc(&raw,total,0));
  auto release=[&](void* p){cuStreamSynchronize(engine.stream);cuMemFreeHost(p);};
  unique_ptr<void,decltype(release)> pinned(raw,release);
  auto host=static_cast<unsigned char*>(raw);
  auto tile_ptr=[&](Segment s,int t){return host+s.offset+t*(s.length/4);};
  D dma,pack;
  for(int iteration=-1;iteration<cycles;iteration++){
    const double outer=now();
#pragma omp parallel for schedule(static)
    for(int i=0;i<16;i++){
      auto s=send[i%4];
      memcpy(tile_ptr(s,i/4),in[i].data(),s.length/4);
    }
    const double inner=now();
    for(auto s:send)ok(cuMemcpyHtoDAsync(s.gpu,host+s.offset,s.length,engine.stream));
    for(int j=0;j<2;j++)ok(cuGraphLaunch(engine.graphs[(j+iteration+2)%2],engine.stream));
    for(auto s:recv)ok(cuMemcpyDtoHAsync(host+s.offset,s.gpu,s.length,engine.stream));
    ok(cuStreamSynchronize(engine.stream));
    const double done=now();
#pragma omp parallel for schedule(static)
    for(int j=0;j<32;j++){
      auto s=recv[(j/16)*4+j%4];
      memcpy(packed[j/16][j%16].data(),tile_ptr(s,(j%16)/4),s.length/4);
    }
    const double end=now();
    if(iteration>=0){
      dma.push_back(1000*(done-inner));
      pack.push_back(1000*(end-outer));
    }
    for(int op=0;op<2;op++)compare(gold[op],packed[op],op);
  }
  extra<<",\"pinned_input_bytes\":"<<sent<<",\"pinned_output_bytes\":"<<total-sent;
  auto write_timings=[&](const char* key,const D& samples){
    extra<<",\""<<key<<"\":[";
    for(size_t i=0;i<samples.size();i++)extra<<(i?",":"")<<samples[i];
    extra<<"]";
  };
  write_timings("pinned_ms",dma);
  write_timings("pinned_pack_ms",pack);

  if(getenv("VR_PIN_END")){
    auto sm=decode(gold[0]),ln=decode(gold[1]);
    rotate(sm.begin(),sm.end()-4*slots,sm.end());
    rotate(ln.begin(),ln.end()-4*slots,ln.end());
    D all,owner,roundtrip,finish;
    double worst=0;
    for(int iteration=-1;iteration<cycles;iteration++){
      const double start=now();
      auto fresh=sealInputs();
    const double outer=now();
#pragma omp parallel for schedule(static)
    for(int i=0;i<16;i++){
      auto s=send[i%4];
      memcpy(tile_ptr(s,i/4),fresh[i].data(),s.length/4);
    }
    const double inner=now();
    for(auto s:send)ok(cuMemcpyHtoDAsync(s.gpu,host+s.offset,s.length,engine.stream));
    for(int j=0;j<2;j++)ok(cuGraphLaunch(engine.graphs[(j+iteration+2)%2],engine.stream));
    for(auto s:recv)ok(cuMemcpyDtoHAsync(host+s.offset,s.gpu,s.length,engine.stream));
    ok(cuStreamSynchronize(engine.stream));
    const double done=now();
#pragma omp parallel for schedule(static)
    for(int j=0;j<32;j++){
      auto s=recv[(j/16)*4+j%4];
      memcpy(packed[j/16][j%16].data(),tile_ptr(s,(j%16)/4),s.length/4);
    }
    const double end=now();

      auto v=decode(packed[0]),w=decode(packed[1]);
      const double decoded=now();
      for(size_t j=0;j<v.size();++j){
        check(isfinite(v[j])&&isfinite(w[j]));
        worst=max({worst,abs(v[j]-sm[j]),abs(w[j]-ln[j])});
      }
      if(iteration>=0){
        all.push_back(1000*(decoded-start));owner.push_back(1000*(outer-start));
        roundtrip.push_back(1000*(end-outer));finish.push_back(1000*(decoded-end));
      }
      if(iteration==0||iteration==cycles-1){
        for(int j=0;j<2;j++)compare(worker.run(fresh,coeff,j==0),packed[j],j);
      }
    }
    check(worst<1e-6);
    extra<<",\"pin_fresh_vs_first_max\":"<<worst;
    write_timings("pin_fresh_total_ms",all);
    write_timings("pin_fresh_owner_ms",owner);
    write_timings("pin_fresh_worker_ms",roundtrip);
    write_timings("pin_fresh_decode_ms",finish);
  }
}
