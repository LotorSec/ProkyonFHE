#pragma once
#include <fcntl.h>
#include <unistd.h>

// The sum and selection evaluators fork before receiving any inputs. No exec
// follows, so O_CLOEXEC alone cannot limit which files they inherit.
// Linux 5.9+ and glibc 2.34+. Only async-signal-safe work after the fork.
inline bool isolateWorkerChannels(int input, int output) noexcept {
    if (input < 3 || output < input) return false;
    const auto first = static_cast<unsigned>(input);
    const auto last = static_cast<unsigned>(output);
    if ((first > 3 && close_range(3, first - 1, 0)) ||
        (last > first + 1 && close_range(first + 1, last - 1, 0)) ||
        close_range(last + 1, ~0u, 0)) return false;
    // Reserve the three standard numbers so a later library open cannot
    // accidentally turn a private file into a standard stream.
    const int nullFd = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (nullFd < 0) return false;
    for (int stream = 0; stream < 3; ++stream)
        if (dup2(nullFd, stream) < 0) return false;
    if (nullFd > 2) close(nullFd);
    return true;
}
