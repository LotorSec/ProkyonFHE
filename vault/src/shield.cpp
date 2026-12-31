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
constexpr int maxOutput = 8192;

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

// Pin before opening for I/O. Closing the chooser leaves no open descriptor
// on a vault mount. Approval reopens and compares the exact reviewed identity.
int inspect(const QString &path, bool program, QString &stamp) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    if (!path.startsWith('/') || QDir::cleanPath(path) != path || path.contains(controls)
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

bool seal(int fd) {
    return !fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL)
        && !lseek(fd, 0, SEEK_SET);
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
    bool prepare(Choice program, Choice input, const std::atomic_bool &cancel) {
        if (cancel.load()) return false;
        worker = inspect(program.path, true, program.stamp);
        if (worker < 0 || cancel.load()) return false;
        const int source = inspect(input.path, false, input.stamp);
        if (source < 0) return false;
        const auto release = qScopeGuard([source] { close(source); });
        file = memfd_create("document", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        policy = memfd_create("policy", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        struct stat st{};
        return file >= 3 && policy >= 3 && filter(policy) && snapshot(source, file, input.stamp, cancel)
            && !fstat(worker, &st) && listedFileStamp(st) == program.stamp;
    }
};

ShieldController::ShieldController(QObject *parent) : QObject(parent) {
    connect(&m_picker, &Picker::chosen, this, [this](const QString &path) {
        if (m_selecting) choose(path, m_choosingProgram);
    });
    connect(&m_picker, &Picker::cancelled, this, [this] {
        m_selecting = false;
        emit changed();
    });
    connect(&m_picker, &Picker::failed, this, [this] {
        m_selecting = false;
        finish(tr("Could not open the file picker. Choose a local file."), true);
    });
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        finish(tr("Time limit reached. Access ended."), true);
    });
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
        finish(tr("Finished. Access ended."), false);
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
    return installed();
}

bool ShieldController::busy() const {
    return m_selecting || active() || m_process.state() != QProcess::NotRunning;
}

QString ShieldController::program() const {
    return m_program.path.isEmpty() ? QString::fromLatin1(wordCounter) : m_program.path;
}

void ShieldController::pick(bool program) {
    if (!available() || busy()) return;
    clearOutput();
    m_selecting = true;
    m_choosingProgram = program;
    emit changed();
    m_picker.open(false, false, program ? tr("Choose a native command-line tool") : tr("Choose a file for this run"));
}

void ShieldController::selectRow(QObject *source, int index) {
    if (!available() || busy()) return;
    auto *browser = qobject_cast<FileBrowser *>(source);
    const auto directory = browser ? browser->fileDirectory() : Storage::Location{};
    if (directory.root.isEmpty() || !browser->unchanged(index)) {
        m_document = {};
        clearOutput();
        return finish(tr("Select one unchanged regular file."), true);
    }
    const auto row = browser->rows().at(index).toMap();
    choose(directory.root + "/" + row["name"].toString(), false, row["stamp"].toString());
}

void ShieldController::choose(const QString &path, bool program, const QString &stamp) {
    clearOutput();
    m_selecting = true;
    auto *task = new QFutureWatcher<QString>(this);
    m_read = task;
    connect(task, &QFutureWatcher<QString>::finished, this, [this, task, path, program] {
        m_read = nullptr;
        task->deleteLater();
        m_selecting = false;
        auto &selected = program ? m_program : m_document;
        if (task->result().isEmpty()) {
            selected = {};
            m_document = {};
            return finish(program ? tr("Choose a native executable owned by you or the system. Scripts and links are unsupported.")
                                  : tr("Choose a regular file up to 64 MiB. Hidden files, links and recovery keys are excluded."), true);
        }
        selected = {path, task->result()};
        emit changed();
    });
    task->setFuture(QtConcurrent::run([path, program, stamp] {
        QString verified = stamp;
        const int file = inspect(path, program, verified);
        if (file < 0) return QString();
        close(file);
        return verified;
    }));
    emit changed();
}

void ShieldController::wordCount() {
    if (busy()) return;
    clearOutput();
    m_program = {};
    emit changed();
}

void ShieldController::grant(int seconds) {
    if (busy() || m_document.stamp.isEmpty() || (seconds != 30 && seconds != 120 && seconds != 300)) return;
    clearOutput();
    if (!installed()) return finish(tr("Shield unavailable. The tool was not run."), true);
    m_status = tr("Preparing a read-only copy…");
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_deadline = QDeadlineTimer(seconds * 1000, Qt::PreciseTimer);
    m_timer.start(seconds * 1000);
    // Keep the descriptors out of the future. They must be released even
    // when lock runs before the queued completion reaches the GUI.
    m_grant = std::make_unique<Grant>();
    auto *task = new QFutureWatcher<bool>(this);
    m_read = task;
    connect(task, &QFutureWatcherBase::finished, this, [this, task] {
        m_read = nullptr;
        task->deleteLater();
        if (!task->result() || m_deadline.hasExpired())
            return finish(tr("Could not prepare this run. Check the file and tool, then choose them again."), true);
        start();
    });
    task->setFuture(QtConcurrent::run([grant = m_grant.get(), tool = Choice{program(), m_program.stamp},
                                      input = m_document, cancel = m_cancel] {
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
    m_status = tr("Running with one file…");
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
    m_status = status;
    m_error = error;
    emit changed();
}

void ShieldController::stop() {
    m_selecting = false;
    m_document = m_program = {};
    clearOutput();
    finish({}, false);
    // A custom executable may itself be on the mount.
    if (m_process.state() != QProcess::NotRunning) m_process.waitForFinished(5000);
    m_picker.cancel();
}
