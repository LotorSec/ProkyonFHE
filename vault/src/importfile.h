#pragma once

#include "storage.h"

#include <QString>
#include <atomic>
#include <functional>
#include <sys/stat.h>

enum class ImportResult { Ok, Exists, Invalid, Io, Changed };

// Call on a worker with the mount ID of the verified, unlocked view. Copy the
// contents only, leaving the original in place. Progress counts both passes.
// An empty file reports (0, 0) on success. Cancellation before publication
// returns Io. On an error after publication the verified copy is left intact.
[[nodiscard]] ImportResult importFile(const QString &source, const QString &mountPath,
                                      const QString &expectedMountId,
                                      std::function<void(qint64, qint64)> progress = {},
                                      const std::atomic_bool *cancel = nullptr);

// A snapshot identity shared with FileBrowser. Never trust the displayed row
// number alone when a new scan can replace the contents of the listing.
QString listedFileStamp(const struct stat &st);

// Both locations must include mount ID, inode and device from fileDirectory().
// The caller binds the vault end to its authenticated view. No existing name
// is replaced. The export direction also requires explicit owner approval and
// a private local directory with support for unnamed temporary files.
[[nodiscard]] ImportResult importListedFile(const Storage::Location &sourceDirectory, const QString &name,
                                            const QString &stamp, const Storage::Location &destination,
                                            std::function<void(qint64, qint64)> progress = {},
                                            const std::atomic_bool *cancel = nullptr);
[[nodiscard]] ImportResult exportListedFile(const Storage::Location &sourceDirectory, const QString &name,
                                            const QString &stamp, const Storage::Location &destination,
                                            std::function<void(qint64, qint64)> progress = {},
                                            const std::atomic_bool *cancel = nullptr);

enum class FileMatch { Same, Different, Unavailable };
[[nodiscard]] FileMatch compareListedFiles(const Storage::Location &sourceDirectory, const QString &name,
                                          const QString &stamp, const Storage::Location &destination,
                                          const QString &destinationStamp, const std::atomic_bool *cancel = nullptr);

// Explicit export of a portable package for separate local verification.
// The extension conveys no evidence of authentication or confidentiality.
[[nodiscard]] ImportResult exportPortablePackage(const Storage::Location &from, const QString &name,
                                                const QString &stamp, const Storage::Location &to,
                                                const std::atomic_bool *cancel = nullptr);
