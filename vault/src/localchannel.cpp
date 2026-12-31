#include "localchannel.h"
#include "secretbuffer.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSocketNotifier>
#include <QTimer>
#include <QtEndian>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/openat2.h>
#include <optional>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
constexpr char Name[] = "prokyon-personal.sock";
constexpr int ConnectionLimit = 8;
constexpr int MaxArgs = 32, MaxJson = 16 * 1024, MaxPassword = 255, MaxResponse = 1024 * 1024;
constexpr int ResponseTimeout = 20 * 60 * 1000;

// Pin the private directory so even a long XDG_RUNTIME_DIR fits in sun_path.
// The kernel resolves the procfs descriptor alias relative to this process.
int runtimeDir(const QString &runtime) {
    if (!runtime.startsWith('/') || runtime == "/" || runtime.contains(QChar::Null)
        || QDir::cleanPath(runtime) != runtime || ::getuid() != ::geteuid())
        return -1;
    open_how how{};
    how.flags = O_DIRECTORY | O_CLOEXEC | O_PATH;
    how.resolve = RESOLVE_NO_SYMLINKS;
    const int dir = int(::syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(runtime).constData(), &how, sizeof(how)));
    if (dir < 0) return -1;
    struct stat st{};
    if (::fstat(dir, &st) || st.st_uid != ::getuid() || (st.st_mode & 0077)) {
        ::close(dir);
        return -1;
    }
    return dir;
}

QByteArray address(int dir) {
    return "/proc/self/fd/" + QByteArray::number(dir) + '/' + Name;
}

bool authorized(QLocalSocket *socket) {
    if (!socket || socket->state() != QLocalSocket::ConnectedState) return false;
    struct ucred peer{};
    socklen_t size = sizeof(peer);
    if (::getsockopt(int(socket->socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &peer, &size)
        || size != sizeof(peer) || peer.uid != ::getuid() || peer.pid <= 0)
        return false;
    struct stat self{}, other{};
    const auto path = "/proc/" + QByteArray::number(peer.pid) + "/exe";
    return !::stat("/proc/self/exe", &self) && !::stat(path.constData(), &other)
        && self.st_dev == other.st_dev && self.st_ino == other.st_ino;
}

bool socketEntry(int dir, struct stat &st) {
    return !::fstatat(dir, Name, &st, AT_SYMLINK_NOFOLLOW) && S_ISSOCK(st.st_mode)
        && st.st_uid == ::getuid() && st.st_nlink == 1;
}

bool removeMatching(int dir, const struct stat &original) {
    struct stat current{};
    return socketEntry(dir, current) && current.st_dev == original.st_dev && current.st_ino == original.st_ino
        && !::unlinkat(dir, Name, 0);
}

bool isTransfer(const QStringList &args) {
    return args.first() == "copy" || args.first() == "copy-folder"
        || args.first() == "backup" || args.first() == "snapshot" || args.first() == "restore";
}

bool validArgs(const QStringList &args) {
    if (args.isEmpty() || args.size() > MaxArgs || args.first().isEmpty()) return false;
    qsizetype size = 0;
    for (const auto &arg : args) {
        size += arg.size();
        if (size > MaxJson || arg.contains(QChar::Null) || !arg.isValidUtf16()) return false;
    }
    return true;
}

bool validPassword(const QByteArray &password) {
    return password.size() <= MaxPassword && password.isValidUtf8()
        && !password.contains('\0') && !password.contains('\n') && !password.contains('\r');
}

// Request: two big-endian 32-bit lengths, UTF-8 JSON string array, then
// raw passphrase bytes. Response: one big-endian length and one JSON object.
constexpr int Header = 2 * sizeof(quint32);
} // namespace

// Bind explicitly so cleanup can check the directory entry's identity. Never
// ask a socket library to unlink whatever happens to be at this name on exit.
struct LocalChannel::Listener {
    int dir = -1, fd = -1;
    struct stat bound{};
    std::unique_ptr<QSocketNotifier> notifier;

    ~Listener() {
        notifier.reset();
        if (S_ISSOCK(bound.st_mode)) removeMatching(dir, bound);
        if (fd >= 0) ::close(fd);
        if (dir >= 0) ::close(dir);
    }
};

LocalChannel::LocalChannel(QObject *parent) : QObject(parent) {}
LocalChannel::~LocalChannel() = default;

bool LocalChannel::listen(const QString &runtime) {
    if (m_listener) return false;
    auto server = std::make_unique<Listener>();
    server->dir = runtimeDir(runtime);
    if (server->dir < 0) return false;
    sockaddr_un endpoint{};
    endpoint.sun_family = AF_UNIX;
    const auto path = address(server->dir);
    if (path.size() >= qsizetype(sizeof(endpoint.sun_path))) return false;
    std::memcpy(endpoint.sun_path, path.constData(), path.size());
    const auto *addr = reinterpret_cast<const sockaddr *>(&endpoint);
    constexpr int flags = SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC;
    struct stat old{};
    if (socketEntry(server->dir, old)) {
        // A stale socket must be both ours and demonstrably not listening.
        const int probe = ::socket(AF_UNIX, flags, 0);
        if (probe < 0) return false;
        const bool stale = ::connect(probe, addr, sizeof(endpoint)) < 0 && errno == ECONNREFUSED;
        ::close(probe);
        if (!stale || !removeMatching(server->dir, old)) return false;
    }
    server->fd = ::socket(AF_UNIX, flags, 0);
    if (server->fd < 0 || ::bind(server->fd, addr, sizeof(endpoint))
        || !socketEntry(server->dir, server->bound)
        || ::fchmodat(server->dir, Name, 0600, AT_SYMLINK_NOFOLLOW)
        || ::listen(server->fd, ConnectionLimit))
        return false;
    server->notifier = std::make_unique<QSocketNotifier>(server->fd, QSocketNotifier::Read);
    connect(server->notifier.get(), &QSocketNotifier::activated, this, &LocalChannel::acceptPeer);
    m_listener = std::move(server);
    return true;
}

void LocalChannel::cancelIncompleteRequests() {
    // A CLI passphrase prompt holds an empty connection. Closing it also
    // interrupts the prompt, even if the same shell is approved again later.
    for (auto *socket : findChildren<QLocalSocket *>(Qt::FindDirectChildrenOnly))
        if (!socket->property("received").toBool()) socket->abort();
}

void LocalChannel::acceptPeer() {
    const int fd = ::accept4(m_listener->fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) return;
    if (findChildren<QLocalSocket *>(Qt::FindDirectChildrenOnly).size() >= ConnectionLimit) {
        ::close(fd);
        return;
    }
    auto *socket = new QLocalSocket(this);
    socket->setReadBufferSize(Header + MaxJson + MaxPassword + 1);
    if (!socket->setSocketDescriptor(fd)) {
        ::close(fd);
        delete socket;
        return;
    }
    connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    if (!authorized(socket)) return socket->abort();
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, socket, &QLocalSocket::abort);
    timer->start(180000); // The user might still be typing into a private TTY prompt.
    connect(socket, &QLocalSocket::readyRead, socket, [this, socket, timer, started = false]() mutable {
        if (socket->property("received").toBool()) return socket->abort();
        if (!started) {
            timer->start(10000);
            started = true;
        }
        if (socket->bytesAvailable() < Header) return;
        char header[Header];
        if (socket->peek(header, Header) != Header) return socket->abort();
        const auto jsonSize = qFromBigEndian<quint32>(header);
        const auto secretSize = qFromBigEndian<quint32>(header + sizeof(quint32));
        if (!jsonSize || jsonSize > MaxJson || secretSize > MaxPassword) return socket->abort();
        const qint64 expected = Header + jsonSize + secretSize;
        if (socket->bytesAvailable() < expected) return;
        if (socket->bytesAvailable() != expected || !authorized(socket) || socket->skip(Header) != Header)
            return socket->abort();
        const auto args = QJsonDocument::fromJson(socket->read(jsonSize)).array();
        if (args.isEmpty() || args.size() > MaxArgs) return socket->abort();
        QStringList words;
        for (const auto &arg : args) {
            if (!arg.isString()) return socket->abort();
            words.append(arg.toString());
        }
        if (!validArgs(words)) return socket->abort();
        static_assert(MaxPassword <= SecretBuffer::Capacity);
        std::optional<SecretBuffer> storage;
        QByteArray password;
        if (secretSize) {
            auto *const bytes = storage.emplace().data();
            if (!bytes || socket->read(bytes, secretSize) != secretSize) return socket->abort();
            // The controller consumes this view synchronously. The buffer
            // wipes the entire allocation even after a short read or rejection.
            password = QByteArray::fromRawData(bytes, secretSize);
            if (!validPassword(password)) return socket->abort();
        }
        socket->setProperty("received", true);
        if (isTransfer(words)) timer->stop();
        else timer->start(ResponseTimeout);
        emit requested(socket, words, password);
    });
}

QLocalSocket *LocalChannel::connectToApp(const QString &runtime, int timeoutMs) {
    if (timeoutMs < 0) return nullptr;
    const int dir = runtimeDir(runtime);
    if (dir < 0) return nullptr;
    const auto cleanup = qScopeGuard([dir] { ::close(dir); });
    struct stat entry{};
    if (!socketEntry(dir, entry) || (entry.st_mode & 0077)) return nullptr;
    auto socket = std::make_unique<QLocalSocket>();
    socket->setReadBufferSize(sizeof(quint32) + MaxResponse + 1);
    socket->connectToServer(QString::fromLatin1(address(dir)));
    if (socket->state() != QLocalSocket::ConnectedState && !socket->waitForConnected(timeoutMs)) return nullptr;
    return authorized(socket.get()) ? socket.release() : nullptr;
}

bool LocalChannel::send(QLocalSocket *socket, const QStringList &args, const QByteArray &password) {
    if (!validArgs(args) || !validPassword(password) || !authorized(socket)) return false;
    socket->setProperty("transfer", isTransfer(args));
    const auto json = QJsonDocument(QJsonArray::fromStringList(args)).toJson(QJsonDocument::Compact);
    if (json.size() > MaxJson) return false;
    quint32 lengths[] = {qToBigEndian(quint32(json.size())), qToBigEndian(quint32(password.size()))};
    // Scatter/gather avoids a second serialized copy of the passphrase.
    iovec parts[] = {{lengths, sizeof(lengths)}, {const_cast<char *>(json.constData()), size_t(json.size())},
                     {const_cast<char *>(password.constData()), size_t(password.size())}};
    msghdr frame{};
    frame.msg_iov = parts;
    frame.msg_iovlen = 3;
    ssize_t written;
    do {
        written = ::sendmsg(int(socket->socketDescriptor()), &frame, MSG_NOSIGNAL | MSG_DONTWAIT);
    } while (written < 0 && errno == EINTR);
    if (written == Header + json.size() + password.size()) return true;
    socket->abort(); // A partial frame is never retried as a second request.
    return false;
}

QJsonObject LocalChannel::readResponse(QLocalSocket *socket) {
    if (!socket) return {};
    QDeadlineTimer deadline(socket->property("transfer").toBool() ? -1 : ResponseTimeout, Qt::PreciseTimer);
    const auto waitFor = [&](qint64 bytes) {
        while (socket->bytesAvailable() < bytes) {
            if (socket->state() != QLocalSocket::ConnectedState || deadline.hasExpired()
                || !socket->waitForReadyRead(int(deadline.remainingTime())))
                return false;
        }
        return true;
    };
    if (!waitFor(sizeof(quint32))) return {};
    quint32 length;
    if (socket->read(reinterpret_cast<char *>(&length), sizeof(length)) != sizeof(length)) return {};
    length = qFromBigEndian(length);
    if (!length || length > MaxResponse || !waitFor(length) || socket->bytesAvailable() != length) return {};
    return QJsonDocument::fromJson(socket->read(length)).object();
}

void LocalChannel::finish(QLocalSocket *socket, const QJsonObject &result) {
    if (!socket || socket->state() != QLocalSocket::ConnectedState) return;
    const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Compact);
    const auto size = qToBigEndian(quint32(bytes.size()));
    if (bytes.size() > MaxResponse || socket->bytesAvailable()
        || socket->write(reinterpret_cast<const char *>(&size), sizeof(size)) != sizeof(size)
        || socket->write(bytes) != bytes.size())
        return socket->abort();
    socket->disconnectFromServer();
}
