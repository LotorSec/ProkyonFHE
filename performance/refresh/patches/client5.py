#!/usr/bin/env python3
"""Opt-in, exact host-side GMP decoder for scale-snu/cheddar-fhe ddca3f3c.
Run python3 client5.py [--root cheddar], then rebuild the shared library.
Set CHEDDAR_DECODE=stock (default), check (both + byte comparison), or fast.
CHEDDAR_THREADS=8 selects host workers per decode. No GPU changes.
"""
import argparse
import hashlib
from pathlib import Path

SHA = '519087cd234a81b80078c7f4ee87baab820b69a323695ec7488e451ea31556b4'
INC = '''#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
'''
COPY = '  CopyDeviceToHost(intt_res, ptxt.mx_);\n'
END = '    data[i] = Complex(real, imag);\n  }\n'
FAST = r'''
  // VR5 host-only inverse CRT. Preserve every limb, the same centered
  // representative, the same GMP conversion, and the original FFT.
  const char *mode5 = std::getenv("CHEDDAR_DECODE");
  const bool check5 = mode5 && std::strcmp(mode5, "check") == 0;
  std::vector<Complex> candidate5;
  if (mode5 && std::strcmp(mode5, "stock") != 0) {
    if (!check5 && std::strcmp(mode5, "fast") != 0)
      throw std::invalid_argument("CHEDDAR_DECODE must be stock, fast or check");
#ifndef USE_GMP
    throw std::runtime_error("Fast host decoding requires USE_GMP=ON");
#else
    struct Integer5 {
      mpz_t x;
      Integer5() { mpz_init(x); }
      Integer5(const Integer5 &) = delete;
      Integer5 &operator=(const Integer5 &) = delete;
      ~Integer5() { mpz_clear(x); }
    };
    if (check5) candidate5.resize(num_slots);
    auto &out5 = check5 ? candidate5 : data;
    Integer5 total5, half5;
    mpz_set_ui(total5.x, 1);
    for (int j = 0; j < num_total_primes; ++j)
      mpz_mul_ui(total5.x, total5.x, static_cast<unsigned long>(primes[j]));
    mpz_fdiv_q_2exp(half5.x, total5.x, 1);
    // Exact division gives the full product excluding j. Reuse it for all slots.
    std::vector<Integer5> weights5(num_total_primes);
    for (int j = 0; j < num_total_primes; ++j)
      mpz_divexact_ui(weights5[j].x, total5.x, static_cast<unsigned long>(primes[j]));

    int nt5 = 8;
    if (const char *s = std::getenv("CHEDDAR_THREADS")) {
      char *end = nullptr;
      const long n = std::strtol(s, &end, 10);
      if (*end || n < 1 || n > 64)
        throw std::invalid_argument("CHEDDAR_THREADS must be 1..64");
      nt5 = static_cast<int>(n);
    }
    while (nt5 > 1 && num_slots / nt5 < 256) --nt5;
    const auto &input5 = intt_res;
    auto worker5 = [&](int tid) {
      Integer5 re, im;
      auto centered = [&](Integer5 &a) {
        mpz_mod(a.x, a.x, total5.x);
        if (mpz_cmp(a.x, half5.x) > 0) mpz_sub(a.x, a.x, total5.x);
        return mpz_get_d(a.x) / scale;
      };
      const int stop = (tid + 1) * num_slots / nt5;
      for (int i = tid * num_slots / nt5; i < stop; ++i) {
        mpz_set_ui(re.x, 0);
        mpz_set_ui(im.x, 0);
        for (int j = 0; j < num_total_primes; ++j) {
          const int index = j * degree + i * gap;
          mpz_addmul_ui(re.x, weights5[j].x, static_cast<unsigned long>(input5[index]));
          mpz_addmul_ui(im.x, weights5[j].x,
                        static_cast<unsigned long>(input5[index + half_degree]));
        }
        out5[i] = Complex(centered(re), centered(im));
      }
    };
    std::vector<std::thread> threads5;
    threads5.reserve(nt5 - 1);
    try {
      for (int t = 1; t < nt5; ++t) threads5.emplace_back(worker5, t);
      worker5(0);
    } catch (...) {
      for (auto &t : threads5) t.join();
      throw;
    }
    for (auto &t : threads5) t.join();
    if (!check5) return;
#endif
  }
'''
CHECK = r'''  if (check5) {
    if (std::memcmp(candidate5.data(), data.data(), data.size() * sizeof(Complex)))
      throw std::runtime_error("ICRT5 mismatch before FFT");
    std::fprintf(stderr, "ICRT5 verified slots=%d primes=%d byte_equal=1\n",
                 num_slots, num_total_primes);
  }
'''


def transform(src, restore=False):
    clean = src.removeprefix(INC) if hasattr(src, 'removeprefix') else (src[len(INC):] if src.startswith(INC) else src)
    clean = clean.replace(COPY + FAST, COPY, 1).replace(END + CHECK, END, 1)
    if hashlib.sha256(clean.rstrip().encode()).hexdigest() != SHA:
        raise ValueError("Expected upstream ddca3f3c Encode.cpp or this exact patch")
    if clean.count(COPY) != 1 or clean.count(END) != 1:
        raise ValueError("Unexpected source anchors")
    return clean if restore else INC + clean.replace(COPY, COPY + FAST).replace(END, END + CHECK)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=Path('cheddar'))
    p.add_argument('--restore', action='store_true')
    a = p.parse_args()
    path = a.root / 'src/core/Encode.cpp'
    source = path.read_text()
    updated = transform(source, a.restore)
    if source != updated:
        path.write_text(updated)
    print(path, "original" if a.restore else "host decoder enabled via CHEDDAR_DECODE=check or fast")
