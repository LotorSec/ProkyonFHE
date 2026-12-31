#pragma once

#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QStringList>
#include <memory>

class LocalChannel final : public QObject {
    Q_OBJECT
public:
    explicit LocalChannel(QObject *parent = nullptr);
    ~LocalChannel() override;

    // Only the GUI holding the exclusive instance lock may listen.
    bool listen(const QString &runtime);
    void cancelIncompleteRequests();
    static QLocalSocket *connectToApp(const QString &runtime, int timeoutMs);
    static bool send(QLocalSocket *socket, const QStringList &args, const QByteArray &password);
    static QJsonObject readResponse(QLocalSocket *socket);
    static void finish(QLocalSocket *socket, const QJsonObject &result);

signals:
    void requested(QLocalSocket *socket, const QStringList &args, QByteArray password);

private:
    struct Listener;
    std::unique_ptr<Listener> m_listener;
    void acceptPeer();
};
