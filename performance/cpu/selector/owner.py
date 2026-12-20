from pathlib import Path
s=Path('early.cpp').read_text()
def rep(a,b):
 global s
 assert s.count(a)==1,a
 s=s.replace(a,b)
rep('Tick receive_reply(Buffer &r) {','Tick receive_reply(Buffer &r, bool read_in_place=false) {')
rep('      memcpy(r.data(), shared->reply, r.size());','      if(!read_in_place) memcpy(r.data(), shared->reply, r.size());')
rep('eval = process.receive_reply(reply);','eval = process.receive_reply(reply,true);')
rep('  bool open(const Buffer &reply, const Buffer &checked, const Ciphertext &verified, Buffer &out,\n            BatchEncoder &decoder) {\n    if (reply != checked)', '''  bool open(const Buffer &reply, const Buffer &checked, const Ciphertext &verified, Buffer &out,
            BatchEncoder &decoder) {
    return open_verified(reply.data(),reply.size(),checked,verified,out,decoder);
  }
  bool open_verified(const uint8_t *reply, size_t n, const Buffer &checked, const Ciphertext &verified, Buffer &out,
            BatchEncoder &decoder) {
    // No decryption of shared bytes. The whole response must agree with
    // the owner's private replay before the owner opens its local copy.
    if (n!=checked.size() || std::memcmp(reply,checked.data(),n)!=0)''')
rep('    for (size_t i = 0; i < N; i++) {\n      need(clear[i] < 65536);\n      out[2 * i] = clear[i] & 255;\n      out[2 * i + 1] = clear[i] >> 8;\n    }', '''    uint64_t limit=0;
    for(size_t i=0;i<N;i++)limit|=clear[i];
    need(limit<65536);
    for(size_t i=0;i<N;i++){
      const uint16_t w=uint16_t(clear[i]);
      memcpy(out.data()+2*i,&w,2);
    }''')
rep('    need(owner->open(reply, verified, product, result, *owner->encoder[0]));','''    need(inline_replay && process.shared);
    need(owner->open_verified(process.shared->reply,reply.size(),verified,product,result,*owner->encoder[0]));''')
rep('      auto before = owner->decryptions;\n      reply.back() ^= 1;', '''      auto before = owner->decryptions;
      memcpy(reply.data(),process.shared->reply,reply.size());
      reply.back() ^= 1;''')
rep('    vector<uint64_t> vals(N);\n    if (col == 2)\n      for (size_t i = 0; i < N; i++)\n        vals[i] = (raw[4 * N + i / 8] >> (i % 8)) & 1;', '''    vector<uint64_t> vals(N);
    if (col == 2) {
      for(size_t i=0;i<N;i+=8){
        uint64_t m=raw[4*N+i/8];
        for(unsigned j=0;j<8;j++) vals[i+j]=(m>>j)&1;
      }
    }''')
rep('    Plaintext p;\n    vector<uint64_t> clear;', '''    Plaintext p(MemoryPoolHandle::ThreadLocal());
    vector<uint64_t> clear;''')
Path('bin/owner.cpp').write_text(s)
