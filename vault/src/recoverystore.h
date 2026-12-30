#pragma once

#include "storage.h"
#include "ninearchive.h"
#include <QList>
#include <QVariantMap>

// Lives outside every vault. The desktop owns scheduling and excludes
// concurrent vault operations. Files here contain no document plaintext.
class RecoveryStore {
public:
    explicit RecoveryStore(const QString &home);
    struct Policy {
        bool valid = true;
        bool guard = false;
        bool automatic = false;
        QByteArray recipient;   // Public key only. Empty selects a standard snapshot.
        QByteArray target;      // A user-approved external volume, never a mount path.
        QByteArray pendingTree; // Verified ciphertext fingerprint, never a document path.
        bool configured = false;
        bool enabled() const { return guard || automatic || !target.isEmpty(); }
    };
    struct Version {
        QString path, id, key, mount;
        QByteArray hash, receipt, recipient, origin, stores, verifiedBy;
        quint64 bytes = 0;
        bool external = false;
        QVariantMap display() const;
    };
    enum class Result { Saved, Current, Invalid, Changed, NoSpace, Io, Key, Damaged, Guard };
    QString root() const { return m_root; }
    Policy policy(const Storage::Location &source, const QString &key) const;
    bool configure(const Storage::Location &source, const QString &key, const Policy &settings) const;
    bool reconnect(const QString &previous, const Storage::Location &source, const QString &key,
                   const Policy &approved) const;
    // Generates an offline recovery file. No decryption secret is saved in
    // preferences. Keep the file separately from this computer and the backup.
    QString exportVerification(const Storage::Location &folder) const;
    QString makeKit(const Storage::Location &folder, QByteArray &recipient) const;
    QList<Version> history(const QString &key, const Storage::Location &drive = {}) const;
    Result save(const Storage::Location &source, const QString &key, const Policy &settings,
                const Storage::Location &drive, bool force, const QByteArray &expectedTree = {}) const;
    Result recover(const QString &package, const QString &keyFile, const Storage::Location &destination,
                   QString &restoredRoot, const QString &expectedId = {}, NineArchive::Report *report = nullptr,
                   const QByteArray &expectedSigner = {}) const;

private:
    QString m_root;
    QByteArray signer(bool create = false) const;
};
