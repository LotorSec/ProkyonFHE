#include "vaultcatalog.h"
#include "privatepreferences.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUuid>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <limits.h>
#include <linux/openat2.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
constexpr char LabelsFile[] = "vaults.json";
constexpr char FoldersFile[] = "folders.json";
constexpr char DrivesFile[] = "drives.json";
constexpr char TerminalFile[] = "terminal-guard.json";
constexpr int TerminalLimit = 5;
constexpr int MaxEntries = 256;
constexpr int MaxBytes = 128 * 1024;
using Entries = QMap<QString, QVariantMap>;
using Folders = QMap<QString, QString>;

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
    if (parent != AT_FDCWD)
        how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(::syscall(SYS_openat2, parent, name.constData(), &how, sizeof(how)));
}

int catalogDirectory(const QString &config, bool create, bool *missing = nullptr) {
    if (!QDir::isAbsolutePath(config) || config.contains(QChar::Null) || (create && !QDir().mkpath(config)))
        return -1;
    const Fd root(safeOpen(AT_FDCWD, QFile::encodeName(config), O_DIRECTORY | O_PATH));
    if (root.fd < 0) {
        if (missing) *missing = errno == ENOENT;
        return -1;
    }
    if (create && ::mkdirat(root.fd, "prokyon-personal", 0700) && errno != EEXIST)
        return -1;
    const int dir = safeOpen(root.fd, "prokyon-personal", O_DIRECTORY | O_RDONLY);
    if (dir < 0 && missing) *missing = errno == ENOENT;
    struct stat st{};
    if (dir >= 0 && (::fstat(dir, &st) || st.st_uid != ::getuid() || (st.st_mode & 0022))) {
        ::close(dir);
        return -1;
    }
    return dir;
}

bool validKey(const QString &key) {
    static const QRegularExpression digest("\\A[0-9a-f]{64}\\z");
    return key.size() == 64 && digest.match(key).hasMatch();
}

bool cleanText(const QString &value) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    return value.isValidUtf16() && !value.contains(controls);
}

bool valid(const QString &key, const QString &name, const QString &group) {
    return validKey(key) && name.size() <= 40 && group.size() <= 24 && cleanText(name) && cleanText(group);
}

bool validFolder(const QString &path) {
    // Never trim or normalize file names. Distinct byte sequences may denote
    // distinct directories, including names with trailing spaces.
    if (path.size() < 2 || path.size() >= PATH_MAX || !path.startsWith('/') || !cleanText(path)
        || QDir::cleanPath(path) != path)
        return false;
    const auto bytes = QFile::encodeName(path);
    return bytes.size() < PATH_MAX && QFile::decodeName(bytes) == path;
}

bool readRows(int dir, const char *name, QJsonArray &rows) {
    const Fd file(safeOpen(dir, name, O_RDONLY | O_NONBLOCK | O_NOCTTY));
    if (file.fd < 0)
        return errno == ENOENT;
    struct stat st{};
    if (::fstat(file.fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::getuid() || (st.st_mode & 0077)
        || st.st_nlink != 1 || st.st_size <= 0 || st.st_size > MaxBytes)
        return false;
    QFile input;
    if (!input.open(file.fd, QIODevice::ReadOnly))
        return false;
    const auto bytes = input.read(MaxBytes + 1);
    if (input.error() != QFile::NoError || bytes.size() != st.st_size)
        return false;
    const auto document = QJsonDocument::fromJson(bytes).object();
    if (document.size() != 2 || document["version"].toInt() != 1 || !document["entries"].isArray())
        return false;
    rows = document["entries"].toArray();
    return rows.size() <= MaxEntries;
}

// The caller holds the directory lock through read, update, rename and fsync.
bool writeRows(int dir, const char *name, const QJsonArray &rows) {
    if (rows.size() > MaxEntries)
        return false;
    const QJsonDocument document(QJsonObject{{"version", 1}, {"entries", rows}});
    const auto bytes = document.toJson(QJsonDocument::Compact);
    if (bytes.size() > MaxBytes)
        return false;
    const auto temp = ".vaults-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    const Fd file(safeOpen(dir, temp, O_WRONLY | O_CREAT | O_EXCL));
    if (file.fd < 0)
        return false;
    auto cleanup = qScopeGuard([&] { ::unlinkat(dir, temp.constData(), 0); });
    if (::write(file.fd, bytes.constData(), bytes.size()) != bytes.size() || ::fsync(file.fd)
        || ::renameat(dir, temp.constData(), dir, name))
        return false;
    cleanup.dismiss();
    return true;
}

bool load(int dir, Entries &entries) {
    QJsonArray rows;
    if (!readRows(dir, LabelsFile, rows))
        return false;
    Entries parsed;
    for (const auto &row : rows) {
        const auto data = row.toObject();
        const auto key = data["key"].toString();
        if (data.size() != 4 || !data["name"].isString() || !data["group"].isString() || !data["pinned"].isBool()
            || !valid(key, data["name"].toString(), data["group"].toString()) || parsed.contains(key))
            return false;
        parsed.insert(key, data.toVariantMap());
    }
    entries.swap(parsed);
    return true;
}

bool load(int dir, Folders &folders) {
    QJsonArray rows;
    if (!readRows(dir, FoldersFile, rows))
        return false;
    Folders parsed;
    for (const auto &row : rows) {
        const auto data = row.toObject();
        const auto path = data["path"].toString(), key = data["key"].toString();
        if (data.size() != 2 || !validFolder(path) || !validKey(key) || parsed.contains(path))
            return false;
        parsed.insert(path, key);
    }
    folders.swap(parsed);
    return true;
}

VaultCatalog::DrivePins readPins(int dir) {
    QJsonArray rows;
    if (!readRows(dir, DrivesFile, rows)) return {};
    VaultCatalog::DrivePins result{true, {}};
    for (const auto &row : rows) {
        const auto hex = row.toString();
        if (!validKey(hex)) return {};
        const auto key = QByteArray::fromHex(hex.toLatin1());
        if (result.keys.contains(key)) return {};
        result.keys.insert(key);
    }
    return result;
}

const VaultCatalog::TerminalGuard Unavailable{false, 0, {}};

VaultCatalog::TerminalGuard readTerminal(int dir) {
    QJsonArray rows;
    if (!readRows(dir, TerminalFile, rows)) return Unavailable;
    if (rows.isEmpty()) return {};
    const auto row = rows.first().toObject();
    const int count = row["failures"].toInt();
    const auto key = row["key"].toString();
    if (rows.size() != 1 || row.size() != 2 || !validKey(key) || count < 1 || count > TerminalLimit)
        return Unavailable;
    return {true, count, key};
}

bool updateTerminal(const QString &config, const QString &key, bool reserve) {
    if (!validKey(key)) return false;
    bool missing = false;
    const Fd dir(catalogDirectory(config, reserve, &missing));
    if (dir.fd < 0) return missing && !reserve;
    if (::flock(dir.fd, LOCK_EX | LOCK_NB)) return false;
    const auto state = readTerminal(dir.fd);
    if (!state.available || (state.failures == TerminalLimit && (reserve || state.key != key)))
        return false;
    if (!reserve && !state.failures) return true;
    QJsonArray rows;
    if (reserve) rows.append(QJsonObject{{"failures", state.failures + 1}, {"key", key}});
    return writeRows(dir.fd, TerminalFile, rows) && ::fsync(dir.fd) == 0;
}
} // namespace

VaultCatalog::VaultCatalog(const QString &testHome) {
    m_config = personalConfigRoot(testHome);
    const Fd dir(catalogDirectory(m_config, false));
    if (dir.fd >= 0) {
        load(dir.fd, m_entries);
        load(dir.fd, m_folders);
    }
}

bool VaultCatalog::DrivePins::full() const { return keys.size() >= MaxEntries; }

VaultCatalog::DrivePins VaultCatalog::drivePins() const {
    bool missing = false;
    const Fd dir(catalogDirectory(m_config, false, &missing));
    if (dir.fd < 0) return {missing, {}};
    return readPins(dir.fd);
}

bool VaultCatalog::setDrivePaired(const QByteArray &fingerprint, bool paired) const {
    if (fingerprint.size() != 32) return false;
    const Fd dir(catalogDirectory(m_config, paired));
    if (dir.fd < 0 || ::flock(dir.fd, LOCK_EX | LOCK_NB)) return false;
    auto pins = readPins(dir.fd);
    if (!pins.available || pins.keys.contains(fingerprint) == paired) return false;
    if (paired) pins.keys.insert(fingerprint);
    else pins.keys.remove(fingerprint);
    auto keys = pins.keys.values();
    std::sort(keys.begin(), keys.end());
    QJsonArray rows;
    for (const auto &key : keys) rows.append(QString::fromLatin1(key.toHex()));
    return writeRows(dir.fd, DrivesFile, rows) && !::fsync(dir.fd);
}

QString VaultCatalog::keyFor(const Storage::Location &location) {
    if (!location.current())
        return {};
    const Fd root(safeOpen(AT_FDCWD, QFile::encodeName(location.root), O_PATH | O_DIRECTORY));
    if (!location.matches(root.fd))
        return {};
    const Fd iv(safeOpen(root.fd, ".prokyon-vault/gocryptfs.diriv", O_RDONLY | O_NONBLOCK | O_NOCTTY));
    struct stat st{};
    constexpr ssize_t length = 16;
    char bytes[length];
    if (iv.fd < 0 || ::fstat(iv.fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size != length
        || ::read(iv.fd, bytes, length) != length || !location.current())
        return {};
    return QString::fromLatin1(QCryptographicHash::hash(QByteArrayView(bytes, length), QCryptographicHash::Sha256).toHex());
}

QVariantList VaultCatalog::entries() const {
    QVariantList rows;
    for (const auto &entry : m_entries)
        rows.append(entry);
    return rows;
}

bool VaultCatalog::save(const QString &key, const QString &name, const QString &group, bool pinned) {
    const auto label = name.normalized(QString::NormalizationForm_C);
    const auto category = group.normalized(QString::NormalizationForm_C);
    if (!valid(key, label, category))
        return false;
    const Fd dir(catalogDirectory(m_config, true));
    Entries updated;
    // Re-read under the lock. Refuse to overwrite an unreadable or future catalog.
    if (dir.fd < 0 || ::flock(dir.fd, LOCK_EX | LOCK_NB) || !load(dir.fd, updated))
        return false;
    if (label.trimmed().isEmpty() && category.trimmed().isEmpty() && !pinned)
        updated.remove(key);
    else
        updated.insert(key, {{"key", key}, {"name", label.trimmed()}, {"group", category.trimmed()}, {"pinned", pinned}});
    QJsonArray rows;
    for (const auto &entry : updated)
        rows.append(QJsonObject::fromVariantMap(entry));
    if (!writeRows(dir.fd, LabelsFile, rows))
        return false;
    m_entries.swap(updated);
    return ::fsync(dir.fd) == 0;
}

bool VaultCatalog::rememberFolder(const QString &path, const QString &key) {
    return validKey(key) && updateFolder(path, key);
}

bool VaultCatalog::forgetFolder(const QString &path) {
    return updateFolder(path, {});
}

VaultCatalog::TerminalGuard VaultCatalog::terminalGuard() const {
    bool missing = false;
    const Fd dir(catalogDirectory(m_config, false, &missing));
    if (dir.fd < 0) return missing ? TerminalGuard{} : Unavailable;
    if (::flock(dir.fd, LOCK_SH | LOCK_NB)) return Unavailable;
    return readTerminal(dir.fd);
}

bool VaultCatalog::reserveTerminal(const QString &key) {
    return updateTerminal(m_config, key, true);
}

bool VaultCatalog::clearTerminal(const QString &key) {
    return updateTerminal(m_config, key, false);
}

bool VaultCatalog::updateFolder(const QString &path, const QString &key) {
    if (!validFolder(path))
        return false;
    const Fd dir(catalogDirectory(m_config, true));
    Folders updated;
    if (dir.fd < 0 || ::flock(dir.fd, LOCK_EX | LOCK_NB) || !load(dir.fd, updated))
        return false;
    if (updated.value(path) == key) {
        m_folders.swap(updated);
        return true;
    }
    if (key.isEmpty())
        updated.remove(path);
    else
        updated.insert(path, key);
    QJsonArray rows;
    for (auto it = updated.cbegin(); it != updated.cend(); ++it)
        rows.append(QJsonObject{{"path", it.key()}, {"key", it.value()}});
    if (!writeRows(dir.fd, FoldersFile, rows))
        return false;
    m_folders.swap(updated);
    return ::fsync(dir.fd) == 0;
}
