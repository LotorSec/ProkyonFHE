#pragma once

#include "storage.h"

namespace DriveIdentity {
enum class State { Missing, Present, Unsupported, Permissions, Invalid };
struct Probe {
    State state = State::Invalid;
    QByteArray fingerprint; // 32 bytes only for Present.
};

// Read-only. A fingerprint identifies a filesystem and its public marker.
// A clone can match. Never use this as a credential or proof of encryption.
[[nodiscard]] Probe inspect(const Storage::Location &drive);

// Only after explicit selection of a current, writable external volume.
// Refuses any existing marker, including a valid one.
[[nodiscard]] Probe create(const Storage::Location &drive);
} // namespace DriveIdentity
