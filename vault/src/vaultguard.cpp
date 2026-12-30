#include "vaultguard.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <memory>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <vector>

namespace VaultGuard {
namespace {
constexpr int MaxDepth = 128;
constexpr size_t MaxEntries = 500000;

struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) ::close(fd); }
};

int safeOpen(int parent, const QByteArray &name, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD)
        how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(::syscall(SYS_openat2, parent, name.constData(), &how, sizeof(how)));
}

// Only the path to the parent may cross a mount, even for bind mounts.
int openRoot(const QFileInfo &path) {
    const Fd parent(safeOpen(AT_FDCWD, QFile::encodeName(path.path()), O_PATH | O_DIRECTORY));
    struct stat st{};
    if (parent.fd < 0 || ::fstat(parent.fd, &st) || (st.st_uid != ::getuid() && st.st_uid != 0)
        || ((st.st_mode & 0022) && !(st.st_mode & S_ISVTX)))
        return -1;
    return safeOpen(parent.fd, QFile::encodeName(path.fileName()), O_RDONLY | O_DIRECTORY);
}

// The pinned descriptor keeps this mount ID live. Recheck the full path
// around each pass so success also refers to the caller's current name.
bool stillNamed(int fd, const QFileInfo &path) {
    const Fd named(openRoot(path));
    constexpr auto mask = STATX_MNT_ID | STATX_INO;
    struct statx a{}, b{};
    return named.fd >= 0 && !::statx(fd, "", AT_EMPTY_PATH, mask, &a)
        && !::statx(named.fd, "", AT_EMPTY_PATH, mask, &b)
        && (a.stx_mask & mask) == mask && (b.stx_mask & mask) == mask
        && a.stx_mnt_id == b.stx_mnt_id && a.stx_ino == b.stx_ino
        && a.stx_dev_major == b.stx_dev_major && a.stx_dev_minor == b.stx_dev_minor;
}

bool supported(int fd) {
    struct statfs fs{};
    if (::fstatfs(fd, &fs)) return false;
    // Do not trust emulated modes on removable, network or FUSE filesystems.
    switch (fs.f_type) {
    case EXT4_SUPER_MAGIC: // also ext2 and ext3
    case BTRFS_SUPER_MAGIC:
    case XFS_SUPER_MAGIC:
    case F2FS_SUPER_MAGIC:
    case TMPFS_MAGIC:
    case OVERLAYFS_SUPER_MAGIC:
        return true;
    default:
        return false;
    }
}

bool safe(const struct stat &st) {
    if (!st.st_ino || st.st_uid != ::getuid() || (st.st_mode & 07022) || !(st.st_mode & S_IRUSR))
        return false;
    if (S_ISDIR(st.st_mode))
        return (st.st_mode & S_IXUSR) && st.st_nlink;
    return S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size >= 0;
}

mode_t targetMode(mode_t original, bool writable) {
    return (writable ? 0600 : 0400) | (original & S_IXUSR);
}

bool matchesMode(int fd, const struct stat &st, bool writable) {
    if ((st.st_mode & 07777) != targetMode(st.st_mode, writable)) return false;
    // Verify what this unprivileged process can actually do, including on
    // filesystems that report permissions but cannot enforce changes to them.
    if (::faccessat(fd, "", W_OK, AT_EMPTY_PATH | AT_EACCESS) == 0) return writable;
    return !writable && (errno == EACCES || errno == EROFS);
}

bool sameNode(const struct stat &a, const struct stat &b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && (a.st_mode & S_IFMT) == (b.st_mode & S_IFMT);
}

bool unchanged(const struct stat &a, const struct stat &b) {
    return sameNode(a, b) && a.st_mode == b.st_mode && a.st_size == b.st_size && a.st_nlink == b.st_nlink
        && a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec
        && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

// Inspect with O_PATH first. Reopen the pinned regular inode, never a name
// that could have changed to a device or FIFO in between the two opens.
int openChild(int parent, const QByteArray &name, dev_t device) {
    const Fd node(safeOpen(parent, name, O_PATH));
    struct stat st{};
    if (node.fd < 0 || ::fstat(node.fd, &st) || !safe(st) || st.st_dev != device) return -1;
    if (S_ISDIR(st.st_mode)) return safeOpen(node.fd, ".", O_RDONLY | O_DIRECTORY);
    return ::open("/proc/self/fd/" + QByteArray::number(node.fd), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

struct Entry {
    QByteArray name;
    struct stat info{};
    std::vector<Entry> children;
};

struct CloseDir {
    void operator()(DIR *dir) const { ::closedir(dir); }
};

template<typename Visitor>
bool eachName(int fd, Visitor visit) {
    const int reader = safeOpen(fd, ".", O_RDONLY | O_DIRECTORY);
    if (reader < 0) return false;
    std::unique_ptr<DIR, CloseDir> stream(::fdopendir(reader));
    if (!stream) {
        ::close(reader);
        return false;
    }
    for (;;) {
        errno = 0;
        const auto *item = ::readdir(stream.get());
        if (!item) return !errno;
        const QByteArray name(item->d_name);
        if (name != "." && name != ".." && !visit(name)) return false;
    }
}

// Validate the complete tree before changing any inode. Keep identities and
// raw directory names, but only O(depth) open descriptors.
bool scan(int fd, Entry &entry, size_t &remaining, int depth = 0) {
    auto &st = entry.info;
    if (::fstat(fd, &st) || !safe(st)) return false;
    if (S_ISREG(st.st_mode)) return true;
    if (depth > MaxDepth) return false;
    if (!eachName(fd, [&](const QByteArray &name) {
        if (!remaining) return false;
        --remaining;
        const Fd child(openChild(fd, name, st.st_dev));
        if (child.fd < 0) return false;
        auto &next = entry.children.emplace_back();
        next.name = name;
        return scan(child.fd, next, remaining, depth + 1);
    })) return false;
    struct stat after{};
    return !::fstat(fd, &after) && unchanged(st, after);
}

enum class Pass { Protect, Allow, Recover, VerifyProtected, VerifyWritable };

bool setMode(int fd, Entry &entry, bool writable) {
    auto &st = entry.info;
    const mode_t mode = targetMode(st.st_mode, writable);
    if ((st.st_mode & 07777) == mode) return matchesMode(fd, st, writable);
    struct stat after{};
    if (::fchmod(fd, mode)) return false;
    while (::fsync(fd))
        if (errno != EINTR) return false;
    if (::fstat(fd, &after) || !safe(after) || !sameNode(st, after)
        || (after.st_mode & 07777) != mode || !matchesMode(fd, after, writable))
        return false;
    st = after;
    return true;
}

// Close directories to changes first. Restore write access from the leaves
// up, keeping the root read-only until all descendants have succeeded.
bool walk(int fd, Entry &entry, Pass pass) {
    struct stat st{};
    if (::fstat(fd, &st) || !safe(st) || !sameNode(entry.info, st)) return false;
    if (pass == Pass::Recover) entry.info = st;
    else if (!unchanged(entry.info, st)) return false;

    const bool verify = pass == Pass::VerifyProtected || pass == Pass::VerifyWritable;
    bool ok = true;
    if (verify) {
        if (!matchesMode(fd, st, pass == Pass::VerifyWritable)) return false;
        if (S_ISDIR(st.st_mode)) {
            size_t count = 0;
            if (!eachName(fd, [&](const QByteArray &) { return ++count <= entry.children.size(); })
                || count != entry.children.size()) return false;
        }
    } else if (pass != Pass::Allow) {
        ok = setMode(fd, entry, false);
    }
    for (auto &child : entry.children) {
        const Fd next(openChild(fd, child.name, st.st_dev));
        if (next.fd < 0 || !walk(next.fd, child, pass)) {
            if (verify || pass == Pass::Allow) return false;
            ok = false; // Continue protecting other validated entries.
        }
    }
    if (!S_ISDIR(st.st_mode) && pass != Pass::Allow) return ok;
    if (::fstat(fd, &st) || !unchanged(entry.info, st)) return false;
    return pass == Pass::Allow ? setMode(fd, entry, true) : ok;
}

bool run(const QString &root, Pass pass) {
    if (::getuid() == 0 || ::getuid() != ::geteuid() || !root.startsWith('/') || root == "/"
        || root.contains(QChar::Null) || root != QDir::cleanPath(root)
        || QFile::decodeName(QFile::encodeName(root)) != root || root == QDir::homePath()
        || QDir::homePath().startsWith(root + '/'))
        return false;

    const QFileInfo path(root);
    const Fd dir(openRoot(path));
    const bool check = pass == Pass::VerifyProtected;
    if (dir.fd < 0 || !supported(dir.fd) || ::flock(dir.fd, (check ? LOCK_SH : LOCK_EX) | LOCK_NB))
        return false;
    Entry tree;
    size_t remaining = MaxEntries;
    if (!scan(dir.fd, tree, remaining) || tree.children.empty() || !stillNamed(dir.fd, path))
        return false;
    const auto verification = pass == Pass::Allow ? Pass::VerifyWritable : Pass::VerifyProtected;
    if ((check || walk(dir.fd, tree, pass)) && walk(dir.fd, tree, verification)
        && stillNamed(dir.fd, path)) return true;
    // Only touch safe entries still matching the preflight identities. Do
    // this through the original descriptor even if the path disappeared.
    if (pass == Pass::Allow) walk(dir.fd, tree, Pass::Recover);
    return false;
}
} // namespace

bool protect(const QString &root) { return run(root, Pass::Protect); }
bool allowWrites(const QString &root) { return run(root, Pass::Allow); }
bool isProtected(const QString &root) { return run(root, Pass::VerifyProtected); }
} // namespace VaultGuard
