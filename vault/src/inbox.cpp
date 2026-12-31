#include "inbox.h"

Inbox::Inbox(const Storage::Tools &tools) : m_scan(tools) {
    m_timer.setInterval(2000);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        if (!m_scan.busy() && m_inFlight.isEmpty()) m_scan.refresh();
    });
    connect(&m_scan, &FileBrowser::changed, this, &Inbox::scanned);
}

void Inbox::start(const Storage::Location &from, const Storage::Location &to,
                  const QString &view, const QString &label, bool postQuantum) {
    if (active()) return;
    m_from = from;
    m_to = to;
    m_label = label;
    m_postQuantum = postQuantum;
    m_scan.setView(view);
    m_initial = true;
    m_notice.clear();
    m_timer.start();
    m_scan.chooseLocalFolder(from.root);
    emit changed();
}

void Inbox::stop(const QString &reason) {
    m_timer.stop();
    m_scan.clear();
    m_seen.clear();
    m_excluded.clear();
    m_copied.clear();
    m_failed.clear();
    m_issues.clear();
    m_inFlight.clear();
    m_label.clear();
    m_from = m_to = {};
    m_verified = 0;
    m_notice = reason;
    emit changed();
}

void Inbox::scanned() {
    if (!active() || m_scan.busy() || !m_inFlight.isEmpty()) return;
    const auto current = m_scan.preview();
    if (!current.inode || current.root != m_from.root || current.inode != m_from.inode
        || current.device != m_from.device || current.mountId != m_from.mountId
        || !m_from.current() || m_scan.truncated()) {
        stop(tr("Auto-protect stopped. Check the folders and the 500-item limit."));
        return;
    }
    // FileBrowser checks the root mount. Avoid touching the vault subfolder
    // here as it resets the filesystem idle timer. Workspace checks it at copy.
    const auto rows = m_scan.rows();
    QSet<QString> names;
    for (const auto &v : rows) names.insert(v.toMap()["name"].toString());
    QHash<QString, Pending> next;
    QVariantMap stable;
    bool notify = m_initial;
    for (const auto &v : rows) {
        const auto row = v.toMap();
        const auto name = row["name"].toString(), stamp = row["stamp"].toString();
        if (m_initial) m_excluded.insert(name);
        if (m_copied.contains(name)) {
            if (m_copied.value(name) != stamp && !m_issues.contains(name)) {
                m_issues.insert(name, tr("Changed since copy. Review the newer original."));
                --m_verified;
                notify = true;
            }
            continue;
        }
        if (m_excluded.contains(name) || stamp.isEmpty() || row["status"] != "outside"
            || row["size"].toLongLong() <= 0 || m_failed.value(name) == stamp
            || name.endsWith(".pqkey") || name.endsWith(".identity") || name.endsWith(".prokyon-key")
            || (m_postQuantum && (name.endsWith(".age") || name.endsWith(".pqk")))
            || name.endsWith(".part") || name.endsWith(".crdownload") || name.endsWith(".tmp")
            || name.endsWith('~') || names.contains(name + ".part") || names.contains(name + ".crdownload"))
            continue;

        // One quiet window per observed version. Timestamps alone can't
        // prove a writer has finished. Keep observing after verification.
        const auto previous = m_seen.constFind(name);
        if (previous == m_seen.cend() || previous->stamp != stamp)
            next.insert(name, Pending{stamp, QDeadlineTimer(6000, Qt::PreciseTimer)});
        else {
            next.insert(name, *previous);
            if (stable.isEmpty() && previous->quiet.hasExpired()) stable = row;
        }
    }
    m_seen = std::move(next);
    m_initial = false;
    if (notify) emit changed();
    if (!m_suspended && !stable.isEmpty()) emit candidate(stable);
}

QStringList Inbox::issues() const {
    QStringList result;
    for (auto it = m_issues.cbegin(); it != m_issues.cend(); ++it)
        result.append(it.key() + QStringLiteral(" — ") + it.value());
    return result;
}

void Inbox::complete(bool ok, const QString &reason) {
    if (!active() || m_inFlight.isEmpty()) return;
    const auto name = std::exchange(m_inFlight, {});
    const auto stamp = m_seen.take(name).stamp;
    if (ok) {
        m_failed.remove(name);
        m_issues.remove(name);
        m_copied.insert(name, stamp);
        ++m_verified;
    } else {
        // Retry changed sources after their new stamp settles. Never spin on
        // a persistent error or overwrite an existing destination.
        m_failed.insert(name, stamp);
        m_issues.insert(name, reason.isEmpty() ? tr("Copy unconfirmed. Check both folders.") : reason);
    }
    if (m_excluded.size() + m_copied.size() + m_failed.size() >= 2000) {
        stop(tr("Session limit reached. Review the copies before restarting auto-protect."));
        return;
    }
    emit changed();
}
