#include "driveidentity.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QFile>
#include <QRegularExpression>
#include <QUuid>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <linux/msdos_fs.h>
#include <linux/openat2.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace DriveIdentity {
namespace {
constexpr char Marker[] = ".prokyon-drive";
constexpr char Header[] = "Prokyon Drive v1\n";
constexpr int RandomBytes = 32;
constexpr int MarkerBytes = sizeof(Header) - 1 + RandomBytes;
constexpr long Ntfs3Magic = 0x7366746e;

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

// exFAT's statfs ID follows the transient device number. Consult only this
// block device's udev record. Missing or unfamiliar records disable pairing.
QByteArray exfatId(dev_t device) {
    const auto path = "/run/udev/data/b" + QByteArray::number(major(device))
                      + ':' + QByteArray::number(minor(device));
    const Fd file(safeOpen(AT_FDCWD, path, O_RDONLY | O_NONBLOCK | O_NOCTTY));
    struct stat st{};
    if (file.fd < 0 || ::fstat(file.fd, &st) || !S_ISREG(st.st_mode) || st.st_uid
        || (st.st_mode & 0022) || st.st_size <= 0 || st.st_size > 128 * 1024)
        return {};
    QByteArray bytes(st.st_size, Qt::Uninitialized);
    if (::read(file.fd, bytes.data(), bytes.size()) != bytes.size()) return {};
    const auto fields = bytes.split('\n');
    if (!fields.contains("E:ID_FS_TYPE=exfat")) return {};
    static const QRegularExpression serial("\\A[0-9A-F]{4}-[0-9A-F]{4}\\z");
    for (const auto &field : fields) {
        if (!field.startsWith("E:ID_FS_UUID=")) continue;
        const auto id = field.mid(sizeof("E:ID_FS_UUID=") - 1).toUpper();
        if (serial.match(QString::fromLatin1(id)).hasMatch())
            return QByteArray::fromHex(id);
    }
    return {};
}

QByteArray filesystemId(int root, dev_t device, const struct statfs &fs) {
    switch (fs.f_type) {
    case EXT4_SUPER_MAGIC: // ext2/3/4, derived from the filesystem UUID
    case BTRFS_SUPER_MAGIC: // Includes the subvolume.
    case Ntfs3Magic: // Volume serial number.
    case TMPFS_MAGIC: // Temporary test fixtures, excluded from drive discovery.
        return QByteArray(reinterpret_cast<const char *>(&fs.f_fsid), sizeof(fs.f_fsid));
    case EXFAT_SUPER_MAGIC:
        return exfatId(device);
    case MSDOS_SUPER_MAGIC: {
        __u32 serial{};
        if (::ioctl(root, FAT_IOCTL_GET_VOLUME_ID, &serial)) return {};
        return QByteArray(reinterpret_cast<const char *>(&serial), sizeof(serial));
    }
#ifdef FS_IOC_GETFSUUID
    case XFS_SUPER_MAGIC:
    case F2FS_SUPER_MAGIC: {
        fsuuid2 uuid{};
        if (::ioctl(root, FS_IOC_GETFSUUID, &uuid) || uuid.len != sizeof(uuid.uuid)) return {};
        return QByteArray(reinterpret_cast<const char *>(uuid.uuid), uuid.len);
    }
#endif
    default:
        return {};
    }
}

bool validMarker(int file, dev_t device, bool portable, struct stat &st) {
    if (file < 0 || ::fstat(file, &st) || st.st_dev != device || !st.st_ino
        || !S_ISREG(st.st_mode) || st.st_uid != ::getuid() || st.st_nlink != 1 || st.st_size != MarkerBytes)
        return false;
    // FAT-family and NTFS mounts may synthesize mode bits. Only allow a
    // readable, user-owned marker without group or world write access.
    return portable ? (st.st_mode & 0400) && !(st.st_mode & 07022)
                    : st.st_mode == (S_IFREG | 0600);
}

bool stillNamed(int root, const QByteArray &name, const struct stat &before) {
    const Fd node(safeOpen(root, name, O_PATH));
    struct stat now{};
    return node.fd >= 0 && !::fstat(node.fd, &now) && now.st_dev == before.st_dev
        && now.st_ino == before.st_ino && now.st_uid == before.st_uid && now.st_mode == before.st_mode
        && now.st_nlink == before.st_nlink && now.st_size == before.st_size
        && now.st_ctim.tv_sec == before.st_ctim.tv_sec && now.st_ctim.tv_nsec == before.st_ctim.tv_nsec;
}

QByteArray publish(int root, const Storage::Location &pinned, bool portable) {
    QByteArray bytes(Header);
    bytes.resize(MarkerBytes);
    if (::getrandom(bytes.data() + sizeof(Header) - 1, RandomBytes, 0) != RandomBytes
        || bytes.endsWith(QByteArray(RandomBytes, '\0')) || !pinned.current())
        return {};

    // Sync a complete record before exposing the final name. On failure an
    // orphan staging file may remain. Never remove a name on external media.
    const auto temp = ".prokyon-pair-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    const Fd file(safeOpen(root, temp, O_CREAT | O_EXCL | O_WRONLY));
    struct stat st{};
    if (file.fd < 0 || (!portable && ::fchmod(file.fd, 0600))
        || ::write(file.fd, bytes.constData(), bytes.size()) != bytes.size() || ::fsync(file.fd)
        || !validMarker(file.fd, pinned.device, portable, st)
        || !pinned.current() || !stillNamed(root, temp, st)
        || ::renameat2(root, temp, root, Marker, RENAME_NOREPLACE) || ::fsync(root)
        || !validMarker(file.fd, pinned.device, portable, st) || !stillNamed(root, Marker, st))
        return {};
    return bytes;
}

Probe probe(const Storage::Location &drive, bool create) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    if (::getuid() != ::geteuid() || !drive.root.isValidUtf16() || drive.root.contains(controls)
        || !drive.current()) return {};
    const Fd root(safeOpen(AT_FDCWD, QFile::encodeName(drive.root), O_DIRECTORY | O_RDONLY));
    struct stat volume{};
    struct statfs fs{};
    if (root.fd < 0 || !drive.matches(root.fd) || ::fstat(root.fd, &volume) || !volume.st_ino
        || !volume.st_dev || (drive.device && drive.device != volume.st_dev) || ::fstatfs(root.fd, &fs))
        return {};
    const Storage::Location pinned{drive.root, drive.mountId, volume.st_ino, volume.st_dev};
    const bool portable = fs.f_type == MSDOS_SUPER_MAGIC || fs.f_type == EXFAT_SUPER_MAGIC
                       || fs.f_type == Ntfs3Magic;
    const auto id = filesystemId(root.fd, volume.st_dev, fs);
    if (id.isEmpty() || id == QByteArray(id.size(), '\0'))
        return {State::Unsupported, {}};
    if (portable && (volume.st_uid != ::getuid() || (volume.st_mode & 0022)))
        return {State::Permissions, {}};

    QByteArray created;
    const Fd existing(safeOpen(root.fd, Marker, O_PATH));
    if (existing.fd < 0) {
        if (errno != ENOENT || !pinned.current()) return {};
        if (!create) return {State::Missing, {}};
        if ((fs.f_flags & ST_RDONLY) || !(volume.st_mode & 0222)
            || ::faccessat(root.fd, ".", W_OK | X_OK, AT_EACCESS))
            return {};
        created = publish(root.fd, pinned, portable);
        if (created.isEmpty()) return {};
    } else if (create) {
        return {};
    }

    // Inspect the pinned inode before opening it for I/O. Never read a
    // device, follow a link or cross a nested mount, even during a refresh.
    const Fd published(create ? safeOpen(root.fd, Marker, O_PATH) : -1);
    const int node = create ? published.fd : existing.fd;
    struct stat st{};
    if (!validMarker(node, pinned.device, portable, st)) return {};
    const Fd file(::open("/proc/self/fd/" + QByteArray::number(node),
                         O_RDONLY | O_CLOEXEC | O_NOATIME | O_NONBLOCK | O_NOCTTY));
    QByteArray bytes(MarkerBytes, Qt::Uninitialized);
    if (file.fd < 0 || ::read(file.fd, bytes.data(), MarkerBytes) != MarkerBytes
        || !bytes.startsWith(Header) || bytes.endsWith(QByteArray(RandomBytes, '\0'))
        || (create && bytes != created) || !stillNamed(root.fd, Marker, st) || !pinned.current())
        return {};

    // No transient mount ID, path or device number. POSIX inodes also
    // distinguish a copied marker. FAT-family mounts may renumber inodes.
    QByteArray record;
    QDataStream out(&record, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << QByteArrayLiteral("prokyon-drive-identity-v1") << quint64(fs.f_type) << id
        << quint64(portable ? 0 : volume.st_ino) << quint64(portable ? 0 : st.st_ino) << bytes;
    if (out.status() != QDataStream::Ok) return {};
    return {State::Present, QCryptographicHash::hash(record, QCryptographicHash::Sha256)};
}
} // namespace

Probe inspect(const Storage::Location &drive) { return probe(drive, false); }
Probe create(const Storage::Location &drive) { return probe(drive, true); }
} // namespace DriveIdentity
