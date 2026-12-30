#pragma once
// Existing Ninefold [9,5] erasure code. Only operates on sealed stripes.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#if defined(__SSSE3__) && !defined(NF_PORTABLE)
#include <tmmintrin.h>
#endif
namespace nfbridge {
using Byte = std::uint8_t;
using Bytes5 = std::array<const Byte*, 5>;
constexpr unsigned slice = 240;
#include "tables.inc"

inline void combine(Byte* out, const Bytes5& src, unsigned mask5, unsigned target) {
    if (mask5 >= 512 || index5[mask5] == 255 || target >= 9)
        throw std::logic_error("bad erasure coordinates");
    const auto& w = weights[index5[mask5]][target];
#if defined(__SSSE3__) && !defined(NF_PORTABLE)
    const auto nibble = _mm_set1_epi8(15);
    __m128i lo[5], hi[5];
    for (unsigned i = 0; i < 5; ++i) {
        lo[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(mul4[w[i]]));
        hi[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(mul4[w[i]] + 16));
    }
    for (unsigned j = 0; j < slice; j += 16) {
        auto parity = _mm_setzero_si128();
        for (unsigned i = 0; i < 5; ++i) {
            auto block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src[i] + j));
            auto low = _mm_shuffle_epi8(lo[i], _mm_and_si128(block, nibble));
            auto high = _mm_shuffle_epi8(hi[i], _mm_and_si128(_mm_srli_epi16(block, 4), nibble));
            parity = _mm_xor_si128(parity, _mm_xor_si128(low, high));
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + j), parity);
    }
#else
    for (unsigned j = 0; j < slice; ++j) {
        Byte parity = 0;
        for (unsigned i = 0; i < 5; ++i) {
            Byte b = src[i][j];
            parity ^= mul4[w[i]][b & 15] ^ mul4[w[i]][16 + (b >> 4)];
        }
        out[j] = parity;
    }
#endif
}
} // namespace nfbridge
