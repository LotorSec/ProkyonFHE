#pragma once

#include "localchannel.h"
#include <QLocalSocket>
#include <QPointer>
#include <QQuickWindow>

class Backend;
class Theme;

// Owned by the live window. All commands run on its GUI thread and share the
// normal backend state machine, including auto-lock and job cancellation.
class TerminalController final : public QObject {
    Q_OBJECT
public:
    TerminalController(Backend &backend, Theme &theme, QQuickWindow &window);
    bool queueReview(const QString &path);
    bool listen(const QString &runtime) { return m_channel.listen(runtime); }

private slots:
    void decide(bool approved);
    void settle();

private:
    QPointer<QLocalSocket> m_requesting;
    QString m_requestLabel, m_reviewPath;
    void request(QLocalSocket *socket, const QStringList &args, QByteArray password);
    void waitFor(QLocalSocket *socket, const QString &operation);
    void show(const QString &section);
    QJsonObject status() const;
    Backend &m_backend;
    Theme &m_theme;
    QQuickWindow &m_window;
    LocalChannel m_channel;
    QPointer<QLocalSocket> m_pending;
    QString m_operation, m_recoveryId;
    bool m_retryLock = false;
};
