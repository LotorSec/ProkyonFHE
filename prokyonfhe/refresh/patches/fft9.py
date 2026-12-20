"""Reorder only public-index lookups in the existing Cheddar host transforms."""
def change(src):
 for inv in [False,True]:
    name='SpecialIFFT' if inv else 'SpecialFFT'
    start=src.index('\n',src.index('::'+name+'('))+1
    end=src.index('\n}',start)
    old=src[start:end]
    assert old.count('BitReverseVector(data);')==1 and old.count('param_.GetGaloisFactor(j)')==1
    new=old.replace('BitReverseVector(data);', '''for (int i=1,j=0; i<num_slots; ++i) {
    int b=num_slots>>1;
    while (j & b) {j^=b;b>>=1;}
    j|=b;
    if(i<j)std::swap(data[i],data[j]);
  }''')
    new=new.replace('  int num_slots = data.size();','''  int num_slots = data.size();
  std::vector<int> factors(num_slots/2);
  for(int k=0;k<num_slots/2;k++) factors[k]=param_.GetGaloisFactor(k);
  std::vector<Complex> stage(num_slots/2);''')
    line=next(l for l in old.splitlines() if 'param_.GetGaloisFactor(j)' in l)
    new=new.replace(line+'\n','').replace('twiddle_factors_[twiddle_index]','stage[j]')
    new=new.replace('    int gap = M_ / st8;', '''    int gap = M_ / st8;
    for(int j=0;j<stride;j++){
'''+line.replace('param_.GetGaloisFactor(j)','factors[j]')+'''
      stage[j]=twiddle_factors_[twiddle_index];
    }''')
    src=src[:start]+'''  if (data.size()==32768 && M_==131072) {
  auto faster=[&](std::vector<Complex> &data) {
'''+new+'''
  };
  const char* mode9=std::getenv("CHEDDAR_DECODE");
  if(mode9 && std::strcmp(mode9,"check")==0){
    auto copy=data;
    faster(copy);
    auto original=[&](std::vector<Complex> &data){
'''+old+'''
    };
    original(data);
    if(copy.size()!=data.size()||std::memcmp(copy.data(),data.data(),data.size()*sizeof(Complex)))
       throw std::runtime_error("special FFT mismatch");
    std::fprintf(stderr,"EXACT9 '''+name+''' 32768\\n");
  } else faster(data);
  return;
  }
'''+old+src[end:]
 return src
