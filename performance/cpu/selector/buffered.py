"""Isolated read batching experiment. Rebuilds one SEAL source component.
This script does not edit the dependency directory. The generator, entropy
source, distribution, coefficient mapping and every arithmetic stage are unchanged.
"""
import hashlib,sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
assert hashlib.sha256(s.encode()).hexdigest()=='93eedac214990633c3ef3795ca151fd67d5b26702d9462e04db8da5b6df20b3c'
def rep(a,b):
 global s
 assert s.count(a)==1,a
 s=s.replace(a,b)
rep('using namespace std;', '''using namespace std;
namespace seal::util {
namespace {
template<class T,size_t Size>
struct WordBuffer {
 T data[Size];
 ~WordBuffer(){seal_memzero(data,sizeof(data));}
};
class BufferedWordStream {
 public:
 using result_type=RandomToStandardAdapter::result_type;
 static constexpr result_type min(){return RandomToStandardAdapter::min();}
 static constexpr result_type max(){return RandomToStandardAdapter::max();}
 BufferedWordStream(std::shared_ptr<UniformRandomGenerator> generator, size_t count)
 : original(generator),n(count==4096?count:0) {
  if(n)generator->generate(n*sizeof(result_type),reinterpret_cast<seal_byte*>(block.data));
 }
 result_type operator()(){
  // Exactly one full word per distribution call at minimum. Rejection
  // draws beyond the prefetched range continue on the same stream.
  return cursor<n?block.data[cursor++]:original();
 }
 size_t consumed()const{return cursor;}
 size_t size()const{return n;}
 private:
 RandomToStandardAdapter original;
 size_t cursor=0,n=0;
 WordBuffer<result_type,4096> block;
};
}
}
''')
rep('RandomToStandardAdapter engine(prng);\n            uniform_int_distribution<uint64_t> dist(0, 2);',
    'BufferedWordStream engine(prng,coeff_count);\n            uniform_int_distribution<uint64_t> dist(0, 2);')
rep('        }\n\n        void sample_poly_normal(','''            if(engine.consumed()!=engine.size())throw logic_error("Unexpected ternary consumption");
        }

        void sample_poly_normal(''')
rep('            auto cbd = [&]() {\n                unsigned char x[6];\n                prng->generate(6, reinterpret_cast<seal_byte *>(x));',
    '''            WordBuffer<unsigned char,6*4096> bytes;
            size_t cursor=0;
            if(coeff_count==4096)prng->generate(sizeof(bytes.data),reinterpret_cast<seal_byte*>(bytes.data));
            auto cbd = [&]() {
                unsigned char x[6];
                if(coeff_count==4096){
                   memcpy(x,bytes.data+cursor,6);
                   cursor+=6;
                } else prng->generate(6,reinterpret_cast<seal_byte*>(x));''')
Path('bin/buffered.cpp').write_text(s)
# Independently link the two alternate functions for an exact comparison
# with the unchanged installed library, including subsequent RNG bytes.
test=s[:s.index('        void sample_poly_uniform(')]+'\n    }\n}\n'
test=test.replace('void sample_poly_','void compare_sample_poly_')
Path('bin/compare_read.cpp').write_text(test)
