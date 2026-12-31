#include "vaultwrite.h"

#include <QFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUuid>

#include <zip.h>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace VaultWrite {
namespace {
struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    ~Fd() { if (fd >= 0) ::close(fd); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
};

// No user-supplied data is interpolated into the XML. An OpenDocument
// package starts with a stored "mimetype" entry without extra fields.
QByteArray officeTemplate(bool spreadsheet) {
    const QByteArray mime = spreadsheet ? "application/vnd.oasis.opendocument.spreadsheet"
                                        : "application/vnd.oasis.opendocument.text";
    QByteArray content =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<office:document-content office:version=\"1.2\""
        " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
        " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
        " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\"><office:body>";
    content += spreadsheet
        ? "<office:spreadsheet><table:table table:name=\"Sheet1\"><table:table-column/>"
          "<table:table-row><table:table-cell/></table:table-row></table:table></office:spreadsheet>"
        : "<office:text><text:p/></office:text>";
    content += "</office:body></office:document-content>";
    const QByteArray manifest =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\""
        " manifest:version=\"1.2\">"
        "<manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"" + mime + "\"/>"
        "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>"
        "</manifest:manifest>";

    // A seekable, in-memory ZIP keeps local headers complete (LibreOffice
    // rejects stored entries with trailing data descriptors). Set a fixed
    // DOS date, 1980-01-01, instead of embedding a local timestamp.
    auto *buffer = zip_source_buffer_create(nullptr, 0, 0, nullptr);
    if (!buffer) return {};
    const auto release = qScopeGuard([&] { zip_source_free(buffer); });
    auto *zip = zip_open_from_source(buffer, ZIP_CREATE | ZIP_TRUNCATE, nullptr);
    if (!zip) return {};
    zip_source_keep(buffer); // zip_close frees the archive's reference.
    const auto add = [zip](const char *path, const QByteArray &data) {
        auto *source = zip_source_buffer(zip, data.constData(), data.size(), 0);
        if (!source) return false;
        const auto index = zip_file_add(zip, path, source, 0);
        if (index < 0) {
            zip_source_free(source);
            return false;
        }
        return zip_set_file_compression(zip, index, ZIP_CM_STORE, 0) == 0
               && zip_file_set_dostime(zip, index, 0, 0x21, 0) == 0;
    };
    if (!add("mimetype", mime) || !add("content.xml", content) || !add("META-INF/manifest.xml", manifest)
        || zip_close(zip)) {
        zip_discard(zip);
        return {};
    }
    zip_stat_t info{};
    if (zip_source_stat(buffer, &info) || !(info.valid & ZIP_STAT_SIZE) || info.size > 8192
        || zip_source_open(buffer))
        return {};
    QByteArray bytes(qsizetype(info.size), Qt::Uninitialized);
    const auto length = zip_source_read(buffer, bytes.data(), info.size);
    if (zip_source_close(buffer) || length != bytes.size()) return {};
    if (bytes.mid(38, mime.size()) != mime) return {};
    return bytes;
}

bool writeAndVerify(int fd, QByteArrayView data, struct stat &written) {
    qsizetype offset = 0;
    while (offset < data.size()) {
        const auto n = ::write(fd, data.data() + offset, size_t(data.size() - offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        offset += n;
    }
    if (::fsync(fd) || ::fstat(fd, &written) || written.st_size != data.size()) return false;
    std::array<char, 16384> check;
    const auto wipe = qScopeGuard([&] { ::explicit_bzero(check.data(), check.size()); });
    offset = 0;
    while (offset < data.size()) {
        const auto n = ::pread(fd, check.data(), qMin(check.size(), size_t(data.size() - offset)), offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || std::memcmp(data.data() + offset, check.data(), size_t(n))) return false;
        offset += n;
    }
    ssize_t extra;
    do {
        extra = ::pread(fd, check.data(), 1, offset);
    } while (extra < 0 && errno == EINTR);
    return extra == 0;
}

// A hidden staging file is permitted only within the selected encrypted view.
// Verify the same inode through publication and never replace an existing name.
Result publish(int dir, const Storage::Location &directory, const QByteArray &name, QByteArrayView data) {
    // Fast path for a collision. Publication below still requires exclusivity.
    struct stat existing{};
    if (!::fstatat(dir, name.constData(), &existing, AT_SYMLINK_NOFOLLOW)) return Result::Exists;
    if (errno != ENOENT) return Result::Io;
    const auto stage = ".prokyon-new-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    const Fd out(::openat(dir, stage.constData(), O_RDWR | O_CLOEXEC | O_CREAT | O_NOFOLLOW | O_EXCL, 0600));
    if (out.fd < 0) return Result::Io;
    struct stat original{};
    if (::fstat(out.fd, &original)) return Result::Io;
    const auto sameInode = [&](const QByteArray &entry) {
        struct stat st{};
        return !::fstatat(dir, entry.constData(), &st, AT_SYMLINK_NOFOLLOW)
               && st.st_dev == original.st_dev && st.st_ino == original.st_ino;
    };
    auto cleanup = qScopeGuard([&] {
        if (sameInode(stage)) ::unlinkat(dir, stage.constData(), 0);
    });
    if (!S_ISREG(original.st_mode) || original.st_uid != ::getuid() || original.st_nlink != 1
        || original.st_size || (original.st_mode & 0077) || Storage::identity(out.fd) != directory.mountId)
        return Result::Changed;
    struct stat written{};
    if (!writeAndVerify(out.fd, data, written)) return Result::Io;
    struct stat checked{};
    if (::fstat(out.fd, &checked) || checked.st_size != data.size() || checked.st_nlink != 1
        || checked.st_ctim.tv_sec != written.st_ctim.tv_sec || checked.st_ctim.tv_nsec != written.st_ctim.tv_nsec
        || checked.st_mtim.tv_sec != written.st_mtim.tv_sec || checked.st_mtim.tv_nsec != written.st_mtim.tv_nsec
        || !directory.current() || !sameInode(stage))
        return Result::Changed;

    if (::renameat2(dir, stage.constData(), dir, name.constData(), RENAME_NOREPLACE)) {
        if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
            return errno == EEXIST || errno == ENOTEMPTY ? Result::Exists : Result::Io;
        // Older FUSE implementations may lack renameat2. Link the pinned
        // descriptor to the final name exclusively, never a replacement stage.
        const auto source = "/proc/self/fd/" + QByteArray::number(out.fd);
        if (::linkat(AT_FDCWD, source.constData(), dir, name.constData(), AT_SYMLINK_FOLLOW))
            return errno == EEXIST ? Result::Exists : Result::Io;
        if (!sameInode(stage) || ::unlinkat(dir, stage.constData(), 0)) return Result::Io;
    }
    cleanup.dismiss();
    return sameInode(name) ? Result::Ok : Result::Changed;
}
} // namespace

bool validName(const QString &name) {
    static const QRegularExpression invalid(R"([/\\\p{Cc}\p{Cf}\p{Zl}\p{Zp}])");
    if (name.isEmpty() || name.size() > 255 || !name.isValidUtf16() || name.startsWith('.')
        || name.trimmed() != name || name.contains(invalid) || name == "Prokyon Recovery"
        || name.endsWith(".prokyon-key") || name == "gocryptfs.conf" || name == "gocryptfs.diriv")
        return false;
    const auto encoded = QFile::encodeName(name);
    return encoded.size() <= 255 && QFile::decodeName(encoded) == name;
}

Result create(const Storage::Location &directory, const QString &name,
              const QString &type, const QString &text) {
    const bool folder = type == "folder";
    const bool office = type == "ods" || type == "odt";
    if (!directory.inode || !directory.device || directory.mountId.isEmpty()
        || !validName(name) || (!folder && !office && type != "txt" && type != "md" && type != "markdown")
        || (!folder && !name.endsWith('.' + type)) || ((folder || office) && !text.isEmpty())
        || text.size() > MaxTextBytes || !text.isValidUtf16() || text.contains(QChar::Null))
        return Result::Invalid;
    if (!directory.current()) return Result::Changed;
    open_how how{};
    how.flags = O_CLOEXEC | O_RDONLY | O_DIRECTORY;
    how.resolve = RESOLVE_NO_SYMLINKS;
    const Fd dir(int(::syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(directory.root).constData(), &how, sizeof(how))));
    if (dir.fd < 0 || !directory.matches(dir.fd)) return Result::Changed;

    const auto entry = QFile::encodeName(name);
    if (folder) {
        if (::mkdirat(dir.fd, entry.constData(), 0700))
            return errno == EEXIST ? Result::Exists : Result::Io;
    } else {
        QByteArray bytes = office ? officeTemplate(type == "ods") : text.toUtf8();
        const auto wipe = qScopeGuard([&] {
            if (!bytes.isEmpty() && bytes.isDetached()) ::explicit_bzero(bytes.data(), size_t(bytes.size()));
        });
        if (office && bytes.isEmpty()) return Result::Io;
        if (bytes.size() > MaxTextBytes) return Result::Invalid;
        const auto result = publish(dir.fd, directory, entry, bytes);
        if (result != Result::Ok) return result;
    }
    if (::fsync(dir.fd) && errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP)
        return Result::Io;
    return directory.current() ? Result::Ok : Result::Changed;
}
} // namespace VaultWrite
