#pragma once

#include "storage.h"

namespace VaultWrite {
enum class Result { Ok, Invalid, Exists, Changed, Io };
constexpr qsizetype MaxTextBytes = 1024 * 1024;

bool validName(const QString &name);

// The caller must supply the pinned identity of a directory in the current
// unlocked vault. Never accept a path or a mount ID from a user interface.
// A file name includes its extension. Office files are blank templates.
Result create(const Storage::Location &directory, const QString &name,
              const QString &type, const QString &text = {});
} // namespace VaultWrite
