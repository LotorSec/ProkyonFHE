// ProkyonFHE CKKS circuit parameters from 9b7a7ab, MIT (see licenses/ProkyonFHE.txt).
// Only a fixed one-layer circuit crosses the worker boundary. No file or key formats.
#pragma once
#include <seal/seal.h>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <sys/resource.h>
#include <sys/prctl.h>

namespace Compute {
using Word = std::uint64_t;
using Batch = std::vector<seal::Ciphertext>;
using Header = std::array<unsigned char,8>;
static_assert(SEAL_VERSION_MAJOR == 4 && SEAL_VERSION_MINOR == 1 && SEAL_VERSION_PATCH == 2);
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
constexpr std::size_t degree = 16384, slots = degree / 2, primes = 8, stride = degree * primes;
constexpr double scale = double(1ULL << 46);
constexpr int maxColumns = 18;

inline void require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid computation");
}
inline void prepare() {
    const rlimit noCore{0,0};
    require(!setrlimit(RLIMIT_CORE, &noCore));
    require(!prctl(PR_SET_DUMPABLE, 0L));
}
inline seal::SEALContext context() {
    using namespace seal;
    EncryptionParameters params(scheme_type::ckks);
    params.set_poly_modulus_degree(degree);
    params.set_coeff_modulus(CoeffModulus::Create(degree, {54,50,50,46,46,46,46,46,54}));
    SEALContext ctx(params, true, sec_level_type::tc128);
    require(ctx.parameters_set() && ctx.first_context_data()->parms().coeff_modulus().size() == primes);
    return ctx;
}
inline Header header(std::size_t columns) {
    require(columns >= 4 && columns <= maxColumns && columns % 2 == 0);
    return {'P','K','Y',2,'M',static_cast<unsigned char>(columns),0,0};
}
// Encrypted (feature, weight) pairs followed by (one, intercept). A terminal
// product retains three components at scale 2^92, without any evaluation keys.
inline seal::Ciphertext evaluate(const seal::SEALContext &ctx, const Batch &inputs) {
    seal::Evaluator evaluator(ctx);
    seal::Ciphertext out;
    evaluator.multiply(inputs.at(0), inputs.at(1), out);
    for (std::size_t i = 2; i < inputs.size(); i += 2) {
        seal::Ciphertext term;
        evaluator.multiply(inputs[i], inputs.at(i + 1), term);
        evaluator.add_inplace(out, term);
    }
    require(out.size() == 3 && out.scale() == scale * scale && seal::is_valid_for(out, ctx));
    return out;
}
}
