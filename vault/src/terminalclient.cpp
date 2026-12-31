#include "terminalclient.h"
#include "../compute/childprocess.h"
#include "localchannel.h"
#include "secretbuffer.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <cstdlib>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QThread>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <memory>
#include <optional>
#include <poll.h>
#include <signal.h>
#include <termios.h>
#include <unistd.h>
#include <utility>

namespace {
constexpr auto usage = R"(Prokyon
Usage: prokyon COMMAND [ARGUMENTS] [--json]

Desktop
  help | --help | -h              Show this guide
  --version                       Show the application version
  open                            Open the desktop window
  protect /absolute/path          Review an item in the desktop before protecting it
  connect                         Match the number in the app and approve this shell
  disconnect                      Revoke this shell's access
  status                          Check engine, mount state and pairing
  check                           Run a local ProkyonFHE self-check
  show workspace|drive|vaults|files|protection|compute|activity|settings
  theme light|dark                Set the application theme
  motion reduced|normal           Set the app's animation preference
  sidebar expand|collapse         Resize the sidebar and workspace
  activity [show|hide|clear]      Read or control live activity
  refresh                         Refresh mounted drives
  quit                            Exit the desktop. Lock any open vault first.

Vaults and files
  vaults                          List vaults, drive pairing, location IDs and backups
  select home|MOUNT_ID|FOLDER_ID  Select a listed location while locked
  select folder PATH              Choose a folder for a new or existing vault
  forget-folder FOLDER_ID         Remove a saved location while locked. Keep all files.
  create                          Create an empty vault at the selected location
  unlock                          Unlock the selected vault
  lock                            Request lock in the running desktop
  lock retry                      If in use, retry every 5 s for 10 min. No force.
  lock cancel                     Stop retrying. Reconnect first; lock revoked access.
  label NAME [GROUP] [--pin]      Replace the selected vault label, group and pin
  unlabel                         Remove that label, group and pin
  copy FILE                       Review a post-quantum .pqk copy in the unlocked vault
  copy --vault-only FILE          Copy and verify now using vault encryption alone
  copy-folder PATH                Review the folder in the desktop app first
  copy-folder --vault-only PATH   Copy now with vault encryption only, including hidden files
  lock-file PATH                  Review a .pqk copy and choose a separate key folder
  lock-file --post-quantum PATH   Same as lock-file PATH (the default)
  lock-file --age PATH            Review a legacy .age copy with one passphrase
  unlock-file PATH                Review a readable copy from .age or .pqk
                                  Enter passphrases and confirm in the desktop app.
                                  Originals stay unless removal approved. No overwrites.
  browse                          Open the unlocked vault in the file manager
  files                           List the current folder or open the unlocked vault
  files folder PATH               Preview a folder without selecting or encrypting it
  files vault|up|refresh|clear    Navigate or clear the file list
  files enter INDEX               Enter a folder by its zero-based row index
  history                         Show protected versions for this vault
  snapshot                        Save and verify a locked vault version
  recover VERSION_ID              Ask the desktop to restore into a fresh folder
  backup MOUNT_ID                 Copy the locked desktop vault to the selected drive
  restore MOUNT_ID "BACKUP_NAME"  Restore to an empty desktop from the selected drive
                                  Use the exact backup name returned by vaults.

Compute
  compute on|off|cancel           Enable, clear and disable, or cancel the active job
  ninefold on|off                 Toggle selection recovery with Compute enabled
  run linear|selection JOB [cpu|gpu|auto]
                                  Enable Compute first. JOB is a path to a .prokyon file.

Examples
  prokyon connect
  prokyon vaults --json
  prokyon select home
  prokyon unlock
  prokyon label "Home archive" Personal --pin
  prokyon copy "./example.txt"
  # Complete the desktop review before locking.
  prokyon lock
  prokyon connect
  prokyon compute on
  prokyon run selection "./job.prokyon" cpu

Create and unlock prompt privately on your terminal. Never put a passphrase in
the command line, shell history, environment or a pipe. Keep labels non-sensitive.
Use connect before desktop actions. Lock revokes access. Access also expires
after 5 minutes idle or 30 minutes total. Use --json for compact output.
New vaults require 15 or more characters (maximum 255 UTF-8 bytes).
After 3, 4 and 5 failed unlocks, wait 5 s, 30 s and 15 minutes respectively.
Five failed terminal unlocks suspend control. Unlock the affected vault in
the desktop app, then connect again. Basic status and lock remain available.
)";

int output(QJsonObject reply, bool compact) {
    if (!reply.value("ok").isBool())
        reply = {{"ok", false}, {"error", "No valid response from the desktop. Check its state before retrying."}};
    const bool ok = reply.value("ok").toBool();
    auto json = QJsonDocument(reply).toJson(compact ? QJsonDocument::Compact : QJsonDocument::Indented);
    if (compact) json.append('\n');
    const size_t size = size_t(json.size());
    if (std::fwrite(json.constData(), 1, size, ok ? stdout : stderr) != size) return 1;
    return ok ? 0 : 1;
}

bool numeric(const QString &text, bool index = false) {
    bool ok;
    const auto value = text.toULongLong(&ok);
    return ok && (index ? value <= INT_MAX : value > 0) && QString::number(value) == text;
}

bool folderId(const QString &text) {
    static const QRegularExpression pattern(QStringLiteral("\\Afolder-[0-9a-f]{64}\\z"));
    return pattern.match(text).hasMatch();
}

// Validate locally before starting a desktop. The receiver independently
// validates every command against the live selection and session state.
bool prepare(QStringList &args) {
    const auto cmd = args.value(0);
    const auto arg = args.value(1);
    const auto n = args.size();
    for (const auto &word : std::as_const(args))
        if (word.isEmpty() || word.contains(QChar::Null)) return false;
    const auto path = [&](int i) {
        auto absolute = QDir::current().absoluteFilePath(args[i]);
        // Resolve ".." according to the real parent, including symlinked
        // ancestors. Leave the final file for the desktop's own checks.
        if (absolute.split('/').contains("..")) {
            const auto parent = absolute.left(absolute.lastIndexOf('/'));
            char *resolved = ::realpath(QFile::encodeName(parent).constData(), nullptr);
            if (!resolved) return false;
            absolute = QFile::decodeName(resolved) + '/' + absolute.section('/', -1);
            ::free(resolved);
        }
        args[i] = QDir::cleanPath(absolute);
        return true;
    };
    if (n == 1)
        return QStringList{"connect", "disconnect", "status", "check", "open", "vaults", "create", "unlock", "lock", "browse", "history", "snapshot",
                           "files", "unlabel", "activity", "refresh", "quit"}.contains(cmd);
    if (cmd == "lock") return n == 2 && (arg == "retry" || arg == "cancel");
    if (cmd == "run") {
        if ((n != 3 && n != 4) || (arg != "linear" && arg != "selection")
            || (n == 4 && !QStringList{"cpu", "gpu", "auto"}.contains(args[3]))) return false;
        return args[2].endsWith(".prokyon", Qt::CaseInsensitive) && path(2);
    }
    if ((cmd == "files" || cmd == "select") && n == 3) {
        if (cmd == "files" && arg == "enter") return numeric(args[2], true);
        if (arg != "folder") return false;
        return path(2);
    }
    if (cmd == "label")
        return arg != "--pin" && !arg.trimmed().isEmpty() && (n == 2 || n == 3 || (n == 4 && args[2] != "--pin" && args[3] == "--pin"));
    if (cmd == "restore") return n == 3 && numeric(arg);
    if ((cmd == "copy" || cmd == "copy-folder") && arg == "--vault-only")
        return n == 3 && args[2] != "--vault-only" && path(2);
    if (cmd == "lock-file" && (arg == "--post-quantum" || arg == "--age"))
        return n == 3 && args[2] != "--post-quantum" && args[2] != "--age" && path(2);
    if (n != 2) return false;
    if (cmd == "copy" || cmd == "copy-folder" || cmd == "lock-file" || cmd == "unlock-file") return path(1);
    if (cmd == "select") return arg == "home" || numeric(arg) || folderId(arg);
    if (cmd == "forget-folder") return folderId(arg);
    if (cmd == "backup") return numeric(arg);
    if (cmd == "recover") return arg.startsWith("v1-") && arg.size() == 56;
    if (cmd == "show") return QStringList{"workspace", "drive", "vaults", "files", "protection", "compute", "activity", "settings"}.contains(arg);
    if (cmd == "files") return QStringList{"vault", "up", "refresh", "clear"}.contains(arg);
    if (cmd == "activity") return QStringList{"show", "hide", "clear"}.contains(arg);
    if (cmd == "theme") return arg == "light" || arg == "dark";
    if (cmd == "motion") return arg == "reduced" || arg == "normal";
    if (cmd == "sidebar") return arg == "expand" || arg == "collapse";
    if (cmd == "compute") return arg == "on" || arg == "off" || arg == "cancel";
    if (cmd == "ninefold") return arg == "on" || arg == "off";
    return false;
}

using Socket = std::unique_ptr<QLocalSocket>;

Socket connectDesktop(const QString &runtime, const QString &command) {
    if (runtime.isEmpty()) return {};
    Socket socket(LocalChannel::connectToApp(runtime, 250));
    if (socket || (command != "connect" && command != "open"))
        return socket;
    QProcess desktop;
    Prokyon::prepareChild(desktop, Prokyon::Child::DesktopSession);
    desktop.setProgram(QCoreApplication::applicationFilePath());
    desktop.setArguments({"open"});
    desktop.setStandardInputFile(QProcess::nullDevice());
    desktop.setStandardOutputFile(QProcess::nullDevice());
    desktop.setStandardErrorFile(QProcess::nullDevice());
    if (!desktop.startDetached()) return {};
    QDeadlineTimer deadline(6000);
    while (!deadline.hasExpired()) {
        socket.reset(LocalChannel::connectToApp(runtime, 150));
        if (socket) break;
        QThread::msleep(75);
    }
    return socket;
}

// The local channel consumes a non-owning view while this fixed buffer is live.
struct Secret {
    static constexpr int InputLimit = 256; // 255 UTF-8 bytes and the terminal's newline
    static_assert(InputLimit <= SecretBuffer::Capacity);
    SecretBuffer buffer;
    char *const data = buffer.data();
    ssize_t size = 0;
};

volatile sig_atomic_t interrupted = 0;
void cancelPrompt(int) { interrupted = 1; }

bool prompt(int tty, int peer, QByteArrayView text, Secret &value) {
    if (interrupted || ::write(tty, text.constData(), text.size()) != text.size()) return false;
    // Stop on a peer disconnect or request timeout. A bounded poll also
    // catches a cancellation arriving just before poll().
    pollfd input[]{{tty, POLLIN, 0}, {peer, POLLIN, 0}};
    while (!interrupted) {
        if (::tcgetpgrp(tty) != ::getpgrp()) return false;
        const int ready = ::poll(input, 2, 100);
        if (ready == 0) continue;
        if (ready < 0 || input[1].revents || !(input[0].revents & POLLIN)) return false;
        value.size = ::read(tty, value.data, Secret::InputLimit);
        break;
    }
    if (interrupted || value.size < 2 || value.data[value.size - 1] != '\n') return false;
    const QByteArrayView bytes(value.data, --value.size);
    return bytes.isValidUtf8() && !bytes.contains('\0') && !bytes.contains('\r');
}

QString readSecret(int tty, int peer, const QString &drive, bool create, Secret &password) {
    termios original{};
    if (::tcgetattr(tty, &original) || ::tcgetpgrp(tty) != ::getpgrp())
        return "A foreground terminal is required.";
    const auto label = QJsonDocument(QJsonObject{{"drive", drive}}).toJson(QJsonDocument::Compact);
    const auto question = label + (create ? "\nNew passphrase: " : "\nPassphrase: ");
    std::optional<Secret> confirmation;
    if (!password.data || (create && !confirmation.emplace().data))
        return "Could not allocate a passphrase buffer.";
    constexpr int stopSignals[]{SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGTSTP, SIGTTIN, SIGTTOU};
    struct sigaction previous[std::size(stopSignals)]{}, action{};
    ::sigemptyset(&action.sa_mask);
    interrupted = 0;
    size_t installed = 0;
    const auto restoreSignals = qScopeGuard([&] {
        while (installed) {
            --installed;
            ::sigaction(stopSignals[installed], &previous[installed], nullptr);
        }
    });
    for (const int signal : stopSignals) {
        // If the shell reclaims the foreground, allow the final tcsetattr
        // to restore echo without stopping this client in the background.
        action.sa_handler = signal == SIGTTOU ? SIG_IGN : cancelPrompt;
        if (::sigaction(signal, &action, &previous[installed])) return "Cannot protect the terminal prompt.";
        ++installed;
    }
    auto hidden = original;
    hidden.c_lflag |= ICANON | ISIG;
    hidden.c_lflag &= ~(ECHO | ECHONL);
    if (::tcsetattr(tty, TCSAFLUSH, &hidden)) return "Cannot disable terminal echo.";
    const bool read = prompt(tty, peer, question, password)
        && (!create || prompt(tty, peer, "\nConfirm passphrase: ", *confirmation));
    int restored;
    do { restored = ::tcsetattr(tty, TCSAFLUSH, &original); } while (restored && errno == EINTR);
    if (restored) return "Could not restore terminal settings. Run stty sane.";
    if (::write(tty, "\n", 1) != 1 || interrupted) return "Cancelled.";
    if (!read) return "Prompt expired or invalid input. Enter one nonempty line of at most 255 UTF-8 bytes.";
    if (create && (password.size != confirmation->size ||
                   std::memcmp(password.data, confirmation->data, size_t(password.size)) != 0))
        return "Passphrases do not match.";
    return {};
}
} // namespace

QString terminalCommandHelp() { return QString::fromUtf8(usage); }

int runTerminalClient(QStringList args, const QString &runtime) {
    const auto cmd = args.value(0);
    // A required positional operand can itself be a file named --json.
    const bool operand = (args.size() == 2 && (cmd == "copy" || cmd == "copy-folder" || cmd == "label"))
        || (args.size() == 3 && (cmd == "run" || cmd == "restore"
            || ((cmd == "files" || cmd == "select") && args[1] == "folder")));
    const bool compact = !operand && args.size() > 1 && args.last() == "--json";
    if (compact) args.removeLast();
    if (args.size() == 1 && (cmd == "help" || cmd == "--help" || cmd == "-h")) {
        std::fputs(usage, stdout);
        return 0;
    }
    if (args.size() == 1 && cmd == "--version") {
        std::puts("Prokyon " PROKYON_VERSION);
        return 0;
    }
    const auto fail = [compact](const QString &error) {
        return output({{"ok", false}, {"error", error}}, compact);
    };
    if (!prepare(args)) return fail("Invalid command. Use prokyon --help.");
    const bool create = cmd == "create";
    const bool needsSecret = create || cmd == "unlock";
    const int tty = needsSecret && ::isatty(STDIN_FILENO) ? ::open("/dev/tty", O_RDWR | O_CLOEXEC | O_NONBLOCK) : -1;
    const auto closeTerminal = qScopeGuard([tty] { if (tty >= 0) ::close(tty); });
    if (needsSecret && tty < 0) return fail("An interactive terminal is required. Do not pipe a passphrase.");
    if (cmd == "connect") {
        if (!::isatty(STDIN_FILENO) || ::tcgetpgrp(STDIN_FILENO) != ::getpgrp())
            return fail("Run prokyon connect in a foreground terminal.");
        const auto number = QString::number(QRandomGenerator::system()->bounded(100000, 1000000));
        args.append(number);
        const int console = ::open("/dev/tty", O_WRONLY | O_CLOEXEC | O_NOCTTY);
        if (console < 0) return fail("No controlling terminal.");
        const auto prompt = "Approve only the matching number in Prokyon: " + number.toLatin1() + '\n';
        const auto written = ::write(console, prompt.constData(), prompt.size());
        ::close(console);
        if (written != prompt.size()) return fail("Could not show the verification number.");
    }
    auto socket = connectDesktop(runtime, cmd);
    if (!socket) return fail("No verified desktop session. Open this version of Prokyon and run prokyon connect.");
    if (needsSecret) {
        if (!LocalChannel::send(socket.get(), {"status"}, {})) return fail("Could not check the selected drive.");
        const auto status = LocalChannel::readResponse(socket.get());
        if (!status.value("ok").toBool()) return output(status, compact);
        if (status.value("lockdown").toBool())
            return fail("Emergency lockdown. Resume access in the desktop app before pairing again.");
        if (status.value("terminalSuspended").toBool())
            return fail("Terminal control suspended. Check the desktop app and unlock the affected vault there.");
        if (!status.value("paired").toBool()) return fail("Run prokyon connect before using this terminal.");
        if (!create && status.contains("unlockNotice")) return fail(status.value("unlockNotice").toString());
        const auto target = status.value("target").toString();
        const auto drive = status.value("drive").toString();
        if (target.isEmpty() || drive.isEmpty() || !status.value(create ? "canCreate" : "canUnlock").toBool())
            return fail("The selected location is not ready for this action. Check vaults first.");
        // Never re-target a prompt after selection changes, or retry a mutation.
        socket.reset(LocalChannel::connectToApp(runtime, 500));
        if (!socket) return fail("Desktop session changed. Check vaults before retrying.");
        Secret password;
        const auto error = readSecret(tty, int(socket->socketDescriptor()), drive, create, password);
        if (!error.isEmpty()) return fail(error);
        if (!LocalChannel::send(socket.get(), {cmd, target}, QByteArray::fromRawData(password.data, password.size)))
            return fail("Could not send the request. Check the desktop state before retrying.");
    } else if (!LocalChannel::send(socket.get(), args, {})) {
        return fail("Could not send the request. Check the desktop state before retrying.");
    }
    return output(LocalChannel::readResponse(socket.get()), compact);
}
