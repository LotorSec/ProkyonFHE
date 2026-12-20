"""Generate a second driver for full client wall time and true complex inputs."""
from pathlib import Path
from patch5 import sub
def driver(src):
    s=sub(src,'    auto refill=[&](int idx,int kind){','''    const bool complex5=env5("COMPLEX5",0)!=0;
    valid5(mode==1 && profile_outputs && slots==32768,"cycle driver needs full slots, graph mode and profiling");
    valid5(!complex5 || env5("VR5_REAL_ONLY",0)==0,"real-only variant cannot process complex input");
    std::cout << "DOMAIN5 " << (complex5 ? "complex" : "real") << std::endl;
    Clock::time_point cycle_start;
    auto refill=[&](int idx,int kind){''')
    s=sub(s,'            for(double r:v.values)expected.emplace_back(r,0.);','''            if(complex5){
                auto q=fixtures::input_vector(500000000u+(idx*(slots/16))+j,true);
                for(size_t k=0;k<v.values.size();++k)expected.emplace_back(v.values[k]*.6875,q.values[k]*.6875);
            }else for(double r:v.values)expected.emplace_back(r,0.);''')
    s=sub(s,'        CT fresh;', '''        // Synthetic generation precedes wall timing. Begin at encoding.
        cycle_start=Clock::now();
        CT fresh;''')
    s=sub(s,'        std::vector<Complex> target=expected;\n        int j=0;', '''        const auto post_square=Clock::now();
        Clock::time_point done4;
        double max_l2=0.;
        int j=0;''')
    s=sub(s,'        for(auto* v:{&result,&y2,&y4}){','''        // Return the final answer first, then perform both diagnostic checks.
        for(auto* v:{&y4,&result,&y2}){
            j=v==&result ? 0 : v==&y2 ? 1 : 2;''')
    s=sub(s,'decoded.size()==target.size()','decoded.size()==expected.size()')
    s=sub(s,'                const auto diff=decoded[k]-target[k];','''                auto ref=expected[k];
                if(j>=1)ref*=ref;
                if(j>=2)ref*=ref;
                const auto diff=decoded[k]-ref;
                max_l2=std::max(max_l2,std::abs(diff));''')
    s=sub(s,'                target[k]*=target[k];','')
    s=sub(s,'            ++j;', '''            if(j==2)done4=Clock::now();''')
    s=sub(s,'        if(write && profile_outputs)for(int o=0;o<3;++o)','''        const auto done_all=Clock::now();
        valid5(max_l2 < .001,"complex error rejected");
        if(write)std::cout<<"W5 "<<index<<" "<<kind<<" "<<duration(cycle_start,begin)<<" "
            <<duration(end,post_square)<<" "<<duration(cycle_start,done4)<<" "<<duration(cycle_start,done_all)
            <<" "<<max_l2<<'\\n';
        if(write && profile_outputs)for(int o=0;o<3;++o)''')
    return s
def generate():
    Path('cycle_driver.cpp').write_text(driver(Path('cheddar_driver.cpp').read_text()))
    r=Path('cheddar_link.py').read_text().replace('cheddar_driver.cpp','cycle_driver.cpp').replace('driver5.o','driver_cycle5.o').replace("target=base/'cheddar5'","target=base/'cycle5'")
    assert "target=base/'cycle5'" in r
    Path('cycle_link.py').write_text(r)
    t=Path('cheddar_trials.py').read_text().replace("cheddar/build/cheddar5","cheddar/build/cycle5").replace("cfg=vars(a).copy()","cfg=vars(a).copy()\n    cfg['complex']=int(os.environ.get('COMPLEX5','0'))")
    assert "exe=Path('cheddar/build/cycle5')" in t
    t=sub(t,"                require(code==0,'nonzero exit')","""                require(code==0,'nonzero exit')
                expected_domain='complex' if cfg['complex'] else 'real'
                require('DOMAIN5 '+expected_domain in t.splitlines(),'wrong domain')
                require(sum(line.startswith('W5 ') for line in t.splitlines())==2*a.count,'incomplete wall timings')""")
    Path('cycle_trials.py').write_text(t)
if __name__=='__main__':generate()
