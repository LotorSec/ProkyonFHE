#pragma once
#include "protocol.h"
#include <QDir>
#include <QFile>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace Compute {
constexpr int limit = 2 * 1024 * 1024;
inline QByteArray readLocal(const QString &path) {
    require(path.startsWith('/') && !path.contains(QChar::Null) && QDir::cleanPath(path) == path
            && path.endsWith(".prokyon", Qt::CaseInsensitive) && QFile::decodeName(QFile::encodeName(path)) == path
            && !path.contains("/.prokyon-vault/"));
    open_how how{};
    how.flags = O_CLOEXEC | O_PATH;
    how.resolve = RESOLVE_NO_SYMLINKS;
    const int fd = int(syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(path).constData(), &how, sizeof(how)));
    require(fd >= 0);
    struct stat st{};
    const bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= limit;
    QFile file("/proc/self/fd/" + QString::number(fd));
    const bool ok = regular && file.open(QIODevice::ReadOnly);
    close(fd);
    require(ok);
    const auto data = file.read(limit + 1);
    struct stat after{};
    require(data.size() == st.st_size && file.error() == QFileDevice::NoError
            && !fstat(file.handle(), &after) && st.st_size == after.st_size
            && st.st_ctim.tv_sec == after.st_ctim.tv_sec && st.st_ctim.tv_nsec == after.st_ctim.tv_nsec);
    return data;
}
}
