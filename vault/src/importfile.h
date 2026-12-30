#pragma once

#include <QString>
#include <atomic>
#include <functional>

enum class ImportResult { Ok, Exists, Invalid, Io, Changed };

// Call on a worker with the mount ID of the verified, unlocked view. Copy the
// contents only, leaving the original in place. Progress counts both passes.
// An empty file reports (0, 0) on success. Cancellation before publication
// returns Io. On an error after publication the verified copy is left intact.
[[nodiscard]] ImportResult importFile(const QString &source, const QString &mountPath,
                                      const QString &expectedMountId,
                                      std::function<void(qint64, qint64)> progress = {},
                                      const std::atomic_bool *cancel = nullptr);
