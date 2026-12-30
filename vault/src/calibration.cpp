#include "calibration.h"

#include <QFile>
#include <QJsonDocument>
#include <QScopeGuard>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

bool preferGpuFromReceipt(const QString &path, const QString &profile) {
    // This optional record guides performance only. Read the checked file
    // and keep Auto on CPU when the receipt is missing, public or incomplete.
    constexpr int limit = 16384;
    if (profile.size() != 64 || !path.startsWith('/') || path.contains(QChar::Null)) return false;
    open_how how{};
    how.flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY;
    how.resolve = RESOLVE_NO_SYMLINKS;
    const int fd = int(::syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(path).constData(), &how, sizeof(how)));
    if (fd < 0) return false;
    const auto closeFile = qScopeGuard([fd] { ::close(fd); });
    struct stat st{};
    if (::fstat(fd, &st) || st.st_uid != ::getuid() || st.st_nlink != 1 || !S_ISREG(st.st_mode)
        || ((st.st_mode & 07777) != 0600 && (st.st_mode & 07777) != 0400)
        || st.st_size <= 0 || st.st_size > limit) return false;
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly)) return false;
    const auto bytes = file.read(limit + 1);
    if (bytes.size() != st.st_size || file.error() != QFileDevice::NoError) return false;
    return preferGpuForSelection(QJsonDocument::fromJson(bytes).object(), profile);
}
