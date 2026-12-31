#pragma once

#include <QObject>
#include <QSocketNotifier>
#include <QVariantList>
#include <QTimer>

// Only fixed messages and event times can reach the session display.
class Activity final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList lines READ lines NOTIFY changed)
    Q_PROPERTY(bool writing READ writing NOTIFY changed)
public:
    explicit Activity(QObject *parent = nullptr);
    ~Activity() override;
    QVariantList lines() const { return m_lines; }
    bool writing() const { return m_pulse.isActive(); }
    enum Event {
        JobInput, SealJob, SelectJob, ProtectJob, RecoveredJob, AccelerateJob, LocalJob, RemoteJob, Replay, CheckedJob, Stopped,
        Online, NoEngine, CheckDrive, Selected, New, Open, Close, BackUp, Recover, Test, Created, Unlocked,
        Locked, Saved, Restored, Verified, Failed, TerminalFailed, TerminalSuspended, FolderSelected, StillOpen, Disconnected, Manual, Encrypt, Compare, Imported, Exported, TransferInterrupted, WatchError, Write, Overflow
    };
    QString append(Event event);
    void watch(const QString &cipher);
    void stop();
    Q_INVOKABLE void clear();

signals:
    void changed();

private:
    void receive();
    int m_fd = -1;
    QSocketNotifier m_reader{QSocketNotifier::Read};
    QTimer m_pulse;
    QVariantList m_lines;
};
