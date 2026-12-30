#include "importfile.h"
#include "storage.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QUuid>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <linux/openat2.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
using Result = ImportResult;
struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) close(fd); }
};

bool clean(const QString &path) {
    return path.size() > 1 && path.startsWith('/') && !path.contains(QChar::Null)
           && QDir::cleanPath(path) == path && QFile::decodeName(QFile::encodeName(path)) == path;
}

// The document portal can itself be a mount. Disallow symlinks at all
// components, but let the caller select regular files through that portal.
int openPath(const QByteArray &path, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    return int(syscall(SYS_openat2, AT_FDCWD, path.constData(), &how, sizeof(how)));
}

bool same(const struct stat &a, const struct stat &b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool unchanged(const struct stat &a, const struct stat &b) {
    return same(a, b) && a.st_size == b.st_size
           && a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec
           && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

bool chunk(int fd, char *buffer, qint64 size, qint64 pos, bool write) {
    for (qint64 offset = 0; offset < size;) {
        const auto n = write ? pwrite(fd, buffer + offset, size - offset, pos + offset)
                             : pread(fd, buffer + offset, size - offset, pos + offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        offset += n;
    }
    return true;
}
} // namespace

ImportResult importFile(const QString &source, const QString &mountPath, const QString &expectedMountId,
                        std::function<void(qint64, qint64)> progress, const std::atomic_bool *cancel) {
    if (!clean(source) || !clean(mountPath) || expectedMountId.isEmpty())
        return Result::Invalid;
    // Keep verification records and offline keys outside the very vault
    // they are intended to recover, including imports from a paired shell.
    const auto parts = source.split('/');
    if (parts.contains(".prokyon-vault") || parts.contains(".prokyon-recovery")
        || parts.contains("Prokyon Recovery") || source.endsWith(".prokyon-key"))
        return Result::Invalid;
    const auto cancelled = [&] { return cancel && cancel->load(); };
    if (cancelled())
        return Result::Io;
    const QByteArray path = QFile::encodeName(source);
    const QByteArray name = path.mid(path.lastIndexOf('/') + 1);
    const QByteArray mount = QFile::encodeName(mountPath);
    const Fd root(openPath(mount, O_DIRECTORY | O_RDONLY));
    struct stat rootInfo{};
    if (root.fd < 0 || Storage::identity(root.fd) != expectedMountId || fstat(root.fd, &rootInfo))
        return Result::Changed;

    // Inspect the type without opening a named pipe or a device for I/O.
    const Fd item(openPath(path, O_PATH));
    struct stat original{}, st{};
    if (item.fd < 0)
        return errno == ELOOP || errno == ENOTDIR ? Result::Invalid : Result::Io;
    if (fstat(item.fd, &original))
        return Result::Io;
    if (!S_ISREG(original.st_mode) || original.st_size < 0
        || original.st_size > std::numeric_limits<qint64>::max() / 2)
        return Result::Invalid;
    if (fstatat(root.fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0)
        return Result::Exists;
    if (errno != ENOENT)
        return Result::Io;
    // Read the already inspected regular inode, even if its name is replaced.
    const Fd input(open("/proc/self/fd/" + QByteArray::number(item.fd), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (input.fd < 0)
        return Result::Io;
    const auto stable = [&] { return !fstat(input.fd, &st) && unchanged(original, st); };
    if (!stable())
        return Result::Changed;

    const QByteArray temporary = ".prokyon-import-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    const Fd output(openat(root.fd, temporary, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600));
    struct stat staged{};
    if (output.fd < 0 || fstat(output.fd, &staged))
        return Result::Io;
    const auto ours = [&] {
        return !fstatat(root.fd, temporary, &st, AT_SYMLINK_NOFOLLOW) && same(staged, st);
    };
    auto cleanup = qScopeGuard([&] {
        if (ours())
            unlinkat(root.fd, temporary, 0);
    });

    const qint64 size = original.st_size, total = size * 2;
    const qint64 step = qMax<qint64>(1, total / 100);
    qint64 last = 0;
    if (progress && total)
        progress(0, total);
    QByteArray data(256 * 1024, Qt::Uninitialized), check(data.size(), Qt::Uninitialized);
    const auto wipe = qScopeGuard([&] {
        ::explicit_bzero(data.data(), size_t(data.size()));
        ::explicit_bzero(check.data(), size_t(check.size()));
    });
    for (int pass = 0; pass < 2; ++pass) {
        for (qint64 pos = 0; pos < size;) {
            if (cancelled())
                return Result::Io;
            const auto amount = qMin<qint64>(size - pos, data.size());
            if (!chunk(input.fd, data.data(), amount, pos, false)
                || !chunk(output.fd, pass ? check.data() : data.data(), amount, pos, !pass)
                || (pass && memcmp(data.constData(), check.constData(), size_t(amount))))
                return stable() ? Result::Io : Result::Changed;
            pos += amount;
            const qint64 done = pos + pass * size;
            if (progress && done < total && (done == size || done - last >= step)) {
                progress(done, total);
                last = done;
            }
        }
        if (cancelled() || (!pass && (fsync(output.fd) || fstat(output.fd, &staged))))
            return Result::Io;
        if (!stable())
            return Result::Changed;
    }

    // Some pseudo-files report size zero yet return bytes. Never import a
    // silently truncated copy. Confirm both paths still identify the same objects.
    char extra;
    if (pread(input.fd, &extra, 1, size) != 0)
        return Result::Invalid;
    const Fd current(openPath(path, O_PATH)), directory(openPath(mount, O_DIRECTORY | O_PATH));
    if (fstat(current.fd, &st) || !unchanged(original, st) || directory.fd < 0
        || Storage::identity(directory.fd) != expectedMountId || fstat(directory.fd, &st) || !same(rootInfo, st)
        || !ours() || !unchanged(staged, st) || st.st_size != size)
        return Result::Changed;
    if (cancelled())
        return Result::Io;

    // Older FUSE versions may lack renameat2. A hard link still creates an
    // exclusive final name. Never fall back to a replacing rename.
    if (renameat2(root.fd, temporary, root.fd, name, RENAME_NOREPLACE)) {
        if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
            return errno == EEXIST || errno == ENOTEMPTY ? Result::Exists : Result::Io;
        if (cancelled())
            return Result::Io;
        if (linkat(root.fd, temporary, root.fd, name, 0))
            return errno == EEXIST ? Result::Exists : Result::Io;
        if (!ours() || unlinkat(root.fd, temporary, 0))
            return Result::Io;
    }
    cleanup.dismiss();
    if (fsync(root.fd) && errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP)
        return Result::Io;
    if (progress)
        progress(total, total);
    return Result::Ok;
}
