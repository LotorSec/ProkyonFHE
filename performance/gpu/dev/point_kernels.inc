// Fused pointwise operations for the fixed four-tile activation graph.
// CUDA: indexed by the uniform modulus lane. Avoid materializing each
// 128-byte by-value array in local memory for every thread.
#if defined(__CUDACC__) && (__CUDACC_VER_MAJOR__ >= 12)
#define PC const __grid_constant__ Scalar
#else
#define PC const Scalar
#endif
K(vr_pt_scalar,W*out,const W*a,const Info*m,int l,int c,int mode,PC k)
    int r=i/N%l;
    W q=m[r].q,x=a[i];
    if(mode==0)out[i]=((i/N/l)%c==0)?addm(x,k.k[r].v,q):x;
    if(mode==1)out[i]=fixmul(x,k.k[r],q);
    if(mode==2)out[i]=x?q-x:0;
}
// Compute all components from one read of each source polynomial.
// One lane owns one (tile, modulus, coefficient) in the output.
K(vr_pt_sq,W*out,const W*a,const Info*m,int l)
    const unsigned width=l*N,t=i/width,p=i%width;
    const Info&q=m[p/N];
    const W x=a[t*2*width+p],y=a[(t*2+1)*width+p];
    W cross=timesm(x,y,q);
    out[(t*3)*width+p]=timesm(x,x,q);
    out[(t*3+1)*width+p]=addm(cross,cross,q.q);
    out[(t*3+2)*width+p]=timesm(y,y,q);
}
K(vr_pt_mul,W*out,const W*a,const W*b,const Info*m,int l,int ca,int cb)
    const unsigned width=l*N,t=i/width,p=i%width;
    const Info&q=m[p/N];
    const unsigned off=t*(ca+cb-1)*width+p;
    const W x=a[t*ca*width+p],y=a[(t*ca+1)*width+p];
    const W u=b[t*cb*width+p],v=b[(t*cb+1)*width+p];
    out[off]=timesm(x,u,q);
    out[off+width]=addm(timesm(y,u,q),timesm(x,v,q),q.q);
    W z=timesm(y,v,q);
    if(cb==3){
        const W w=b[(t*cb+2)*width+p];
        z=addm(z,timesm(x,w,q),q.q);
        W high=timesm(y,w,q);
        if(ca==3){
            const W h=a[(t*ca+2)*width+p];
            z=addm(z,timesm(h,u,q),q.q);
            high=addm(high,timesm(h,v,q),q.q);
            out[off+4*width]=timesm(h,w,q);
        }
        out[off+3*width]=high;
    }
    out[off+2*width]=z;
}
// Fixed linear combinations use the original SEAL-encoded scalar words.
// Missing components of the weighting terms are implicit zeros.
K(vr_pt_affine,W*out,const W*base,const W*a,const W*b,const Info*m,
        int l,int c,PC ka,PC kb,int factor)
    const int r=i/N%l,tc=i/(N*l);
    const W q=m[r].q;
    W x=base[i];
    if(tc%c<2){
        unsigned at=(tc/c*2+tc%c)*N*l+i%(N*l);
        x=addm(x,fixmul(a[at],ka.k[r],q),q);
        if(b)x=addm(x,fixmul(b[at],kb.k[r],q),q);
    }
    if(factor==6)x=addm(x,addm(x,x,q),q);
    if(factor==4)x=addm(x,x,q);
    if(factor!=1)x=addm(x,x,q);
    out[i]=x;
}
// Softmax centers all four columns, then uses the unchanged scale metadata.
K(vr_pt_four,W*o0,W*o1,W*o2,W*o3,const W*s0,const W*s1,const W*s2,const W*s3,const Info*m,int l,int centered)
    W q=m[i/N%l].q,a=s0[i],b=s1[i],c=s2[i],d=s3[i];
    W sum=addm(addm(a,b,q),addm(c,d,q),q);
    if(centered){
        W aa=addm(a,a,q),bb=addm(b,b,q),cc=addm(c,c,q),dd=addm(d,d,q);
        o0[i]=subm(addm(aa,aa,q),sum,q);
        o1[i]=subm(addm(bb,bb,q),sum,q);
        o2[i]=subm(addm(cc,cc,q),sum,q);
        o3[i]=subm(addm(dd,dd,q),sum,q);
    }else o0[i]=sum;
}
K(vr_pt_low,W*out,const W*a,const W*b,const Info*m,int l,int keep)
    unsigned tc=i/(keep*N),p=i%(keep*N);
    W q=m[p/N].q,x=a[tc*l*N+p];
    x=addm(x,x,q);
    x=addm(x,x,q);
    if(tc%3!=2)x=subm(x,b[(tc/3*2+tc%3)*l*N+p],q);
    out[i]=x;
}
K(vr_pt_fourth,W*out,const W*a,const W*b,const W*c,const Info*m,int l,int comps,PC one)
    int r=i/N%l;
    W q=m[r].q,v=addm(a[i],addm(b[i],c[i],q),q);
    out[i]=subm((i/N/l)%comps==0 ? one.k[r].v : 0,v,q);
}
// LayerNorm contrasts and final reconstruction.
K(vr_pt_contrast,W*o0,W*o1,W*o2,const W*s0,const W*s1,const W*s2,const W*s3,const Info*m,int from,int l)
    unsigned p=i/(l*N)*from*N+i%(l*N);
    W q=m[i/N%l].q,a=s0[p],b=s1[p],c=s2[p],d=s3[p];
    W x=subm(a,b,q),y=subm(c,d,q);
    o0[i]=subm(addm(a,b,q),addm(c,d,q),q);
    o1[i]=addm(x,y,q);
    o2[i]=subm(x,y,q);
}
K(vr_pt_end,W*o0,W*o1,W*o2,W*o3,const W*s0,const W*s1,const W*s2,const Info*m,int l)
    W q=m[i/N%l].q,a=s0[i],b=s1[i],c=s2[i];
    W bc=addm(b,c,q),diff=subm(b,c,q);
    o0[i]=addm(a,bc,q);
    o1[i]=subm(a,bc,q);
    o2[i]=subm(diff,a,q);
    o3[i]=subm(0,addm(a,diff,q),q);
}
#undef PC
