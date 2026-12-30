// Portal request pattern adapted from Omacut's src/portalfilepicker.cpp.
// Copyright (c) 2026 David Heinemeier Hansson, MIT (see LICENSE).
#include "picker.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QUrl>
#include <QUuid>
#include <QtConcurrentRun>

namespace {
constexpr auto service = "org.freedesktop.portal.Desktop";
constexpr auto desktop = "/org/freedesktop/portal/desktop";
constexpr auto request = "org.freedesktop.portal.Request";

void closeRequest(const QString &path) {
    // Close is best-effort. Never block the lock action on a portal reply.
    auto close = QDBusMessage::createMethodCall(service, path, request, "Close");
    close.setAutoStartService(false);
    QDBusConnection::sessionBus().send(close);
}

QString localFile(const QStringList &uris) {
    if (uris.size() != 1)
        return {};
    const QUrl url(uris.first(), QUrl::StrictMode);
    if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty()
        || url.hasQuery() || url.hasFragment())
        return {};
    const QString path = url.toLocalFile();
    if (!path.startsWith('/') || path.startsWith("//") || path.contains(QChar::Null)
        || path.toUtf8() != QByteArray::fromPercentEncoding(url.path(QUrl::FullyEncoded).toUtf8()))
        return {};
    return path;
}
}

Picker::Picker(QObject *parent) : QObject(parent) {
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, &Picker::fail);
}

Picker::~Picker() {
    reset();
}

void Picker::open(bool job, bool directory, const QString &caption) {
    reset();
    m_directory = directory;
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed();
        return;
    }
    if (!m_portal) {
        m_portal = new QDBusServiceWatcher(service, bus, QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(m_portal, &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString &, const QString &oldOwner, const QString &) {
                    if (!oldOwner.isEmpty() && !m_path.isEmpty())
                        fail();
                });
    }

    // Subscribe before OpenFile. A quick selection can precede the method reply.
    const QString token = "prokyon_" + QUuid::createUuid().toString(QUuid::Id128);
    const QString sender = bus.baseService().mid(1).replace('.', '_');
    const QString predicted = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
    if (!subscribe(predicted)) {
        fail();
        return;
    }
    m_timeout.start(10 * 60 * 1000);
    const QVariantMap options{{"handle_token", token}, {"modal", true}, {"multiple", false}, {"directory", directory}};
    auto call = QDBusMessage::createMethodCall(service, desktop, "org.freedesktop.portal.FileChooser", "OpenFile");
    const auto title = !caption.isEmpty() ? caption : directory ? tr("Choose a folder") : job ? tr("Choose a compute job") : tr("Encrypt a copy");
    call << QString() << title << options;
    auto *pending = new QDBusPendingCallWatcher(bus.asyncCall(call, 10000), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this,
            [this, pending, predicted, generation = m_generation] {
        const QDBusPendingReply<QDBusObjectPath> reply = *pending;
        pending->deleteLater();
        const QString actual = reply.isValid() ? reply.value().path() : QString();
        // A cancelled request may only now have returned its legacy handle.
        if (generation != m_generation || m_path.isEmpty()) {
            if (!actual.isEmpty() && actual != predicted && actual != m_path)
                closeRequest(actual);
            return;
        }
        if (actual.isEmpty()) {
            fail();
        } else if (actual != predicted) {
            unsubscribe();
            if (!subscribe(actual))
                fail();
        }
    });
}

bool Picker::subscribe(const QString &path) {
    m_path = path;
    return QDBusConnection::sessionBus().connect(service, path, request, "Response",
                                                 this, SLOT(response(uint,QVariantMap,QDBusMessage)));
}

void Picker::unsubscribe() {
    if (m_path.isEmpty())
        return;
    QDBusConnection::sessionBus().disconnect(service, m_path, request, "Response",
                                             this, SLOT(response(uint,QVariantMap,QDBusMessage)));
    m_path.clear();
}

void Picker::reset() {
    ++m_generation;
    m_timeout.stop();
    if (!m_path.isEmpty()) {
        closeRequest(m_path);
        unsubscribe();
    }
}

void Picker::cancel() {
    if (m_timeout.isActive()) {
        reset();
        emit cancelled();
    }
}

void Picker::fail() {
    reset();
    emit failed();
}

void Picker::response(uint code, const QVariantMap &results, const QDBusMessage &message) {
    // Disconnecting a match does not retract signals already queued in Qt.
    if (m_path.isEmpty() || message.path() != m_path)
        return;
    unsubscribe();
    if (code == 1) {
        cancel();
        return;
    }
    const QString path = localFile(results.value("uris").toStringList());
    if (code != 0 || path.isEmpty()) {
        fail();
        return;
    }

    // A removable filesystem may stall even on metadata access. The copy
    // operation must also check the file descriptor after opening the path.
    auto *check = new QFutureWatcher<bool>(this);
    connect(check, &QFutureWatcher<bool>::finished, this, [this, check, path, generation = m_generation] {
        check->deleteLater();
        if (generation != m_generation)
            return;
        reset();
        if (check->result())
            emit chosen(path);
        else
            emit failed();
    });
    check->setFuture(QtConcurrent::run([path, directory = m_directory] {
        const QFileInfo file(path);
        return !file.isSymLink() && (directory ? file.isDir() : file.isFile());
    }));
}
