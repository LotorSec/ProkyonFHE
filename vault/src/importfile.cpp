#include "importfile.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUuid>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <utility>

QString listedFileStamp(const struct stat &st) {
    return QStringLiteral("%1:%2:%3:%4.%5:%6.%7")
        .arg(quint64(st.st_dev)).arg(quint64(st.st_ino)).arg(qint64(st.st_size))
        .arg(qint64(st.st_mtim.tv_sec)).arg(qint64(st.st_mtim.tv_nsec))
        .arg(qint64(st.st_ctim.tv_sec)).arg(qint64(st.st_ctim.tv_nsec));
}

namespace {
using Result = ImportResult;
using Progress = std::function<void(qint64, qint64)>;
struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) close(fd); }
    int release() { return std::exchange(fd, -1); }
};

bool clean(const QString &path) {
    return path.size() > 1 && path.startsWith('/') && !path.contains(QChar::Null)
           && QDir::cleanPath(path) == path && QFile::decodeName(QFile::encodeName(path)) == path;
}

// The document portal can itself be a mount. Disallow symlinks at all
// components, but let the caller select regular files through that portal.
int openPath(const QByteArray &path, int flags, int parent = AT_FDCWD) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD)
        how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(syscall(SYS_openat2, parent, path.constData(), &how, sizeof(how)));
}

bool same(const struct stat &a, const struct stat &b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool unchanged(const struct stat &a, const struct stat &b) {
    return same(a, b) && a.st_size == b.st_size
           && a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec
           && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

bool reserved(const QString &path) {
    const auto parts = path.split('/');
    return parts.contains(".prokyon-vault") || parts.contains(".prokyon-recovery")
        || parts.contains("Prokyon Recovery") || path.endsWith(".prokyon-key")
        || (path.endsWith(".pqkey") || path.endsWith(".identity")) || parts.contains("gocryptfs.conf") || parts.contains("gocryptfs.diriv");
}

bool validSelection(const Storage::Location &a, const Storage::Location &b, const QString &name) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    auto validFolder = [](const Storage::Location &dir) {
        return dir.inode && dir.device && !dir.mountId.isEmpty() && clean(dir.root)
            && !reserved(dir.root) && !dir.root.contains(controls);
    };
    return getuid() == geteuid() && validFolder(a) && validFolder(b)
        && !(a.inode == b.inode && a.device == b.device)
        && !name.isEmpty() && !name.startsWith('.') && !name.contains('/') && !name.contains(controls)
        && QFile::decodeName(QFile::encodeName(name)) == name
        && !reserved(name);
}

// Walk the selected path through pinned parents. A raw ciphertext tree can
// have an ordinary-looking name, so also check its ancestors for markers.
enum class Place { Vault, Local, Export };
int listedDirectory(const Storage::Location &location, Place place) {
    Fd parent(open("/", O_DIRECTORY | O_PATH | O_CLOEXEC));
    if (parent.fd < 0) return -1;
    for (const auto &part : location.root.split('/', Qt::SkipEmptyParts)) {
        const int next = openat(parent.fd, QFile::encodeName(part), O_DIRECTORY | O_PATH | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) return -1;
        close(parent.fd);
        parent.fd = next;
        struct stat marker{};
        for (const auto *file : {"gocryptfs.conf", "gocryptfs.diriv"})
            if (!fstatat(next, file, &marker, AT_SYMLINK_NOFOLLOW) || errno != ENOENT)
                return -1;
    }
    Fd readable(openat(parent.fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    struct stat st{};
    struct statfs fs{};
    if (readable.fd < 0 || !location.matches(readable.fd) || fstatfs(readable.fd, &fs)
        || fs.f_type == PROC_SUPER_MAGIC || fs.f_type == SYSFS_MAGIC
        || (place != Place::Vault && fs.f_type == FUSE_SUPER_MAGIC)
        || (place == Place::Export && (fstat(readable.fd, &st) || st.st_uid != getuid() || (st.st_mode & 0022))))
        return -1;
    return readable.release();
}

struct Input {
    Fd data{-1};
    struct stat original{};

    Result readFrom(int parent, const QByteArray &path, const QString *stamp) {
        // Inspect with O_PATH before opening anything for I/O.
        const Fd item(openPath(path, O_PATH, parent));
        if (item.fd < 0) {
            if (errno == ELOOP || errno == ENOTDIR) return Result::Invalid;
            return stamp ? Result::Changed : Result::Io;
        }
        if (fstat(item.fd, &original)) return Result::Io;
        if (!S_ISREG(original.st_mode) || original.st_size < 0
            || original.st_size > std::numeric_limits<qint64>::max() / 2
            || (stamp && original.st_nlink != 1))
            return Result::Invalid;
        if (stamp && listedFileStamp(original) != *stamp) return Result::Changed;
        data.fd = open("/proc/self/fd/" + QByteArray::number(item.fd), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (data.fd < 0) return Result::Io;
        return stable() ? Result::Ok : Result::Changed;
    }

    bool stable() const {
        struct stat st{};
        return !fstat(data.fd, &st) && unchanged(original, st);
    }
    bool current(int parent, const QByteArray &path) const {
        const Fd item(openPath(path, O_PATH, parent));
        struct stat st{};
        return item.fd >= 0 && !fstat(item.fd, &st) && unchanged(original, st);
    }
    bool atEnd() const {
        char extra;
        return pread(data.fd, &extra, 1, original.st_size) == 0;
    }
};

struct Buffers {
    QByteArray data{256 * 1024, Qt::Uninitialized};
    QByteArray check{data.size(), Qt::Uninitialized};
    ~Buffers() {
        ::explicit_bzero(data.data(), size_t(data.size()));
        ::explicit_bzero(check.data(), size_t(check.size()));
    }
};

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
// Both the picker and the split view use the same copy, read-back verification,
// cancellation and no-replacement publication path. Plaintext outputs are
// unnamed until verified, even on cancellation or interruption.
Result copyVerified(const Input &input, const Fd &root, const QByteArray &name, bool exporting,
                    const std::function<bool()> &current, const Progress &progress,
                    const std::atomic_bool *cancel) {
    const auto cancelled = [&] { return cancel && cancel->load(); };
    struct stat st{};
    if (fstatat(root.fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0)
        return Result::Exists;
    if (errno != ENOENT)
        return Result::Io;
    if (cancelled()) return Result::Io;

    const QByteArray temporary = exporting ? QByteArray{} :
        ".prokyon-import-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    const Fd output(exporting
        ? openat(root.fd, ".", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600)
        : openat(root.fd, temporary, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600));
    struct stat staged{};
    if (output.fd < 0 || fstat(output.fd, &staged))
        return Result::Io;
    const auto ours = [&] {
        struct stat entry{};
        return !exporting && !fstatat(root.fd, temporary, &entry, AT_SYMLINK_NOFOLLOW) && same(staged, entry);
    };
    auto cleanup = qScopeGuard([&] {
        if (ours())
            unlinkat(root.fd, temporary, 0);
    });
    if (!S_ISREG(staged.st_mode) || staged.st_size || staged.st_nlink != (exporting ? 0u : 1u)
        || Storage::identity(output.fd) != Storage::identity(root.fd)
        || (exporting && (staged.st_uid != getuid() || fchmod(output.fd, 0600))))
        return Result::Io;

    const qint64 size = input.original.st_size, total = size * 2;
    const qint64 step = qMax<qint64>(1, total / 100);
    qint64 last = 0;
    if (progress && total)
        progress(0, total);
    Buffers buffers;
    auto &data = buffers.data;
    auto &check = buffers.check;
    for (int pass = 0; pass < 2; ++pass) {
        for (qint64 pos = 0; pos < size;) {
            if (cancelled())
                return Result::Io;
            const auto amount = qMin<qint64>(size - pos, data.size());
            if (!chunk(input.data.fd, data.data(), amount, pos, false)
                || !chunk(output.fd, pass ? check.data() : data.data(), amount, pos, !pass)
                || (pass && memcmp(data.constData(), check.constData(), size_t(amount))))
                return input.stable() ? Result::Io : Result::Changed;
            pos += amount;
            const qint64 done = pos + pass * size;
            if (progress && done < total && (done == size || done - last >= step)) {
                progress(done, total);
                last = done;
            }
        }
        if (cancelled() || (!pass && (fsync(output.fd) || fstat(output.fd, &staged))))
            return Result::Io;
        if (!input.stable())
            return Result::Changed;
    }

    // Some pseudo-files report size zero yet return bytes. Never import a
    // silently truncated copy. Confirm both paths still identify the same objects.
    if (!input.atEnd()) return Result::Invalid;
    if (!current() || fstat(output.fd, &st) || !unchanged(staged, st) || st.st_size != size
        || st.st_nlink != (exporting ? 0u : 1u)
        || (exporting && (st.st_uid != getuid() || (st.st_mode & 07777) != 0600)))
        return Result::Changed;
    if (!exporting && (fstatat(root.fd, temporary, &st, AT_SYMLINK_NOFOLLOW) || !unchanged(staged, st)))
        return Result::Changed;
    if (cancelled()) return Result::Io;

    // linkat publishes an unnamed plaintext inode or a pinned temporary on
    // older FUSE versions lacking renameat2. Both operations fail on collision.
    if (exporting || renameat2(root.fd, temporary, root.fd, name, RENAME_NOREPLACE)) {
        if (!exporting && errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
            return errno == EEXIST || errno == ENOTEMPTY ? Result::Exists : Result::Io;
        if (cancelled()) return Result::Io;
        if (linkat(AT_FDCWD, "/proc/self/fd/" + QByteArray::number(output.fd), root.fd, name, AT_SYMLINK_FOLLOW))
            return errno == EEXIST ? Result::Exists : Result::Io;
        if (!exporting && (!ours() || unlinkat(root.fd, temporary, 0)))
            return Result::Io;
    }
    cleanup.dismiss();
    if (fsync(root.fd) && (exporting || (errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP)))
        return Result::Io;
    if (fstatat(root.fd, name, &st, AT_SYMLINK_NOFOLLOW) || !same(staged, st) || st.st_size != size)
        return Result::Changed;
    if (progress)
        progress(total, total);
    return Result::Ok;
}

Result transferListed(const Storage::Location &from, const QString &name, const QString &stamp,
                      const Storage::Location &to, bool exporting, const Progress &progress,
                      const std::atomic_bool *cancel, bool portable = false) {
    if (!validSelection(from, to, name) || stamp.isEmpty()
        || (exporting && (name.endsWith(".age") || name.endsWith(".pqk") != portable)))
        return Result::Invalid;
    if (cancel && cancel->load()) return Result::Io;
    const Place sourcePlace = exporting ? Place::Vault : Place::Local;
    const Place targetPlace = exporting ? Place::Export : Place::Vault;
    const Fd source(listedDirectory(from, sourcePlace)), target(listedDirectory(to, targetPlace));
    if (source.fd < 0 || target.fd < 0) return Result::Changed;
    const auto leaf = QFile::encodeName(name);
    Input input;
    const auto result = input.readFrom(source.fd, leaf, &stamp);
    if (result != Result::Ok) return result;
    const auto current = [&] {
        const Fd a(listedDirectory(from, sourcePlace)), b(listedDirectory(to, targetPlace));
        return a.fd >= 0 && b.fd >= 0 && input.current(a.fd, leaf);
    };
    return copyVerified(input, target, leaf, exporting, current, progress, cancel);
}
} // namespace

ImportResult importFile(const QString &source, const QString &mountPath, const QString &expectedMountId,
                        Progress progress, const std::atomic_bool *cancel) {
    if (!clean(source) || !clean(mountPath) || expectedMountId.isEmpty() || reserved(source))
        return Result::Invalid;
    if (cancel && cancel->load()) return Result::Io;
    const QByteArray path = QFile::encodeName(source);
    const QByteArray name = path.mid(path.lastIndexOf('/') + 1);
    const Fd root(openPath(QFile::encodeName(mountPath), O_DIRECTORY | O_RDONLY));
    struct stat rootInfo{};
    if (root.fd < 0 || Storage::identity(root.fd) != expectedMountId || fstat(root.fd, &rootInfo))
        return Result::Changed;
    const Storage::Location destination{mountPath, expectedMountId, rootInfo.st_ino, rootInfo.st_dev};
    Input input;
    const auto result = input.readFrom(AT_FDCWD, path, nullptr);
    if (result != Result::Ok) return result;
    const auto current = [&] { return destination.current() && input.current(AT_FDCWD, path); };
    return copyVerified(input, root, name, false, current, progress, cancel);
}

ImportResult importListedFile(const Storage::Location &from, const QString &name, const QString &stamp,
                              const Storage::Location &to, Progress progress, const std::atomic_bool *cancel) {
    return transferListed(from, name, stamp, to, false, progress, cancel);
}

ImportResult exportListedFile(const Storage::Location &from, const QString &name, const QString &stamp,
                              const Storage::Location &to, Progress progress, const std::atomic_bool *cancel) {
    return transferListed(from, name, stamp, to, true, progress, cancel);
}

FileMatch compareListedFiles(const Storage::Location &from, const QString &name, const QString &stamp,
                             const Storage::Location &to, const QString &destinationStamp,
                             const std::atomic_bool *cancel) {
    const auto cancelled = [&] { return cancel && cancel->load(); };
    if (cancelled() || !validSelection(from, to, name) || stamp.isEmpty() || destinationStamp.isEmpty())
        return FileMatch::Unavailable;
    const Fd source(listedDirectory(from, Place::Local)), target(listedDirectory(to, Place::Vault));
    const auto leaf = QFile::encodeName(name);
    Input a, b;
    if (source.fd < 0 || target.fd < 0 || a.readFrom(source.fd, leaf, &stamp) != Result::Ok
        || b.readFrom(target.fd, leaf, &destinationStamp) != Result::Ok || same(a.original, b.original))
        return FileMatch::Unavailable;
    bool equal = a.original.st_size == b.original.st_size;
    if (equal && a.original.st_size) {
        Buffers buffers;
        for (qint64 pos = 0; pos < a.original.st_size;) {
            const auto count = qMin<qint64>(a.original.st_size - pos, buffers.data.size());
            if (cancelled() || !chunk(a.data.fd, buffers.data.data(), count, pos, false)
                || !chunk(b.data.fd, buffers.check.data(), count, pos, false))
                return FileMatch::Unavailable;
            if (memcmp(buffers.data.constData(), buffers.check.constData(), size_t(count))) {
                equal = false;
                break;
            }
            pos += count;
        }
    }
    if (!a.atEnd() || !b.atEnd() || !from.current() || !to.current() || !a.current(source.fd, leaf)
        || !b.current(target.fd, leaf) || cancelled())
        return FileMatch::Unavailable;
    return equal ? FileMatch::Same : FileMatch::Different;
}


ImportResult exportPortablePackage(const Storage::Location &from, const QString &name, const QString &stamp,
                                   const Storage::Location &to, const std::atomic_bool *cancel) {
    return transferListed(from, name, stamp, to, true, {}, cancel, true);
}
