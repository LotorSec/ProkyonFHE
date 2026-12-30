// The inputs already use SEAL's NTT representation. One thread handles a
// coefficient for one RNS modulus. 9 pairs * 2 terms * (2^54)^2 < 2^113.
#include <cuda_runtime.h>
#include <cstdint>
using Word = std::uint64_t;
using Wide = unsigned __int128;

__global__ void terms(const Word *inputs, const Word *moduli, Word *out,
                      int count, int n, int stride) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= stride) return;
    const Word q = moduli[i / n];
    Wide c0 = 0, c1 = 0, c2 = 0;
    for (int j = 0; j < count; j += 2) {
        const Word *a = inputs + 2 * j * stride + i;
        const Word *b = a + 2 * stride;
        c0 += Wide(a[0]) * b[0];
        c1 += Wide(a[0]) * b[stride] + Wide(a[stride]) * b[0];
        c2 += Wide(a[stride]) * b[stride];
    }
    out[i] = c0 % q;
    out[i + stride] = c1 % q;
    out[i + 2 * stride] = c2 % q;
}

// Check the actual kernel image on the default device, without loading a job.
bool linearKernelAvailable() {
    cudaFuncAttributes attributes{};
    return cudaFuncGetAttributes(&attributes, terms) == cudaSuccess
        && attributes.maxThreadsPerBlock >= 256;
}

bool gpuProduct(const Word *input, const Word *moduli, Word *output, int count, int n, int primes) {
    const int stride = n * primes;
    const auto inBytes = 2 * stride * count * sizeof(Word), outBytes = 3 * stride * sizeof(Word);
    const auto modBytes = primes * sizeof(Word);
    Word *in = nullptr, *mods = nullptr, *out = nullptr;
    bool ok = cudaMalloc(&in, inBytes) == cudaSuccess && cudaMalloc(&mods, modBytes) == cudaSuccess
           && cudaMalloc(&out, outBytes) == cudaSuccess
           && cudaMemcpy(in, input, inBytes, cudaMemcpyHostToDevice) == cudaSuccess
           && cudaMemcpy(mods, moduli, modBytes, cudaMemcpyHostToDevice) == cudaSuccess;
    if (ok) {
        terms<<<(stride + 255) / 256, 256>>>(in, mods, out, count, n, stride);
        ok = cudaGetLastError() == cudaSuccess
             && cudaMemcpy(output, out, outBytes, cudaMemcpyDeviceToHost) == cudaSuccess;
    }
    cudaFree(in);
    cudaFree(mods);
    cudaFree(out);
    return ok;
}
