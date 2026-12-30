#include "backupdevice.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QUuid>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace BackupDevice {
namespace {
constexpr char Directory[] = "Prokyon Recovery";
constexpr char Marker[] = ".prokyon-device";
constexpr char Header[] = "Prokyon Recovery v1\n";
constexpr int RandomBytes = 32;
constexpr int MarkerBytes = sizeof(Header) - 1 + RandomBytes;

struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    ~Fd() { if (fd >= 0) ::close(fd); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
};

int safeOpen(int parent, const QByteArray &name, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.mode = (flags & O_CREAT) ? 0600 : 0;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD) how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(::syscall(SYS_openat2, parent, name.constData(), &how, sizeof(how)));
}

// Neither mount IDs nor device numbers persist across reconnects. Restrict
// enrollment to filesystems with Unix permissions and stable inode numbers.
// tmpfs is local and usable for temporary fixtures, never listed by Volumes.
QByteArray filesystemId(int root) {
    struct statfs fs{};
    if (::fstatfs(root, &fs) || (fs.f_flags & ST_RDONLY)) return {};
    QByteArray id;
    switch (fs.f_type) {
    case EXT4_SUPER_MAGIC: // ext2, ext3 and ext4
    case BTRFS_SUPER_MAGIC:
    case TMPFS_MAGIC:
        id = QByteArray(reinterpret_cast<const char *>(&fs.f_fsid), sizeof(fs.f_fsid));
        break;
#ifdef FS_IOC_GETFSUUID
    case XFS_SUPER_MAGIC:
    case F2FS_SUPER_MAGIC: {
        // f_fsid may be derived from the current device number.
        fsuuid2 uuid{};
        if (::ioctl(root, FS_IOC_GETFSUUID, &uuid) || uuid.len != sizeof(uuid.uuid)) return {};
        id = QByteArray(reinterpret_cast<const char *>(uuid.uuid), uuid.len);
        break;
    }
#endif
    default:
        return {};
    }
    if (id == QByteArray(id.size(), '\0')) return {};
    return QByteArray::number(fs.f_type) + ':' + id;
}

bool privateNode(int fd, dev_t device, mode_t mode, struct stat &st) {
    return fd >= 0 && !::fstat(fd, &st) && st.st_dev == device && st.st_ino
        && st.st_uid == ::getuid() && st.st_mode == mode;
}

bool stillNamed(int parent, const char *name, const struct stat &node) {
    const Fd current(safeOpen(parent, name, O_PATH));
    struct stat st{};
    return current.fd >= 0 && !::fstat(current.fd, &st)
        && node.st_dev == st.st_dev && node.st_ino == st.st_ino && node.st_mode == st.st_mode
        && node.st_uid == st.st_uid && node.st_nlink == st.st_nlink && node.st_size == st.st_size
        && node.st_ctim.tv_sec == st.st_ctim.tv_sec && node.st_ctim.tv_nsec == st.st_ctim.tv_nsec;
}

// Publish a complete marker and directory together, without replacing any
// name. A failed write can leave a private staging directory for inspection.
QByteArray create(int root, const Storage::Location &pinned) {
    QByteArray bytes(Header);
    bytes.resize(MarkerBytes);
    if (::getrandom(bytes.data() + sizeof(Header) - 1, RandomBytes, 0) != RandomBytes) return {};
    const auto name = ".prokyon-recovery-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    if (!pinned.current() || ::mkdirat(root, name, 0700)) return {};
    const Fd dir(safeOpen(root, name, O_DIRECTORY | O_RDONLY));
    struct stat folder{}, marker{};
    if (!privateNode(dir.fd, pinned.device, S_IFDIR | 0700, folder)) return {};
    const Fd file(safeOpen(dir.fd, Marker, O_WRONLY | O_CREAT | O_EXCL));
    if (!privateNode(file.fd, pinned.device, S_IFREG | 0600, marker) || marker.st_nlink != 1
        || ::write(file.fd, bytes.constData(), MarkerBytes) != MarkerBytes || ::fsync(file.fd)
        || ::fsync(dir.fd) || ::fstat(dir.fd, &folder) || !pinned.current()
        || !stillNamed(root, name, folder)
        || ::renameat2(root, name, root, Directory, RENAME_NOREPLACE) || ::fsync(root))
        return {};
    return bytes;
}

QByteArray identify(const Storage::Location &drive, bool enroll) {
    const auto path = folder(drive);
    if (path.isEmpty() || drive.mountId.isEmpty() || ::getuid() != ::geteuid()) return {};
    const Fd root(safeOpen(AT_FDCWD, QFile::encodeName(drive.root), O_DIRECTORY | O_RDONLY));
    struct stat volume{};
    if (root.fd < 0 || !drive.matches(root.fd) || ::fstat(root.fd, &volume)
        || !volume.st_ino || !volume.st_dev || (drive.device && drive.device != volume.st_dev)
        || !(volume.st_mode & 0222) || ::faccessat(root.fd, ".", W_OK | X_OK, AT_EACCESS))
        return {};
    const auto id = filesystemId(root.fd);
    if (id.isEmpty()) return {};
    const Storage::Location pinned{drive.root, drive.mountId, volume.st_ino, volume.st_dev};

    // Never add a marker to an existing folder, even an empty one.
    QByteArray created;
    struct stat directory{}, marker{};
    if (enroll && ::fstatat(root.fd, Directory, &directory, AT_SYMLINK_NOFOLLOW)) {
        if (errno != ENOENT) return {};
        created = create(root.fd, pinned);
        if (created.isEmpty()) return {};
    }
    const Fd dir(safeOpen(root.fd, Directory, O_DIRECTORY | O_RDONLY));
    if (!privateNode(dir.fd, volume.st_dev, S_IFDIR | 0700, directory)) return {};

    // Inspect via O_PATH before opening the recorded regular file for I/O.
    const Fd node(safeOpen(dir.fd, Marker, O_PATH));
    if (!privateNode(node.fd, volume.st_dev, S_IFREG | 0600, marker)
        || marker.st_nlink != 1 || marker.st_size != MarkerBytes)
        return {};
    const Fd file(::open("/proc/self/fd/" + QByteArray::number(node.fd), O_RDONLY | O_CLOEXEC | O_NOATIME));
    QByteArray bytes(MarkerBytes, Qt::Uninitialized);
    if (file.fd < 0 || ::read(file.fd, bytes.data(), MarkerBytes) != MarkerBytes
        || !bytes.startsWith(Header) || bytes.endsWith(QByteArray(RandomBytes, '\0'))
        || (!created.isEmpty() && bytes != created) || !stillNamed(dir.fd, Marker, marker)
        || !stillNamed(root.fd, Directory, directory) || !pinned.current())
        return {};

    QByteArray record;
    QDataStream out(&record, QIODevice::WriteOnly);
    out << id << quint64(volume.st_ino) << quint64(directory.st_ino) << quint64(marker.st_ino) << bytes;
    return QCryptographicHash::hash(record, QCryptographicHash::Sha256);
}
} // namespace

QByteArray enroll(const Storage::Location &drive) {
    return identify(drive, true);
}

bool matches(const Storage::Location &drive, const QByteArray &token) {
    return token.size() == 32 && identify(drive, false) == token;
}

QString folder(const Storage::Location &drive) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    const auto &path = drive.root;
    if (!path.startsWith('/') || path == "/" || !path.isValidUtf16() || path.contains(controls)
        || QDir::cleanPath(path) != path || QFile::decodeName(QFile::encodeName(path)) != path)
        return {};
    return path + '/' + Directory;
}
} // namespace BackupDevice
