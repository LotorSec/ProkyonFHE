#pragma once

#include <QDeadlineTimer>
#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <memory>

class QLocalSocket;

// Only a new authorized command refreshes the idle deadline. A transfer may
// finish after expiry, but it cannot keep a terminal authorized indefinitely.
class TerminalExpiry final {
public:
    explicit TerminalExpiry(QDeadlineTimer now = QDeadlineTimer::current(Qt::PreciseTimer))
        : m_limit(now + 30 * 60 * 1000), m_deadline(now + IdleMs) {}

    bool touch(QDeadlineTimer now = QDeadlineTimer::current(Qt::PreciseTimer)) {
        if (now >= m_deadline) return false;
        m_deadline = qMin(now + IdleMs, m_limit);
        return true;
    }
    bool expired() const { return m_deadline.hasExpired(); }
    int remainingMs() const { return int(qMax<qint64>(1, m_deadline.remainingTime())); }

private:
    static constexpr int IdleMs = 5 * 60 * 1000;
    const QDeadlineTimer m_limit;
    QDeadlineTimer m_deadline;
};

// The transport has already authenticated the peer executable. Each GUI
// window may additionally authorize one foreground terminal and its shell.
class TerminalAccess final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString label READ label NOTIFY changed)

public:
    explicit TerminalAccess(QObject *parent = nullptr);
    ~TerminalAccess() override;
    static QString peerLabel(QLocalSocket *socket);
    bool approve(QLocalSocket *socket);
    bool allows(QLocalSocket *socket) const;
    void touch();
    QString label() const;
    Q_INVOKABLE void revoke();

signals:
    void changed();

private:
    struct Grant;
    std::unique_ptr<Grant> m_grant;
    QSocketNotifier m_exit{QSocketNotifier::Read};
    QTimer m_timer;
    void schedule();
};
