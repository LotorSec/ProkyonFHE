// Synthetic equivalence test only. No live keys, user input or timing code.
// The deterministic test factory is intentionally restricted to this executable.
#ifndef PROKYON_EQUIVALENCE_TEST_ONLY
#error "Build this private deterministic fixture only with check.sh"
#endif
#include <seal/seal.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace seal;
namespace fs = std::filesystem;
constexpr std::size_t slots = 4096;
constexpr std::size_t fixtures = 8;
void check(bool value) {
    if (!value) throw std::runtime_error("fixture check failed");
}
prng_seed_type fixture_seed(std::size_t id, std::size_t lane) {
    prng_seed_type result{};
    for (std::size_t i=0;i<result.size();++i)
        result[i]=0x4141000000000000ULL + (id<<24) + (lane<<12) + i;
    return result;
}
// Each SEAL request in this single-threaded fixture gets a distinct, repeatable
// test stream. The production sampler and production key source are untouched.
class TestFactory final: public UniformRandomGeneratorFactory {
    std::size_t id_, call_=0;
    std::shared_ptr<UniformRandomGenerator> create_impl(prng_seed_type) override {
        return std::make_shared<Blake2xbPRNG>(fixture_seed(id_,++call_));
    }
public:
    explicit TestFactory(std::size_t id)
        : UniformRandomGeneratorFactory(prng_seed_type{}),id_(id) {}
};
void streams(std::size_t id, std::ofstream& out) {
    const auto seed=fixture_seed(id,0);
    Blake2xbPRNG a(seed), b(seed);
    std::vector<seal_byte> many, single;
    for(std::size_t n: {1,4094,1,4096,4097,31,8193,65537}) {
        auto end=many.size();
        many.resize(end+n);
        a.generate(n,many.data()+end);
    }
    single.resize(many.size());
    b.generate(single.size(),single.data());
    check(single==many);
    out.write(reinterpret_cast<const char*>(many.data()),many.size());
}
void one_key(std::size_t id, const fs::path& outdir) {
    EncryptionParameters parms(scheme_type::bgv);
    parms.set_poly_modulus_degree(slots);
    parms.set_coeff_modulus(CoeffModulus::BFVDefault(slots,sec_level_type::tc128));
    parms.set_plain_modulus(65537);
    parms.set_random_generator(std::make_shared<TestFactory>(id));
    SEALContext ctx(parms,true,sec_level_type::tc128);
    check(ctx.parameters_set());
    KeyGenerator creator(ctx);
    PublicKey pub;
    creator.create_public_key(pub);
    const auto prefix=outdir/std::to_string(id);
    check(fs::create_directory(prefix));
    std::ofstream pk(prefix/"public.bin",std::ios::binary);
    pub.save(pk,compr_mode_type::none);
    pk.close();
    check(pk.good());
    BatchEncoder codec(ctx);
    Encryptor en(ctx,pub,creator.secret_key());
    Decryptor de(ctx,creator.secret_key());
    Evaluator eval(ctx);
    check(codec.slot_count()==slots);
    std::array<std::vector<std::uint64_t>,3> values;
    for(auto& v:values) v.resize(slots);
    for(std::size_t i=0;i<slots;i++) {
        values[0][i]=(41*i+11*id)&65535;
        values[1][i]=(65535-((17*i+31*id)&65535));
        switch(id%4) {
        case 0: values[2][i]=0; break;
        case 1: values[2][i]=1; break;
        case 2: values[2][i]=i%2; break;
        default: values[2][i]=((i*59+id*101)>>6)&1;
        }
    }
    for(bool symmetric:{false,true}) {
        std::ofstream wire(prefix/(symmetric?"symmetric.bin":"asymmetric.bin"),std::ios::binary);
        std::array<Ciphertext,3> sealed;
        for(std::size_t k=0;k<sealed.size();k++) {
            Plaintext p;
            codec.encode(values[k],p);
            if(symmetric) en.encrypt_symmetric(p,sealed[k]);
            else en.encrypt(p,sealed[k]);
            check(is_valid_for(sealed[k],ctx));
            sealed[k].save(wire,compr_mode_type::none);
        }
        Ciphertext result;
        eval.sub(sealed[0],sealed[1],result);
        eval.multiply_inplace(result,sealed[2]);
        eval.add_inplace(result,sealed[1]);
        check(result.size()==3 && is_valid_for(result,ctx));
        result.save(wire,compr_mode_type::none);
        wire.close();
        check(wire.good());
        Plaintext plain;
        de.decrypt(result,plain);
        std::vector<std::uint64_t> decoded;
        codec.decode(plain,decoded);
        check(decoded.size()==slots);
        for(std::size_t i=0;i<slots;i++)
            check(decoded[i]==values[values[2][i]?0:1][i]);
        std::ofstream output(prefix/(symmetric?"sym-clear.bin":"pub-clear.bin"),std::ios::binary);
        output.write(reinterpret_cast<const char*>(decoded.data()),slots*sizeof(decoded.front()));
        output.close();
        check(output.good());
    }
}
}
int main(int argc,char** argv) try {
    check(argc==2);
    const fs::path dest(argv[1]);
    check(fs::create_directory(dest));
    std::ofstream stream(dest/"direct-stream.bin",std::ios::binary);
    for(std::size_t id=0;id<fixtures;id++) {
        streams(id,stream);
        one_key(id,dest);
    }
    stream.close();
    check(stream.good());
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<"\n";return 1;
}
