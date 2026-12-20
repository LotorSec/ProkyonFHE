  // Compare identical keys, inputs, outputs and CPU references on the same GPU.
  // Exclude setup and conversions, exactly as in matched_ms. Time complete pairs.
  if(const char* refimage=getenv("VR_SCREEN")){
    check(engine.radix && engine.fast && eval.point);
    struct Trial{
        unique_ptr<gpu::Engine> e;
        unique_ptr<gpu::Eval> v;
        gpu::V in,ans[2];
        size_t nodes=0;
    };
    Trial variants[4];
    for(int j=0;j<4;j++){
        auto &t=variants[j];
        t.e=make_unique<gpu::Engine>(j==0?refimage:argv[3]);
        check(t.e->radix==(j!=0));
        t.e->fast=j==2;
        t.v=make_unique<gpu::Eval>(*t.e,ctx,r);
        t.v->point=j==3;
        gpu::Worker model(*t.v);
        t.in=t.v->inputs(in);
        for(int op=0;op<2;op++) {
            if(op)t.e->nextArena();
            t.e->begin();t.ans[op]=model.run(t.in,coeff,op==0);t.e->finish(op);
        }
        check(t.v->switches==eval.switches);
    }
    auto both=[&](int mode,int first){
        auto& e=mode<4?*variants[mode].e:engine;
        ok(cuGraphLaunch(e.graphs[first],e.stream));
        ok(cuGraphLaunch(e.graphs[1-first],mode==5?e.peer:e.stream));
        ok(cuStreamSynchronize(e.stream));
        if(mode==5)ok(cuStreamSynchronize(e.peer));
    };
    auto verify=[&](int mode){
        for(int op=0;op<2;op++)
            compare(gold[op],mode<4?variants[mode].v->results(variants[mode].ans[op]):eval.results(outputs[op]),op);
    };
    for(int j=0;j<12;j++)for(int i=0;i<6;i++){
        both(i,j%2);
        if(j==11)verify(i);
    }
    extra<<",\"screen_nodes\":[";
    for(auto& t:variants)extra<<t.e->launches<<",";
    extra<<engine.launches<<","<<engine.launches<<"],\"screen_ms\":[";
    // Balanced order, each variant visits every timing position.
    const int order[]={0,1,5,2,4,3};
    for(int k=0;k<36;k++){
        double ms[6];
        for(int pos:order){
            int i=(pos+k)%6;
            auto t=now();both(i,(k/6+k)%2);ms[i]=1000*(now()-t);
        }
        extra<<(k?",[":"[");
        for(int i=0;i<6;i++)extra<<(i?",":"")<<ms[i];
        extra<<"]";
        if(k%6==5)for(int i=0;i<6;i++){both(i,k%2);verify(i);}
    }
    extra<<"]";
  }
