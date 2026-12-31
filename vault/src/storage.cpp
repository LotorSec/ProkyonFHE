#include "storage.h"
#include "vaultguard.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Storage {
namespace {
constexpr char Folder[] = ".prokyon-vault";
constexpr char Tag[] = "ProkyonPersonal";

struct Fd {
    int value;
    explicit Fd(int fd) : value(fd) {}
    ~Fd() { if (value >= 0) ::close(value); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
};
int openDir(const QString &path) {
    open_how how{};
    how.flags = O_CLOEXEC | O_DIRECTORY | O_PATH;
    how.resolve = RESOLVE_NO_SYMLINKS;
    return int(::syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(path).constData(), &how, sizeof(how)));
}
QString mountIdFor(int fd) {
    if (fd < 0)
        return {};
    struct statx info {};
    const int flags = AT_EMPTY_PATH | AT_STATX_DONT_SYNC;
#ifdef STATX_MNT_ID_UNIQUE
    if (::statx(fd, "", flags, STATX_MNT_ID_UNIQUE, &info) == 0 && (info.stx_mask & STATX_MNT_ID_UNIQUE))
        return QString::number(info.stx_mnt_id);
#endif
    if (::statx(fd, "", flags, STATX_MNT_ID, &info) == 0 && (info.stx_mask & STATX_MNT_ID))
        return QString::number(info.stx_mnt_id);
    return {};
}
bool verifyFile(const QString &name, const QByteArray &expected) {
    QFile file(name);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return QFileInfo(name).isExecutable() && file.open(QIODevice::ReadOnly) && hash.addData(&file)
           && hash.result().toHex() == expected;
}
// Wipe only buffers we own. Implicitly shared Qt copies, other processes
// and the operating system are outside this best-effort cleanup.
void wipeOwned(QByteArray &bytes) {
    if (!bytes.isEmpty() && bytes.isDetached())
        ::explicit_bzero(bytes.data(), size_t(bytes.size()));
}
// Both writes fit in an empty Linux pipe. Keep the secret out of the
// QProcess write queue and avoid copying it to append a newline.
int passwordPipe(QByteArrayView pw) {
    int pipefd[2];
    if (pw.isEmpty() || pw.size() > 255 || ::pipe2(pipefd, O_CLOEXEC)) return -1;
    Fd reader(pipefd[0]), writer(pipefd[1]);
    if (::write(writer.value, pw.data(), size_t(pw.size())) != pw.size()
        || ::write(writer.value, "\n", 1) != 1) return -1;
    return ::fcntl(reader.value, F_DUPFD_CLOEXEC, 3);
}

// Only called off the GUI thread. gocryptfs reads one line from a pipe and
// its daemon inherits /dev/null. Never capture the init output or log secrets.
bool run(const QString &program, const QStringList &args, QByteArray input = {},
         int directory = -1, QByteArray *output = nullptr) {
    QProcess child;
    child.setProgram(program);
    child.setArguments(args);
    QProcessEnvironment env;
    env.insert("PATH", "/usr/bin");
    env.insert("LANG", "C.UTF-8");
    child.setProcessEnvironment(env);
    // Qt applies this after the child modifier has consumed the directory
    // and passphrase descriptors. Only standard streams survive exec.
    QProcess::UnixProcessParameters params;
    params.flags = QProcess::UnixProcessFlag::CloseFileDescriptors | QProcess::UnixProcessFlag::DisableCoreDumps;
    child.setUnixProcessParameters(params);
    child.setStandardErrorFile(QProcess::nullDevice());
    if (!output)
        child.setStandardOutputFile(QProcess::nullDevice());
    const auto wipe = qScopeGuard([&] { wipeOwned(input); });
    Fd pass(directory >= 0 ? passwordPipe(input) : -1);
    if (directory >= 0) {
        if (pass.value < 0) return false;
        wipeOwned(input);
        child.setStandardInputFile(QProcess::nullDevice());
        child.setChildProcessModifier([&child, directory, fd=pass.value] {
            if (::dup2(fd, STDIN_FILENO) < 0)
                child.failChildProcessModifier("dup2", errno);
            if (::fchdir(directory) != 0)
                child.failChildProcessModifier("fchdir", errno);
        });
    }
    child.start();
    const bool sent = child.waitForStarted(5000)
        && (directory >= 0 || child.write(input.constData(), input.size()) == input.size());
    if (directory < 0) child.closeWriteChannel();
    if (!sent || !child.waitForFinished(60000) || child.exitStatus() != QProcess::NormalExit
        || child.exitCode() != 0)
        return false;
    if (output)
        *output = child.readAllStandardOutput();
    return true;
}
bool checkRuntime(const QString &path) {
    struct stat st {};
    const auto name = QFile::encodeName(path);
    return path.startsWith('/') && !path.contains('\n') && QFileInfo(path).canonicalFilePath() == path
           && ::lstat(name, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid()
           && !(st.st_mode & 0077);
}
QString nonce() { return QUuid::createUuid().toString(QUuid::Id128); }
} // namespace

Tools Tools::local() {
    if (QCoreApplication::applicationDirPath() == QStringLiteral(PROKYON_BUILD_DIR))
        return {ENGINE_PATH, WORKER_PATH, qEnvironmentVariable("XDG_RUNTIME_DIR")};
    const auto lib = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../lib/prokyon-personal");
    return {lib + "/gocryptfs", lib + "/circuits", qEnvironmentVariable("XDG_RUNTIME_DIR")};
}
QString identity(int fd) { return mountIdFor(fd); }
QString identity(const QString &root) {
    Fd dir(openDir(root));
    return mountIdFor(dir.value);
}
bool Location::matches(int fd) const {
    struct stat st{};
    return !mountId.isEmpty() && mountIdFor(fd) == mountId
           && (!inode || (!::fstat(fd, &st) && st.st_ino == inode && (!device || st.st_dev == device)));
}
bool Location::current() const {
    if (!root.startsWith('/') || root == "/" || root.contains(QChar::Null)
        || QDir::cleanPath(root) != root || QFile::decodeName(QFile::encodeName(root)) != root)
        return false;
    Fd dir(openDir(root));
    return matches(dir.value);
}

bool available(const Tools &tools) {
    return checkRuntime(tools.runtime) && verifyFile(tools.engine, ENGINE_SHA256)
           && QFileInfo("/usr/bin/fusermount3").isExecutable()
           && ::access("/dev/fuse", R_OK | W_OK) == 0;
}

QString fileHelper() {
#ifdef FILE_HELPER_PATH
    const auto dir = QCoreApplication::applicationDirPath();
    const auto path = dir == QStringLiteral(PROKYON_BUILD_DIR) ? QStringLiteral(FILE_HELPER_PATH)
        : QDir::cleanPath(dir + "/../lib/prokyon-personal/age-file");
    if (!QFileInfo(path).isSymLink() && verifyFile(path, FILE_HELPER_SHA256)) return path;
#endif
    return {};
}

namespace {
Cipher configuredCipher(int directory, bool creating = false) {
    Fd file(::openat(directory, "gocryptfs.conf", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    struct stat st {};
    if (file.value < 0 || ::fstat(file.value, &st) || !S_ISREG(st.st_mode)
        || st.st_size <= 0 || st.st_size > 65536)
        return Cipher::Invalid;
    QFile config;
    if (!config.open(file.value, QIODevice::ReadOnly))
        return Cipher::Invalid;
    const auto raw = config.read(65537);
    if (raw.size() != st.st_size || config.error() != QFile::NoError)
        return Cipher::Invalid;
    const auto fields = QJsonDocument::fromJson(raw).object();
    const auto flags = fields["FeatureFlags"].toArray();
    const auto kdf = fields["ScryptObject"].toObject();
    const auto cost = kdf["N"].toInt();
    auto encodedBytes = [](const QJsonValue &value, int length) {
        const auto encoded = value.toString().toLatin1();
        const auto decoded = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
        return decoded.size() == length && decoded.toBase64() == encoded;
    };
    if (fields["Version"].toInt() != 2 || !encodedBytes(fields["EncryptedKey"], 64)
        || !encodedBytes(kdf["Salt"], 32) || (cost != 131072 && (creating || cost != 65536))
        || kdf["R"].toInt() != 8 || kdf["P"].toInt() != 1 || kdf["KeyLen"].toInt() != 32
        || fields.contains("FIDO2") || (fields.contains("LongNameMax") && fields["LongNameMax"].toInt(-1) != 0))
        return Cipher::Invalid;

    // Exactly one content cipher. Counting only recognised flags also
    // rejects duplicates, unsupported modes and non-string values.
    const bool aes = flags.contains("GCMIV128");
    const bool xchacha = flags.contains("XChaCha20Poly1305");
    const int optional = int(flags.contains("Raw64")) + int(flags.contains("LongNames"));
    if (aes == xchacha || !flags.contains("EMENames") || !flags.contains("DirIV")
        || !flags.contains("HKDF") || flags.size() != 4 + optional)
        return Cipher::Invalid;
    // Keep the Linux AES reader compatible with older name encodings.
    if ((creating || xchacha) && optional != 2)
        return Cipher::Invalid;
    return aes ? Cipher::Aes256Gcm : Cipher::XChaCha20Poly1305;
}
} // namespace

Cipher cipherProfile(const QString &cipherDirectory) {
    Fd root(openDir(cipherDirectory));
    return configuredCipher(root.value);
}

QString cipherName(Cipher cipher) {
    switch (cipher) {
    case Cipher::Aes256Gcm: return QStringLiteral("AES-256-GCM");
    case Cipher::XChaCha20Poly1305: return QStringLiteral("XChaCha20-Poly1305");
    default: return {};
    }
}

bool validConfig(const QString &cipher) { return cipherProfile(cipher) != Cipher::Invalid; }

State inspect(const Location &location) {
    if (!location.current())
        return State::Invalid;
    const QString path = location.cipher();
    struct stat st {};
    if (::lstat(QFile::encodeName(path), &st))
        return errno == ENOENT ? State::Missing : State::Invalid;
    if (!S_ISDIR(st.st_mode) || identity(path) != location.mountId)
        return State::Invalid;
    for (const auto name : {"/gocryptfs.conf", "/gocryptfs.diriv"}) {
        if (::lstat(QFile::encodeName(path + name), &st) || !S_ISREG(st.st_mode) || st.st_size <= 0)
            return State::Invalid;
    }
    return validConfig(path) ? State::Ready : State::Invalid;
}

View view(const Tools &tools) {
    QFile file("/proc/self/mountinfo");
    if (!file.open(QIODevice::ReadOnly) || !checkRuntime(tools.runtime))
        return {false, {}};
    QString result;
    const auto table = file.readAll();
    if (table.isEmpty() || file.error() != QFile::NoError)
        return {false, {}};
    for (const auto &line : table.split('\n')) {
        const auto fields = line.split(' ');
        if (fields.size() < 10)
            continue;
        QByteArray name = fields[4];
        name.replace("\\040", " ").replace("\\011", "\t").replace("\\012", "\n").replace("\\134", "\\");
        const auto path = QFile::decodeName(name);
        if (!path.startsWith(tools.runtime + "/Prokyon-"))
            continue;
        const auto split = fields.indexOf("-", 6);
        if (split < 0 || split + 2 >= fields.size() || fields[split + 1] != "fuse.gocryptfs"
            || fields[split + 2] != Tag || !result.isEmpty() || QFileInfo(path).path() != tools.runtime)
            return {false, {}};
        result = path;
    }
    return {true, result};
}

bool validPassphrase(QByteArrayView pw, bool create) {
    if (pw.isEmpty() || pw.size() > 255 || pw.trimmed().isEmpty() || !pw.isValidUtf8()
        || pw.contains('\n') || pw.contains('\r') || pw.contains('\0')) return false;
    // Count Unicode scalar values in validated UTF-8 without decoding another secret.
    return !create || std::count_if(pw.begin(), pw.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; }) >= 15;
}

bool initialize(const Tools &tools, const Location &location, QByteArray password, Cipher cipher) {
    const auto wipe = qScopeGuard([&] { wipeOwned(password); });
    QStringList args{"-quiet", "-nosyslog", "-scryptn=17"};
    if (cipher == Cipher::XChaCha20Poly1305)
        args << "-xchacha";
    else if (cipher != Cipher::Aes256Gcm)
        return false;
    args << "-init" << "--" << ".";
    const auto v = view(tools);
    if (!v.known || v.open() || !available(tools) || !validPassphrase(password, true)
        || inspect(location) != State::Missing)
        return false;
    Fd parent(openDir(location.root));
    const auto staging = (".Prokyon-creating-" + nonce()).toUtf8();
    Fd syncParent(::openat(parent.value, ".", O_DIRECTORY | O_CLOEXEC | O_RDONLY));
    if (syncParent.value < 0 || !location.matches(parent.value) || ::mkdirat(parent.value, staging, 0700))
        return false;
    Fd dir(::openat(parent.value, staging, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY));
    if (dir.value < 0 || mountIdFor(dir.value) != location.mountId)
        return false;
    // A failed initialization leaves its private staging directory for inspection.
    // We never recursively remove or replace anything on a user's disk.
    if (!run(tools.engine, args, std::move(password), dir.value)
        || configuredCipher(dir.value, true) != cipher || !location.current())
        return false;
    for (const auto *name : {"gocryptfs.conf", "gocryptfs.diriv"}) {
        Fd metadata(::openat(dir.value, name, O_CLOEXEC | O_NOFOLLOW | O_RDONLY | O_NONBLOCK));
        struct stat info {};
        if (metadata.value < 0 || ::fstat(metadata.value, &info) || !S_ISREG(info.st_mode)
            || !info.st_size || (!::strcmp(name, "gocryptfs.diriv") && info.st_size != 16) || ::fsync(metadata.value))
            return false;
    }
    if (::fsync(dir.value) != 0)
        return false;
    return ::renameat2(parent.value, staging, parent.value, Folder, RENAME_NOREPLACE) == 0
           && ::fsync(syncParent.value) == 0 && inspect(location) == State::Ready
           && cipherProfile(location.cipher()) == cipher;
}

bool unlock(const Tools &tools, const Location &location, QByteArray password, bool guarded, bool *writeIssue) {
    if (writeIssue) *writeIssue = false;
    const auto wipe = qScopeGuard([&] { wipeOwned(password); });
    const auto v = view(tools);
    if (!v.known || v.open() || !available(tools) || !validPassphrase(password, false)
        || inspect(location) != State::Ready)
        return false;
    Fd parent(openDir(location.root));
    if (!location.matches(parent.value)) return false;
    Fd dir(::openat(parent.value, Folder, O_CLOEXEC | O_NOFOLLOW | O_DIRECTORY | O_PATH));
    if (mountIdFor(dir.value) != location.mountId)
        return false;
    const QString path = tools.runtime + "/Prokyon-" + nonce();
    const auto encoded = QFile::encodeName(path);
    if (::mkdir(encoded, 0700))
        return false;
    const auto removeEmpty = qScopeGuard([&] { ::rmdir(encoded); });
    Fd under(::open(encoded, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY));
    if (under.value < 0)
        return false;
    const bool mounted = run(tools.engine, {"-quiet", "-nosyslog", "-idle=15m", "-noexec", "-nosuid",
        "-nodev", "-fsname", Tag, "--", ".", path}, std::move(password), dir.value);
    // A stale path must never accept plaintext after the FUSE view disappears.
    const bool protectedPath = ::fchmod(under.value, 0500) == 0;
    if (!mounted || !protectedPath || !location.current() || view(tools).path != path) {
        if (view(tools).path == path)
            lock(tools);
        return false;
    }
    // gocryptfs has authenticated the passphrase and reported the correct
    // mount. Never clear read-only modes just to try a password.
    if (!guarded && writeIssue && ::faccessat(dir.value, "", W_OK, AT_EMPTY_PATH | AT_EACCESS))
        *writeIssue = true;
    if (guarded && !VaultGuard::allowWrites(location.cipher())) {
        // A later change in media support must not strand the owner or
        // count a correct passphrase as a failure. Keep the authenticated
        // view for recovery only when the caller can display the warning.
        if (writeIssue && view(tools).path == path && location.current()) {
            *writeIssue = true;
            return true;
        }
        if (view(tools).path == path && lock(tools)) (void)VaultGuard::protect(location.cipher());
        return false;
    }
    return true;
}

bool lock(const Tools &tools) {
    const View before = view(tools);
    if (!before.open())
        return before.known;
    run("/usr/bin/fusermount3", {"-u", "--", before.path});
    const View after = view(tools);
    if (!after.known || after.open())
        return false;
    ::rmdir(QFile::encodeName(before.path));
    return true;
}

bool sample(const Tools &tools) {
    if (!verifyFile(tools.worker, WORKER_SHA256))
        return false;
    // Match the native PFC1 framing. Each synthetic row computes quantity × price.
    const QByteArray plan("PFC1 bgv 4096 2 3 1\ni 0 0\ni 1 0\n* 0 1\n2");
    QByteArray input, result;
    QDataStream out(&input, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint32(plan.size());
    out.writeRawData(plan.constData(), plan.size());
    for (int i = 0; i < 4096; ++i)
        out << double(i % 31) << double(1 + i % 113);
    if (!run(tools.worker, {}, std::move(input), -1, &result) || result.size() != 4096 * 8)
        return false;
    QDataStream values(result);
    values.setByteOrder(QDataStream::LittleEndian);
    for (int i = 0; i < 4096; ++i) {
        double actual = 0;
        values >> actual;
        if (actual != double((i % 31) * (1 + i % 113)))
            return false;
    }
    return values.status() == QDataStream::Ok;
}
} // namespace Storage
