#pragma once

#include <QString>

namespace UnlockLimit {
struct Status {
    int failures = 0;
    int seconds = 0;
    bool available = true;
};

// Used only when a verified passphrase is followed by a device challenge.
// Preserve earlier failures and never undo a subsequent reservation.
struct Reservation {
    int previous = 0;
    qint64 last = -1;
    qint64 at = -1;
};
void refund(const QString &runtime, const QString &key, Reservation &reservation);

// Session-local pacing for the app. Count the attempt before starting the
// unlock, then clear only after success. Tests can supply boot-time seconds.
Status check(const QString &runtime, const QString &key, qint64 now = -1);
bool reserve(const QString &runtime, const QString &key, qint64 now = -1, Reservation *reservation = nullptr);
void clear(const QString &runtime, const QString &key);
} // namespace UnlockLimit
