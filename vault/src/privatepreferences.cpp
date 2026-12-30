#include "privatepreferences.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStandardPaths>
#include <cerrno>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
bool localPath(const QString &path) {
    return path.size() > 1 && path.startsWith('/') && !path.contains(QChar::Null)
        && QDir::cleanPath(path) == path && QFile::decodeName(QFile::encodeName(path)) == path;
}
}

QString personalConfigRoot(const QString &testHome) {
    if (!testHome.isEmpty()) return localPath(testHome) ? testHome + "/.config" : QString{};
    // Do not let Qt fall back to a different catalogue when an explicit
    // configuration directory is relative or contains parent traversals.
    const auto xdg = qgetenv("XDG_CONFIG_HOME");
    if (!xdg.isEmpty() && (!xdg.startsWith('/') || xdg.split('/').contains("..")
                           || QFile::encodeName(QFile::decodeName(xdg)) != xdg))
        return {};
    const auto root = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
    return localPath(root) ? root : QString{};
}

// QSettings preserves the previous mode on replacement. Start it with a
// private file even if the process has a permissive umask.
QString privatePreferences(const QString &path, bool writing) {
    if (!localPath(path)) return {};
    const QFileInfo prefs(path);
    const auto name = prefs.fileName();
    if (name != "appearance.ini" && name != "compute.ini") return {};
    const auto directory = prefs.absolutePath();
    if (writing && !QDir().mkpath(directory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
        return {};

    // Dotfile managers may link a parent. Resolve it once and use that
    // directory for both validation and QSettings. Do not follow an INI link.
    const auto canonical = QFileInfo(directory).canonicalFilePath();
    if (!localPath(canonical)) return {};
    open_how how{};
    how.flags = O_DIRECTORY | O_PATH | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    const int dir = int(::syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(canonical).constData(), &how, sizeof(how)));
    if (dir < 0) return {};
    const auto closeDir = qScopeGuard([dir] { ::close(dir); });
    struct stat st{};
    if (::fstat(dir, &st) || st.st_uid != ::getuid() || (st.st_mode & 0022))
        return {};
    const auto entry = QFile::encodeName(name);
    constexpr int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY;
    int fd = ::openat(dir, entry.constData(), flags);
    if (fd < 0 && errno == ENOENT && writing)
        fd = ::openat(dir, entry.constData(), flags | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return {};
    const auto closeFile = qScopeGuard([fd] { ::close(fd); });
    if (::fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::getuid() || st.st_nlink != 1
        || (st.st_mode & 0022))
        return {};
    const auto mode = st.st_mode & 0600;
    if (!(mode & 0400) || (writing && !(mode & 0200))) return {};
    if ((st.st_mode & 07777) != mode && ::fchmod(fd, mode)) return {};
    return QDir(canonical).filePath(name);
}
