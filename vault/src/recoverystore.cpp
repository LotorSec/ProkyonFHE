#include "recoverystore.h"
#include "backupdevice.h"
#include "backupspace.h"
#include "ninearchive.h"
#include "secretbuffer.h"
#include "snapshot.h"
#include "vaultcatalog.h"
#include "vaultguard.h"

#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QTimeZone>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUuid>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <linux/openat2.h>
#include <sodium.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
using Storage::Location;
using Version = RecoveryStore::Version;
using Result = RecoveryStore::Result;
const QString stampFormat = "yyyyMMdd-HHmmss-zzz'Z'";
const QRegularExpression versionId("\\Av1-[0-9]{8}-[0-9]{6}-[0-9]{3}Z-[0-9a-f]{32}\\z");

struct Fd {
    int n;
    explicit Fd(int fd) : n(fd) {}
    ~Fd() { if (n >= 0) ::close(n); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
};
unsigned char *raw(QByteArray &b) { return reinterpret_cast<unsigned char *>(b.data()); }
const unsigned char *raw(const QByteArray &b) { return reinterpret_cast<const unsigned char *>(b.constData()); }
unsigned char *raw(SecretBuffer &b) { return reinterpret_cast<unsigned char *>(b.data()); }
const unsigned char *raw(const SecretBuffer &b) { return reinterpret_cast<const unsigned char *>(b.data()); }
void wipe(QByteArray &b) { if (b.isDetached() && !b.isEmpty()) sodium_memzero(b.data(), size_t(b.size())); }
QString uuid() { return QUuid::createUuid().toString(QUuid::Id128); }
bool digest(const QString &s) {
    static const QRegularExpression pattern("\\A[a-f0-9]{64}\\z");
    return pattern.match(s).hasMatch();
}
QByteArray decode(const QString &s) { return digest(s) ? QByteArray::fromHex(s.toLatin1()) : QByteArray{}; }
QString hex(const QByteArray &b) { return QString::fromLatin1(b.toHex()); }
QByteArray originId(const Location &source, const QString &key) {
    return QCryptographicHash::hash(source.root.toUtf8() + '\0' + key.toLatin1(), QCryptographicHash::Sha256);
}
QString policyPath(const QString &root, const Location &source, const QString &key) {
    return root + "/policy-" + hex(originId(source, key));
}
int openDir(const QString &path) {
    if (path.size() < 2 || !path.startsWith('/') || path.contains(QChar::Null)
        || path != QDir::cleanPath(path) || QFile::decodeName(QFile::encodeName(path)) != path) return -1;
    open_how how{};
    how.flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    return int(::syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(path).constData(), &how, sizeof how));
}
bool trusted(int dir, bool privateOnly) {
    struct stat st{};
    return dir >= 0 && !::fstat(dir, &st) && st.st_uid == ::getuid()
        && !(st.st_mode & (privateOnly ? 0077 : 0022));
}
// Compare all nine stored streams before skipping a scheduled write. Restore
// deliberately tolerates damaged streams and verifies the reconstructed tree.
QByteArray storeDigest(const QString &payload, const QString &mount) {
    const Fd dir(openDir(payload));
    if (!trusted(dir.n, true) || Storage::identity(dir.n) != mount) return {};
    QCryptographicHash combined(QCryptographicHash::Sha256);
    for (int i = 1; i <= 9; ++i) {
        const auto name = "store-" + QByteArray::number(i);
        const Fd fd(::openat(dir.n, name.constData(), O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));
        struct stat st{};
        if (fd.n < 0 || ::fstat(fd.n, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::getuid()
            || st.st_nlink != 1 || st.st_size <= 0 || Storage::identity(fd.n) != mount) return {};
        QCryptographicHash stream(QCryptographicHash::Sha256);
        QFile file;
        if (!file.open(fd.n, QIODevice::ReadOnly) || !stream.addData(&file) || file.pos() != st.st_size
            || file.error() != QFileDevice::NoError) return {};
        combined.addData(stream.result());
    }
    return combined.result();
}
Result capacity(const QString &base, quint64 bytes, bool ninefold) {
    struct statvfs fs{};
    if (::statvfs(QFile::encodeName(base).constData(), &fs) || !fs.f_frsize) return Result::Io;
    const auto needed = BackupSpace::estimate(bytes,ninefold);
    if (!needed) return Result::NoSpace;
    if (fs.f_bavail <= (needed - 1) / fs.f_frsize) return Result::NoSpace;
    return Result::Current;
}
bool safeFolder(const Location &loc) {
    const auto parts = loc.root.split('/');
    if (parts.contains(".prokyon-vault") || parts.contains(".prokyon-recovery")
        || parts.contains("Prokyon Recovery")) return false;
    const Fd fd(openDir(loc.root));
    return trusted(fd.n, false) && loc.matches(fd.n);
}
bool makePrivate(const QString &path) {
    const QFileInfo item(path);
    const Fd parent(openDir(item.path()));
    if (!trusted(parent.n, false)) return false;
    if (::mkdirat(parent.n, QFile::encodeName(item.fileName()).constData(), 0700) && errno != EEXIST) return false;
    const Fd dir(openDir(path));
    return trusted(dir.n, true) && Storage::identity(dir.n) == Storage::identity(parent.n) && !::fsync(parent.n);
}

// A positive size means the descriptor passed all checks. Only a missing
// file permits creation of a new signing key.
qsizetype openPrivate(const QString &path, Fd &fd, bool *missing) {
    if (missing) *missing = false;
    const QFileInfo item(path);
    const Fd dir(openDir(item.path()));
    if (dir.n < 0) {
        if (missing) *missing = errno == ENOENT;
        return 0;
    }
    if (!trusted(dir.n, false)) return 0;
    fd.n = ::openat(dir.n, QFile::encodeName(item.fileName()).constData(), O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if (fd.n < 0) {
        if (missing) *missing = errno == ENOENT;
        return 0;
    }
    struct stat st{};
    if (::fstat(fd.n, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::getuid() || (st.st_mode & 0077)
        || st.st_nlink != 1 || st.st_size < 1 || st.st_size > 8192) return 0;
    return st.st_size;
}
QByteArray readPrivate(const QString &path, bool *missing = nullptr) {
    Fd fd(-1);
    const auto size = openPrivate(path, fd, missing);
    if (!size) return {};
    QByteArray data(size, Qt::Uninitialized);
    if (::read(fd.n, data.data(), size_t(size)) != size) {
        wipe(data);
        return {};
    }
    return data;
}
bool publishFile(const QString &path, QByteArrayView data, bool replace = false) {
    const QFileInfo item(path);
    const Fd dir(openDir(item.path()));
    if (!trusted(dir.n, false)) return false;
    const auto tmp = ".write-" + uuid().toLatin1();
    const Fd out(::openat(dir.n, tmp.constData(), O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600));
    if (out.n < 0) return false;
    auto cleanup = qScopeGuard([&] { ::unlinkat(dir.n, tmp.constData(), 0); });
    if (::write(out.n, data.constData(), size_t(data.size())) != data.size() || ::fchmod(out.n, 0400)
        || ::fsync(out.n) || ::renameat2(dir.n, tmp.constData(), dir.n, QFile::encodeName(item.fileName()).constData(),
                                         replace ? 0 : RENAME_NOREPLACE)) return false;
    cleanup.dismiss();
    return !::fsync(dir.n);
}
bool loadSigningSecret(const QString &root, bool create, SecretBuffer &sk) {
    static_assert(crypto_sign_SECRETKEYBYTES <= SecretBuffer::Capacity);
    if (!sk.data() || sodium_init() < 0 || (create && !makePrivate(root))) return false;
    const QString name = root + "/signing-key";
    bool missing = false;
    Fd fd(-1);
    const auto size = openPrivate(name, fd, &missing);
    if (!missing)
        return size == crypto_sign_SECRETKEYBYTES && ::read(fd.n, sk.data(), size_t(size)) == size;
    if (!create) return false;
    QByteArray pk(crypto_sign_PUBLICKEYBYTES, Qt::Uninitialized);
    return !crypto_sign_keypair(raw(pk), raw(sk))
        && publishFile(name, QByteArrayView(sk.data(), crypto_sign_SECRETKEYBYTES));
}
QByteArray publicPart(const SecretBuffer &sk) {
    QByteArray pk(crypto_sign_PUBLICKEYBYTES, Qt::Uninitialized);
    if (crypto_sign_ed25519_sk_to_pk(raw(pk), raw(sk))) return {};
    return pk;
}
QByteArray sign(const Version &v, const SecretBuffer &sk) {
    QJsonObject obj{{"id",v.id},{"vault",v.key},{"tree",hex(v.hash)},{"receipt",hex(v.receipt)},
                    {"origin",hex(v.origin)},{"stores",hex(v.stores)},{"bytes",QString::number(v.bytes)},
                    {"recipient",hex(v.recipient)},{"format","prokyon-vault-snapshot-1"}};
    const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    QByteArray signature(crypto_sign_BYTES, Qt::Uninitialized);
    if (crypto_sign_detached(raw(signature), nullptr, raw(bytes), bytes.size(), raw(sk))) return {};
    return signature + bytes;
}
Version inspectVersion(const QString &path, const QByteArray &pin, const QString &mount) {
    const auto name = QFileInfo(path).fileName();
    if (!versionId.match(name).hasMatch() || pin.size() != crypto_sign_PUBLICKEYBYTES || mount.isEmpty()) return {};
    const Fd dir(openDir(path));
    if (!trusted(dir.n, true) || Storage::identity(dir.n) != mount) return {};
    for (int i=1; i<=9; ++i) {
        const auto packet = readPrivate(path + "/record-" + QString::number(i));
        if (packet.size() <= crypto_sign_BYTES) continue;
        const auto bytes = packet.mid(crypto_sign_BYTES);
        if (crypto_sign_verify_detached(raw(packet), raw(bytes), bytes.size(), raw(pin))) continue;
        const auto obj = QJsonDocument::fromJson(bytes).object();
        Version v;
        v.verifiedBy = pin;
        v.id = obj["id"].toString();
        v.path = path;
        v.mount = mount;
        v.key = obj["vault"].toString();
        v.origin = decode(obj["origin"].toString());
        v.stores = decode(obj["stores"].toString());
        bool validSize = false;
        v.bytes = obj["bytes"].toString().toULongLong(&validSize);
        v.hash = decode(obj["tree"].toString());
        v.recipient = decode(obj["recipient"].toString());
        v.receipt = decode(obj["receipt"].toString());
        if (v.id != name || obj["format"] != "prokyon-vault-snapshot-1" || !digest(v.key)
            || !validSize || !v.bytes || v.origin.isEmpty() || v.stores.isEmpty() != v.recipient.isEmpty()
            || v.hash.isEmpty() || v.recipient.isEmpty() != v.receipt.isEmpty()
            || hex(v.recipient) != obj["recipient"].toString() || hex(v.receipt) != obj["receipt"].toString()) return {};
        return v;
    }
    return {};
}

// A private directory is made visible by a single no-replace rename. Never
// remove a published version or recursively delete a path supplied by a user.
class Stage {
public:
    Stage(const QString &parent, const QString &mount)
        : base(parent), name(".pending-" + uuid()), dir(openDir(parent)) {
        if (!trusted(dir.n, false) || mount.isEmpty() || Storage::identity(dir.n) != mount
            || ::mkdirat(dir.n, name.toLatin1().constData(), 0700)) return;
        const Fd stage(openDir(path()));
        if (!trusted(stage.n, true) || ::fstat(stage.n, &id)) return;
        location = {path(), mount, id.st_ino, id.st_dev};
    }
    QString path() const { return base + '/' + name; }
    bool valid() const { return location.inode && location.current(); }
    bool publish(const QString &finalName) {
        struct stat check{};
        if (!valid() || ::fstatat(dir.n, name.toLatin1().constData(), &check, AT_SYMLINK_NOFOLLOW)
            || check.st_ino != id.st_ino || check.st_dev != id.st_dev) return false;
        const Fd stage(openDir(path()));
        if (!location.matches(stage.n) || ::fsync(stage.n)) return false;
        return !::renameat2(dir.n, name.toLatin1().constData(), dir.n,
                            QFile::encodeName(finalName).constData(), RENAME_NOREPLACE) && !::fsync(dir.n);
    }
private:
    QString base, name;
    Fd dir;
    struct stat id{};
    Location location;
};
} // namespace

RecoveryStore::RecoveryStore(const QString &home) : m_root(home + "/.prokyon-recovery") {}

QByteArray RecoveryStore::signer(bool create) const {
    SecretBuffer sk;
    if (!loadSigningSecret(m_root, create, sk)) return {};
    return publicPart(sk);
}

RecoveryStore::Policy RecoveryStore::policy(const Location &source, const QString &key) const {
    Policy p;
    if (!digest(key)) return p;
    bool missing = false;
    const auto bytes = readPrivate(policyPath(m_root, source, key), &missing);
    if (missing) return p;
    p.configured = true;
    const auto obj = QJsonDocument::fromJson(bytes).object();
    p.guard = obj["guard"].toBool();
    p.automatic = obj["auto"].toBool();
    p.recipient = decode(obj["recipient"].toString());
    p.target = decode(obj["target"].toString());
    const bool pending = obj.contains("pendingTree");
    if (pending) p.pendingTree = decode(obj["pendingTree"].toString());
    p.valid = obj.size() == (pending ? 6 : 5) && (!pending || (!p.pendingTree.isEmpty() && !p.recipient.isEmpty()))
        && obj["vault"] == key && obj["guard"].isBool() && obj["auto"].isBool()
        && obj["recipient"].isString() && hex(p.recipient) == obj["recipient"].toString()
        && obj["target"].isString() && hex(p.target) == obj["target"].toString();
    // Never act on partially parsed settings. The vault can still be opened
    // with its original passphrase to retrieve files.
    if (!p.valid) {
        p = Policy{};
        p.valid = false;
    }
    return p;
}

bool RecoveryStore::configure(const Location &source, const QString &key, const Policy &settings) const {
    if (!settings.valid || !digest(key) || !source.current() || VaultCatalog::keyFor(source) != key
        || (!settings.pendingTree.isEmpty() && (settings.pendingTree.size()!=32 || settings.recipient.isEmpty()))
        || (!settings.recipient.isEmpty() && settings.recipient.size() != 32)
        || (!settings.target.isEmpty() && settings.target.size() != 32) || signer(true).isEmpty()) return false;
    QJsonObject obj{{"vault",key},{"guard",settings.guard},{"auto",settings.automatic},
                          {"recipient",hex(settings.recipient)},{"target",hex(settings.target)}};
    if (!settings.pendingTree.isEmpty()) obj.insert("pendingTree",hex(settings.pendingTree));
    return publishFile(policyPath(m_root, source, key), QJsonDocument(obj).toJson(QJsonDocument::Compact), true);
}

bool RecoveryStore::reconnect(const QString &previous, const Location &source, const QString &key,
                              const Policy &approved) const {
    // A restored copy can share the vault ID. Move a plan only after an
    // explicit choice, never from a live folder or onto an existing plan.
    if (!digest(key) || !approved.valid || !approved.configured || previous == source.root
        || !source.current() || Storage::inspect(source) != Storage::State::Ready
        || VaultCatalog::keyFor(source) != key) return false;
    const Location old{previous,{}};
    const auto p = policy(old,key);
    if (!p.valid || !p.configured || p.guard != approved.guard || p.automatic != approved.automatic
        || p.target != approved.target || p.recipient != approved.recipient || p.pendingTree != approved.pendingTree)
        return false;
    const Fd dir(openDir(m_root));
    if (!trusted(dir.n,true)) return false;
    const auto from = "policy-" + originId(old,key).toHex();
    const auto to = "policy-" + originId(source,key).toHex();
    struct stat st{};
    if (::lstat(QFile::encodeName(previous),&st) == 0 || errno != ENOENT) return false;
    return !::renameat2(dir.n,from.constData(),dir.n,to.constData(),RENAME_NOREPLACE) && !::fsync(dir.n);
}

QString RecoveryStore::exportVerification(const Location &folder) const {
    if (!safeFolder(folder)) return {};
    const auto pin = signer(true);
    if (pin.isEmpty()) return {};
    const auto file = QByteArray("PRKYPUB1") + pin;
    const QString dest = folder.root + "/Verify-" + uuid() + ".prokyon-key";
    return publishFile(dest,file) && folder.current() && readPrivate(dest) == file ? dest : QString{};
}

QString RecoveryStore::makeKit(const Location &folder, QByteArray &recipient) const {
    recipient.clear();
    if (!safeFolder(folder)) return {};
    const auto pin = signer(true);
    if (pin.isEmpty()) return {};
    QByteArray pk(crypto_box_PUBLICKEYBYTES, Qt::Uninitialized);
    QByteArray file("PRKYKEY1", 8);
    file.append(pin);
    file.resize(40 + crypto_box_SECRETKEYBYTES);
    const auto clear = qScopeGuard([&] { wipe(file); });
    if (crypto_box_keypair(raw(pk), raw(file) + 40)) return {};
    const QString dest = folder.root + "/Recovery-" + uuid() + ".prokyon-key";
    if (!folder.current() || !publishFile(dest, file) || !folder.current()) return {};
    auto check = readPrivate(dest);
    const auto cleanCheck = qScopeGuard([&] { wipe(check); });
    if (check.size() != file.size() || sodium_memcmp(file.constData(), check.constData(), file.size())) return {};
    recipient = pk;
    return dest;
}

QVariantMap RecoveryStore::Version::display() const {
    const auto stamp = QDateTime::fromString(id.mid(3, 20), stampFormat);
    const auto utc = QDateTime(stamp.date(), stamp.time(), QTimeZone::UTC);
    return {{"id", id}, {"when", utc.toLocalTime().toString("yyyy-MM-dd  HH:mm:ss")},
            {"external", external}, {"ninefold", !recipient.isEmpty()}, {"vault",key.left(10)}};
}

QList<Version> RecoveryStore::history(const QString &key, const Location &drive) const {
    QList<Version> result;
    const auto pin = signer();
    if (pin.isEmpty()) return result;
    const bool external = !drive.root.isEmpty();
    if (external && !drive.current()) return result;
    const auto folder = external ? BackupDevice::folder(drive) : m_root;
    const Fd dir(openDir(folder));
    if (!trusted(dir.n, true)) return result;
    const auto mount = Storage::identity(dir.n);
    if (mount.isEmpty() || (external && drive.mountId != mount)) return result;
    const auto names = QDir(folder).entryList({"v1-*"}, QDir::Dirs | QDir::NoSymLinks,
                                              QDir::Name | QDir::Reversed);
    for (const auto &name : names) {
        auto v = inspectVersion(folder + '/' + name, pin, mount);
        if (v.id.isEmpty() || (!key.isEmpty() && v.key != key)) continue;
        v.external = external;
        result.append(v);
    }
    return result;
}

Result RecoveryStore::save(const Location &source, const QString &key, const Policy &settings,
                           const Location &drive, bool force, const QByteArray &expectedTree) const {
    if (!settings.valid || !digest(key) || Storage::inspect(source) != Storage::State::Ready
        || VaultCatalog::keyFor(source) != key) return Result::Invalid;
    const bool external = !drive.root.isEmpty();
    const auto current = [&] {
        return source.current() && VaultCatalog::keyFor(source) == key
            && (!external || (drive.mountId != source.mountId && BackupDevice::matches(drive, settings.target)));
    };
    if (!current()) return Result::Changed;
    SecretBuffer sk;
    if (!loadSigningSecret(m_root, true, sk)) return Result::Key;
    const auto base = external ? BackupDevice::folder(drive) : m_root;
    const auto mount = external ? drive.mountId : Storage::identity(base);
    if (mount.isEmpty() || base == source.cipher() || base.startsWith(source.cipher() + '/')) return Result::Invalid;
    quint64 bytes = 0;
    const auto hash = vaultFingerprint(source.cipher(), source.mountId, &bytes);
    const auto origin = originId(source, key);
    if (hash.isEmpty() || (!expectedTree.isEmpty() && hash != expectedTree)) return Result::Changed;
    if (!force) {
        const auto versions = history(key, drive);
        for (const auto &v : versions) {
            if (v.origin != origin) continue;
            const auto payload = v.path + "/data";
            if (v.hash == hash && v.recipient == settings.recipient && VaultGuard::isProtected(v.path)) {
                const bool complete = v.recipient.isEmpty() ? vaultFingerprint(payload, mount) == hash
                                                            : storeDigest(payload, mount) == v.stores;
                if (complete && current()) return Result::Current;
            }
            break;
        }
    }
    const auto space = capacity(base, bytes, !settings.recipient.isEmpty());
    if (space != Result::Current) return space;
    Stage stage(base, mount);
    if (!current() || !stage.valid()) return Result::Changed;
    const auto payload = stage.path() + "/data";
    Version v;
    v.id = "v1-" + QDateTime::currentDateTimeUtc().toString(stampFormat) + '-' + uuid();
    v.key = key;
    v.hash = hash;
    v.bytes = bytes;
    v.origin = origin;
    v.recipient = settings.recipient;
    if (v.recipient.isEmpty()) {
        if (copyVault(source.cipher(), payload, source.mountId, mount) != CopyResult::Ok
            || vaultFingerprint(payload, mount) != hash) return Result::Io;
    } else {
        if (!makePrivate(payload) || Storage::identity(payload) != mount
            || !NineArchive::write(source.cipher(), payload, v.recipient, v.receipt)
            || v.receipt.size() != 32) return Result::Io;
        v.stores = storeDigest(payload, mount);
        if (v.stores.isEmpty()) return Result::Io;
    }
    if (!stage.valid() || !current() || vaultFingerprint(source.cipher(), source.mountId) != hash)
        return Result::Changed;
    const auto packet = sign(v, sk);
    const auto pub = publicPart(sk);
    if (packet.isEmpty() || pub.isEmpty() || crypto_sign_verify_detached(raw(packet),raw(packet)+crypto_sign_BYTES,
        packet.size()-crypto_sign_BYTES, raw(pub))) return Result::Key;
    // Replicate the signed receipt alongside the stores. Missing one file
    // should not make a recoverable Ninefold package unusable.
    for (int i=1; i <= (v.recipient.isEmpty() ? 1 : 9); ++i) {
        const auto record = stage.path() + "/record-" + QString::number(i);
        if (!publishFile(record, packet) || readPrivate(record) != packet) return Result::Io;
    }
    if (!stage.valid() || !VaultGuard::protect(stage.path()) || !VaultGuard::isProtected(stage.path()))
        return Result::Guard;
    if (!current() || !stage.publish(v.id)) return Result::Changed;
    const auto committed = inspectVersion(base + '/' + v.id, pub, mount);
    return current() && committed.id == v.id && committed.hash == hash ? Result::Saved : Result::Changed;
}

Result RecoveryStore::recover(const QString &package, const QString &keyFile, const Location &destination,
                              QString &restoredRoot, const QString &expectedId, NineArchive::Report *report,
                              const QByteArray &expectedSigner) const {
    if (report) *report = {};
    restoredRoot.clear();
    if (!safeFolder(destination) || sodium_init() < 0 || destination.root == package
        || destination.root.startsWith(package + '/')) return Result::Invalid;
    const QString mount = Storage::identity(package);
    QByteArray kit = keyFile.isEmpty() ? QByteArray{} : readPrivate(keyFile);
    const auto clear = qScopeGuard([&] { wipe(kit); });
    if (!keyFile.isEmpty() && (!keyFile.endsWith(".prokyon-key") || !((kit.size()==72 && kit.startsWith("PRKYKEY1"))
            || (kit.size()==40 && kit.startsWith("PRKYPUB1")))))
        return Result::Key;
    const auto pin = kit.isEmpty() ? signer() : kit.mid(8, 32);
    if (pin.isEmpty() || (!expectedId.isEmpty() && pin != (expectedSigner.isEmpty() ? signer() : expectedSigner)))
        return Result::Key;
    const auto v = inspectVersion(package, pin, mount);
    if (v.id.isEmpty() || (!expectedId.isEmpty() && v.id != expectedId)) return Result::Damaged;
    const auto payload = package + "/data";
    if (Storage::identity(payload) != mount) return Result::Changed;
    if (!v.recipient.isEmpty()) {
        QByteArray recipient(crypto_box_PUBLICKEYBYTES, Qt::Uninitialized);
        if (kit.size() != 72 || crypto_scalarmult_base(raw(recipient),raw(kit)+40) || recipient != v.recipient)
            return Result::Key;
    }
    const auto space = capacity(destination.root, v.bytes, false);
    if (space != Result::Current) return space;
    Stage stage(destination.root, destination.mountId);
    if (!stage.valid()) return Result::Changed;
    const auto restored = stage.path() + "/.prokyon-vault";
    if (v.recipient.isEmpty()) {
        if (copyVault(payload, restored, mount, destination.mountId) != CopyResult::Ok) return Result::Io;
    } else {
        if (!makePrivate(restored)) return Result::Io;
        auto secret = QByteArray::fromRawData(kit.constData() + 40, 32);
        if (!NineArchive::restore(payload, restored, secret, v.receipt, report)) return Result::Damaged;
    }
    const Location staged{stage.path(), destination.mountId};
    if (!stage.valid() || Storage::identity(package) != mount || !destination.current()
        || Storage::inspect(staged) != Storage::State::Ready || VaultCatalog::keyFor(staged) != v.key
        || vaultFingerprint(restored, destination.mountId) != v.hash) return Result::Damaged;
    const auto name = "Prokyon restored " + v.id.mid(3,20) + '-' + uuid().left(8);
    if (!stage.publish(name) || !destination.current()) return Result::Io;
    restoredRoot = destination.root + '/' + name;
    return Result::Saved;
}
