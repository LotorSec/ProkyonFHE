#include "activity.h"
#include <QFile>
#include <QTime>
#include <sys/inotify.h>
#include <unistd.h>

Activity::Activity(QObject *parent) : QObject(parent) {
    m_pulse.setSingleShot(true);
    m_pulse.setInterval(850);
    connect(&m_pulse, &QTimer::timeout, this, &Activity::changed);
    connect(&m_reader, &QSocketNotifier::activated, this, &Activity::receive);
}
Activity::~Activity() { stop(); }

QString Activity::append(Event event) {
    QString tag, text;
    switch (event) {
    case JobInput: tag = "JOB"; text = tr("Checking job locally"); break;
    case SealJob: tag = "FHE"; text = tr("Encrypting inputs and weights"); break;
    case SelectJob: tag = "BGV"; text = tr("Encrypting choices and flags"); break;
    case ProtectJob: tag = "NF9"; text = tr("Checking authenticated fragments"); break;
    case RecoveredJob: tag = "NF9"; text = tr("Recovered bytes match the encrypted request"); break;
    case AccelerateJob: tag = "GPU"; text = tr("Evaluating the encrypted selection on NVIDIA"); break;
    case LocalJob: tag = "RUN"; text = tr("Evaluating ciphertext on this computer"); break;
    case RemoteJob: tag = "SSH"; text = tr("Sending encrypted job to worker"); break;
    case Replay: tag = "CHK"; text = tr("Comparing encrypted results locally"); break;
    case CheckedJob: tag = "OK"; text = tr("Replay and accuracy checks passed"); break;
    case Stopped: tag = "SYS"; text = tr("Local job stopped"); break;
    case Online: tag = "SYS"; text = tr("gocryptfs ready"); break;
    case NoEngine: tag = "ERR"; text = tr("Storage helper unavailable"); break;
    case CheckDrive: tag = "SYS"; text = tr("Checking mounted drives"); break;
    case Selected: tag = "USB"; text = tr("Drive selected"); break;
    case New: tag = "RUN"; text = tr("Creating encrypted folder"); break;
    case Open: tag = "RUN"; text = tr("Unlocking vault"); break;
    case Close: tag = "RUN"; text = tr("Closing private view"); break;
    case BackUp: tag = "RUN"; text = tr("Copying encrypted backup"); break;
    case Recover: tag = "RUN"; text = tr("Restoring encrypted files"); break;
    case Test: tag = "FHE"; text = tr("Running the ProkyonFHE self-check…"); break;
    case Encrypt: tag = "RUN"; text = tr("Encrypting a copy"); break;
    case Compare: tag = "CHK"; text = tr("Reading back and comparing bytes"); break;
    case Imported: tag = "OK"; text = tr("Copy matches source"); break;
    case Exported: tag = "OK"; text = tr("Readable copy verified outside the vault"); break;
    case TransferInterrupted: tag = "WARN"; text = tr("Transfer interrupted."); break;
    case Created: tag = "OK"; text = tr("Vault created and locked"); break;
    case Unlocked: tag = "OK"; text = tr("Private view mounted"); break;
    case Locked: tag = "OK"; text = tr("Private view closed"); break;
    case Saved: tag = "OK"; text = tr("Copy matches source"); break;
    case Restored: tag = "OK"; text = tr("Desktop vault restored"); break;
    case Verified: tag = "OK"; text = tr("ProkyonFHE self-check passed"); break;
    case Failed: tag = "ERR"; text = tr("Action failed. Check the message above."); break;
    case TerminalFailed: tag = "WARN"; text = tr("Terminal unlock failed"); break;
    case TerminalSuspended: tag = "WARN"; text = tr("Terminal control suspended"); break;
    case FolderSelected: tag = "SYS"; text = tr("Vault folder selected"); break;
    case StillOpen: tag = "WARN"; text = tr("Vault still open"); break;
    case Disconnected: tag = "WARN"; text = tr("Drive disconnected"); break;
    case Manual: tag = "SYS"; text = tr("Desktop selected"); break;
    case WatchError: tag = "WARN"; text = tr("Write activity unavailable"); break;
    case Write: tag = "I/O"; text = tr("Encrypted folder write detected"); break;
    case Overflow: tag = "WARN"; text = tr("Some activity events were skipped"); break;
    }
    if (m_lines.size() >= 32)
        m_lines.removeFirst();
    m_lines.append(QVariantMap{{"clock", QTime::currentTime().toString("HH:mm:ss")},
                              {"tag", tag}, {"detail", text}});
    emit changed();
    return text;
}

void Activity::clear() {
    m_lines.clear();
    emit changed();
}

void Activity::watch(const QString &cipher) {
    stop();
    m_fd = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (m_fd < 0 || ::inotify_add_watch(m_fd, QFile::encodeName(cipher),
        IN_ONLYDIR | IN_DONT_FOLLOW | IN_MODIFY | IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF) < 0) {
        stop();
        append(WatchError);
        return;
    }
    m_reader.setSocket(m_fd);
    m_reader.setEnabled(true);
}

void Activity::stop() {
    m_reader.setEnabled(false);
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
    if (writing()) {
        m_pulse.stop();
        emit changed();
    }
}

void Activity::receive() {
    // Watch the ciphertext root only. Never inspect event names. An indication
    // of I/O is not a file count, a progress estimate or proof of durability.
    alignas(inotify_event) char buffer[16384];
    const auto size = ::read(m_fd, buffer, sizeof(buffer));
    bool modified = false, dropped = false, ended = false;
    for (ssize_t off = 0; off + ssize_t(sizeof(inotify_event)) <= size;) {
        const auto *e = reinterpret_cast<const inotify_event *>(buffer + off);
        modified |= (e->mask & (IN_MODIFY | IN_CLOSE_WRITE)) != 0;
        dropped |= (e->mask & IN_Q_OVERFLOW) != 0;
        ended |= (e->mask & (IN_IGNORED | IN_MOVE_SELF | IN_DELETE_SELF | IN_UNMOUNT)) != 0;
        off += sizeof(*e) + e->len;
    }
    if (dropped)
        append(Overflow);
    if (modified) {
        const bool burst = writing();
        m_pulse.start();
        if (!burst)
            append(Write);
    }
    if (ended) {
        stop();
        append(WatchError);
    }
}
