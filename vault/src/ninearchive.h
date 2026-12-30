#pragma once

#include <QByteArray>
#include <QString>
#include <QList>

namespace NineArchive {
// Piece numbers are one-based, as on disk. The minimum is meaningful only
// after a successful restore and is the worst authenticated stripe.
struct Report {
    QList<int> missing, unreadable, wrongLength;
    unsigned minimum = 9;
    bool degraded() const { return minimum < 9 || !missing.isEmpty() || !unreadable.isEmpty() || !wrongLength.isEmpty(); }
};
// Linux, absolute paths. The caller keeps the verified gocryptfs ciphertext
// copy locked and both trees exclusive throughout the operation. Use a new,
// private (0700), empty staging directory. Publish only on success. On failure
// discard the stage, which can contain incomplete files. As with copyVault,
// only directory structure, filenames and regular file contents are preserved.
//
// The raw crypto_box keys and receipt are 32 bytes each. Pin the receipt
// independently of the nine stores. A public recipient key alone cannot
// establish who wrote an archive.
[[nodiscard]] bool write(const QString &sourceDir, const QString &emptyPackageDir,
                         const QByteArray &publicKey, QByteArray &receipt);
[[nodiscard]] bool restore(const QString &packageDir, const QString &emptyOutputDir,
                           const QByteArray &secretKey, const QByteArray &receipt, Report *report = nullptr);

enum class Error { None, Invalid, Io, Changed, TooFewStores, Corrupt, WrongKey, Crypto };
// Status of the most recent write or restore on the calling thread.
Error lastError();
}
