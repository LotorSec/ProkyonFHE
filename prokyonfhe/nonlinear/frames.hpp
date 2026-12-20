// Lossless, fixed-width storage for this local SEAL CKKS benchmark on x86-64.
// Inputs and outputs keep all limbs. CRC detects accidental corruption only.
#include <array>
#include <cstring>
#include <immintrin.h>
#include <cstdint>
#include <type_traits>
namespace frames {
using U=uint64_t;
constexpr int columns=16;
constexpr size_t capacity=64ull<<20;
struct Header {
  U magic, seq, kind, packed;
  parms_id_type id;
  U size, limbs, payload;
  double scale;
  uint32_t crc[columns];
  U tag,pad[3];
};
static_assert(sizeof(Header)==192);
constexpr U magic = 0x31454D4152465256ULL;
uint32_t crc(const void *start,size_t bytes){
  auto p=(const unsigned char*)start;
  U a=0xffffffff,b=0,c=0,d=0;
  for(size_t i=0;i<bytes;i+=32){
    U q[4];memcpy(q,p+i,32);
    a=_mm_crc32_u64(a,q[0]);b=_mm_crc32_u64(b,q[1]);
    c=_mm_crc32_u64(c,q[2]);d=_mm_crc32_u64(d,q[3]);
  }
  return _mm_crc32_u64(_mm_crc32_u64(a,b),_mm_crc32_u64(c,d));
}
// Each 32-word group fills exactly 23, 25 or 27 output words.
template<int B,int J=0>
inline void put32(const U *src,U *dst){
  constexpr int j=J*B/64,s=J*B%64;
  U x=src[J];
  if constexpr(s==0) dst[j]=x;
  else dst[j]|=x<<s;
  if constexpr(s+B>64)dst[j+1]=x>>(64-s);
  if constexpr(J<31)put32<B,J+1>(src,dst);
}
template<int B,int J=0>
inline void get32(const U *src,U *dst){
  constexpr int j=J*B/64,s=J*B%64;
  U x=src[j]>>s;
  if constexpr(s+B>64)x|=src[j+1]<<(64-s);
  dst[J]=x&((1ull<<B)-1);
  if constexpr(J<31)get32<B,J+1>(src,dst);
}
template<bool pack,int B>
inline void transform(const U *src,U *dst) {
  for(int i=0;i<int(degree);i+=32){
    if constexpr(pack)put32<B>(src+i,dst+(i/32)*(B/2));
    else get32<B>(src+(i/32)*(B/2),dst+i);
  }
}
template<bool put>
size_t transfer(unsigned char *buf,size_t avail,V& group,const SEALContext &ctx,U seq,U kind,int packed) {
  check(packed>=0 && packed<=2 && (packed<2 || (kind==2 || kind==3)));
  int count=(packed==2?12:columns);
  check(avail>=sizeof(Header) && avail<=capacity && (uintptr_t(buf)%8==0));
  Header h{};
  if constexpr(put) {
    check(group.size()==columns);
    auto &x=group[0];
    h.magic=magic; h.seq=seq;h.kind=kind;h.packed=packed; h.id=x.parms_id();
    h.size=x.size(); h.limbs=x.coeff_modulus_size();h.scale=x.scale();
  } else {
    memcpy(&h,buf,sizeof(h));
    auto original=h.tag;h.tag=0;
    check(original==crc(&h,sizeof(h))&&h.magic==magic&&h.seq==seq&&h.kind==kind&&h.packed==static_cast<U>(packed));
  }
  auto cp=ctx.get_context_data(h.id);
  check(cp && h.id!=ctx.key_parms_id() && h.size>=2 && h.size<=8 &&
        isfinite(h.scale) && h.scale>0 && log2(h.scale)<cp->total_coeff_modulus_bit_count());
  if(kind==1)check(h.id==ctx.first_parms_id()&&h.size==2);
  auto &ms=cp->parms().coeff_modulus();
  check(ms.size()==h.limbs && h.limbs<=8 && cp->parms().poly_modulus_degree()==degree);
  size_t step=0;
  for(auto &q:ms){check(q.bit_count()==46 || q.bit_count()==50 || q.bit_count()==54);step+=degree*(packed?q.bit_count():64)/8;}
  step*=h.size;
  const auto total=step*count+sizeof(h);
  check(total<=avail);
  if constexpr(!put) {check(h.payload==total-sizeof(h)&&total==avail);group.resize(columns);}
  else h.payload=total-sizeof(h);
  std::atomic<bool> ok{true};
#pragma omp parallel for schedule(static)
  for(int k=0;k<count;k++) {
    try {
      U *frame=reinterpret_cast<U*>(buf+sizeof(h)+step*k);
      auto &ct=group[packed==2?(k+k/3):k];
      if constexpr(!put) {
        check(crc(frame,step)==h.crc[k]);
        ct.resize(ctx,h.id,h.size);
        ct.is_ntt_form()=true;ct.scale()=h.scale;ct.correction_factor()=1;
      } else {
        check(ct.size()==h.size && ct.is_ntt_form() && ct.correction_factor()==1 &&
              ct.scale()==h.scale && ct.parms_id()==h.id && ct.coeff_modulus_size()==ms.size());
      }
      if(!packed) {
        if constexpr(put)memcpy(frame,ct.data(),step);
        else memcpy(ct.data(),frame,step);
      } else {
        auto pos=frame;
        for(size_t j=0;j<h.size;j++)for(size_t l=0;l<ms.size();l++) {
          auto raw=ct.data(j)+l*degree;
          auto src=put?raw:pos,dst=put?pos:raw;
          if(ms[l].bit_count()==54)transform<put,54>(src,dst);
          else if(ms[l].bit_count()==50)transform<put,50>(src,dst);
          else transform<put,46>(src,dst);
          pos+=degree*ms[l].bit_count()/64;
        }
        check(size_t(pos-frame)*8==step);
      }
      if constexpr(put)h.crc[k]=crc(frame,step);
      else check(is_valid_for(ct,ctx));
    } catch(...) {ok=false;}
  }
  check(ok);
  // Recreate the redundant fourth coordinate with public operations only.
  // Both numerical circuits compute the same fourth coordinate in the evaluator.
  if constexpr(!put)if(packed==2){
    Evaluator ev(ctx);CKKSEncoder codec(ctx);
    Plaintext one;
    if(kind==2)codec.encode(1.,h.id,h.scale,one);
    for(int b=0;b<16;b+=4){
      auto &t=group[b+3];ev.add(group[b],group[b+1],t);
      ev.add_inplace(t,group[b+2]);ev.negate_inplace(t);
      if(kind==2)ev.add_plain_inplace(t,one);
      check(is_valid_for(t,ctx));
    }
  }
  if constexpr(put) {h.tag=crc(&h,sizeof(h));memcpy(buf,&h,sizeof(h));}
  return total;
}
void test(unsigned char *buf,V& group,const SEALContext &ctx,U kind){
  for(int mode=0;mode<(kind==1?2:3);mode++){
    size_t len=transfer<true>(buf,capacity,group,ctx,123,kind,mode);
    V copy;transfer<false>(buf,len,copy,ctx,123,kind,mode);
    for(int i=0;i<columns;i++) {
      auto &a=group[i],&b=copy[i];
      check(a.parms_id()==b.parms_id() && a.size()==b.size() && a.scale()==b.scale() &&
        memcmp(a.data(),b.data(),a.size()*degree*a.coeff_modulus_size()*8)==0);
    }
    auto reject=[&](size_t n,int seq,int role,int dense){
      try {transfer<false>(buf,n,copy,ctx,seq,role,dense);}
      catch(const exception&){return;} check(false);
    };
    reject(len-8,123,kind,mode);reject(len,124,kind,mode);reject(len,123,kind+1,mode);reject(len,123,kind,!mode);
    for(size_t i:{size_t(0),sizeof(Header),len-1}){buf[i]^=1;reject(len,123,kind,mode);buf[i]^=1;}
  }
}
}
