#include "shield.h"

#include "../compute/childprocess.h"
#include "filebrowser.h"
#include "importfile.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QtConcurrentRun>
#include <cstring>
#include <fcntl.h>
#include <linux/close_range.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>
#ifdef PROKYON_SHIELD_SECCOMP
#include <seccomp.h>
#endif

namespace {
constexpr auto sandbox = "/usr/bin/bwrap";
constexpr auto wordCounter = "/usr/bin/wc";
constexpr int maxBytes = 64 * 1024 * 1024;
constexpr int requiredSeals = F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL;
constexpr int maxOutput = 8192;
constexpr int selectionSeconds = 60;
constexpr int resultSeconds = 60;

bool installed() {
#ifdef PROKYON_SHIELD_SECCOMP
    struct stat st{};
    return getuid() != 0 && getuid() == geteuid() && getgid() == getegid()
        && !lstat(sandbox, &st) && S_ISREG(st.st_mode) && !st.st_uid
        && !(st.st_mode & (S_ISUID | S_ISGID | 0022)) && !access(sandbox, X_OK);
#else
    return false;
#endif
}

bool displayable(const QString &text) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    return text.isValidUtf16() && !text.contains(controls);
}

// Pin before opening for I/O. Closing the chooser leaves no open descriptor
// on a vault mount. Approval reopens and compares the exact reviewed identity.
int inspect(const QString &path, bool program, QString &stamp) {
    if (!path.startsWith('/') || QDir::cleanPath(path) != path || !displayable(path)
        || QFile::decodeName(QFile::encodeName(path)) != path || path.startsWith("/proc/")
        || path.startsWith("/sys/") || path.startsWith("/dev/")) return -1;
    if (!program && (path.contains("/.") || path.contains("/Prokyon Recovery/")
        || path.endsWith(".prokyon-key") || (path.endsWith(".pqkey") || path.endsWith(".identity"))
        || path.endsWith("/gocryptfs.conf") || path.endsWith("/gocryptfs.diriv"))) return -1;

    open_how how{};
    how.flags = O_PATH | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    const int item = int(syscall(SYS_openat2, AT_FDCWD, QFile::encodeName(path).constData(), &how, sizeof how));
    if (item < 0) return -1;
    const auto release = qScopeGuard([item] { close(item); });
    struct stat st{};
    struct statfs fs{};
    if (fstat(item, &st) || !S_ISREG(st.st_mode) || st.st_size < 0
        || fstatfs(item, &fs) || fs.f_type == PROC_SUPER_MAGIC || fs.f_type == SYSFS_MAGIC) return -1;
    if (program) {
        if ((st.st_uid && st.st_uid != geteuid()) || st.st_mode & (S_ISUID | S_ISGID | 0022)
            || faccessat(item, "", X_OK, AT_EACCESS | AT_EMPTY_PATH)) return -1;
    } else if (st.st_size > maxBytes || st.st_nlink != 1) return -1;

    const auto id = listedFileStamp(st);
    if (!stamp.isEmpty() && stamp != id) return -1;
    const int fd = open("/proc/self/fd/" + QByteArray::number(item), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -1;
    char magic[4]{};
    if (fd < 3 || fstat(fd, &st) || listedFileStamp(st) != id || (program &&
        (pread(fd, magic, sizeof magic, 0) != sizeof magic || memcmp(magic, "\177ELF", 4)))) {
        close(fd);
        return -1;
    }
    stamp = id;
    return fd;
}

QString inspectCounter() {
    QString stamp;
    const int counter = inspect(QString::fromLatin1(wordCounter), true, stamp);
    if (counter >= 0) close(counter);
    return stamp;
}

bool seal(int fd) {
    return !fcntl(fd, F_ADD_SEALS, requiredSeals) && !lseek(fd, 0, SEEK_SET);
}

int duplicateSnapshot(int fd) {
    const int pinned = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    if (pinned < 0) return -1;
    const auto release = qScopeGuard([pinned] { close(pinned); });
    const int seals = fcntl(pinned, F_GET_SEALS);
    struct stat st{};
    struct statfs fs{};
    if (seals < 0 || (seals & requiredSeals) != requiredSeals
        || fstat(pinned, &st) || !S_ISREG(st.st_mode) || st.st_nlink || st.st_uid != geteuid()
        || st.st_size < 0 || st.st_size > maxBytes || fstatfs(pinned, &fs) || fs.f_type != TMPFS_MAGIC)
        return -1;

    // A plain dup shares the producer's file position, often at EOF. Reopen
    // our pinned memfd read-only with an independent offset starting at zero.
    return open("/proc/self/fd/" + QByteArray::number(pinned), O_RDONLY | O_CLOEXEC);
}

// Give the worker a bounded one-time snapshot, never a view of later edits.
bool snapshot(int source, int dest, const QString &stamp, const std::atomic_bool &cancel) {
    char buffer[65536];
    const auto clear = qScopeGuard([&] { explicit_bzero(buffer, sizeof buffer); });
    off_t copied = 0;
    while (!cancel.load()) {
        const auto n = read(source, buffer, sizeof buffer);
        if (n < 0 || copied + n > maxBytes) return false;
        if (!n) {
            struct stat st{};
            return !fstat(source, &st) && copied == st.st_size && stamp == listedFileStamp(st) && seal(dest);
        }
        if (write(dest, buffer, n) != n) return false;
        copied += n;
    }
    return false;
}

// The worker also gets private network, user, PID, UTS and IPC namespaces.
// Block socket creation at the syscall boundary, including asynchronous I/O.
// Allow normal threads but keep this a single-program grant.
bool filter(int fd) {
#ifdef PROKYON_SHIELD_SECCOMP
    const auto ctx = seccomp_init(SCMP_ACT_ALLOW);
    if (!ctx) return false;
    const auto release = qScopeGuard([ctx] { seccomp_release(ctx); });
    for (auto call : {SCMP_SYS(socket), SCMP_SYS(socketpair), SCMP_SYS(io_uring_setup),
         SCMP_SYS(io_uring_enter), SCMP_SYS(io_uring_register), SCMP_SYS(ptrace),
         SCMP_SYS(process_vm_readv), SCMP_SYS(process_vm_writev), SCMP_SYS(keyctl),
         SCMP_SYS(add_key), SCMP_SYS(request_key), SCMP_SYS(setns), SCMP_SYS(unshare),
         SCMP_SYS(mount), SCMP_SYS(bpf), SCMP_SYS(perf_event_open), SCMP_SYS(fork), SCMP_SYS(vfork)})
        if (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), call, 0)) return false;
    return !seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOSYS), SCMP_SYS(clone3), 0)
        && !seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(clone), 1,
                              SCMP_A0(SCMP_CMP_MASKED_EQ, CLONE_THREAD, 0))
        && !seccomp_export_bpf(ctx, fd) && seal(fd);
#else
    Q_UNUSED(fd);
    return false;
#endif
}
} // namespace

struct ShieldController::Grant {
    int worker = -1, file = -1, policy = -1;
    ~Grant() {
        for (int fd : {worker, file, policy}) if (fd >= 0) close(fd);
    }
    bool prepareInput(Choice input, const std::atomic_bool &cancel) {
        // A locked file already supplied the complete, immutable input.
        if (file >= 3) return input.path.isEmpty() && input.stamp.isEmpty();
        if (input.stamp.isEmpty()) return false;
        const int source = inspect(input.path, false, input.stamp);
        if (source < 0) return false;
        const auto release = qScopeGuard([source] { close(source); });
        file = memfd_create("document", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        return file >= 3 && snapshot(source, file, input.stamp, cancel);
    }
    bool prepare(Choice program, Choice input, const std::atomic_bool &cancel) {
        if (cancel.load() || program.stamp.isEmpty()) return false;
        worker = inspect(program.path, true, program.stamp);
        if (worker < 0 || cancel.load()) return false;
        policy = memfd_create("policy", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        struct stat st{};
        return policy >= 3 && filter(policy) && !cancel.load() && prepareInput(input, cancel)
            && !fstat(worker, &st) && listedFileStamp(st) == program.stamp;
    }
};

ShieldController::ShieldController(QObject *parent) : QObject(parent) {
    connect(&m_picker, &Picker::chosen, this, [this](const QString &path) {
        if (m_selecting) choose(path, m_choosingProgram);
    });
    connect(&m_picker, &Picker::cancelled, this, [this] {
        if (m_selecting) stop();
    });
    connect(&m_picker, &Picker::failed, this, [this] {
        if (m_selecting) finish(tr("Could not open the file picker. Choose a local file."), true);
    });
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &ShieldController::expire);
    connect(&m_countdown, &QTimer::timeout, this, &ShieldController::statusChanged);
    connect(this, &ShieldController::changed, this, &ShieldController::statusChanged);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &ShieldController::readOutput);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (active() && error == QProcess::FailedToStart)
            finish(tr("Shield could not start. No tool was run."), true);
        else if (!active()) emit changed();
    });
    connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (!active()) { emit changed(); return; }
        readOutput();
        if (!active()) return;
        if (m_deadline.hasExpired()) return finish(tr("Time limit reached. Access ended."), true);
        if (status != QProcess::NormalExit || code || !m_stdout.isValidUtf8())
            return finish(tr("Shield or the tool failed. Check the sandbox requirements and tool compatibility."), true);
        m_result = QString::fromUtf8(m_stdout);
        m_result.replace('\r', ' ');
        for (auto &c : m_result) {
            if (c != '\n' && c != '\t' && (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format))
                c = QChar::ReplacementCharacter;
        }
        finish(m_result.isEmpty() ? tr("Finished. Access ended.") : QString(), false);
    });
}

ShieldController::~ShieldController() {
    // QProcess can emit finished from its destructor as it reaps a killed
    // child. No callback may refer to members that have already been freed.
    m_process.disconnect(this);
    m_picker.disconnect(this);
    stop();
}

bool ShieldController::available() const {
    return !m_lockdown && installed();
}

void ShieldController::setLockdown(bool locked) {
    if (m_lockdown == locked) return;
    m_lockdown = locked;
    if (locked) stop();
    emit lockdownChanged();
}

bool ShieldController::busy() const {
    return m_selecting || active() || m_process.state() != QProcess::NotRunning;
}

bool ShieldController::hasInput() const {
    return fromLockedFile() ? m_grant && m_grant->file >= 3 : !m_document.stamp.isEmpty();
}

bool ShieldController::canGrant() const {
    return !m_lockdown && m_phase == Phase::Pending && !busy() && !m_deadline.hasExpired()
        && hasInput() && !m_program.stamp.isEmpty();
}

QString ShieldController::status() const {
    if (!m_status.isEmpty() || m_phase == Phase::Idle) return m_status;
    const auto seconds = (m_deadline.remainingTime() + 999) / 1000;
    if (m_phase == Phase::Pending) return tr("No access granted. Selection clears in %1 s.").arg(seconds);
    if (m_phase == Phase::Running) return tr("Running with one file. Access ends in %1 s.").arg(seconds);
    return tr("Access ended. Output clears in %1 s.").arg(seconds);
}

QString ShieldController::result() const {
    return m_phase == Phase::Result && !m_deadline.hasExpired() ? m_result : QString();
}

QString ShieldController::program() const {
    return m_program.path.isEmpty() ? QString::fromLatin1(wordCounter) : m_program.path;
}

void ShieldController::setDeadline(Phase phase, int seconds) {
    m_phase = phase;
    m_deadline = QDeadlineTimer(seconds * 1000, Qt::PreciseTimer);
    m_timer.start(seconds * 1000);
    m_countdown.start(1000);
}

void ShieldController::expire() {
    if (m_phase == Phase::Pending) finish(tr("Selection expired. Choose again."), true);
    else if (m_phase == Phase::Running) finish(tr("Time limit reached. Access ended."), true);
    else if (m_phase == Phase::Result) stop();
}

bool ShieldController::offerSnapshot(int fd, const QString &label) {
    if (!available() || busy() || m_phase != Phase::Idle || label.trimmed().isEmpty()
        || !displayable(label)) return false;
    auto pending = std::make_unique<Grant>();
    pending->file = duplicateSnapshot(fd);
    if (pending->file < 3) return false;

    m_grant = std::move(pending);
    m_snapshotLabel = label;
    m_counterStamp = inspectCounter();
    setDeadline(Phase::Pending, selectionSeconds);
    wordCount();
    return true;
}

bool ShieldController::beginSelection() {
    if (m_lockdown) return false;
    // Opening another picker or switching tools cannot renew the first choice.
    if (m_phase != Phase::Pending) {
        m_document = m_program = {};
        m_snapshotLabel.clear();
        setDeadline(Phase::Pending, selectionSeconds);
    } else if (m_deadline.hasExpired()) {
        expire();
        return false;
    }
    clearOutput();
    m_selecting = true;
    return true;
}

void ShieldController::pick(bool program) {
    if (!available() || busy() || (!program && fromLockedFile()) || !beginSelection()) return;
    m_choosingProgram = program;
    m_picker.open(false, false, program ? tr("Choose a native command-line tool") : tr("Choose a file for this run"));
    emit changed();
}

void ShieldController::selectRow(QObject *source, int index) {
    if (!available() || busy() || fromLockedFile()) return;
    auto *browser = qobject_cast<FileBrowser *>(source);
    const auto directory = browser ? browser->fileDirectory() : Storage::Location{};
    if (directory.root.isEmpty() || !browser->unchanged(index))
        return finish(tr("Select one unchanged regular file."), true);
    const auto row = browser->rows().at(index).toMap();
    choose(directory.root + "/" + row["name"].toString(), false, row["stamp"].toString());
}

void ShieldController::choose(const QString &path, bool program, const QString &stamp) {
    if ((!program && fromLockedFile()) || !beginSelection()) return;
    auto *task = new QFutureWatcher<Inspection>(this);
    m_read = task;
    connect(task, &QFutureWatcherBase::finished, this, [this, task, path, program] {
        m_read = nullptr;
        task->deleteLater();
        m_selecting = false;
        if (m_deadline.hasExpired()) return expire();
        const auto checked = task->result();
        if (checked.stamp.isEmpty())
            return finish(program ? tr("Choose a native executable owned by you or the system. Scripts and links are unsupported.")
                                  : tr("Choose a regular file up to 64 MiB. Hidden files, links and recovery keys are excluded."), true);
        if (program) {
            m_program = {path, checked.stamp};
        } else {
            m_document = {path, checked.stamp};
            m_counterStamp = checked.counterStamp;
            if (m_program.path.isEmpty()) m_program.stamp = m_counterStamp;
        }
        if (m_program.stamp.isEmpty()) m_status = tr("Choose a native command-line tool");
        emit changed();
    });
    task->setFuture(QtConcurrent::run([path, program, stamp] {
        Inspection checked{stamp, {}};
        const int file = inspect(path, program, checked.stamp);
        if (file < 0) return Inspection{};
        close(file);
        // Even the default executable needs an identity before approval.
        if (!program) checked.counterStamp = inspectCounter();
        return checked;
    }));
    emit changed();
}

void ShieldController::wordCount() {
    if (m_lockdown || busy()) return;
    if (m_phase != Phase::Pending || !hasInput()) return stop();
    if (m_deadline.hasExpired()) return expire();
    clearOutput();
    m_program = {{}, m_counterStamp};
    if (m_counterStamp.isEmpty()) m_status = tr("Choose a native command-line tool");
    emit changed();
}

void ShieldController::grant(int seconds) {
    if (m_phase == Phase::Pending && m_deadline.hasExpired()) return expire();
    if (!canGrant() || (seconds != 30 && seconds != 120 && seconds != 300)) return;
    clearOutput();
    if (!available()) return finish(tr("Shield unavailable. The tool was not run."), true);
    // Consume both choices before scheduling any work. Paths stay on screen
    // for review, but even a failed run requires a fresh selection.
    const Choice input = m_document, tool{program(), m_program.stamp};
    m_document.stamp.clear();
    m_program.stamp.clear();
    m_counterStamp.clear();
    m_status = tr("Preparing a read-only copy…");
    m_cancel = std::make_shared<std::atomic_bool>(false);
    setDeadline(Phase::Running, seconds);
    // Keep the descriptors out of the future. They must be released even
    // when lock runs before the queued completion reaches the GUI.
    if (!m_grant) m_grant = std::make_unique<Grant>();
    auto *task = new QFutureWatcher<bool>(this);
    m_read = task;
    connect(task, &QFutureWatcherBase::finished, this, [this, task] {
        m_read = nullptr;
        task->deleteLater();
        if (m_deadline.hasExpired()) return expire();
        if (!task->result())
            return finish(tr("Could not prepare this run. Check the file and tool, then choose them again."), true);
        start();
    });
    task->setFuture(QtConcurrent::run([grant = m_grant.get(), tool, input, cancel = m_cancel] {
        return grant->prepare(tool, input, *cancel);
    }));
    emit changed();
}

void ShieldController::start() {
    const auto &grant = *m_grant;
    Prokyon::prepareChild(m_process);
    m_process.setWorkingDirectory("/");
    m_process.setStandardInputFile(QProcess::nullDevice());
    m_process.setStandardErrorFile(QProcess::nullDevice());
    // All other inherited descriptors stay close-on-exec. The three isolated
    // inputs are consumed by bwrap, never supplied as descriptors to the tool.
    const int last = std::max({grant.worker, grant.file, grant.policy});
    auto params = m_process.unixProcessParameters();
    params.lowestFileDescriptorToClose = last + 1;
    m_process.setUnixProcessParameters(params);
    m_process.setChildProcessModifier([process = &m_process, last, worker = grant.worker, file = grant.file, policy = grant.policy] {
        rlimit memory{};
        if (getrlimit(RLIMIT_AS, &memory)) process->failChildProcessModifier("Shield limits", errno);
        memory.rlim_cur = memory.rlim_max = std::min<rlim_t>(memory.rlim_cur, 1UL << 30);
        if (syscall(SYS_close_range, 3u, unsigned(last), CLOSE_RANGE_CLOEXEC)
            || fcntl(worker, F_SETFD, 0) || fcntl(file, F_SETFD, 0) || fcntl(policy, F_SETFD, 0)
            || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || setrlimit(RLIMIT_AS, &memory))
            process->failChildProcessModifier("Shield setup", errno);
    });
    QStringList args{"--unshare-all", "--unshare-user", "--disable-userns", "--new-session",
                     "--die-with-parent", "--cap-drop", "ALL", "--hostname", "shield",
                     "--clearenv", "--setenv", "HOME", "/tmp", "--setenv", "LC_ALL", "C.UTF-8",
                     "--setenv", "CUDA_VISIBLE_DEVICES", "", "--ro-bind", "/usr/lib", "/usr/lib",
                     "--symlink", "usr/lib", "/lib"};
    if (QFileInfo("/usr/lib64").canonicalFilePath() == "/usr/lib")
        args << "--symlink" << "lib" << "/usr/lib64";
    else if (QFileInfo("/usr/lib64").isDir())
        args << "--ro-bind" << "/usr/lib64" << "/usr/lib64";
    args << "--symlink" << "usr/lib64" << "/lib64"
         << "--ro-bind-fd" << QString::number(grant.worker) << "/tool"
         << "--ro-bind-data" << QString::number(grant.file) << "/input/document"
         << "--size" << "16777216" << "--tmpfs" << "/tmp" << "--chdir" << "/tmp"
         << "--remount-ro" << "/" << "--seccomp" << QString::number(grant.policy)
         << "--" << "/tool" << "/input/document";
    if (m_deadline.hasExpired()) return expire();
    m_status.clear();
    m_process.start(sandbox, args, QIODevice::ReadOnly);
    m_grant.reset();
    emit changed();
}

void ShieldController::readOutput() {
    auto chunk = m_process.readAllStandardOutput();
    const auto clear = qScopeGuard([&] { explicit_bzero(chunk.data(), size_t(chunk.size())); });
    if (!active()) return;
    if (m_stdout.size() + chunk.size() > maxOutput)
        return finish(tr("Output exceeded 8 KiB. Access ended and the result was discarded."), true);
    m_stdout.append(chunk);
}

void ShieldController::clearOutput() {
    m_result.fill(QChar::Null);
    m_result.clear();
    m_status.clear();
    m_error = false;
}

void ShieldController::finish(const QString &status, bool error) {
    m_timer.stop();
    m_countdown.stop();
    m_selecting = false;
    m_picker.cancel();
    if (m_cancel) m_cancel->store(true);
    if (m_read) {
        // Inspection and preparation are mutually exclusive. Neither needs
        // the event loop, and deleting the watcher drops queued completions.
        m_read->waitForFinished();
        delete m_read;
        m_read = nullptr;
    }
    m_grant.reset();
    m_cancel.reset();
    if (m_process.state() != QProcess::NotRunning) m_process.kill();
    explicit_bzero(m_stdout.data(), size_t(m_stdout.size()));
    m_stdout.clear();
    if (!error && m_phase == Phase::Running && !m_result.isEmpty()) {
        setDeadline(Phase::Result, resultSeconds);
    } else {
        m_phase = Phase::Idle;
        m_document = m_program = {};
        m_snapshotLabel.clear();
        m_counterStamp.clear();
        clearOutput();
    }
    m_status = status;
    m_error = error;
    emit changed();
}

void ShieldController::stop() {
    finish({}, false);
    // A custom executable may itself be on the mount.
    if (m_process.state() != QProcess::NotRunning) m_process.waitForFinished(5000);
}
