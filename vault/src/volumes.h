#pragma once

#include <QFile>
#include <QObject>
#include <QSocketNotifier>
#include <QVariantList>

#include <functional>

// A snapshot of external filesystems already mounted in this process's namespace.
// Listing a drive never mounts, unlocks, or writes to it.
class Volumes : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList drives READ drives NOTIFY changed)

public:
    explicit Volumes(QObject *parent = nullptr);

    QVariantList drives() const { return m_drives; }
    bool contains(const QString &root) const;

public slots:
    void refresh();

signals:
    void changed();

private:
    friend class LifecycleTests;
    friend class DrivePairingTests;
    friend class FileLevelsTests;
    friend class WorkspaceTests;
    friend class VaultEditorTests;
    friend class RecoveryTests;
    friend class VolumesTests;
    using Inspect = std::function<QString(const QString &, quint64, bool *)>;
    Volumes(const QString &mountInfo, const QString &sysRoot, Inspect inspect, QObject *parent);
    QVariantList snapshot() const;

    QString m_mountInfo;
    QString m_sysRoot;
    Inspect m_inspect;
    QVariantList m_drives;
    QFile m_mountEvents;
    QSocketNotifier m_notifier{QSocketNotifier::Exception};
};
