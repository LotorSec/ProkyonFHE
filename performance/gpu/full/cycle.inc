  if(getenv("VR_FULL_COUNT")){
    const int samples=stoi(getenv("VR_FULL_COUNT"));
    check(samples>=2 && samples<=256);
    auto ref=read_vec(dir+"truth",8*rows);
    V fresh(16);
    D v(4*rows),w(4*rows);
    CUevent uploaded{},computed{};
#ifdef PROKYON_OPT
#include "owner.inc"
    check(engine.fast && engine.radix && eval.point);
    ok(cuEventCreate(&uploaded,CU_EVENT_DISABLE_TIMING));
    ok(cuEventCreate(&computed,CU_EVENT_DISABLE_TIMING));
#endif
    D prep,transfer,decoding,elapsed,verified_ms;
    double peak=0,peak_sum=0;
    for(int i=-2;i<samples;i++){
        const double start=now();
#ifdef PROKYON_OPT
        fast_owner.prepare(fresh);
        double ready=now();
#else
        fresh=sealInputs();
        double ready=now();
#pragma omp parallel for schedule(static)
        for(int k=0;k<16;k++){
            auto s=send[k%4];
            memcpy(tile_ptr(s,k/4),fresh[k].data(),s.length/4);
        }
#endif
        for(auto s:send)ok(cuMemcpyHtoDAsync(s.gpu,host+s.offset,s.length,engine.stream));
#ifdef PROKYON_OPT
        // Peer only reads the four inputs after the upload completes.
        // Its result is transferred as soon as LayerNorm is done, independently
        // of the longer Softmax graph. A final wait joins both transfers.
        ok(cuEventRecord(uploaded,engine.stream));
        ok(cuStreamWaitEvent(engine.peer,uploaded,0));
        ok(cuGraphLaunch(engine.graphs[0],engine.stream));
        ok(cuGraphLaunch(engine.graphs[1],engine.peer));
        for(int j=0;j<8;j++){
            auto s=recv[j];
            ok(cuMemcpyDtoHAsync(host+s.offset,s.gpu,s.length,j<4?engine.stream:engine.peer));
        }
        ok(cuEventRecord(computed,engine.peer));
        ok(cuStreamWaitEvent(engine.stream,computed,0));
        ok(cuStreamSynchronize(engine.stream));
        double completed=now();
        fast_owner.finish(v,w);
#else
        for(int j=0;j<2;j++)ok(cuGraphLaunch(engine.graphs[(j+i+2)%2],engine.stream));
        for(auto s:recv)ok(cuMemcpyDtoHAsync(host+s.offset,s.gpu,s.length,engine.stream));
        ok(cuStreamSynchronize(engine.stream));
#pragma omp parallel for schedule(static)
        for(int j=0;j<32;j++){
            auto s=recv[(j/16)*4+j%4];
            memcpy(packed[j/16][j%16].data(),tile_ptr(s,(j%16)/4),s.length/4);
        }
        double completed=now();
        v=decode(packed[0]);w=decode(packed[1]);
#endif
        const double decoded=now();
        check(v.size()==4*rows && w.size()==4*rows);
        for(size_t j=0;j<4*rows;++j){
            check(isfinite(v[j]) && isfinite(w[j]));
            peak=max({peak,abs(v[j]-ref[j]),abs(w[j]-ref[4*rows+j])});
            if(j%4==0)peak_sum=max(peak_sum,abs((v[j]+v[j+1]+v[j+2]+v[j+3])-1.));
        }
        check(peak<1e-6 && peak_sum<1e-6);
        const double checked=now();
        if(i>=0){
            prep.push_back(1000*(ready-start));
            transfer.push_back(1000*(completed-ready));
            decoding.push_back(1000*(decoded-completed));
            elapsed.push_back(1000*(decoded-start));
            verified_ms.push_back(1000*(checked-start));
        }
        if(i==0||i==samples-1){
            for(int j=0;j<2;j++)compare(worker.run(fresh,coeff,j==0),packed[j],j);
        }
        // Match the original internal timing boundary, excluding temporary destruction.
#ifndef PROKYON_OPT
        fresh.clear();
#endif
    }
#ifdef PROKYON_OPT
    ok(cuEventDestroy(computed));ok(cuEventDestroy(uploaded));
#endif
    extra<<",\"cycle_peak\":"<<peak<<",\"cycle_sum_error\":"<<peak_sum;
    write_timings("cycle_prepare_ms",prep);
    write_timings("cycle_transfer_eval_ms",transfer);
    write_timings("cycle_decode_ms",decoding);
    write_timings("cycle_total_ms",elapsed);
    write_timings("cycle_checked_ms",verified_ms);
  }
