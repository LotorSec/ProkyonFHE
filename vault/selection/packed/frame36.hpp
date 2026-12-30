#pragma once
// Fixed-form, little-endian BGV ciphertext records for this specific public
// SEAL context. Each complete word is stored in one low uint32 and a nibble.
// Every code point of the 64-byte header is fixed by the agreed profile.
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "frame36 requires little endian"
#endif
namespace frame36 {
constexpr size_t limbs=2, stride=limbs*N, header=64;
constexpr size_t size(size_t k){return header + (stride * k / 2) * 9;}
constexpr size_t shape(size_t size_){
  return size_==size(2) ? 2 : size_==size(3) ? 3 : 0;
}
using Head=array<uint64_t,8>;
Head make_header(const parms_id_type &id,size_t k){
 return {0x3144564e36335256ULL,k,N,limbs,id[0],id[1],id[2],id[3]};
}
inline void pack(const uint64_t* __restrict src, uint8_t* __restrict dst,size_t count){
 const auto n=count/2;
 uint64_t reject=0;
 for(size_t i=0;i<n;++i){
    uint64_t a=src[i],b=src[i+n];
    reject|=a|b;
    uint32_t al=uint32_t(a),bl=uint32_t(b);
    memcpy(dst+4*i,&al,4);memcpy(dst+4*(i+n),&bl,4);
    dst[8*n+i]=uint8_t((a>>32)|((b>>28)&0xf0));
 }
 need((reject>>36)==0);
}
inline void unpack(const uint8_t* __restrict src,uint64_t* __restrict dst,size_t count){
 const auto n=count/2;
 for(size_t i=0;i<n;++i){
   uint32_t al,bl;memcpy(&al,src+4*i,4);memcpy(&bl,src+4*(i+n),4);
   const uint64_t hi=src[8*n+i];
   dst[i]=uint64_t(al)|((hi&0x0f)<<32);
   dst[i+n]=uint64_t(bl)|((hi&0xf0)<<28);
 }
}
}
inline size_t save_frame(const Ciphertext &obj,uint8_t *buf,size_t limit) {
 using namespace frame36;
 const size_t k=shape(limit);
 need(k && obj.size()==k && obj.is_ntt_form() && obj.correction_factor()==1 &&
      obj.scale()==1.0 && obj.poly_modulus_degree()==N && obj.coeff_modulus_size()==limbs &&
      obj.dyn_array().size()==stride*k);
 auto h=make_header(obj.parms_id(),k);
 memcpy(buf,h.data(),header);
 pack(obj.data(),buf+header,stride*k);
 return limit;
}
inline void load_frame(const SEALContext &ctx,const uint8_t *buf,size_t len, Ciphertext &obj){
 using namespace frame36;
 const auto k=shape(len);
 auto head=make_header(ctx.first_parms_id(),k);
 need(k && ctx.key_parms_id()==profile && !memcmp(head.data(),buf,header));
 auto &pr=ctx.first_context_data()->parms();
 need(pr.scheme()==scheme_type::bgv && pr.poly_modulus_degree()==N &&
      pr.coeff_modulus().size()==limbs && pr.coeff_modulus()[0].bit_count()<=36 &&
      pr.coeff_modulus()[1].bit_count()<=36);
 Ciphertext temp(obj.pool());
 temp.resize(ctx,ctx.first_parms_id(),k);
 temp.is_ntt_form()=true;
 temp.correction_factor()=1;
 temp.scale()=1.0;
 unpack(buf+header,temp.data(),stride*k);
 // Decode once into private memory and reject invalid residues before use.
 need(is_valid_for(temp,ctx));
 obj=std::move(temp);
}
