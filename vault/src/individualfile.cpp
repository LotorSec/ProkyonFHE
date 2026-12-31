#include "individualfile.h"
#include "importfile.h"
#include "vaultwrite.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace IndividualFile {
bool TouchSequence::accept(QByteArrayView line) {
    if (pair) {
        if (!seal || !required) return false;
        static constexpr QByteArrayView steps[] = {
            "T main-register\n", "T main-protect\n", "T swap\n", "T spare-register\n",
            "T spare-protect\n", "T spare-verify\n", "T swap-back\n", "T main-verify\n"
        };
        const int index = step ? step - 3 : 0;
        if (index < 0 || index >= 8 || line != steps[index]) return false;
        step = 4 + index;
    } else if (!seal && !step && line == "T verified\n") step = 12;
    else if (line == "T register\n" && required && !step) step = 1;
    else if (line == "T protect\n" && required && step == 1) step = 2;
    else if (line == "T verify\n" && (seal ? required && step == 2 : !step)) step = 3;
    else return false;
    return true;
}

struct Receipt::Proof {
    QString path, output, vaultMountId;
    Storage::Location parent, target;
    struct stat source{}, sealed{};
    QByteArray plainHash, sealedHash;
    std::atomic_bool used{false};

    static Result publish(const QString &helper, QString path, QString output, const QString &vaultMountId,
                          bool seal, QByteArrayView password, const std::atomic_bool *cancel,
                          Receipt &receipt, const QString &expectedToken,
                          const Storage::Location &expectedDestination);
    Result recheck(bool remove, QString *recoveryPath) const;
};

namespace {
struct Fd {
    int fd;
    explicit Fd(int value = -1) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) ::close(fd); }
};

QByteArray descriptor(int fd) { return "/proc/self/fd/" + QByteArray::number(fd); }
bool cancelled(const std::atomic_bool *flag) { return flag && flag->load(); }

bool safePath(const QString &path) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    if (!path.startsWith('/') || path.size() < 2 || path != QDir::cleanPath(path)
        || !path.isValidUtf16() || path.contains(controls) || QFile::decodeName(QFile::encodeName(path)) != path)
        return false;
    const auto parts = path.split('/');
    return !parts.contains(".prokyon-vault") && !parts.contains(".prokyon-recovery")
        && !parts.contains("Prokyon Recovery") && !path.endsWith(".prokyon-key") && !parts.contains("gocryptfs.conf")
        && !parts.contains("gocryptfs.diriv");
}

bool sameFile(const struct stat &a, const struct stat &b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode && a.st_uid == b.st_uid
        && a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

bool unchanged(const struct stat &a, const struct stat &b) {
    return sameFile(a, b) && a.st_nlink == b.st_nlink
        && a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

// Storage::identity may use the unique mount ID. The older ID from the
// same pinned descriptor is the one recorded in /proc/self/mountinfo.
bool isGocryptfs(int fd) {
    struct statx info{};
    QFile table("/proc/self/mountinfo");
    if (::statx(fd, "", AT_EMPTY_PATH | AT_STATX_DONT_SYNC, STATX_MNT_ID, &info)
        || !(info.stx_mask & STATX_MNT_ID) || !table.open(QIODevice::ReadOnly))
        return false;
    const auto prefix = QByteArray::number(quint64(info.stx_mnt_id)) + ' ';
    for (const auto &line : table.readAll().split('\n'))
        if (line.startsWith(prefix)) return line.contains(" - fuse.gocryptfs ");
    return false;
}

enum class Place { Local, Vault, LocalOrVault };

struct Directory {
    Fd root;
    Storage::Location location;
    bool vault = false;

    bool open(const QString &path, Place place, const QString &vaultMountId) {
        if (!safePath(path) || ::getuid() != ::geteuid()) return false;
        // Reject cipher directories and backup trees even when the selected
        // leaf is several levels below the directory containing the config.
        const QString parent = QFileInfo(path).path();
        root.fd = ::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
        if (root.fd < 0) return false;
        for (const auto &part : parent.split('/', Qt::SkipEmptyParts)) {
            const int next = ::openat(root.fd, QFile::encodeName(part).constData(),
                                      O_PATH | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC);
            if (next < 0) return false;
            ::close(root.fd);
            root.fd = next;
            struct stat marker{};
            for (const auto *name : {"gocryptfs.conf", "gocryptfs.diriv"})
                if (!::fstatat(next, name, &marker, AT_SYMLINK_NOFOLLOW) || errno != ENOENT) return false;
        }
        const int readable = ::openat(root.fd, ".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        if (readable < 0) return false;
        ::close(root.fd);
        root.fd = readable;
        struct stat info{};
        struct statfs fs{};
        if (::fstat(root.fd, &info) || !info.st_ino || info.st_uid != ::getuid() || (info.st_mode & 0022)
            || ::fstatfs(root.fd, &fs)
            || fs.f_type == PROC_SUPER_MAGIC || fs.f_type == SYSFS_MAGIC)
            return false;
        location = {parent, Storage::identity(root.fd), info.st_ino, info.st_dev};
        vault = fs.f_type == FUSE_SUPER_MAGIC;
        if (vault) {
            if (place == Place::Local || vaultMountId.isEmpty() || location.mountId != vaultMountId
                || !isGocryptfs(root.fd)) return false;
        } else if (place == Place::Vault) {
            return false;
        }
        return location.current();
    }

    bool matches(const QByteArray &name, const struct stat &expected) const {
        struct stat current{};
        return !::fstatat(root.fd, name.constData(), &current, AT_SYMLINK_NOFOLLOW)
            && unchanged(expected, current);
    }

    bool sync() const {
        if (!::fsync(root.fd)) return true;
        // As with file imports, some FUSE versions lack directory fsync.
        return vault && (errno == EINVAL || errno == ENOSYS || errno == EOPNOTSUPP);
    }
};

Result writeFailure() {
    return errno == ENOSPC || errno == EDQUOT || errno == EFBIG ? Result::NoSpace : Result::Failed;
}

// Only an encrypted output in the pinned view may have a staging name.
// Local files, including every plaintext export, stay unnamed until verified.
struct Stage {
    const Directory &dir;
    Fd file;
    QByteArray temporary;

    explicit Stage(const Directory &directory) : dir(directory) {}
    ~Stage() {
        if (!temporary.isEmpty() && ours()) ::unlinkat(dir.root.fd, temporary.constData(), 0);
    }

    bool ours() const {
        struct stat pinned{}, entry{};
        return file.fd >= 0 && !::fstat(file.fd, &pinned)
            && !::fstatat(dir.root.fd, temporary.constData(), &entry, AT_SYMLINK_NOFOLLOW)
            && pinned.st_dev == entry.st_dev && pinned.st_ino == entry.st_ino;
    }

    bool create() {
        if (dir.vault) {
            temporary = ".prokyon-age-" + QUuid::createUuid().toByteArray(QUuid::Id128);
            file.fd = ::openat(dir.root.fd, temporary.constData(),
                               O_CREAT | O_EXCL | O_NOFOLLOW | O_RDWR | O_CLOEXEC, 0600);
        } else {
            file.fd = ::openat(dir.root.fd, ".", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
        }
        struct stat initial{};
        return file.fd >= 0 && !::fstat(file.fd, &initial) && S_ISREG(initial.st_mode)
            && !initial.st_size && initial.st_uid == ::getuid() && initial.st_nlink == (dir.vault ? 1u : 0u)
            && Storage::identity(file.fd) == dir.location.mountId && !::fchmod(file.fd, 0600);
    }

    Result publish(const QByteArray &name, const struct stat &staged, const std::atomic_bool *cancel) {
        const auto root = dir.root.fd;
        if (dir.vault && !dir.matches(temporary, staged)) return Result::Changed;
        if (cancelled(cancel)) return Result::Cancelled;
        if (dir.vault) {
            if (!::renameat2(root, temporary.constData(), root, name.constData(), RENAME_NOREPLACE)) {
                temporary.clear();
                return Result::Ok;
            }
            if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
                return errno == EEXIST || errno == ENOTEMPTY ? Result::Exists : Result::Failed;
            if (cancelled(cancel)) return Result::Cancelled;
        }
        // linkat creates an exclusive name also on older FUSE implementations
        // without renameat2. Link the pinned inode, never a replacement stage.
        if (::linkat(AT_FDCWD, descriptor(file.fd).constData(), root, name.constData(), AT_SYMLINK_FOLLOW))
            return errno == EEXIST ? Result::Exists : writeFailure();
        if (dir.vault) {
            if (!ours() || ::unlinkat(root, temporary.constData(), 0)) return Result::Failed;
            temporary.clear();
        }
        return Result::Ok;
    }
};

// Inspect the inode without opening a device or FIFO. Reopen through the
// pinned descriptor so a replacement cannot change what the helper reads.
struct Input {
    Fd handle;
    struct stat info{};

    bool open(const Directory &dir, const QByteArray &name) {
        open_how how{};
        how.flags = O_PATH | O_CLOEXEC;
        how.resolve = RESOLVE_BENEATH | RESOLVE_NO_XDEV | RESOLVE_NO_SYMLINKS;
        const Fd item(int(::syscall(SYS_openat2, dir.root.fd, name.constData(), &how, sizeof(how))));
        if (item.fd < 0 || ::fstat(item.fd, &info) || !S_ISREG(info.st_mode) || info.st_size < 0
            || info.st_nlink != 1 || info.st_uid != ::getuid() || (info.st_mode & 07022)
            || Storage::identity(item.fd) != dir.location.mountId)
            return false;
        handle.fd = ::open(descriptor(item.fd).constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        struct stat current{};
        return handle.fd >= 0 && !::fstat(handle.fd, &current)
            && unchanged(info, current) && dir.matches(name, info);
    }
};

QString tokenFor(const Directory &dir, const struct stat &info) {
    auto data = dir.location.mountId.toLatin1();
    for (const auto n : {quint64(dir.location.device), quint64(dir.location.inode), quint64(info.st_dev),
                         quint64(info.st_ino), quint64(info.st_size), quint64(info.st_mtim.tv_sec),
                         quint64(info.st_mtim.tv_nsec), quint64(info.st_ctim.tv_sec), quint64(info.st_ctim.tv_nsec)})
        data += ':' + QByteArray::number(n);
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

constexpr quint64 totalWork = 1'000'000;
constexpr quint64 helperWork = 800'000;
constexpr quint64 digestWork = (totalWork - helperWork) / 2;

bool awaitResume(StreamControl *control, const std::atomic_bool *cancel) {
    if (control && control->pause.load()) {
        control->paused = true;
        while (control->pause.load() && !cancelled(cancel)) QThread::msleep(40);
        control->paused = false;
    }
    return !cancelled(cancel);
}

template<typename Consume>
Result readChunks(int fd, off_t size, const std::atomic_bool *cancel, StreamControl *control,
                  quint64 start, quint64 work, Consume consume) {
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    const auto wipe = qScopeGuard([&] { ::explicit_bzero(buffer.data(), size_t(buffer.size())); });
    for (off_t offset = 0;;) {
        if (!awaitResume(control, cancel)) return Result::Cancelled;
        const auto length = offset == size ? 1 : qMin<off_t>(size - offset, buffer.size());
        const auto n = ::pread(fd, buffer.data(), size_t(length), offset);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return Result::Failed;
        if (!n && offset == size) break;
        if (!n || offset == size) return Result::Changed;
        const auto result = consume(QByteArrayView(buffer.constData(), n));
        if (result != Result::Ok) return result;
        offset += n;
        if (control) {
            // Scale only the progress display. File offsets remain exact even
            // when multiplying a byte count by work would overflow.
            const auto done = quint64(static_cast<long double>(offset) * work / size);
            control->done = qMin(start + done, totalWork - 1);
        }
    }
    if (control) control->done = qMin(start + work, totalWork - 1);
    return Result::Ok;
}

Result digest(int fd, off_t size, const std::atomic_bool *cancel, QByteArray &out,
              StreamControl *control = nullptr, quint64 start = 0, quint64 work = digestWork) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto result = readChunks(fd, size, cancel, control, start, work, [&](QByteArrayView bytes) {
        hash.addData(bytes);
        return Result::Ok;
    });
    if (result == Result::Ok) out = hash.result().toHex();
    return result;
}

struct PortableRuntime {
    QString python, script;

    bool available() const {
#if defined(PORTABLE_SHA256) && defined(STREAMING_SHA256) && defined(TOUCH_SHA256)
        const auto verified = [](const QString &path, const char *expected) {
            QFile source(path);
            const QFileInfo info(source);
            if (!info.isFile() || info.isSymLink() || info.size() > 1024 * 1024
                || !source.open(QIODevice::ReadOnly)) return false;
            const auto bytes = source.read(info.size() + 1);
            return bytes.size() == info.size() && source.error() == QFileDevice::NoError
                && QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() == expected;
        };
        return QFileInfo(python).isExecutable() && QFileInfo(python).isFile()
            && verified(script, PORTABLE_SHA256)
            && verified(QFileInfo(script).path() + "/streaming.py", STREAMING_SHA256)
            && verified(QFileInfo(script).path() + "/touch.py", TOUCH_SHA256);
#else
        return false;
#endif
    }
};

PortableRuntime runtime() {
#if defined(UNIFIED_PACKAGED)
    const auto base = QDir::cleanPath(QCoreApplication::applicationDirPath()
        + "/../opt/prokyon-pq/0.3.0/runtime/");
    return {base + "/bin/python3", base + "/lib/python3.14/site-packages/prokyon/portable.py"};
#elif defined(UNIFIED_PYTHON)
    return {QStringLiteral(UNIFIED_PYTHON), QDir::cleanPath(
        QFileInfo(QStringLiteral(UNIFIED_SCRIPT)).path() + "/../prokyon/portable.py")};
#else
    return {};
#endif
}

// Avoid Qt's queued stdin buffer. The bounded line fits in a new empty pipe.
int passwordPipe(QByteArrayView password, QByteArrayView recovery) {
    int ends[2];
    if (::pipe2(ends, O_CLOEXEC)) return -1;
    const Fd reader(ends[0]), writer(ends[1]);
    if (::write(writer.fd, password.data(), size_t(password.size())) != password.size()
        || ::write(writer.fd, "\n", 1) != 1) return -1;
    if (!recovery.isEmpty() && (::write(writer.fd, recovery.data(), size_t(recovery.size())) != recovery.size()
        || ::write(writer.fd, "\n", 1) != 1)) return -1;
    return ::fcntl(reader.fd, F_DUPFD_CLOEXEC, 7);
}

// Only the portable helper may send progress before the final hash pair.
// Parse one bounded line at a time so a long stream never accumulates a log.
struct HelperProgress {
    int phase = 0;
    quint64 done = 0;

    bool accept(const QByteArray &line, bool seal, StreamControl *control) {
        const auto fields = line.chopped(1).split(' ');
        if (fields.size() != 4 || fields[0] != "P" || fields[3] != QByteArray::number(totalWork))
            return false;
        const auto nextPhase = fields[1].toInt();
        const auto nextDone = fields[2].toULongLong();
        if (fields[1] != QByteArray::number(nextPhase) || fields[2] != QByteArray::number(nextDone)
            || (nextPhase != 1 && !(seal ? nextPhase >= 2 && nextPhase <= 4 : nextPhase == 5))
            || nextPhase < phase || nextDone < done || nextDone > helperWork) return false;
        phase = nextPhase;
        done = nextDone;
        if (control) {
            control->phase = phase;
            control->done = done;
        }
        return true;
    }
};

enum class ReadMode { Export, Snapshot, Recovery };
Result run(const QString &helper, bool seal, QByteArrayView password, int input, int output,
           const std::atomic_bool *cancel, QByteArray &response, int key = -1,
           int backup = -1, QByteArrayView recovery = {}, StreamControl *control = nullptr,
           ShareAction shareAction = ShareAction::None, bool requireTouch = false,
           bool verifiedPair = false, ReadMode mode = ReadMode::Export) {
    const bool portable = key >= 0 && shareAction == ShareAction::None;
    const Fd source(::fcntl(input, F_DUPFD_CLOEXEC, 7)), target(::fcntl(output, F_DUPFD_CLOEXEC, 7));
    const Fd pass(passwordPipe(password, recovery));
    const Fd primary(key >= 0 ? ::fcntl(key, F_DUPFD_CLOEXEC, 7) : -1);
    const Fd secondary(backup >= 0 ? ::fcntl(backup, F_DUPFD_CLOEXEC, 7) : -1);
    if (source.fd < 0 || target.fd < 0 || pass.fd < 0
        || (key >= 0 && primary.fd < 0) || (portable && seal && secondary.fd < 0)) return Result::Failed;
    // The GUI worker owns the scratch tree so cancellation can safely kill
    // the child even in the middle of a temporary PC1 database transaction.
    std::unique_ptr<QTemporaryDir> scratch;
    QProcess child;
    QProcessEnvironment env;
    if (portable) {
        scratch = std::make_unique<QTemporaryDir>();
        if (!scratch->isValid()) return Result::Failed;
        env.insert("TMPDIR", scratch->path());
    }
    env.insert("PATH", "/usr/bin");
    env.insert("LANG", "C.UTF-8");
    child.setProcessEnvironment(env);
    child.setWorkingDirectory("/");
    child.setStandardInputFile(QProcess::nullDevice());
    child.setStandardErrorFile(QProcess::nullDevice());
    QProcess::UnixProcessParameters params;
    params.flags = QProcess::UnixProcessFlag::CloseFileDescriptors | QProcess::UnixProcessFlag::DisableCoreDumps;
    params.lowestFileDescriptorToClose = key >= 0 ? (backup >= 0 ? 7 : 6) : 5;
    child.setUnixProcessParameters(params);
    child.setChildProcessModifier([&child, in=source.fd, out=target.fd, secret=pass.fd,
                                   owner=primary.fd, fallback=secondary.fd, parent=::getpid(), mode] {
        if (mode != ReadMode::Export) {
            const struct rlimit limit{snapshotLimit, snapshotLimit};
            if (::setrlimit(RLIMIT_FSIZE, &limit)) child.failChildProcessModifier("size", errno);
        }
        // A paused helper must not keep credentials or temporary files alive
        // if the GUI worker disappears. Check the race before prctl as well.
        if (owner >= 0 && (::prctl(PR_SET_PDEATHSIG, SIGKILL) || ::getppid() != parent))
            child.failChildProcessModifier("parent", ESRCH);
        if (::dup2(secret, STDIN_FILENO) < 0 || ::dup2(in, 3) < 0 || ::dup2(out, 4) < 0
            || (owner >= 0 && ::dup2(owner, 5) < 0) || (fallback >= 0 && ::dup2(fallback, 6) < 0))
            child.failChildProcessModifier("dup2", errno);
    });
    QString action;
    switch (shareAction) {
    case ShareAction::Send: action = "share"; break;
    case ShareAction::Receive: action = "receive"; break;
    case ShareAction::Generate: action = "identity"; break;
    case ShareAction::None: action = seal ? "seal" : "open"; break;
    }
    if (portable) {
        const auto pq = runtime();
        if (!pq.available()) return Result::Failed;
        if (verifiedPair && !requireTouch) return Result::Invalid;
        if (requireTouch) {
            if (!seal) return Result::Invalid;
            action = verifiedPair ? "seal-verified" : "seal-touch";
        } else if (mode == ReadMode::Recovery) action = "check-recovery";
        child.start(pq.python, {"-I", "-B", pq.script, action});
    } else {
        child.start(helper, {action});
    }
    const auto stop = qScopeGuard([&] {
        if (child.state() != QProcess::NotRunning) {
            child.kill();
            child.waitForFinished(5000);
        }
    });
    if (!child.waitForStarted(5000)) return Result::Failed;
    const Fd pid(portable && control && child.processId() > 0
        ? int(::syscall(SYS_pidfd_open, child.processId(), 0)) : -1);
    constexpr int idleLimit = 30 * 60 * 1000;
    QDeadlineTimer deadline(idleLimit);
    HelperProgress progress;
    TouchSequence sequence{seal, requireTouch, verifiedPair};
    response.clear();
    for (;;) {
        if (cancelled(cancel)) return Result::Cancelled;
        if (deadline.hasExpired()) return Result::Failed;
        while (child.canReadLine()) {
            const auto line = child.readLine(132);
            if (!response.isEmpty() || !line.endsWith('\n')) return Result::Failed;
            if (portable && line.startsWith("T ")) {
                if (!sequence.accept(line)) return Result::Failed;
                if (control) control->touch = sequence.step;
                deadline.setRemainingTime(60000);
            } else if (portable && line.startsWith("P ")) {
                if (control) control->touch = 0;
                if (line.size() > 32 || !progress.accept(line, seal, control)) return Result::Failed;
                deadline.setRemainingTime(idleLimit);
            } else {
                if (line.size() != 130) return Result::Failed;
                response = line;
            }
        }
        if (child.bytesAvailable() > 130 || (!response.isEmpty() && child.bytesAvailable()))
            return Result::Failed;
        if (child.state() == QProcess::NotRunning) break;
        // Key setup invokes time-limited subprocesses. Defer pausing until the
        // helper has entered its streaming phase, then signal only our pidfd.
        if (control && !control->touch.load() && control->pause.load() && progress.phase >= (seal ? 2 : 5)) {
            const auto remaining = deadline.remainingTime();
            if (pid.fd < 0) return Result::Failed;
            if (::syscall(SYS_pidfd_send_signal, pid.fd, SIGSTOP, nullptr, 0) == 0) {
                if (!awaitResume(control, cancel)) return Result::Cancelled;
                if (::syscall(SYS_pidfd_send_signal, pid.fd, SIGCONT, nullptr, 0) && errno != ESRCH)
                    return Result::Failed;
                deadline.setRemainingTime(remaining);
            } else if (errno != ESRCH) return Result::Failed;
        }
        child.waitForReadyRead(100);
    }
    if (cancelled(cancel)) return Result::Cancelled;
    if (child.exitStatus() != QProcess::NormalExit) return Result::Failed;
    if (portable && child.exitCode() == 5) return Result::TouchPolicy;
    if (portable && child.exitCode() == 4) return Result::TouchUnavailable;
    if (portable && child.exitCode() == 3) return Result::NoSpace;
    if (child.exitCode() == 2) return Result::Invalid;
    if (child.exitCode() || !sequence.complete() || child.bytesAvailable() || response.size() != 130) return Result::Failed;
    return Result::Ok;
}

bool identifyAt(const QString &source, Place place, const QString &vaultMountId, QString &token) {
    token.clear();
    Directory dir;
    Input input;
    if (!dir.open(source, place, vaultMountId) || !input.open(dir, QFile::encodeName(QFileInfo(source).fileName())))
        return false;
    token = tokenFor(dir, input.info);
    return true;
}
} // namespace

bool identify(const QString &source, QString &token) {
    return identifyAt(source, Place::Local, {}, token);
}

bool exportReady(const QString &output, const Storage::Location &destination) {
    Directory directory;
    if (!destination.inode || !directory.open(output, Place::Local, {}) || directory.location.root != destination.root
        || !destination.matches(directory.root.fd)) return false;
    Stage probe(directory);
    return probe.create() && destination.current();
}

Storage::Location shareDestination(const QString &path) {
    Directory dir;
    if (!dir.open(path + "/Prokyon-public.txt", Place::Local, {}) || dir.location.root != path)
        return {};
    Stage probe(dir);
    return probe.create() && dir.location.current() ? dir.location : Storage::Location{};
}

static bool recipientShape(QByteArrayView key) {
    // Reject multiple lines and non-native encodings before previewing the key.
    // age performs the actual encoding and checksum validation before use.
    if (!key.startsWith("age1") || key.size() < 62 || key.size() > 2048) return false;
    for (const char ch : key)
        if (!(ch >= 'a' && ch <= 'z') && !(ch >= '0' && ch <= '9')) return false;
    return true;
}

bool readRecipient(const QString &path, QByteArray &recipient) {
    recipient.clear();
    Directory dir;
    Input input;
    const auto name = QFile::encodeName(QFileInfo(path).fileName());
    if (!dir.open(path, Place::Local, {}) || !input.open(dir, name)
        || input.info.st_size < 62 || input.info.st_size > 2049) return false;
    QByteArray line(input.info.st_size, Qt::Uninitialized);
    const auto wipe = qScopeGuard([&] { ::explicit_bzero(line.data(), size_t(line.size())); });
    if (::pread(input.handle.fd, line.data(), size_t(line.size()), 0) != line.size()
        || !dir.matches(name, input.info) || !dir.location.current()) return false;
    auto key = QByteArrayView(line);
    if (key.endsWith('\n')) key.chop(1);
    if (!recipientShape(key)) return false;
    recipient = QByteArray(key.data(), key.size());
    return true;
}

Result processShare(const QString &helper, const ShareRequest &request, QByteArrayView password,
                    const std::atomic_bool *cancel, QString *publicFingerprint) {
    if (publicFingerprint) publicFingerprint->clear();
    if (cancelled(cancel)) return Result::Cancelled;
    const bool generate = request.action == ShareAction::Generate;
    const bool receive = request.action == ShareAction::Receive;
    const bool send = request.action == ShareAction::Send;
    if (!safePath(helper) || !safePath(request.output) || !request.destination.inode
        || QFileInfo(request.output).path() != request.destination.root
        || (generate && request.output != request.destination.root + "/Prokyon-private.identity")
        || (request.inVault && ((!send && !receive) || !request.listedFolder.inode || request.listedStamp.isEmpty()))
        || (send && (!recipientShape(request.recipient) || !password.isEmpty()
                     || !request.output.endsWith(".share.age")))
        || (receive && (!request.source.endsWith(".age") || !request.output.endsWith(".received")))
        || (!send && ((!generate && !receive) || !Storage::validPassphrase(password, generate))))
        return Result::Invalid;

    const auto leaf = [](const QString &path) { return QFile::encodeName(QFileInfo(path).fileName()); };
    const auto inputName = leaf(request.source), keyName = leaf(request.identity);
    const auto outputName = leaf(request.output), publicName = leaf(request.publicPath());
    Directory from, to, keys;
    Input input, credential;
    const auto sourcePlace = request.inVault ? Place::Vault : Place::Local;
    if (!to.open(request.output, Place::Local, {}) || !request.destination.matches(to.root.fd)
        || (!generate && (!from.open(request.source, sourcePlace, request.listedFolder.mountId)
                          || !input.open(from, inputName) || tokenFor(from, input.info) != request.token))
        || (request.listedFolder.inode && (!request.listedFolder.matches(from.root.fd)
            || request.listedFolder.root != from.location.root || listedFileStamp(input.info) != request.listedStamp))
        || (receive && (!keys.open(request.identity, Place::Local, {}) || !credential.open(keys, keyName)
                        || tokenFor(keys, credential.info) != request.identityToken)))
        return Result::Changed;
    const auto vacant = [&](const QByteArray &name) {
        struct stat st{};
        return ::fstatat(to.root.fd, name.constData(), &st, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
    };
    if (!vacant(outputName) || (generate && !vacant(publicName))) return Result::Exists;

    Stage output(to), pub(to);
    if (!output.create() || (generate && !pub.create())) return writeFailure();
    const int first = generate ? pub.file.fd : input.handle.fd;
    QByteArray response;
    auto result = run(helper, !receive, send ? QByteArrayView(request.recipient) : password,
                      first, output.file.fd, cancel, response, credential.handle.fd, -1, {}, nullptr, request.action);
    if (result != Result::Ok) return result;
    struct stat staged{}, publicStat{};
    const auto inspectStage = [](const Stage &stage, struct stat &st) {
        return !::fsync(stage.file.fd) && !::fstat(stage.file.fd, &st) && st.st_nlink == 0
            && (st.st_mode & 07777) == 0600 && st.st_uid == ::getuid() && st.st_size >= 0;
    };
    if (!inspectStage(output, staged) || (generate && !inspectStage(pub, publicStat))) return Result::Failed;
    QByteArray firstHash, outputHash;
    result = digest(first, generate ? publicStat.st_size : input.info.st_size, cancel, firstHash);
    if (result != Result::Ok) return result;
    result = digest(output.file.fd, staged.st_size, cancel, outputHash);
    if (result != Result::Ok) return result;
    if (response != (receive ? outputHash + ' ' + firstHash : firstHash + ' ' + outputHash) + '\n')
        return Result::Failed;

    const auto current = [&] {
        return to.location.current() && (generate || (from.location.current() && from.matches(inputName, input.info)))
            && (!receive || (keys.location.current() && keys.matches(keyName, credential.info)));
    };
    const auto publish = [&](Stage &stage, const QByteArray &name, struct stat &st) {
        struct stat now{};
        if (!current() || ::fstat(stage.file.fd, &now) || !unchanged(st, now)) return Result::Changed;
        auto saved = stage.publish(name, st, nullptr);
        if (saved != Result::Ok) return saved;
        if (::fsync(stage.file.fd) || !to.sync() || ::fstat(stage.file.fd, &now)) return writeFailure();
        if (!sameFile(st, now) || now.st_nlink != 1 || !to.matches(name, now)) return Result::Changed;
        st = now;
        return Result::Ok;
    };
    // Check cancellation before committing. Publish the encrypted identity
    // first so no public key can be sent before a verified private copy exists.
    if (cancelled(cancel)) return Result::Cancelled;
    result = publish(output, outputName, staged);
    if (result != Result::Ok) return result;
    if (generate) {
        if (!to.matches(outputName, staged)) return Result::Changed;
        result = publish(pub, publicName, publicStat);
        if (result != Result::Ok) return result;
    }
    if (!current() || !to.matches(outputName, staged)) return Result::Changed;
    if (generate && publicFingerprint) *publicFingerprint = QString::fromLatin1(firstHash);
    return Result::Ok;
}

bool portableAvailable() {
    return runtime().available();
}

struct PortableFile::Document {
    Input input;
    Storage::Location vault;
    QString path, token;
};

// An existing file is opened relative to its pinned parent. For a generated
// document, from pins only the output directory. Its input is always memory.
struct PortableSource {
    const PortableFile &request;
    const QByteArray name;
    Directory from, other;
    Input file;

    explicit PortableSource(const PortableFile &job)
        : request(job), name(QFile::encodeName(QFileInfo(job.source).fileName())) {}
    const Input &input() const { return request.document() ? request.m_document->input : file; }
    const Directory &destination() const { return other.root.fd < 0 ? from : other; }

    bool current() const {
        const auto &doc = request.m_document;
        if (!doc) return from.matches(name, file.info);
        struct stat now{};
        return request.source == doc->path && request.token == doc->token
            && from.location.root == doc->vault.root && doc->vault.matches(from.root.fd)
            && VaultWrite::isSealedDocument(doc->input.handle.fd)
            && !::fstat(doc->input.handle.fd, &now) && unchanged(doc->input.info, now);
    }

    static bool pinned(Directory &dir, const QString &path, Place place, const Storage::Location &expected) {
        return expected.inode && expected.device && dir.open(path, place, expected.mountId)
            && dir.location.root == expected.root && expected.matches(dir.root.fd);
    }

    bool open() {
        const auto empty = [](const Storage::Location &dir) {
            return dir.root.isEmpty() && dir.mountId.isEmpty() && !dir.inode && !dir.device;
        };
        if (request.document())
            return request.seal && !request.sourceInVault && empty(request.restoreFolder)
                && pinned(from, request.output(), Place::Vault, request.vaultFolder) && current();
        if (request.sourceInVault) {
            if (!pinned(from, request.source, Place::Vault, request.vaultFolder)) return false;
        } else if (!from.open(request.source, Place::Local, {})) return false;
        if (!file.open(from, name) || tokenFor(from, file.info) != request.token) return false;

        if (request.seal) {
            if (!empty(request.restoreFolder)) return false;
            return request.sourceInVault || empty(request.vaultFolder)
                || pinned(other, request.output(), Place::Vault, request.vaultFolder);
        }
        if (request.sourceInVault)
            return pinned(other, request.output(), Place::Local, request.restoreFolder);
        return empty(request.vaultFolder) && empty(request.restoreFolder);
    }
};

bool PortableFile::setDocument(const QString &name, const QString &type, const QString &text) {
    // A failed edit must never reuse an older snapshot or a filesystem input.
    m_document.reset();
    source.clear();
    token.clear();
    seal = true;
    sourceInVault = false;
    restoreFolder = {};
    if (!VaultWrite::validName(name)
        || QFile::encodeName(name + ".recovery.pqkey").size() > 255) return false;
    const auto path = vaultFolder.root + '/' + name;
    Directory directory;
    if (!PortableSource::pinned(directory, path + ".pqk", Place::Vault, vaultFolder)) return false;
    auto doc = std::make_shared<Document>();
    doc->input.handle.fd = VaultWrite::sealedDocument(name, type, text);
    if (doc->input.handle.fd < 0 || ::fstat(doc->input.handle.fd, &doc->input.info)) return false;
    doc->vault = vaultFolder;
    doc->path = path;
    doc->token = QUuid::createUuid().toString(QUuid::Id128);
    source = doc->path;
    token = doc->token;
    m_document = std::move(doc);
    return true;
}

qint64 PortableFile::sourceSize() const {
    return document() ? m_document->input.info.st_size : QFileInfo(source).size();
}

namespace {
// The helper requires every output to be unnamed. Only after both keys and
// the local archive have been verified may ciphertext enter a named stage.
Result copyArchive(const Stage &archive, const struct stat &verified, const QByteArray &expected,
                   Stage &copy, struct stat &staged, const std::atomic_bool *cancel, StreamControl *control) {
    if (!copy.create()) return writeFailure();
    constexpr auto work = digestWork / 2;
    auto result = readChunks(archive.file.fd, verified.st_size, cancel, control, helperWork + 2 * work, work,
                             [&](QByteArrayView bytes) {
        while (!bytes.isEmpty()) {
            const auto n = ::write(copy.file.fd, bytes.data(), size_t(bytes.size()));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return writeFailure();
            bytes = bytes.sliced(n);
        }
        return Result::Ok;
    });
    if (result != Result::Ok) return result;
    struct stat now{};
    if (::fstat(archive.file.fd, &now) || !unchanged(verified, now)) return Result::Changed;
    if (::fsync(copy.file.fd) || ::fstat(copy.file.fd, &staged)) return writeFailure();
    if (staged.st_size != verified.st_size || staged.st_nlink != 1
        || (staged.st_mode & 07777) != 0600 || staged.st_uid != ::getuid()) return Result::Changed;
    QByteArray hash;
    result = digest(copy.file.fd, staged.st_size, cancel, hash, control, helperWork + 3 * work, work);
    if (result != Result::Ok) return result;
    return hash == expected && copy.dir.matches(copy.temporary, staged) ? Result::Ok : Result::Changed;
}
} // namespace

Snapshot::~Snapshot() {
    if (fd >= 0) ::close(fd);
}

bool canReadPrivate(const PortableFile &r) {
    const bool pq = r.source.endsWith(".pqk");
    if (r.seal || r.document() || r.requireTouch || r.verifiedPair || r.token.isEmpty()
        || (!pq && (!r.source.endsWith(".age") || r.source.endsWith(".share.age")))
        || QFileInfo(r.source).fileName().size() <= 4) return false;
    QString token;
    if (r.sourceInVault) {
        if (!r.vaultFolder.current() || QFileInfo(r.source).path() != r.vaultFolder.root
            || !identifyVault(r.source, r.vaultFolder.mountId, token)) return false;
    } else if (!identify(r.source, token)) return false;
    if (r.token != token) return false;
    return !pq || (portableAvailable() && r.keyFolder.current() && r.keyFolder.inode
        && QFileInfo(r.keyPath).path() == r.keyFolder.root && r.keyPath.endsWith(".pqkey")
        && identify(r.keyPath, token) && token == r.keyToken);
}

Result readPrivate(const QString &helper, const PortableFile &r, QByteArrayView password,
                   bool recoveryOnly, const std::atomic_bool *cancel, StreamControl *control,
                   Snapshot &snapshot) {
    const bool pq = r.source.endsWith(".pqk");
    if (snapshot.fd >= 0 || (!pq && (recoveryOnly || !safePath(helper)))
        || !Storage::validPassphrase(password, false) || !canReadPrivate(r)) return Result::Invalid;
    if (cancelled(cancel)) return Result::Cancelled;
    const auto name = QFile::encodeName(QFileInfo(r.source).fileName());
    const auto keyName = QFile::encodeName(QFileInfo(r.keyPath).fileName());
    Directory from, keys;
    Input source, key;
    if (!from.open(r.source, r.sourceInVault ? Place::Vault : Place::Local, r.vaultFolder.mountId)
        || (r.sourceInVault && !r.vaultFolder.matches(from.root.fd))
        || !source.open(from, name) || tokenFor(from, source.info) != r.token) return Result::Changed;
    if (pq && (!keys.open(r.keyPath, Place::Local, {}) || !r.keyFolder.matches(keys.root.fd)
        || !key.open(keys, keyName) || tokenFor(keys, key.info) != r.keyToken)) return Result::Changed;

    const Fd memory(::memfd_create("prokyon-private", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (memory.fd < 0 || ::fchmod(memory.fd, 0600)) return Result::Failed;
    if (control) control->total = totalWork;
    QByteArray response;
    auto result = run(helper, false, password, source.handle.fd, memory.fd, cancel, response,
                      key.handle.fd, -1, {}, control, ShareAction::None, false, false,
                      recoveryOnly ? ReadMode::Recovery : ReadMode::Snapshot);
    struct stat out{};
    // A native age file just over the limit can fit the conservative
    // preflight bound. Only authenticated bytes reach this descriptor.
    if (!pq && result == Result::Failed && !::fstat(memory.fd, &out)
        && out.st_size == snapshotLimit) return Result::NoSpace;
    if (result != Result::Ok) return result;
    if (::fcntl(memory.fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL)
        || ::fstat(memory.fd, &out) || out.st_nlink || out.st_size < 0 || out.st_size > snapshotLimit)
        return Result::Failed;
    if (control) control->phase = 6;
    QByteArray cipher, plain;
    result = digest(source.handle.fd, source.info.st_size, cancel, cipher, control, helperWork);
    if (result != Result::Ok) return result;
    result = digest(memory.fd, out.st_size, cancel, plain, control, helperWork + digestWork);
    if (result != Result::Ok) return result;
    if (response != plain + ' ' + cipher + '\n') return Result::Failed;
    if (!from.location.current() || !from.matches(name, source.info)
        || (pq && (!keys.location.current() || !keys.matches(keyName, key.info)))) return Result::Changed;
    if (cancelled(cancel)) return Result::Cancelled;
    if (!recoveryOnly) {
        snapshot.fd = ::open(descriptor(memory.fd).constData(), O_RDONLY | O_CLOEXEC);
        if (snapshot.fd < 0) return Result::Failed;
        snapshot.size = out.st_size;
    }
    return Result::Ok;
}

QString PortableFile::output() const {
    if (document()) {
        if (!seal || sourceInVault || source != m_document->path || vaultFolder.root != m_document->vault.root)
            return {};
        return m_document->path + ".pqk";
    }
    const QFileInfo file(source);
    if (seal) {
        if (!vaultFolder.root.isEmpty()) return vaultFolder.root + '/' + file.fileName() + ".pqk";
        return sourceInVault ? QString{} : source + ".pqk";
    }
    if (sourceInVault && restoreFolder.root.isEmpty()) return {};
    return (sourceInVault ? restoreFolder.root : file.path()) + "/Restored " + file.fileName().chopped(4);
}

QString PortableFile::recoveryPath() const {
    return keyFolder.root + '/' + QFileInfo(source).fileName() + ".recovery.pqkey";
}

bool PortableFile::ready() const {
    const QFileInfo file(source);
    if (!portableAvailable() || token.isEmpty() || !safePath(output()) || !keyFolder.inode
        || !keyFolder.current() || QFileInfo(keyPath).path() != keyFolder.root
        || !keyPath.endsWith(".pqkey") || file.fileName().endsWith(".pqkey")
        || file.fileName().endsWith(".identity")) return false;
    PortableSource origin(*this);
    if (!origin.open()) return false;
    if (!seal) {
        QString current;
        return source.endsWith(".pqk") && file.fileName().size() > 4
            && (!sourceInVault || exportReady(output(), restoreFolder))
            && identify(keyPath, current) && current == keyToken;
    }
    const auto &parent = origin.from.location;
    return !source.endsWith(".pqk") && !source.endsWith(".age")
        && (parent.device != keyFolder.device || parent.inode != keyFolder.inode)
        && keyPath == keyFolder.root + '/' + file.fileName() + ".pqkey"
        && exportReady(keyPath, keyFolder) && safePath(recoveryPath());
}

Result processPortable(const PortableFile &request, QByteArrayView password,
                       QByteArrayView recovery, const std::atomic_bool *cancel, StreamControl *control,
                       QString *publishedStamp) {
    if (publishedStamp) publishedStamp->clear();
    const bool seal = request.seal;
    if (control) {
        control->phase = 0;
        control->touch = 0;
        control->done = 0;
        control->total = totalWork;
        control->paused = false;
    }
    if (cancelled(cancel)) return Result::Cancelled;
    if (!request.ready() || !Storage::validPassphrase(password, seal)
        || (seal ? (!Storage::validPassphrase(recovery, true) || recovery == password) : !recovery.isEmpty()))
        return Result::Invalid;
    const auto leaf = [](const QString &path) { return QFile::encodeName(QFileInfo(path).fileName()); };
    const auto outputName = leaf(request.output());
    const auto keyName = leaf(request.keyPath), backupName = leaf(request.recoveryPath());
    PortableSource origin(request);
    Directory keys;
    Input credential;
    if (!origin.open()
        || !keys.open(request.keyPath, Place::Local, {}) || !request.keyFolder.matches(keys.root.fd))
        return Result::Changed;
    const auto &from = origin.from;
    const auto &input = origin.input();
    const auto &to = origin.destination();
    if (seal && from.location.device == keys.location.device && from.location.inode == keys.location.inode)
        return Result::Invalid;
    if (!seal && (!credential.open(keys, keyName) || request.keyToken != tokenFor(keys, credential.info)))
        return Result::Changed;
    const auto vacant = [](const Directory &dir, const QByteArray &name) {
        struct stat st{};
        return ::fstatat(dir.root.fd, name.constData(), &st, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
    };
    const auto available = [&] {
        return vacant(to, outputName) && (!seal || (vacant(keys, keyName) && vacant(keys, backupName)));
    };
    if (!available()) return Result::Exists;

    Stage output(to.vault ? keys : to), owner(keys), backup(keys), vaultCopy(to);
    errno = 0;
    if (!output.create() || (seal && (!owner.create() || !backup.create()))) return writeFailure();
    QByteArray response;
    auto result = run({}, seal, password, input.handle.fd, output.file.fd, cancel, response,
                      seal ? owner.file.fd : credential.handle.fd, backup.file.fd, recovery, control,
                      ShareAction::None, request.requireTouch, request.verifiedPair);
    if (result != Result::Ok) return result;
    if (control) {
        control->phase = 6;
        control->done = helperWork;
    }
    if (!awaitResume(control, cancel)) return Result::Cancelled;
    struct stat sealed{}, primary{}, secondary{};
    const auto staged = [](const Stage &stage, struct stat &st) {
        return !::fsync(stage.file.fd) && !::fstat(stage.file.fd, &st) && st.st_nlink == 0
            && (st.st_mode & 07777) == 0600 && st.st_uid == ::getuid();
    };
    if (!staged(output, sealed) || (seal && (!staged(owner, primary) || !staged(backup, secondary))))
        return Result::Failed;
    // A vault seal has two more passes, copying the archive and checking it.
    const auto work = to.vault ? digestWork / 2 : digestWork;
    QByteArray inHash, outHash;
    result = digest(input.handle.fd, input.info.st_size, cancel, inHash, control, helperWork, work);
    if (result != Result::Ok) return result;
    result = digest(output.file.fd, sealed.st_size, cancel, outHash, control, helperWork + work, work);
    if (result != Result::Ok) return result;
    if (response != (seal ? inHash + ' ' + outHash : outHash + ' ' + inHash) + '\n')
        return Result::Failed;

    const auto current = [&] {
        return from.location.current() && to.location.current() && keys.location.current()
            && origin.current() && (seal || keys.matches(keyName, credential.info));
    };
    if (to.vault) {
        if (!current()) return Result::Changed;
        struct stat copied{};
        result = copyArchive(output, sealed, outHash, vaultCopy, copied, cancel, control);
        if (result != Result::Ok) return result;
        sealed = copied;
    }

    // Once the first credential can become visible, finish the whole commit.
    if (!awaitResume(control, cancel)) return Result::Cancelled;
    if (!available()) return Result::Exists;
    if (control) control->phase = 7;
    const auto publish = [&](Stage &stage, const QByteArray &name, struct stat &st) {
        struct stat now{};
        if (!current() || ::fstat(stage.file.fd, &now) || !unchanged(st, now)) return Result::Changed;
        const auto saved = stage.publish(name, st, nullptr);
        if (saved != Result::Ok) return saved;
        if (::fsync(stage.file.fd) || !stage.dir.sync() || ::fstat(stage.file.fd, &now)) return writeFailure();
        if (!sameFile(st, now) || now.st_nlink != 1 || !stage.dir.matches(name, now))
            return Result::Changed;
        st = now;
        return Result::Ok;
    };
    // Across filesystems no single atomic rename exists. Publish the two
    // verified credentials first, then the archive. Never unlink user data.
    const auto keysReady = [&] {
        return !seal || (keys.matches(keyName, primary) && keys.matches(backupName, secondary));
    };
    if (seal) {
        result = publish(owner, keyName, primary);
        if (result != Result::Ok) return result;
        result = publish(backup, backupName, secondary);
        if (result != Result::Ok) return result;
        if (!keysReady()) return Result::Changed;
    }
    result = publish(to.vault ? vaultCopy : output, outputName, sealed);
    if (result != Result::Ok) return result;
    if (!current() || !keysReady()) return Result::Changed;
    // publish() refreshed sealed with a post-link fstat on the pinned output.
    if (seal && publishedStamp) *publishedStamp = listedFileStamp(sealed);
    if (control) control->done = totalWork;
    return Result::Ok;
}

bool identifyVault(const QString &source, const QString &vaultMountId, QString &token) {
    return identifyAt(source, Place::Vault, vaultMountId, token);
}

Result process(const QString &helper, const QString &source, bool seal, QByteArrayView password,
               const std::atomic_bool *cancel, Receipt &receipt, const QString &expectedToken) {
    return Receipt::Proof::publish(helper, source, {}, {}, seal, password, cancel, receipt, expectedToken, {});
}

Result processVault(const QString &helper, const QString &source, const QString &output,
                    const QString &vaultMountId, bool seal, QByteArrayView password,
                    const std::atomic_bool *cancel, Receipt &receipt, const QString &expectedToken,
                    const Storage::Location &expectedDestination) {
    const auto ageName = QFileInfo(seal ? output : source).fileName();
    if (vaultMountId.isEmpty() || expectedToken.isEmpty() || !ageName.endsWith(".age") || ageName.size() <= 4) {
        receipt = {};
        return Result::Invalid;
    }
    return Receipt::Proof::publish(helper, source, output, vaultMountId, seal, password, cancel, receipt,
                                   expectedToken, expectedDestination);
}

Result Receipt::Proof::publish(const QString &helper, QString path, QString output, const QString &vaultMountId,
                               bool seal, QByteArrayView password, const std::atomic_bool *cancel,
                               Receipt &receipt, const QString &expectedToken,
                               const Storage::Location &expectedDestination) {
    receipt = {};
    if (cancelled(cancel)) return Result::Cancelled;
    if (!safePath(helper) || !Storage::validPassphrase(password, seal) || (!seal && !path.endsWith(".age")))
        return Result::Invalid;
    const bool vault = !vaultMountId.isEmpty();
    if (!vault) output = seal ? path + ".age" : path.chopped(4);
    const auto name = QFile::encodeName(QFileInfo(path).fileName());
    const auto destination = QFile::encodeName(QFileInfo(output).fileName());
    const auto sourcePlace = !vault ? Place::Local : (seal ? Place::LocalOrVault : Place::Vault);
    Directory dir, other;
    Input input;
    if (!safePath(output) || (!vault && QFileInfo(path).path() != QFileInfo(output).path())
        || !dir.open(path, sourcePlace, vaultMountId) || !input.open(dir, name))
        return expectedToken.isEmpty() ? Result::Invalid : Result::Changed;
    if (!expectedToken.isEmpty() && expectedToken != tokenFor(dir, input.info)) return Result::Changed;
    if (vault && !other.open(output, seal ? Place::Vault : Place::Local, vaultMountId)) return Result::Changed;
    const auto &dest = vault ? other : dir;
    if (expectedDestination.inode && (expectedDestination.root != dest.location.root
        || !expectedDestination.matches(dest.root.fd))) return Result::Changed;

    struct stat st{};
    if (!::fstatat(dest.root.fd, destination.constData(), &st, AT_SYMLINK_NOFOLLOW)) return Result::Exists;
    if (errno != ENOENT) return Result::Failed;
    Stage stage(dest);
    if (!stage.create()) return Result::Failed;
    if (cancelled(cancel)) return Result::Cancelled;
    QByteArray response;
    const int fd = stage.file.fd;
    auto result = run(helper, seal, password, input.handle.fd, fd, cancel, response);
    if (result != Result::Ok) return result;
    struct stat staged{};
    if (::fsync(fd) || ::fstat(fd, &staged) || (staged.st_mode & 07777) != 0600
        || staged.st_uid != ::getuid() || staged.st_nlink != (dest.vault ? 1u : 0u) || staged.st_size < 0)
        return Result::Failed;
    QByteArray sourceHash, outputHash;
    result = digest(input.handle.fd, input.info.st_size, cancel, sourceHash);
    if (result != Result::Ok) return result;
    result = digest(fd, staged.st_size, cancel, outputHash);
    if (result != Result::Ok) return result;
    const auto current = [&] {
        return dir.location.current() && (!vault || dest.location.current()) && dir.matches(name, input.info);
    };
    if (!current() || ::fstat(fd, &st) || !unchanged(staged, st)) return Result::Changed;
    const auto &plain = seal ? sourceHash : outputHash;
    const auto &encrypted = seal ? outputHash : sourceHash;
    if (response != plain + ' ' + encrypted + '\n') return Result::Failed;
    result = stage.publish(destination, staged, cancel);
    if (result != Result::Ok) return result;
    // Publication can change the link count and ctime. Capture the new values
    // from the same descriptor, then verify both directory entries again.
    if (::fsync(fd) || !dest.sync() || ::fstat(fd, &st)) return Result::Failed;
    if (!sameFile(staged, st) || st.st_nlink != 1 || !current() || !dest.matches(destination, st))
        return Result::Changed;
    receipt.path = path;
    receipt.output = output;
    if (seal) {
        receipt.proof = std::make_shared<Receipt::Proof>();
        auto &proof = *receipt.proof;
        proof.path = path;
        proof.output = output;
        proof.vaultMountId = vaultMountId;
        proof.parent = dir.location;
        proof.target = dest.location;
        proof.source = input.info;
        proof.sealed = st;
        proof.plainHash = sourceHash;
        proof.sealedHash = outputHash;
    }
    return Result::Ok;
}

bool verifiedVaultCopy(const Receipt &receipt) {
    const auto proof = receipt.proof;
    return proof && !proof->vaultMountId.isEmpty() && !proof->used.load()
        && receipt.path == proof->path && receipt.output == proof->output
        && proof->recheck(false, nullptr) == Result::Ok;
}

Result removeVerified(const Receipt &receipt, QString *recoveryPath) {
    if (recoveryPath) recoveryPath->clear();
    const auto proof = receipt.proof;
    if (!proof || proof->used.exchange(true) || receipt.path != proof->path || receipt.output != proof->output)
        return Result::Invalid;
    return proof->recheck(true, recoveryPath);
}

Result Receipt::Proof::recheck(bool remove, QString *recoveryPath) const {
    const auto name = QFile::encodeName(QFileInfo(path).fileName());
    const auto encrypted = QFile::encodeName(QFileInfo(output).fileName());
    const bool vault = !vaultMountId.isEmpty();
    const auto sourcePlace = vault && parent.mountId == vaultMountId ? Place::Vault : Place::Local;
    Directory dir, other;
    Input original, copy;
    if (!dir.open(path, sourcePlace, vaultMountId) || !parent.matches(dir.root.fd)
        || !original.open(dir, name) || !unchanged(source, original.info)
        || (vault && !other.open(output, Place::Vault, vaultMountId)))
        return Result::Changed;
    const auto &dest = vault ? other : dir;
    if (!target.matches(dest.root.fd) || !copy.open(dest, encrypted) || !unchanged(sealed, copy.info))
        return Result::Changed;
    const int root = dir.root.fd;
    const int lock = remove ? LOCK_EX : LOCK_SH;
    if (::flock(original.handle.fd, lock | LOCK_NB) || ::flock(copy.handle.fd, LOCK_SH | LOCK_NB))
        return Result::Failed;
    QByteArray currentPlain, currentSealed;
    auto result = digest(original.handle.fd, original.info.st_size, nullptr, currentPlain);
    if (result != Result::Ok) return result;
    result = digest(copy.handle.fd, copy.info.st_size, nullptr, currentSealed);
    if (result != Result::Ok) return result;
    if (currentPlain != plainHash || currentSealed != sealedHash) return Result::Changed;
    if (::fsync(copy.handle.fd) || !dest.sync() || (vault && remove && !dir.sync())) return Result::Failed;
    const auto current = [&] {
        return parent.current() && (!vault || target.current()) && dest.matches(encrypted, copy.info);
    };
    if (!current() || !dir.matches(name, original.info)) return Result::Changed;
    if (!remove) return Result::Ok;

    // Linux cannot condition unlinkat on an inode. Move to an unpredictable
    // sibling first, then recheck the pinned file and encrypted copy. Never
    // overwrite an item that appears at the old name during rollback.
    const auto held = "Prokyon recovery " + QUuid::createUuid().toByteArray(QUuid::Id128);
    if (::renameat2(root, name.constData(), root, held.constData(), RENAME_NOREPLACE))
        return Result::Failed;
    auto restore = qScopeGuard([&] {
        if (::renameat2(root, held.constData(), root, name.constData(), RENAME_NOREPLACE)) {
            if (recoveryPath) *recoveryPath = QDir(parent.root).filePath(QString::fromLatin1(held));
        } else {
            dir.sync();
        }
    });
    struct stat moved{};
    if (::fstat(original.handle.fd, &moved) || !sameFile(original.info, moved) || moved.st_nlink != 1
        || !current() || !dir.matches(held, moved))
        return Result::Changed;
    if (::unlinkat(root, held.constData(), 0)) return Result::Failed;
    restore.dismiss();
    return dir.sync() ? Result::Ok : Result::Failed;
}
} // namespace IndividualFile
