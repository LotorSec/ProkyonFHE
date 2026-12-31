#pragma once

#include "picker.h"

#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QProcess>
#include <atomic>
#include <memory>

// Only owner actions in the desktop grant access. There is deliberately no
// path-taking command, IPC method, reusable approval or ambient system grant.
class ShieldController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY lockdownChanged)
    Q_PROPERTY(bool lockdown READ lockdown NOTIFY lockdownChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool canGrant READ canGrant NOTIFY changed)
    Q_PROPERTY(bool error READ error NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString document READ document NOTIFY changed)
    Q_PROPERTY(bool fromLockedFile READ fromLockedFile NOTIFY changed)
    Q_PROPERTY(QString program READ program NOTIFY changed)
    Q_PROPERTY(QString result READ result NOTIFY changed)

public:
    explicit ShieldController(QObject *parent = nullptr);
    ~ShieldController() override;
    bool available() const;
    bool lockdown() const { return m_lockdown; }
    void setLockdown(bool locked);
    bool busy() const;
    bool active() const { return bool(m_cancel); }
    bool canGrant() const;
    bool error() const { return m_error; }
    QString status() const;
    QString document() const { return fromLockedFile() ? m_snapshotLabel : m_document.path; }
    bool fromLockedFile() const { return !m_snapshotLabel.isEmpty(); }
    QString program() const;
    QString result() const;

    // Desktop only. The caller authenticates the contents and owns fd on
    // both success and failure. The label is display text, never a path to open.
    [[nodiscard]] bool offerSnapshot(int fd, const QString &label);

    Q_INVOKABLE void pick(bool program);
    Q_INVOKABLE void selectRow(QObject *browser, int index);
    Q_INVOKABLE void wordCount();
    Q_INVOKABLE void grant(int seconds);
    Q_INVOKABLE void stop();

signals:
    void changed();
    void statusChanged();
    void lockdownChanged();

private:
    friend class ShieldTests;
    enum class Phase { Idle, Pending, Running, Result };
    struct Choice { QString path, stamp; };
    struct Inspection { QString stamp, counterStamp; };
    struct Grant;
    void setDeadline(Phase phase, int seconds);
    void expire();
    bool hasInput() const;
    bool beginSelection();
    void choose(const QString &path, bool program, const QString &stamp = {});
    void start();
    void readOutput();
    void finish(const QString &status, bool error);
    void clearOutput();

    Picker m_picker;
    QProcess m_process;
    QTimer m_timer, m_countdown;
    QDeadlineTimer m_deadline;
    Phase m_phase = Phase::Idle;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QFutureWatcherBase *m_read = nullptr;
    std::unique_ptr<Grant> m_grant;
    Choice m_document, m_program;
    QString m_snapshotLabel, m_counterStamp;
    bool m_lockdown = false, m_selecting = false, m_choosingProgram = false, m_error = false;
    QString m_status, m_result;
    QByteArray m_stdout;
};
