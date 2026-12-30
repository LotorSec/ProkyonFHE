// Synthetic, owner-side recovery checks. Keep production snapshot randomness.
#include "ninefold/ninefold_bridge.hpp"

#include <bitset>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace nfbridge;

void expect(const Owner &owner, const Stores &stores, const Buffer &input,
            unsigned healthy, const std::string &which) {
    unsigned available = 9; // A failed call must also clear a previous count.
    Buffer output;
    try {
        output = restore_checked(owner, stores, available);
    } catch (const Unavailable &) {
        if (healthy >= 5) throw std::runtime_error(which + ": expected recovery");
        if (!output.empty() || available != 0)
            throw std::runtime_error(which + ": published partial recovery");
        return;
    }
    if (healthy < 5) throw std::runtime_error(which + ": accepted insufficient fragments");
    if (available != healthy || output != input)
        throw std::runtime_error(which + ": wrong worker count or recovered bytes");
}

void recovery() {
    // The last 73-byte record is short, so the final stripe contains both
    // payload and padding. Exact comparison includes the returned length.
    Buffer input(2 * page_payload - 11);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = Byte((131 * i + i / 251) & 255);
    Owner owner;
    const Stores all = seal(input, owner);
    expect(owner, all, input, 9, "all stores");
    Owner second;
    const auto another = seal(input, second);
    if (owner.snapshot == second.snapshot || owner.seed == second.seed || all == another)
        throw std::runtime_error("independent snapshots were not fresh");
    expect(second, another, input, 9, "second snapshot");
    expect(owner, another, input, 0, "mismatched snapshot");

    unsigned five = 0, four = 0;
    for (unsigned mask = 0; mask < (1u << all.size()); ++mask) {
        const std::bitset<9> present(mask);
        const auto n = present.count();
        if (n != 5 && n != 4) continue;
        Stores subset;
        for (unsigned w = 0; w < all.size(); ++w)
            if (present[w]) subset[w] = all[w];
        expect(owner, subset, input, unsigned(n), "available mask " + present.to_string());
        if (n == 5) ++five;
        else ++four;
    }
    if (five != 126 || four != 126) throw std::runtime_error("incomplete worker combinations");

    // Only the final stripe is affected. Count authenticated fragments, not
    // populated buffers. Failure here must also discard the entire first page.
    auto damaged = all;
    for (unsigned w : {0u, 3u, 6u, 8u})
        damaged[w][offset(1, 15, w) + (w < 5 ? 0 : slice)] ^= 1;
    expect(owner, damaged, input, 5, "four damaged fragments");
    damaged[2][offset(1, 15, 2) + slice] ^= 1;
    expect(owner, damaged, input, 4, "five damaged fragments");
}
} // namespace

int main() {
    try {
        recovery();
        std::cout << "Ninefold passed all 126 five-store recoveries, 126 four-store rejections "
                     "and final-stripe integrity checks.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Ninefold recovery test failed: " << error.what() << '\n';
        return 1;
    }
}
