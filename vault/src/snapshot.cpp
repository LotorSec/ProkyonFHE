#include "snapshot.h"
#include "storage.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QUuid>
#include <QtEndian>
#include <QtNumeric>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/openat2.h>
#include <memory>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace {
using Result = CopyResult;

struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) close(fd); }
};

// The two parent paths may lead onto other disks. From those open descriptors
// downward, even a bind mount onto the same filesystem is a boundary.
int safeOpen(int parent, const QByteArray &name, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.mode = (flags & O_CREAT) ? 0600 : 0;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD)
        how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(syscall(SYS_openat2, parent, name.constData(), &how, sizeof(how)));
}

Result openError() {
    return errno == ELOOP || errno == EXDEV || errno == ENOTDIR ? Result::Invalid : Result::Io;
}

bool cleanPath(const QString &path) {
    return path.size() > 1 && path.startsWith('/') && !path.contains(QChar::Null)
           && QDir::cleanPath(path) == path && QFile::decodeName(QFile::encodeName(path)) == path;
}

bool sameNode(const struct stat &a, const struct stat &b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool unchanged(const struct stat &before, const struct stat &after) {
    return sameNode(before, after) && before.st_size == after.st_size
           && before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec
           && before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
}

struct Entry {
    QByteArray name;
    struct stat original{}, created{};
    std::vector<Entry> children;
};

struct CloseDir {
    void operator()(DIR *dir) const { closedir(dir); }
};

struct Import {
    quint64 sourceInode;
    quint64 sourceDevice;
    const std::atomic_bool *cancel;
};

bool stopped(const Import *request) {
    return request && request->cancel && request->cancel->load();
}

// Record identities before creating the output. In particular, a bind alias of
// an inner directory must not let us stage files inside the source vault.
Result scan(int source, const struct stat &destinationParent, Entry &folder, const Import *request, int depth = 0) {
    if (depth > 128 || sameNode(folder.original, destinationParent))
        return Result::Invalid;

    const int reader = safeOpen(source, ".", O_DIRECTORY | O_RDONLY);
    if (reader < 0)
        return Result::Io;
    std::unique_ptr<DIR, CloseDir> stream(fdopendir(reader));
    if (!stream) {
        close(reader);
        return Result::Io;
    }
    bool config = false, iv = false;
    for (;;) {
        if (stopped(request))
            return Result::Io;
        errno = 0;
        const auto *de = readdir(stream.get());
        if (!de) {
            if (errno)
                return Result::Io;
            return request || depth || (config && iv) ? Result::Ok : Result::Invalid;
        }
        const QByteArray name(de->d_name);
        if (name == "." || name == "..")
            continue;
        if (request) {
            // A selected home or drive can also host the vault or backups.
            // Skip only the reserved top-level directories, never links.
            if (name == ".prokyon-vault" || name == ".prokyon-recovery" || name == "Prokyon Recovery") {
                const Fd reserved(safeOpen(source, name, O_DIRECTORY | O_PATH));
                if (depth || reserved.fd < 0)
                    return Result::Invalid;
                continue;
            }
            if (name == "gocryptfs.conf" || name == "gocryptfs.diriv" || name.endsWith(".prokyon-key")
                || name.endsWith(".pqkey") || name.endsWith(".identity"))
                return Result::Invalid;
        }

        Entry &child = folder.children.emplace_back();
        child.name = name;
        const Fd node(safeOpen(source, name, O_PATH));
        if (node.fd < 0)
            return openError();
        if (fstat(node.fd, &child.original))
            return Result::Io;
        if (S_ISDIR(child.original.st_mode)) {
            const Result result = scan(node.fd, destinationParent, child, request, depth + 1);
            if (result != Result::Ok)
                return result;
        } else if (S_ISREG(child.original.st_mode) && child.original.st_nlink == 1 && child.original.st_size >= 0) {
            config |= name == "gocryptfs.conf";
            iv |= name == "gocryptfs.diriv";
        } else {
            return Result::Invalid;
        }
    }
}

// Read only the regular inode we inspected. A path changed to a device
// between enumeration and copying must not be opened for I/O.
int openRecorded(int parent, const QByteArray &name, const struct stat &expected) {
    if (S_ISDIR(expected.st_mode))
        return safeOpen(parent, name, O_RDONLY | O_DIRECTORY);
    const Fd node(safeOpen(parent, name, O_PATH));
    struct stat st{};
    if (node.fd < 0 || fstat(node.fd, &st) || !sameNode(expected, st)
        || !S_ISREG(st.st_mode) || st.st_nlink != 1)
        return -1;
    return open("/proc/self/fd/" + QByteArray::number(node.fd), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
}

// Reads check the complete length, including in the verification pass.
bool transfer(int input, int output, off_t size, bool verify, const Import *request) {
    QByteArray data(qMin<off_t>(size, 256 * 1024), Qt::Uninitialized);
    QByteArray check(verify ? data.size() : 0, Qt::Uninitialized);
    const auto wipe = qScopeGuard([&] {
        if (request) {
            if (!data.isEmpty()) ::explicit_bzero(data.data(), size_t(data.size()));
            if (!check.isEmpty()) ::explicit_bzero(check.data(), size_t(check.size()));
        }
    });
    off_t pos = 0;
    while (pos < size) {
        if (stopped(request))
            return false;
        const auto got = pread(input, data.data(), size_t(qMin<off_t>(size - pos, data.size())), pos);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        for (ssize_t done = 0; done < got;) {
            const auto n = verify ? pread(output, check.data() + done, got - done, pos + done)
                                  : pwrite(output, data.data() + done, got - done, pos + done);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return false;
            done += n;
        }
        if (verify && memcmp(data.constData(), check.constData(), size_t(got)) != 0)
            return false;
        pos += got;
    }
    // Some pseudo-files return data despite reporting a zero size.
    char extra;
    return !request || pread(input, &extra, 1, size) == 0;
}

Result fill(int source, int target, Entry &folder, const Import *request) {
    for (Entry &child : folder.children) {
        if (stopped(request))
            return Result::Io;
        const bool dir = S_ISDIR(child.original.st_mode);
        const Fd input(openRecorded(source, child.name, child.original));
        struct stat current{};
        if (input.fd < 0 || fstat(input.fd, &current) || !unchanged(child.original, current))
            return Result::Changed;
        if (dir && mkdirat(target, child.name.constData(), 0700))
            return Result::Io;
        const Fd output(safeOpen(target, child.name, dir ? O_RDONLY | O_DIRECTORY : O_RDWR | O_CREAT | O_EXCL));
        if (output.fd < 0 || fstat(output.fd, &child.created))
            return Result::Io;
        if (dir) {
            const Result result = fill(input.fd, output.fd, child, request);
            if (result != Result::Ok)
                return result;
        } else {
            // Filesystem-native copy-on-write for sealed data where supported.
            // The complete byte comparison below is mandatory on both paths.
            const bool cloned = !request && current.st_size > 0 && ::ioctl(output.fd, FICLONE, input.fd) == 0;
            if ((!cloned && !transfer(input.fd, output.fd, current.st_size, false, request)) || fsync(output.fd))
                return Result::Io;
        }
        if (fstat(output.fd, &child.created))
            return Result::Io;
    }
    return fsync(target) ? Result::Io : Result::Ok;
}

// The per-entry checks below verify every required name. Compare the count
// too, so a staged tree containing additional names cannot be published.
bool expectedCount(int target, size_t expected, const Import *request) {
    const int reader = safeOpen(target, ".", O_DIRECTORY | O_RDONLY);
    if (reader < 0)
        return false;
    std::unique_ptr<DIR, CloseDir> stream(fdopendir(reader));
    if (!stream) {
        close(reader);
        return false;
    }
    for (;;) {
        if (stopped(request))
            return false;
        errno = 0;
        const auto *de = readdir(stream.get());
        if (!de)
            return !errno && expected == 0;
        if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) {
            if (!expected)
                return false;
            --expected;
        }
    }
}

// Reopen both trees so verification also covers the names that will be used
// on restore. Source changes invalidate the whole copy.
Result verifyTree(int source, int target, const Entry &entry, const Import *request) {
    if (stopped(request))
        return Result::Io;
    struct stat original{}, copied{};
    if (fstat(source, &original) || fstat(target, &copied))
        return Result::Io;
    if (!unchanged(entry.original, original) || !sameNode(entry.created, copied)
        || (request && !unchanged(entry.created, copied)))
        return Result::Changed;
    if (S_ISDIR(original.st_mode)) {
        if (!expectedCount(target, entry.children.size(), request))
            return Result::Changed;
        for (const auto &child : entry.children) {
            const Fd input(openRecorded(source, child.name, child.original));
            const Fd output(openRecorded(target, child.name, child.created));
            if (input.fd < 0 || output.fd < 0)
                return Result::Changed;
            const auto result = verifyTree(input.fd, output.fd, child, request);
            if (result != Result::Ok)
                return result;
        }
    } else if (original.st_size != copied.st_size || !transfer(source, target, original.st_size, true, request)) {
        return Result::Io;
    }
    if (request && (fstat(target, &copied) || !unchanged(entry.created, copied)))
        return Result::Changed;
    return !fstat(source, &original) && unchanged(entry.original, original) ? Result::Ok : Result::Changed;
}

bool matches(int parent, const Entry &entry) {
    struct stat s{};
    return !fstatat(parent, entry.name.constData(), &s, AT_SYMLINK_NOFOLLOW) && sameNode(entry.created, s);
}

// Remove only entries actually created by this call. Never recursively delete
// unknown children or follow a path that no longer names the staged object.
void discard(int parent, const Entry &entry) {
    if (!entry.created.st_mode || !matches(parent, entry))
        return;
    const bool dir = S_ISDIR(entry.created.st_mode);
    if (dir) {
        const Fd child(safeOpen(parent, entry.name, O_RDONLY | O_DIRECTORY));
        struct stat opened{};
        if (child.fd < 0 || fstat(child.fd, &opened) || !sameNode(entry.created, opened))
            return;
        for (const auto &item : entry.children)
            discard(child.fd, item);
    }
    if (matches(parent, entry))
        unlinkat(parent, entry.name.constData(), dir ? AT_REMOVEDIR : 0);
}

// The actual gocryptfs mount must still be present. Never write plaintext
// to the directory underneath it or to a replacement at either endpoint.
bool liveView(const QString &view) {
    Storage::Tools tools;
    tools.runtime = QFileInfo(view).path();
    return Storage::view(tools).path == view;
}

bool stillAt(const QString &path, const QString &mount, const struct stat &before) {
    const Fd fd(safeOpen(AT_FDCWD, QFile::encodeName(path), O_DIRECTORY | O_PATH));
    struct stat current{};
    return fd.fd >= 0 && Storage::identity(fd.fd) == mount
        && !fstat(fd.fd, &current) && sameNode(before, current);
}

Result copyTree(const QString &source, const QString &destination,
                const QString &sourceId, const QString &destinationId, const Import *request) {
    if (!cleanPath(source) || !cleanPath(destination) || source == destination
        || destination.startsWith(source + '/'))
        return Result::Invalid;

    const QFileInfo src(source), dst(destination);
    const Fd srcParent(safeOpen(AT_FDCWD, QFile::encodeName(src.path()), O_DIRECTORY | O_PATH));
    if (srcParent.fd < 0)
        return openError();
    // A folder import can start at the root of a mounted device. A backup
    // must still reside on its validated parent volume.
    const Fd in(request ? safeOpen(AT_FDCWD, QFile::encodeName(source), O_DIRECTORY | O_RDONLY)
                        : safeOpen(srcParent.fd, QFile::encodeName(src.fileName()), O_DIRECTORY | O_RDONLY));
    if (in.fd < 0)
        return openError();
    const Fd parent(safeOpen(AT_FDCWD, QFile::encodeName(dst.path()), O_DIRECTORY | O_RDONLY));
    if (parent.fd < 0)
        return openError();

    if ((!sourceId.isEmpty() && Storage::identity(request ? in.fd : srcParent.fd) != sourceId)
        || (!destinationId.isEmpty() && Storage::identity(parent.fd) != destinationId))
        return Result::Changed;
    Entry root;
    struct stat st{};
    const QByteArray name = QFile::encodeName(dst.fileName());
    if (!fstatat(parent.fd, name.constData(), &st, AT_SYMLINK_NOFOLLOW))
        return Result::Exists;
    if (errno != ENOENT || fstat(parent.fd, &st) || fstat(in.fd, &root.original))
        return Result::Io;
    if (request && (root.original.st_ino != request->sourceInode
                    || root.original.st_dev != request->sourceDevice
                    || root.original.st_dev == st.st_dev || !liveView(dst.path())))
        return Result::Changed;
    Result result = scan(in.fd, st, root, request);
    if (result != Result::Ok)
        return result;

    root.name = ".prokyon-copy-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    if (mkdirat(parent.fd, root.name.constData(), 0700))
        return Result::Io;
    const Fd stage(safeOpen(parent.fd, root.name, O_RDONLY | O_DIRECTORY));
    if (stage.fd < 0 || fstat(stage.fd, &root.created))
        return Result::Io;

    result = fill(in.fd, stage.fd, root, request);
    if (result == Result::Ok && fstat(stage.fd, &root.created))
        result = Result::Io;
    if (result == Result::Ok)
        result = verifyTree(in.fd, stage.fd, root, request);
    if (result == Result::Ok && ((!sourceId.isEmpty() && !stillAt(source, sourceId, root.original))
        || (!destinationId.isEmpty() && !stillAt(dst.path(), destinationId, st))
        || (request && !liveView(dst.path()))))
        result = Result::Changed;
    if (result == Result::Ok && !matches(parent.fd, root))
        result = Result::Changed;
    if (stopped(request))
        result = Result::Io;
    if (result == Result::Ok) {
        if (!renameat2(parent.fd, root.name.constData(), parent.fd, name.constData(), RENAME_NOREPLACE))
            return fsync(parent.fd) ? Result::Io : Result::Ok;
        result = errno == EEXIST || errno == ENOTEMPTY ? Result::Exists : Result::Io;
    }
    discard(parent.fd, root);
    return result;
}

bool fingerprint(int fd, Entry &entry, QCryptographicHash &hash, quint64 &total) {
    struct stat st{};
    if (::fstat(fd, &st) || !unchanged(entry.original, st)) return false;
    auto number = [&](quint64 value) {
        const auto n = qToBigEndian(value);
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(&n), sizeof n));
    };
    const bool directory = S_ISDIR(st.st_mode);
    // Budget a 4 KiB block for allocation rounding or directory data and
    // another for metadata per entry. Use logical sizes even for sparse
    // files and assume no savings from compression or copy-on-write.
    constexpr quint64 overhead = 2 * 4096;
    if (qAddOverflow(total, overhead, &total)
        || (!directory && qAddOverflow(total, quint64(st.st_size), &total))) return false;
    number(directory ? 1 : 0);
    number(entry.name.size());
    hash.addData(entry.name);
    if (directory) {
        number(entry.children.size());
        std::sort(entry.children.begin(), entry.children.end(),
                  [](const Entry &a, const Entry &b) { return a.name < b.name; });
        for (auto &child : entry.children) {
            const Fd next(openRecorded(fd, child.name, child.original));
            if (next.fd < 0 || !fingerprint(next.fd, child, hash, total)) return false;
        }
    } else {
        number(st.st_size);
        QFile file;
        if (!file.open(fd, QIODevice::ReadOnly) || !hash.addData(&file) || file.pos() != st.st_size)
            return false;
    }
    return !::fstat(fd, &st) && unchanged(entry.original, st);
}
} // namespace

QByteArray vaultFingerprint(const QString &source, const QString &mountId, quint64 *bytes) {
    if (bytes) *bytes = 0;
    if (!cleanPath(source) || mountId.isEmpty()) return {};
    const Fd dir(safeOpen(AT_FDCWD, QFile::encodeName(source), O_RDONLY | O_DIRECTORY));
    Entry root;
    if (dir.fd < 0 || Storage::identity(dir.fd) != mountId || ::fstat(dir.fd, &root.original)
        || scan(dir.fd, {}, root, nullptr) != Result::Ok) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayLiteral("Prokyon encrypted tree v1"));
    quint64 total = 0;
    if (!fingerprint(dir.fd, root, hash, total) || !stillAt(source, mountId, root.original)) return {};
    const auto digest = hash.result();
    if (bytes && !digest.isEmpty()) *bytes = total;
    return digest;
}

CopyResult copyVault(const QString &source, const QString &destination,
                     const QString &sourceId, const QString &destinationId) {
    return copyTree(source, destination, sourceId, destinationId, nullptr);
}

CopyResult importFolder(const QString &source, const QString &view, const QString &sourceId,
                        quint64 sourceInode, quint64 sourceDevice, const QString &viewId,
                        const std::atomic_bool *cancel) {
    if (!cleanPath(source) || !cleanPath(view) || sourceId.isEmpty() || !sourceInode || !sourceDevice || viewId.isEmpty()
        || sourceId == viewId || source == view || source.startsWith(view + '/')
        || view.startsWith(source + '/'))
        return Result::Invalid;
    const auto parts = source.split('/');
    if (parts.contains(".prokyon-vault") || parts.contains(".prokyon-recovery") || parts.contains("Prokyon Recovery"))
        return Result::Invalid;
    const Import request{sourceInode, sourceDevice, cancel};
    const QString name = QFileInfo(source).fileName();
    return copyTree(source, view + '/' + name, sourceId, viewId, &request);
}
