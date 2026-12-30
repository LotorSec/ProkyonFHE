#pragma once
// Include after the packed selector's checked frame36 codec and Columns alias.
#include "driver.hpp"

namespace selection_cuda {
// Only invoked in the forked worker, after load_frame has validated each
// private ciphertext. The trusted parent's replay stays entirely in SEAL.
inline Tick evaluate(const seal::SEALContext &ctx, Columns &inputs,
                     std::uint8_t *reply, std::size_t size) {
    static_assert(N == 4096 && frame36::stride == 8192 && Wide == 110656);
    need(reply && size == Wide && ctx.parameters_set() && ctx.key_parms_id() == profile);
    const auto &primes = ctx.first_context_data()->parms().coeff_modulus();
    need(primes.size() == 2);
    std::array<const std::uint64_t *, 3> columns{};
    for (std::size_t i = 0; i < columns.size(); ++i) {
        const auto &c = inputs[i];
        need(c.size() == 2 && c.is_ntt_form() && c.parms_id() == ctx.first_parms_id()
             && c.correction_factor() == 1 && c.scale() == 1.0
             && c.dyn_array().size() == 2 * frame36::stride);
        columns[i] = c.data();
    }
    auto prime = [&](std::size_t i) {
        const auto &m = primes[i];
        return Prime{m.value(), m.const_ratio()[0], m.const_ratio()[1]};
    };
    const auto start = ns();
    seal::Ciphertext product;
    product.resize(ctx, ctx.first_parms_id(), 3);
    product.is_ntt_form() = true;
    product.correction_factor() = 1;
    product.scale() = 1.0;
    evaluateDevice(columns, prime(0), prime(1), product.data());
    const auto elapsed = ns() - start;
    need(save_frame(product, reply, size) == size);
    return elapsed;
}
} // namespace selection_cuda
