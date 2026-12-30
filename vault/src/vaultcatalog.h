#pragma once

#include "storage.h"
#include <QMap>
#include <QSet>
#include <QVariantMap>

// Local preferences and terminal attempt tracking. Neither is proof of a
// vault's identity, its mount state, or a successful unlock.
class VaultCatalog {
public:
    explicit VaultCatalog(const QString &testHome = {});

    // Call after Storage::inspect(location) returns Ready. A restored copy
    // shares its source's root directory IV and therefore its display label.
    static QString keyFor(const Storage::Location &location);
    QVariantMap entry(const QString &key) const { return m_entries.value(key); }
    QVariantList entries() const;
    bool save(const QString &key, const QString &name, const QString &group, bool pinned);

    // Separate, private list of explicitly chosen parent paths. These are
    // hints only. Check the live location and its key before using a vault.
    QMap<QString, QString> folders() const { return m_folders; }
    bool rememberFolder(const QString &path, const QString &key);
    bool forgetFolder(const QString &path);

    // Recognition only. Never grant access or select a backup using this list.
    struct DrivePins {
        bool available = false;
        QSet<QByteArray> keys;
        bool full() const;
    };
    DrivePins drivePins() const;
    bool setDrivePaired(const QByteArray &fingerprint, bool paired) const;

    struct TerminalGuard {
        bool available = true;
        int failures = 0;
        QString key;
    };
    TerminalGuard terminalGuard() const;
    bool reserveTerminal(const QString &key);
    bool clearTerminal(const QString &key);

private:
    bool updateFolder(const QString &path, const QString &key);
    QString m_config;
    QMap<QString, QVariantMap> m_entries;
    QMap<QString, QString> m_folders;
};
