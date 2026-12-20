// Up to eight products of two <60-bit residues fit exactly in 128 bits.
struct Acc128 { W lo,hi; };
VI Acc128 add_product(Acc128 x,W a,W b){
    W next=x.lo+a*b;
    return {next,x.hi+hi64(a,b)+(next<x.lo)};
}
VI W reduce128(Acc128 x,const Info&m){
    W lo=x.lo,hi=x.hi;
    W t=lo*m.hi,u=t+hi64(lo,m.lo),v=u+hi*m.lo;
    W quo=hi*m.hi+hi64(lo,m.hi)+(u<t)+hi64(hi,m.lo)+(v<u);
    return once(lo-quo*m.q,m.q);
}
// Read the diagonal directly from the original NTT source. Use its former
// space to hold the P row. Each thread computes both key components.
K(vr_switch_pair,W*out,const W*raised,const W*ek,const W*src,const Info*m,int l)
    const int a=i/N,r=a%(l+1),tile=a/(l+1),k=r==l?P:r;
    Acc128 lo{0,0},hi{0,0};
    for(int j=0;j<l;++j){
        int row=r==l?j:r;
        W x=r==j ? src[((tile*3+2)*l+j)*N+i%N]
                 : raised[((tile*l+row)*l+j)*N+i%N];
        const W* y=ek+((j*2)*KQ+k)*N+i%N;
        lo=add_product(lo,x,y[0]);
        hi=add_product(hi,x,y[KQ*N]);
    }
    const int index=(tile*2*(l+1)+r)*N+i%N;
    out[index]=reduce128(lo,m[k]);
    out[index+(l+1)*N]=reduce128(hi,m[k]);
}
