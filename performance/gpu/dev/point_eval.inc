// Pointwise fusion is opt-in and keeps the staged and separate controls intact.
bool point=std::getenv("VR_POINT") && !std::strcmp(std::getenv("VR_POINT"),"1") &&
    !std::getenv("VR_STAGED") && !std::getenv("VR_SEPARATE");
void pt_check(const C& a,const C& b) const {
    insist(a.id==b.id && a.c==b.c && abs(a.value/b.value-1.)<1e-12,"pointwise geometry");
}
C pt_affine(const C& base,const C& a,Scalar ka,const C* b=nullptr,Scalar kb={},int factor=1){
    insist(a.id==base.id && a.c==2 && (factor==1||factor==2||factor==4||factor==6),"affine inputs");
    if(b)insist(b->id==base.id && b->c==2,"affine second input");
    auto z=make(base.l,base.c,base.value);
    CALL(vr_pt_affine,z.count(),z.data(),base.data(),a.data(),b?b->data():nullptr,m,base.l,base.c,ka,kb,factor);
    return z;
}
void pt_four(const C* x,C* out,bool centered){
    for(int i=1;i<4;i++)pt_check(x[0],x[i]);
    W* p[4]{};
    for(int i=0;i<(centered?4:1);i++){
        out[i]=make(x->l,x->c,x->value);
        p[i]=out[i].data();
    }
    CALL(vr_pt_four,x->count(),p[0],p[1],p[2],p[3],x[0].data(),x[1].data(),x[2].data(),x[3].data(),m,x->l,int(centered));
}
C pt_low(const C& a,const C& b,const parms_id_type& id){
    insist(a.c==3 && b.c==2 && a.id==b.id && abs(a.value*4/b.value-1.)<1e-12, "projection inputs");
    unsigned l=a.l;
    while(l && levels[l]!=id)--l;
    auto z=make(l,a.c,a.value*4.);
    CALL(vr_pt_low,z.count(),z.data(),a.data(),b.data(),m,a.l,l);
    return z;
}
C pt_fourth(const C* x,Scalar one){
    pt_check(x[0],x[1]);pt_check(x[0],x[2]);
    auto z=make(x->l,x->c,x->value);
    CALL(vr_pt_fourth,z.count(),z.data(),x[0].data(),x[1].data(),x[2].data(),m,x->l,x->c,one);
    return z;
}
void pt_contrast(const C* x,C* out,const parms_id_type& id){
    for(int i=1;i<4;i++)pt_check(x[0],x[i]);
    unsigned l=x->l;
    while(l && levels[l]!=id)--l;
    for(int i=0;i<3;i++)out[i]=make(l,x->c,x->value);
    CALL(vr_pt_contrast,out->count(),out[0].data(),out[1].data(),out[2].data(),x[0].data(),x[1].data(),x[2].data(),x[3].data(),m,x->l,l);
}
void pt_end(const C* x,C* out){
    pt_check(x[0],x[1]);pt_check(x[0],x[2]);
    for(int i=0;i<4;i++)out[i]=make(x->l,x->c,x->value);
    CALL(vr_pt_end,x->count(),out[0].data(),out[1].data(),out[2].data(),out[3].data(),x[0].data(),x[1].data(),x[2].data(),m,x->l);
}
