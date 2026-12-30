#pragma once

#include <QString>

namespace UnlockLimit {
struct Status {
    int failures = 0;
    int seconds = 0;
    bool available = true;
};

// Session-local pacing for the app. Count the attempt before starting the
// unlock, then clear only after success. Tests can supply boot-time seconds.
Status check(const QString &runtime, const QString &key, qint64 now = -1);
bool reserve(const QString &runtime, const QString &key, qint64 now = -1);
void clear(const QString &runtime, const QString &key);
} // namespace UnlockLimit
