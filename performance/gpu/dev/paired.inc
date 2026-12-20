  // Reuse the same keys, polynomials, encrypted input and reference for the
  // three schedules. Run all six permutations to balance order and clocks.
  if(getenv("VR_MATCHED")){
    check(!getenv("VR_STAGED")&&!getenv("VR_SEPARATE"));
    const int reps=36;
    setenv("VR_STAGED","1",1);
    gpu::Engine staged(argv[3]);gpu::Eval se(staged,ctx,r);gpu::Worker sw(se);
    auto si=se.inputs(in);gpu::V so[2];
    for(int i=0;i<2;i++){
      if(i)staged.nextArena();
      staged.begin();so[i]=sw.run(si,coeff,i==0);staged.finish(i);
    }
    unsetenv("VR_STAGED");setenv("VR_SEPARATE","1",1);
    gpu::Engine separate(argv[3]);gpu::Eval fe(separate,ctx,r);gpu::Worker fw(fe);
    auto fi=fe.inputs(in);gpu::V fo[2];
    for(int i=0;i<2;i++){
      if(i)separate.nextArena();
      separate.begin();fo[i]=fw.run(fi,coeff,i==0);separate.finish(i);
    }
    unsetenv("VR_SEPARATE");
    gpu::Engine *dev[]={&staged,&separate,&engine};
    gpu::Eval *evaluator[]={&se,&fe,&eval};
    gpu::V *answers[]={so,fo,outputs};
    auto both=[](gpu::Engine& e,int first){
      ok(cuGraphLaunch(e.graphs[first],e.stream));
      ok(cuGraphLaunch(e.graphs[1-first],e.concurrent?e.peer:e.stream));
      ok(cuStreamSynchronize(e.stream));
      if(e.concurrent)ok(cuStreamSynchronize(e.peer));
    };
    for(int j=0;j<15;j++)for(auto e:dev)both(*e,j%2);
    array<int,3> order={0,1,2};
    extra<<",\"matched_ms\":[";
    for(int k=0;k<reps;k++){
      double result[3];
      for(int index:order){
        double start=now();both(*dev[index],k%2);
        result[index]=1000*(now()-start);
      }
      extra<<(k?",[":"[")<<result[0]<<","<<result[1]<<","<<result[2]<<"]";
      if(k%6==5){
        for(int i=0;i<3;i++)for(int op=0;op<2;op++)
          compare(gold[op],evaluator[i]->results(answers[i][op]),op);
      }
      next_permutation(order.begin(),order.end());
    }
    extra<<"]";
  }
