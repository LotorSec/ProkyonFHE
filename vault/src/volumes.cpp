#include "volumes.h"

#include <QDBusConnection>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>

#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace {

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString decodeField(QByteArray bytes) {
    // Decode the backslash last, so a literal "\040" is not read as a space.
    bytes.replace("\\040", " ").replace("\\011", "\t").replace("\\012", "\n").replace("\\134", "\\");
    const auto value = QString::fromUtf8(bytes);
    if (value.toUtf8() != bytes)
        return {};
    for (const auto c : value) {
        if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format)
            return {};
    }
    return value;
}

bool isUserMount(const QString &root) {
    const auto home = QDir::homePath();
    if (root.isEmpty() || root != QDir::cleanPath(root) || root == home || home.startsWith(root + '/'))
        return false;
    return root.startsWith("/run/media/") || root.startsWith("/media/") || root.startsWith("/mnt/")
        || root.startsWith(home + '/');
}

QString blockDevice(const QString &sys, QByteArray number, const QString &filesystem, const QByteArray &source) {
    // Btrfs uses a synthetic dev_t for the filesystem. Its mount source names
    // a real block device, including the mapper node for an unlocked drive.
    if (filesystem == "btrfs" && number.startsWith("0:")) {
        const auto device = decodeField(source);
        struct stat st {};
        if (!device.startsWith("/dev/") || ::stat(QFile::encodeName(device).constData(), &st) != 0
            || !S_ISBLK(st.st_mode))
            return {};
        number = QByteArray::number(major(st.st_rdev)) + ':' + QByteArray::number(minor(st.st_rdev));
    }
    static const QRegularExpression devNumber("^[0-9]+:[0-9]+$");
    if (!devNumber.match(QString::fromLatin1(number)).hasMatch())
        return {};
    return QFileInfo(sys + "/dev/block/" + QString::fromLatin1(number)).canonicalFilePath();
}

bool isExternal(QString node, const QString &sys) {
    // Follow exactly one already-unlocked LUKS mapping. Never infer that
    // loop, RAID or arbitrary device-mapper stacks are external drives.
    if (node.startsWith(sys + "/devices/virtual/block/dm-")) {
        if (!readFile(node + "/dm/uuid").startsWith("CRYPT-LUKS"))
            return false;
        const auto slaves = QDir(node + "/slaves").entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        if (slaves.size() != 1)
            return false;
        node = slaves.first().canonicalFilePath();
    }
    if (!node.startsWith(sys + "/devices/") || node.startsWith(sys + "/devices/virtual/"))
        return false;
    if (QFileInfo::exists(node + "/partition"))
        node = QFileInfo(node).absolutePath();
    // USB SSDs often have removable=0. An SD host may also carry internal eMMC.
    static const QRegularExpression usb("/usb[0-9]+/");
    return usb.match(node).hasMatch() || readFile(node + "/removable").trimmed() == "1"
        || (node.contains("/mmc_host/") && readFile(node + "/device/type").trimmed() == "SD");
}

QString inspectMount(const QString &root, quint64 expected, bool *writable) {
    const int fd = ::open(QFile::encodeName(root).constData(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return {};
    const auto closeFd = qScopeGuard([fd] { ::close(fd); });
    // A stacked or newly detached mount may still have a row in the snapshot.
    // Both ID queries use one descriptor so a path swap cannot mix two mounts.
    struct statx info {};
    const int flags = AT_EMPTY_PATH | AT_STATX_DONT_SYNC;
    if (::statx(fd, "", flags, STATX_MNT_ID, &info) || !(info.stx_mask & STATX_MNT_ID)
        || info.stx_mnt_id != expected)
        return {};
    *writable = *writable && ::faccessat(fd, ".", W_OK | X_OK, AT_EACCESS) == 0;
#ifdef STATX_MNT_ID_UNIQUE
    if (::statx(fd, "", flags, STATX_MNT_ID_UNIQUE, &info) == 0 && (info.stx_mask & STATX_MNT_ID_UNIQUE))
        return QString::number(info.stx_mnt_id);
#endif
    return QString::number(expected);
}

} // namespace

Volumes::Volumes(QObject *parent) : Volumes("/proc/self/mountinfo", "/sys", inspectMount, parent) {
    // Linux reports mount namespace changes as POLLPRI on /proc/self/mounts.
    m_mountEvents.setFileName("/proc/self/mounts");
    if (m_mountEvents.open(QIODevice::ReadOnly)) {
        connect(&m_notifier, &QSocketNotifier::activated, this, &Volumes::refresh);
        m_notifier.setSocket(m_mountEvents.handle());
        m_notifier.setEnabled(true);
    }
    // A USB disconnect can remove the block device before the mount vanishes.
    auto bus = QDBusConnection::systemBus();
    for (const auto signal : {"InterfacesRemoved", "InterfacesAdded"})
        bus.connect("org.freedesktop.UDisks2", "/org/freedesktop/UDisks2",
                    "org.freedesktop.DBus.ObjectManager", signal, this, SLOT(refresh()));
    refresh();
}

Volumes::Volumes(const QString &mountInfo, const QString &sysRoot, Inspect inspect, QObject *parent)
    : QObject(parent), m_mountInfo(mountInfo), m_sysRoot(sysRoot), m_inspect(std::move(inspect)) {}

QVariantList Volumes::snapshot() const {
    static const QSet<QByteArray> local{"ext2", "ext3", "ext4", "btrfs", "exfat", "ntfs3", "vfat", "xfs", "f2fs"};
    QVariantList drives;
    const auto lines = readFile(m_mountInfo).split('\n');
    for (const auto &line : lines) {
        const auto fields = line.split(' ');
        const auto split = fields.indexOf("-", 6);
        if (split < 6 || fields.size() < split + 4 || !local.contains(fields[split + 1]))
            continue;
        const auto mountId = fields[0].toULongLong();
        const auto root = decodeField(fields[4]);
        const auto filesystem = QString::fromLatin1(fields[split + 1]);
        if (!mountId || !isUserMount(root) || (fields[3] != "/" && filesystem != "btrfs"))
            continue;
        const auto device = blockDevice(m_sysRoot, fields[2], filesystem, fields[split + 2]);
        if (!isExternal(device, m_sysRoot))
            continue;
        bool writable = fields[5].split(',').contains("rw") && fields[split + 3].split(',').contains("rw");
        const auto id = m_inspect(root, mountId, &writable);
        if (!id.isEmpty())
            drives.append(QVariantMap{{"path", root}, {"label", QFileInfo(root).fileName()},
                                      {"writable", writable}, {"id", id}, {"filesystem", filesystem}});
    }
    std::sort(drives.begin(), drives.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value("path").toString() < b.toMap().value("path").toString();
    });
    return drives;
}

void Volumes::refresh() {
    const auto current = snapshot();
    if (m_drives != current) {
        m_drives = current;
        emit changed();
    }
}

bool Volumes::contains(const QString &root) const {
    // Compare with a live snapshot even when a queued hotplug signal has not
    // been processed yet. A new disk at the same mountpoint needs reselection.
    for (const auto &drive : m_drives) {
        if (drive.toMap().value("path").toString() == root)
            return snapshot().contains(drive);
    }
    return false;
}
