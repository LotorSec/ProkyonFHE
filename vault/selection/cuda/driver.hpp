#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace selection_cuda {
// This layout matches the unmodified upstream pg7 kernel's Prime argument.
struct Prime { unsigned long long q, lo, hi; };
static_assert(sizeof(Prime) == 24);

struct WorkerScope {
    WorkerScope() = default;
    WorkerScope(const WorkerScope &) = delete;
    WorkerScope &operator=(const WorkerScope &) = delete;
    ~WorkerScope();
};

// Only call in a standalone probe, never in the parent before fork.
std::string device();
void evaluateDevice(const std::array<const std::uint64_t *, 3> &columns,
                    Prime low, Prime high, std::uint64_t *result);
} // namespace selection_cuda
