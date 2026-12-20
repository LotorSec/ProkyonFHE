import client5
from pathlib import Path
import json
orig=Path('Encode.cpp').read_text()
src=client5.transform(orig).split(client5.COPY)[1].split('\n}\n\ntemplate <typename word>')[0]
big=Path('BigInt_gmp.cpp').read_text().replace('#include "common/Assert.h"','#include <cassert>\n#define AssertFalse(b,msg) assert(!(b))').replace('"core/BigInt.h"','"BigInt.h"')
out=client5.INC+'''#include <complex>
#include <iostream>
#include <chrono>
#include <vector>
#include <random>
#include <string>
'''+big+'''
namespace cheddar {
using Complex=std::complex<double>;
template<typename word>void decode5(std::vector<Complex> &data,int num_slots,int degree,
    const std::vector<word> &primes, const std::vector<word> &intt_res, double scale){
  int half_degree=degree/2,gap=half_degree/num_slots,num_total_primes=primes.size();
  data.resize(num_slots);
'''+src+r'''
}
void run(const std::string &label,const std::vector<uint32_t> &primes, int num_slots, double scale){
  int degree=65536;
  std::mt19937 gen(1235771);
  std::vector<uint32_t> v(primes.size()*degree);
  for (size_t j=0;j<primes.size();j++)
    for(int i=0;i<degree;++i) {
      int slot=(i%(degree/2))/(degree/2/num_slots);
      v[j*degree+i]=slot==0?0:slot==1?primes[j]-1:slot==2?1:gen()%primes[j];
    }
  std::vector<Complex> ref, cand;
  auto run1=[&](const char *mode, const char *threads, std::vector<Complex> &dest){
    setenv("CHEDDAR_DECODE",mode,1);
    setenv("CHEDDAR_THREADS",threads,1);
    auto t0=std::chrono::steady_clock::now();
    decode5(dest,num_slots,degree,primes,v,scale);
    auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    std::cout<<label<<" slots="<<num_slots<<" n="<<primes.size()<<" "<<mode<<" "<<threads<<" "<<ms<<" ms\n";
  };
  run1("check","8",ref);
  for(auto t:{"1","3","8","16"}) {
    run1("fast",t,cand);
    if(memcmp(cand.data(),ref.data(),cand.size()*sizeof(Complex))) std::abort();
  }
}
}
int main(){
'''
for idx,path in enumerate(sorted(Path('.').glob('bootparam*.json'))):
    cfg=json.loads(path.read_text())
    lvl=cfg['default_encryption_level']
    for l in ([lvl,lvl-1,lvl-2,0] if idx==2 else [lvl]):
        a,b=cfg['level_config'][l]
        primes=cfg['main_primes'][:a]+cfg['terminal_primes'][:b]
        scale=2.**cfg['log_default_scale']
        out+='  cheddar::run("'+path.stem+'_'+str(l)+'",{'+','.join(map(str,primes))+'},'+('32768' if l else '16')+','+str(scale)+');\n'
out+='}\n'
Path('local.cpp').write_text(out)
