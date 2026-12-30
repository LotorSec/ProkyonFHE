// Driver-only adapter to ProkyonFHE pg7. No runtime registration, device
// queries or allocations at process startup. The CPU path needs no driver.
#include "driver.hpp"
#include <cuda.h>
#include <dlfcn.h>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace selection_cuda {
namespace {
#include "pg7_image.inc"

constexpr std::size_t limbs = 2 * 4096;
constexpr std::size_t columnBytes = 2 * limbs * sizeof(std::uint64_t);
constexpr std::size_t requestBytes = 3 * columnBytes;
constexpr std::size_t responseBytes = 3 * limbs * sizeof(std::uint64_t);

[[noreturn]] void unavailable() { throw std::runtime_error("CUDA selection unavailable"); }
void check(CUresult rc) { if (rc != CUDA_SUCCESS) unavailable(); }

struct Library {
    void *handle = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
    Library() { if (!handle) unavailable(); }
    ~Library() { dlclose(handle); }
    Library(const Library &) = delete;
    Library &operator=(const Library &) = delete;

    template <typename Function>
    Function symbol(const char *name) const {
        auto p = reinterpret_cast<Function>(dlsym(handle, name));
        if (!p) unavailable();
        return p;
    }
};

// The headers select versioned ABI symbols, including cuMemAlloc_v2.
#define PROKYON_STR_IMPL(s) #s
#define PROKYON_STR(s) PROKYON_STR_IMPL(s)
#define PROKYON_DRIVER(name) decltype(&::name) name = library.symbol<decltype(&::name)>(PROKYON_STR(name))
struct Driver {
    Library library;
    PROKYON_DRIVER(cuInit);
    PROKYON_DRIVER(cuDeviceGet);
    PROKYON_DRIVER(cuDeviceGetCount);
    PROKYON_DRIVER(cuDeviceGetName);
    PROKYON_DRIVER(cuDriverGetVersion);
    PROKYON_DRIVER(cuDevicePrimaryCtxRetain);
    PROKYON_DRIVER(cuDevicePrimaryCtxRelease);
    PROKYON_DRIVER(cuCtxSetCurrent);
    PROKYON_DRIVER(cuModuleLoadData);
    PROKYON_DRIVER(cuModuleUnload);
    PROKYON_DRIVER(cuModuleGetFunction);
    PROKYON_DRIVER(cuStreamCreate);
    PROKYON_DRIVER(cuStreamDestroy);
    PROKYON_DRIVER(cuStreamSynchronize);
    PROKYON_DRIVER(cuMemAllocHost);
    PROKYON_DRIVER(cuMemFreeHost);
    PROKYON_DRIVER(cuMemAlloc);
    PROKYON_DRIVER(cuMemFree);
    PROKYON_DRIVER(cuMemcpyHtoDAsync);
    PROKYON_DRIVER(cuMemcpyDtoHAsync);
    PROKYON_DRIVER(cuLaunchKernel);
};
#undef PROKYON_DRIVER
#undef PROKYON_STR
#undef PROKYON_STR_IMPL

struct Session {
    Driver api;
    CUdevice dev{};
    CUcontext context{};
    CUmodule module{};
    CUfunction kernel{};
    CUstream stream{};
    CUdeviceptr input{}, output{};
    void *upload{}, *download{};

    // Separate initialization allows cleanup after any partial failure.
    void start() {
        check(api.cuInit(0));
        int count = 0;
        check(api.cuDeviceGetCount(&count));
        if (count < 1) unavailable();
        check(api.cuDeviceGet(&dev, 0)); // ordinal within CUDA_VISIBLE_DEVICES
        check(api.cuDevicePrimaryCtxRetain(&context, dev));
        check(api.cuCtxSetCurrent(context));
        // An unsupported GPU must fail here. The image has real SASS only.
        check(api.cuModuleLoadData(&module, image));
        check(api.cuModuleGetFunction(&kernel, module, "pg7_select"));
        check(api.cuStreamCreate(&stream, CU_STREAM_NON_BLOCKING));
        check(api.cuMemAllocHost(&upload, requestBytes));
        check(api.cuMemAllocHost(&download, responseBytes));
        check(api.cuMemAlloc(&input, requestBytes));
        check(api.cuMemAlloc(&output, responseBytes));
    }

    ~Session() {
        if (stream) api.cuStreamSynchronize(stream);
        if (input) api.cuMemFree(input);
        if (output) api.cuMemFree(output);
        if (upload) api.cuMemFreeHost(upload);
        if (download) api.cuMemFreeHost(download);
        if (stream) api.cuStreamDestroy(stream);
        if (module) api.cuModuleUnload(module);
        if (context) {
            api.cuCtxSetCurrent(nullptr);
            api.cuDevicePrimaryCtxRelease(dev);
        }
    }
};

thread_local std::unique_ptr<Session> active;
} // namespace

WorkerScope::~WorkerScope() { active.reset(); }

std::string device() {
    Session probe;
    probe.start();
    char name[128]{};
    int driver = 0;
    check(probe.api.cuDeviceGetName(name, sizeof(name), probe.dev));
    check(probe.api.cuDriverGetVersion(&driver));
    return std::string(name) + " / CUDA driver API " + std::to_string(driver);
}

void evaluateDevice(const std::array<const std::uint64_t *, 3> &columns,
                    Prime low, Prime high, std::uint64_t *result) {
    if (!active) {
        auto candidate = std::make_unique<Session>();
        candidate->start();
        active = std::move(candidate);
    }
    auto &s = *active;
    for (std::size_t i = 0; i < columns.size(); ++i)
        std::memcpy(static_cast<unsigned char *>(s.upload) + i * columnBytes, columns[i], columnBytes);
    check(s.api.cuMemcpyHtoDAsync(s.input, s.upload, requestBytes, s.stream));
    void *args[] = {&s.input, &s.output, &low, &high};
    check(s.api.cuLaunchKernel(s.kernel, limbs / 128, 1, 1, 128, 1, 1, 0, s.stream, args, nullptr));
    check(s.api.cuMemcpyDtoHAsync(s.download, s.output, responseBytes, s.stream));
    check(s.api.cuStreamSynchronize(s.stream));
    std::memcpy(result, s.download, responseBytes);
}
} // namespace selection_cuda
