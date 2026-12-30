#include "terminalaccess.h"

#include <QFile>
#include <QLocalSocket>
#include <QRegularExpression>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
struct Process {
    int parent, group, session, tty, foreground;
    quint64 start;
};

// Only kernel status fields are used. The parenthesized comm field can
// contain spaces and closing parentheses, so count from its final delimiter.
bool process(pid_t pid, Process &out) {
    if (pid <= 0) return false;
    const auto base = QStringLiteral("/proc/%1").arg(pid);
    struct stat st{};
    if (::stat(QFile::encodeName(base).constData(), &st) || st.st_uid != ::getuid()) return false;
    QFile file(base + "/stat");
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto bytes = file.read(4096);
    const auto end = bytes.lastIndexOf(')');
    if (end < 0 || !bytes.startsWith(QByteArray::number(pid) + " (")) return false;
    const auto fields = bytes.mid(end + 2).split(' ');
    if (fields.size() < 20 || fields[0] == "Z" || fields[0] == "X") return false;
    // Linux /proc/<pid>/stat fields 4-8 and 22, starting at field 3.
    out = {fields[1].toInt(), fields[2].toInt(), fields[3].toInt(), fields[4].toInt(),
           fields[5].toInt(), fields[19].toULongLong()};
    return out.session > 0 && out.tty != 0 && out.start != 0;
}

struct Terminal {
    QString name;
    dev_t filesystem = 0;
    ino_t inode = 0;
    dev_t device = 0;
    int session = 0;
    pid_t shell = 0;
    quint64 shellStart = 0;

    bool matches(const Terminal &other) const {
        return !name.isEmpty() && name == other.name && filesystem == other.filesystem
            && inode == other.inode && device == other.device && session == other.session
            && shell == other.shell && shellStart == other.shellStart;
    }
};

Terminal identify(QLocalSocket *socket) {
    if (!socket || socket->state() != QLocalSocket::ConnectedState) return {};
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (::getsockopt(int(socket->socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &peer, &size)
        || size != sizeof(peer) || peer.uid != ::getuid())
        return {};

    Process client{}, parent{};
    if (!process(peer.pid, client) || client.group <= 0 || client.foreground != client.group
        || !process(client.parent, parent) || parent.session != client.session || parent.tty != client.tty)
        return {};

    // Match FD 0 to the controlling device and to the local devpts node.
    // Neither the terminal nor its contents are opened.
    const auto input = "/proc/" + QByteArray::number(peer.pid) + "/fd/0";
    char path[64];
    const auto n = ::readlink(input.constData(), path, sizeof(path));
    if (n <= 0 || n >= ssize_t(sizeof(path))) return {};
    path[n] = '\0';
    static const QRegularExpression ttyName(QStringLiteral("\\A/dev/pts/[0-9]+\\z"));
    const auto name = QString::fromLatin1(path, n);
    if (!ttyName.match(name).hasMatch()) return {};
    struct stat source{}, local{};
    if (::stat(input.constData(), &source) || ::lstat(path, &local) || !S_ISCHR(source.st_mode)
        || source.st_dev != local.st_dev || source.st_ino != local.st_ino || source.st_rdev != local.st_rdev
        || source.st_rdev != dev_t(quint32(client.tty)))
        return {};
    return {name, source.st_dev, source.st_ino, source.st_rdev, client.session, client.parent, parent.start};
}
} // namespace

struct TerminalAccess::Grant {
    Terminal terminal;
    int pidfd = -1;
    TerminalExpiry expiry;

    ~Grant() { if (pidfd >= 0) ::close(pidfd); }

    bool live() const {
        // Also check synchronously in case a command arrives before the
        // event loop dispatches either the shell-exit or the timer event.
        pollfd watch{pidfd, POLLIN, 0};
        return pidfd >= 0 && !expiry.expired() && ::poll(&watch, 1, 0) == 0;
    }
};

TerminalAccess::TerminalAccess(QObject *parent) : QObject(parent) {
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &TerminalAccess::schedule);
    connect(&m_exit, &QSocketNotifier::activated, this, &TerminalAccess::revoke);
}

TerminalAccess::~TerminalAccess() = default;

QString TerminalAccess::peerLabel(QLocalSocket *socket) {
    return identify(socket).name;
}

QString TerminalAccess::label() const {
    return m_grant && m_grant->live() ? m_grant->terminal.name : QString();
}

bool TerminalAccess::approve(QLocalSocket *socket) {
    const auto terminal = identify(socket);
    if (terminal.name.isEmpty()) return false;
    auto next = std::make_unique<Grant>();
    next->terminal = terminal;
    next->pidfd = int(::syscall(SYS_pidfd_open, terminal.shell, 0));
    // Pin the same parent observed before opening the pidfd. A new process
    // inheriting the PTY or reusing the PID cannot inherit this grant.
    if (!next->live() || !terminal.matches(identify(socket)) || !next->live()) return false;
    if (m_grant) m_exit.setEnabled(false);
    m_grant = std::move(next);
    m_exit.setSocket(m_grant->pidfd);
    m_exit.setEnabled(true);
    schedule();
    emit changed();
    return bool(m_grant);
}

bool TerminalAccess::allows(QLocalSocket *socket) const {
    return m_grant && m_grant->live() && m_grant->terminal.matches(identify(socket)) && m_grant->live();
}

void TerminalAccess::touch() {
    if (!m_grant || !m_grant->live() || !m_grant->expiry.touch()) return revoke();
    schedule();
}

void TerminalAccess::schedule() {
    if (!m_grant || !m_grant->live()) return revoke();
    m_timer.start(m_grant->expiry.remainingMs());
}

void TerminalAccess::revoke() {
    if (!m_grant) return;
    m_timer.stop();
    m_exit.setEnabled(false);
    m_grant.reset();
    emit changed();
}
