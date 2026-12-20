"""Add optional, exact pointwise fusion to the generated evaluator only."""
def point_ops(body):
    def replace(old,new):
        nonlocal body
        if body.count(old)!=1:
            raise ValueError("Pointwise schedule no longer matches: "+old)
        body=body.replace(old,new)
    def guarded(start,stop,fast):
        a=body.index(start)
        b=body.index(stop,a)+len(stop)
        old=body[a:b]
        replace(old,'if(ev.point){\n'+fast+'\n    }else{\n    '+old+'\n    }')

    guarded('for(int i=0;i<int(in.size());i++)ev.mod_switch_to','ev.sub(x,y,contrast[2]);\n    }',
        '      for(int tile=0;tile<tiles;tile++)ev.pt_contrast(in.data()+4*tile,w.data()+3*tile,start->parms_id());')
    guarded('ev.add_inplace(y,weighted(t[j]', 'y.scale()));',
        '      y=ev.pt_affine(y,t[j],constant(t[j],a[0],y.scale()/t[j].scale()));')
    replace('C x=weighted(sq[j],a[k],group[j].scale());','''C x;
      if(ev.point) {
        const auto s=group[j].scale();
        x=ev.pt_affine(group[j],sq[j],constant(sq[j],a[k],s/sq[j].scale()),
                       &t[j],constant(t[j],a[k+1],s/t[j].scale()),i%3==0 ? 6 : i%3==2 ? 4 : 2);
      }else{
      x=weighted(sq[j],a[k],group[j].scale());''')
    replace('ev.add_inplace(x,x);x.scale()*=2.;','ev.add_inplace(x,x);\n      }\n      x.scale()*=2.;')
    guarded('ev.add_inplace(last,weighted(move(sq[tile])','weighted(move(t[tile]),a[12],last.scale()));',
        '''      last=ev.pt_affine(last,sq[tile],constant(sq[tile],a[11],last.scale()/sq[tile].scale()),
                         &t[tile],constant(t[tile],a[12],last.scale()/t[tile].scale()));''')
    guarded('C bc, bmc;','ev.negate_inplace(out[4 * tile + 3]);',
        '      ev.pt_end(terms,out.data()+4*tile);')
    replace('C l=weighted(z,a[2],q.scale());\n    ev.add_inplace(l,q);','''C l;
    if(ev.point)l=ev.pt_affine(q,z,constant(z,a[2],q.scale()/z.scale()));
    else { l=weighted(z,a[2],q.scale());ev.add_inplace(l,q); }''')
    replace('C r=weighted(move(z),a[4],q.scale());','''C r;
    if(ev.point)r=ev.pt_affine(q,z,constant(z,a[4],q.scale()/z.scale()),&u,constant(u,a[5],q.scale()/u.scale()));
    else{
    r=weighted(move(z),a[4],q.scale());''')
    replace('ev.add_inplace(r,weighted(move(u),a[5],q.scale()));','ev.add_inplace(r,weighted(move(u),a[5],q.scale()));\n    }')
    guarded('ev.add_inplace(v,weighted(u','v.scale()));',
        '      v=ev.pt_affine(v,u,constant(u,2*a[2]-a[1]*a[1],v.scale()/u.scale()));')
    replace('for (int j=0;j<n/4;j++) total[j]=sum(in,4*j);','''for (int j=0;j<n/4;j++) {
        if(ev.point)ev.pt_four(in.data()+4*j,h.data()+4*j,true);
        else total[j]=sum(in,4*j);
      }''')
    replace('ev.add(in[i],in[i],h[i]);','if(!ev.point){\n        ev.add(in[i],in[i],h[i]);')
    replace('ev.sub_inplace(h[i],total[i/4]);','ev.sub_inplace(h[i],total[i/4]);\n        }')
    replace('means[j]=sum(h,4*j);','if(ev.point)ev.pt_four(h.data()+4*j,&means[j],false);\n        else means[j]=sum(h,4*j);')
    replace('auto &v=h[r];','auto &v=h[r];\n            if(ev.point){v=ev.pt_low(v,means[j],level->parms_id());continue;}')
    guarded('C fourth=out[4*j];','out[4*j+3]=shift(move(fourth),1.);',
        '      out[4*j+3]=ev.pt_fourth(out.data()+4*j,constant(out[4*j],1.,out[4*j].scale()));')
    return body
