#include "protocol.h"
#include <iostream>
#include <unistd.h>
#ifdef PROKYON_CUDA
bool linearKernelAvailable();
bool gpuProduct(const Compute::Word *, const Compute::Word *, Compute::Word *, int, int, int);
#endif

int main(int argc, char **argv) try {
    using namespace Compute;
    prepare();
    alarm(90);
    if (argc == 2 && std::string(argv[1]) == "--probe") {
#ifdef PROKYON_CUDA
        if (linearKernelAvailable()) {
            std::cout << "linear-cuda\n";
            return 0;
        }
#endif
        return 1;
    }
    const bool gpu = argc == 2 && std::string(argv[1]) == "--gpu";
    require(argc == 1 || gpu);
#ifndef PROKYON_CUDA
    require(!gpu);
#endif
    std::ios::sync_with_stdio(false);
    Header request{};
    require(bool(std::cin.read(reinterpret_cast<char *>(request.data()), request.size())));
    const auto columns = request[5];
    require(request == header(columns));
    const auto ctx = context();
    Batch inputs(columns);
    for (auto &x : inputs) {
        x.resize(ctx, ctx.first_parms_id(), 2);
        x.is_ntt_form() = true;
        x.scale() = scale;
        require(bool(std::cin.read(reinterpret_cast<char *>(x.data()), 2 * stride * sizeof(Word))));
        require(seal::is_valid_for(x, ctx));
    }
    require(std::cin.peek() == EOF && !std::cin.bad());
    const auto send = [](const Word *words) {
        std::cout.write(reinterpret_cast<const char *>(words), 3 * stride * sizeof(Word));
        std::cout.flush();
        require(bool(std::cout));
    };
#ifdef PROKYON_CUDA
    if (gpu) {
        std::vector<Word> moduli, flat, result(3 * stride);
        for (auto &q : ctx.first_context_data()->parms().coeff_modulus()) moduli.push_back(q.value());
        for (auto &x : inputs) flat.insert(flat.end(), x.data(), x.data() + 2 * stride);
        require(gpuProduct(flat.data(), moduli.data(), result.data(), columns, degree, primes));
        send(result.data());
        return 0;
    }
#endif
    send(evaluate(ctx, inputs).data());
    return 0;
} catch (...) {
    std::cerr << "Unable to evaluate the encrypted job.\n";
    return 1;
}
