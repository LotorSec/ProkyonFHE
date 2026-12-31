#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QTimer>
#include <QUrl>
#include <utility>

// Serve an artificial file choice on the private bus. No real desktop dialog
// or user data is involved. The backend, storage engine and file copy are real.
class FixtureRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")
public:
    bool closed = false;
public slots:
    Q_NOREPLY void Close() { closed = true; }
};

class FixturePortal : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.FileChooser")
public:
    QString source, nextSource;
    int calls = 0;
    int folderCalls = 0;
    FixtureRequest request;
    bool delay = false;
    bool cancel = false;
public slots:
    QDBusObjectPath OpenFile(const QString &, const QString &, const QVariantMap &opts) {
        if (opts.value("directory").toBool()) ++folderCalls;
        else ++calls;
        const auto client = message().service().mid(1).replace('.', '_');
        const auto path = "/org/freedesktop/portal/desktop/request/" + client + '/' + opts["handle_token"].toString();
        if (delay)
            connection().registerObject(path, &request, QDBusConnection::ExportAllSlots);
        auto reply = QDBusMessage::createSignal(path, "org.freedesktop.portal.Request", "Response");
        if (cancel) reply << uint(1) << QVariantMap{};
        else reply << uint(0) << QVariantMap{{"uris", QStringList{QUrl::fromLocalFile(source).toString(QUrl::FullyEncoded)}}};
        if (!nextSource.isEmpty()) source = std::exchange(nextSource, {});
        QTimer::singleShot(delay ? 400 : 5, this, [bus=connection(), reply] { bus.send(reply); });
        return QDBusObjectPath(path);
    }
};
