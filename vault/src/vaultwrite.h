#pragma once

#include "storage.h"

namespace VaultWrite {
enum class Result { Ok, Invalid, Exists, Changed, Io };
constexpr qsizetype MaxTextBytes = 1024 * 1024;

bool validName(const QString &name);

// Produce the same bytes as create() in an anonymous, immutable memory file.
// The caller owns the descriptor and must close it. Failure returns -1.
[[nodiscard]] int sealedDocument(const QString &name, const QString &type, const QString &text);
bool isSealedDocument(int fd);

// The caller must supply the pinned identity of a directory in the current
// unlocked vault. Never accept a path or a mount ID from a user interface.
// A file name includes its extension. Office files are blank templates.
Result create(const Storage::Location &directory, const QString &name,
              const QString &type, const QString &text = {});
} // namespace VaultWrite
