// Same one-worker process, shared-memory slots and owner code as CUDA.
// The CPU control reconstructs SEAL objects with fixed public metadata.
void serveCPU(Bus *bus,int lanes,const SEALContext&ctx,int rounds){
    Ciphertext x[3],answer;
    Evaluator ev(ctx);
    for(auto& u:x){
        u.resize(ctx,ctx.first_parms_id(),2);
        u.is_ntt_form()=true;u.correction_factor()=1;
    }
    bus->ready.store(1);
    int todo=lanes*rounds;
    while(todo){
        bool found=false;
        for(int i=0;i<lanes;i++){
            auto &slot=bus->slots[i];
            if(slot.state.load(memory_order_acquire)!=1)continue;
            for(int j=0;j<3;j++)memcpy(x[j].data(),slot.input+j*2*Limbs,ni/3);
            ev.sub(x[0],x[1],answer);ev.multiply_inplace(answer,x[2]);ev.add_inplace(answer,x[1]);
            memcpy(slot.output,answer.data(),no);
            slot.state.store(2,memory_order_release);
            --todo;found=true;
        }
        if(!found)_mm_pause();
    }
}
