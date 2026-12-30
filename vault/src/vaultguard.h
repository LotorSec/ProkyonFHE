#pragma once

#include <QString>

namespace VaultGuard {
// Only for an exclusively held, caller-validated ciphertext tree or snapshot.
// The caller handles authentication, locking the view and excluding writers.
// These calls normalize modes, retaining owner execute on executable files.
// protect() denies ordinary writes and directory changes inside the tree.
// It cannot revoke open handles, prevent a parent rename or stop an owner
// from changing permissions. A failed operation can leave mixed modes.
[[nodiscard]] bool protect(const QString &root);
[[nodiscard]] bool allowWrites(const QString &root);
[[nodiscard]] bool isProtected(const QString &root);
} // namespace VaultGuard
