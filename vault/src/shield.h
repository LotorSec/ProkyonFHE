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
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool error READ error NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString document READ document NOTIFY changed)
    Q_PROPERTY(QString program READ program NOTIFY changed)
    Q_PROPERTY(QString result READ result NOTIFY changed)

public:
    explicit ShieldController(QObject *parent = nullptr);
    ~ShieldController() override;
    bool available() const;
    bool busy() const;
    bool active() const { return bool(m_cancel); }
    bool error() const { return m_error; }
    QString status() const { return m_status; }
    QString document() const { return m_document.path; }
    QString program() const;
    QString result() const { return m_result; }

    Q_INVOKABLE void pick(bool program);
    Q_INVOKABLE void selectRow(QObject *browser, int index);
    Q_INVOKABLE void wordCount();
    Q_INVOKABLE void grant(int seconds);
    Q_INVOKABLE void stop();

signals:
    void changed();

private:
    friend class ShieldTests;
    struct Choice { QString path, stamp; };
    struct Grant;
    void choose(const QString &path, bool program, const QString &stamp = {});
    void start();
    void readOutput();
    void finish(const QString &status, bool error);
    void clearOutput();

    Picker m_picker;
    QProcess m_process;
    QTimer m_timer;
    QDeadlineTimer m_deadline;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QFutureWatcherBase *m_read = nullptr;
    std::unique_ptr<Grant> m_grant;
    Choice m_document, m_program;
    bool m_selecting = false, m_choosingProgram = false, m_error = false;
    QString m_status, m_result;
    QByteArray m_stdout;
};
