#pragma once

#include "storage.h"

namespace BackupDevice {
// The caller checks live membership in Volumes and writability before use.
// Only enroll may create the private destination, after explicit selection.
// An existing enrollment is reused. Failure returns an empty token.
[[nodiscard]] QByteArray enroll(const Storage::Location &drive);

// Read-only check of the current writable destination. This identifies the
// filesystem and marker, not physical hardware. A full clone can match.
[[nodiscard]] bool matches(const Storage::Location &drive, const QByteArray &token);

// Pure path construction. Check matches immediately before copying and pass
// the current mount ID to the copy operation.
QString folder(const Storage::Location &drive);
} // namespace BackupDevice
