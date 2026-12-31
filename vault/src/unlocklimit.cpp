#include "unlocklimit.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUuid>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace UnlockLimit {
namespace {
constexpr char Directory[] = "prokyon-unlock";
constexpr int Reset = 900;
constexpr int Wait[] = {0, 0, 0, 5, 30, Reset};
constexpr Status Unavailable{0, 0, false};
enum class Action { Check, Reserve, Clear, Refund };

struct Fd {
    int fd;
    explicit Fd(int fd) : fd(fd) {}
    ~Fd() { if (fd >= 0) ::close(fd); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
};

int openPrivate(int parent, const QByteArray &name, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.mode = (flags & O_CREAT) ? 0600 : 0;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD) how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(::syscall(SYS_openat2, parent, name.constData(), &how, sizeof(how)));
}

bool privateDirectory(int fd) {
    struct stat st{};
    return fd >= 0 && !::fstat(fd, &st) && st.st_uid == ::getuid() && (st.st_mode & 07777) == 0700;
}

QByteArray record(int count, qint64 last) {
    return QByteArray::number(count) + ' ' + QByteArray::number(last);
}

bool load(int dir, const QByteArray &name, int &count, qint64 &last) {
    const Fd file(openPrivate(dir, name, O_RDONLY | O_NONBLOCK | O_NOCTTY));
    if (file.fd < 0) return errno == ENOENT;
    struct stat st{};
    char bytes[22]; // One digit, space, up to 19 decimal digits, one extra byte.
    if (::fstat(file.fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::getuid()
        || (st.st_mode & 07777) != 0600 || st.st_nlink != 1 || st.st_size < 3 || st.st_size > 21
        || ::read(file.fd, bytes, sizeof(bytes)) != st.st_size)
        return false;
    const QByteArrayView data(bytes, st.st_size);
    count = data.front() - '0';
    bool ok = false;
    last = data.sliced(2).toLongLong(&ok);
    return ok && last >= 0 && count >= 1 && count <= 5 && data == record(count, last);
}

bool save(int dir, const QByteArray &name, const QByteArray &data) {
    const auto temp = "." + QUuid::createUuid().toByteArray(QUuid::Id128);
    const Fd file(openPrivate(dir, temp, O_CREAT | O_EXCL | O_WRONLY));
    if (file.fd < 0) return false;
    auto cleanup = qScopeGuard([&] { ::unlinkat(dir, temp.constData(), 0); });
    if (::fchmod(file.fd, 0600) || ::write(file.fd, data.constData(), size_t(data.size())) != data.size()
        || ::fsync(file.fd) || ::renameat(dir, temp.constData(), dir, name.constData()))
        return false;
    cleanup.dismiss();
    return ::fsync(dir) == 0;
}

// Return the status before the requested operation. The directory lock
// survives atomic replacement of a record and covers the entire reservation.
Status apply(Action action, const QString &runtime, const QString &key, qint64 now,
             Reservation *reservation = nullptr) {
    static const QRegularExpression digest("\\A[0-9a-f]{64}\\z");
    if (now < -1 || key.size() != 64 || !digest.match(key).hasMatch() || ::getuid() != ::geteuid()
        || !runtime.startsWith('/') || runtime == "/" || runtime.contains(QChar::Null)
        || runtime != QDir::cleanPath(runtime) || QFile::decodeName(QFile::encodeName(runtime)) != runtime)
        return Unavailable;
    const Fd root(openPrivate(AT_FDCWD, QFile::encodeName(runtime), O_PATH | O_DIRECTORY));
    if (!privateDirectory(root.fd)) return Unavailable;
    if (action == Action::Reserve && ::mkdirat(root.fd, Directory, 0700) && errno != EEXIST)
        return Unavailable;
    const Fd dir(openPrivate(root.fd, Directory, O_RDONLY | O_DIRECTORY));
    if (dir.fd < 0 && errno == ENOENT && action != Action::Reserve) return {};
    const int lock = action == Action::Check ? LOCK_SH : LOCK_EX;
    if (!privateDirectory(dir.fd) || ::flock(dir.fd, lock | LOCK_NB)) return Unavailable;

    const auto name = key.toLatin1();
    int count = 0;
    qint64 last = 0;
    if (!load(dir.fd, name, count, last)) return Unavailable;
    if (action == Action::Refund) {
        if (!reservation || reservation->at < 0 || reservation->at != last
            || reservation->previous != count - 1) return Unavailable;
        if (count > 1) {
            if (!save(dir.fd, name, record(count - 1, reservation->last))) return Unavailable;
            return {};
        }
    }
    if (action == Action::Clear || action == Action::Refund) {
        if (count && (::unlinkat(dir.fd, name.constData(), 0) || ::fsync(dir.fd))) return Unavailable;
        return {};
    }
    if (now == -1) {
        timespec time{};
        if (::clock_gettime(CLOCK_BOOTTIME, &time)) return Unavailable;
        now = time.tv_sec;
    }
    if (now < last) return Unavailable;
    const auto age = now - last;
    if (age >= Reset) count = 0;
    if (age < Wait[count]) return {count, int(Wait[count] - age)};
    if (action == Action::Reserve) {
        if (!save(dir.fd, name, record(count + 1, now))) return Unavailable;
        if (reservation) *reservation = {count, last, now};
    }
    return {count, 0};
}
} // namespace

Status check(const QString &runtime, const QString &key, qint64 now) {
    return apply(Action::Check, runtime, key, now);
}

void refund(const QString &runtime, const QString &key, Reservation &reservation) {
    apply(Action::Refund, runtime, key, -1, &reservation);
    reservation = {};
}

bool reserve(const QString &runtime, const QString &key, qint64 now, Reservation *reservation) {
    if (reservation) *reservation = {};
    const auto prior = apply(Action::Reserve, runtime, key, now, reservation);
    return prior.available && !prior.seconds;
}

void clear(const QString &runtime, const QString &key) {
    apply(Action::Clear, runtime, key, -1);
}
} // namespace UnlockLimit
