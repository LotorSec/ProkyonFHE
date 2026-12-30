#pragma once

#include <QtGlobal>

#include <limits>

namespace BackupSpace {

// Bytes needed to back up a stream, including the reserve; 0 means overflow.
// The nine frames plus sealed metadata need about twice the stream bytes.
// Reserve extra for page rounding, receipts, and other filesystem activity.
inline quint64 estimate(quint64 bytes, bool ninefold) {
    constexpr quint64 reserve = 64ULL * 1024 * 1024;
    const quint64 limit = std::numeric_limits<quint64>::max() - reserve;
    if (bytes > limit || (ninefold && bytes > limit / 5 * 2)) return 0;
    return reserve + (ninefold ? 2 * bytes + bytes / 2 : bytes);
}

}
