#include "protection.h"
#include "backend.h"
#include "backupdevice.h"
#include "backupspace.h"
#include "snapshot.h"
#include "vaultguard.h"

#include <QDir>
#include <QDateTime>
#include <QLocale>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QtConcurrentRun>
#include <algorithm>
#include <limits>
#include <sys/stat.h>

using Storage::Location;
using Result = RecoveryStore::Result;

Protection::Protection(Backend *backend, const QString &home)
    : m_app(backend), m_repo(home.isEmpty() ? QDir::homePath() : home) {
    m_hour.setInterval(60 * 60 * 1000);
    m_defer.setSingleShot(true);
    connect(&m_hour, &QTimer::timeout, this, &Protection::schedule);
    connect(&m_defer, &QTimer::timeout, this, &Protection::runScheduled);
    connect(&m_job, &QFutureWatcher<Outcome>::finished, this, &Protection::finish);
    // Backend::finished calls sync() before recording whether its Open job
    // succeeded. Only the subsequent owned, browsable view proves an unlock.
    connect(m_app, &Backend::changed, this, [this] {
        if (!m_check.version.isEmpty() && !m_check.unlocked && !checkingRestore()
            && m_app->canBrowse() && selectedRestore())
            confirmRestore(Proof::Unlock);
    });
    connect(&m_picker, &Picker::chosen, this, &Protection::picked);
    connect(&m_picker, &Picker::cancelled, this, &Protection::cancelPicker);
    connect(&m_picker, &Picker::failed, this, [this] {
        cancelPicker();
        message(tr("Could not open the file chooser."), true);
    });
}
Protection::~Protection() { m_job.waitForFinished(); }

bool Protection::ready(bool needVault) const {
    return m_app->acceptsActions() && !m_app->mounted() && m_app->known() && !m_app->compute()->busy()
        && (!needVault || (!m_key.isEmpty() && m_policy.valid && m_app->exists() && m_app->m_connected
            && m_app->m_selected.current() && VaultCatalog::keyFor(m_app->m_selected) == m_key));
}

void Protection::message(const QString &text, bool error) {
    m_error = error;
    m_note = text;
    emit changed();
}

void Protection::resetCheck() {
    ++m_checkGeneration;
    if (!m_check.version.isEmpty() && !m_restored.isEmpty() && m_keepNotice) {
        m_keepNotice = false;
        m_note.clear();
    }
    m_check = {};
    m_restored.clear();
}

bool Protection::selectedRestore() const {
    const auto &selected = m_app->m_selected;
    const auto &root = m_check.root;
    return root.inode && selected.root == root.root && selected.inode == root.inode
        && selected.device == root.device && selected.mountId == root.mountId
        && m_app->m_connected && m_app->m_selectedKey == m_check.key
        && m_check.cipher.current() && VaultCatalog::keyFor(root) == m_check.key;
}

void Protection::confirmRestore(Proof proof) {
    // An unlocked copy is writable. Neither another version with the same
    // vault identity nor a document added after restore can earn this result.
    // Read ciphertext on a worker so the user can still lock immediately.
    const auto generation = ++m_checkGeneration;
    m_check.pending = proof;
    auto *scan = new QFutureWatcher<bool>(this);
    connect(scan, &QFutureWatcherBase::finished, this, [this, scan, generation, proof] {
        scan->deleteLater();
        if (generation != m_checkGeneration) return;
        if (!scan->result() || !selectedRestore()) {
            resetCheck();
            return message(tr("The restored copy changed or could not be verified. Run Test recovery again."), true);
        }
        m_check.pending = Proof::None;
        m_check.unlocked = true;
        m_check.document = proof == Proof::Document;
        emit changed();
    });
    scan->setFuture(QtConcurrent::run([cipher=m_check.cipher, tree=m_check.tree] {
        return cipher.current() && vaultFingerprint(cipher.root, cipher.mountId) == tree && cipher.current();
    }));
    emit changed();
}

void Protection::documentCheckStarted() {
    if (!m_check.document && m_check.pending != Proof::Document) return;
    ++m_checkGeneration;
    m_check.pending = Proof::None;
    m_check.document = false;
    emit changed();
}

void Protection::documentVerified(const Location &folder) {
    // The SingleFile job can still be busy here. Bind its pinned source
    // directory to the actual live view, including nested vault folders.
    if ((!m_check.unlocked && m_check.pending != Proof::Unlock) || !selectedRestore()
        || !m_app->m_ours || m_app->lockdown() || m_app->m_lockAfter || !folder.inode || !folder.current()) return;
    const auto live = Storage::view(m_app->m_tools);
    if (!live.open() || live.path != m_app->m_view.path
        || (folder.root != live.path && !folder.root.startsWith(live.path + '/'))
        || folder.mountId != Storage::identity(live.path)
        || folder.mountId == Storage::identity(m_app->m_tools.runtime)) return;
    confirmRestore(Proof::Document);
}

void Protection::sync() {
    if (m_app->mounted() && m_guarded) { m_guarded = false; emit changed(); }
    const auto key = m_app->m_selectedKey, path = m_app->m_selected.root;
    const bool switched = m_root != path || m_key != key;
    if (!m_check.version.isEmpty() && (!m_check.root.current() || !m_check.cipher.current()
        || ((switched || path == m_check.root.root) && !selectedRestore()))) {
        resetCheck();
        if (!switched) message(tr("The restored vault changed. Run Test recovery again."), true);
    }
    if (!switched) return;
    m_root = path;
    m_key = key;
    ++m_generation;
    m_history.clear();
    m_listing = false;
    m_guarded = false;
    m_restored.clear();
    m_externalCheck.clear();
    m_waitingDrive = false;
    m_keepNotice = false;
    m_policy = m_repo.policy(m_app->m_selected, key);
    findPrevious();
    if (!busy()) message(m_policy.valid ? QString{} : tr("Protection settings could not be verified."), !m_policy.valid);
    if (m_policy.enabled()) schedule();
    emit changed();
}

bool Protection::savePolicy(const RecoveryStore::Policy &next) {
    if (!m_repo.configure(m_app->m_selected, m_key, next)) {
        message(tr("Could not save protection settings. Check folder permissions."), true);
        return false;
    }
    m_policy = next;
    m_policy.configured = true;
    m_previous.clear();
    if (next.enabled()) m_hour.start();
    emit changed();
    return true;
}

void Protection::findPrevious() {
    m_previous.clear();
    if (!policyKnown() || m_policy.configured || !m_app->folderVault()) return;
    // Only consult previously bookmarked folders. Never scan other folders
    // or infer permission to adopt another copy's backup destination.
    for (const auto &path : m_app->m_catalog.folders().keys(m_key)) {
        if (path == m_root || QFileInfo::exists(path)) continue;
        const auto p = m_repo.policy({path,{}},m_key);
        if (p.valid && p.configured && (p.enabled() || !p.recipient.isEmpty())) m_previous.insert(path,p);
    }
}

QString Protection::planSummary(const QString &path) const {
    if (!m_previous.contains(path)) return {};
    const auto p = m_previous.value(path);
    QStringList items{p.recipient.isEmpty() ? tr("Standard") : tr("Ninefold")};
    if (p.guard) items << tr("Deletion guard");
    if (p.automatic) items << tr("Automatic local snapshots");
    if (!p.target.isEmpty()) items << tr("Approved external drive");
    if (!p.pendingTree.isEmpty()) items << tr("Backup pending");
    return items.join(" · ");
}

void Protection::reconnect(const QString &path) {
    if (!ready() || !m_previous.contains(path) || m_policy.configured) return;
    const auto live = Storage::view(m_app->m_tools);
    if (!live.known || live.open() || m_app->m_catalog.folders().value(path) != m_key
        || !m_repo.reconnect(path,m_app->m_selected,m_key,m_previous.value(path))) {
        m_policy = m_repo.policy(m_app->m_selected,m_key);
        findPrevious();
        return message(tr("Could not confirm the move. Check both locations and the saved settings."),true);
    }
    m_policy = m_repo.policy(m_app->m_selected,m_key);
    m_previous.clear();
    if (!m_policy.valid || !m_policy.configured)
        return message(tr("Protection settings could not be verified."),true);
    (void)m_app->m_catalog.forgetFolder(path);
    if (m_policy.enabled()) begin(Task::Automatic);
    else message(tr("Reconnected the backup settings for this vault."));
}

void Protection::keepSeparate() {
    if (!ready() || m_previous.isEmpty() || m_policy.configured) return;
    if (savePolicy({})) message(tr("This copy has its own settings. The previous backup plan was kept."));
}

bool Protection::recordPending(const QByteArray &tree) {
    if (tree.size()!=32 || !ninefold() || !policyKnown() || backupPending()) return false;
    auto next = m_policy;
    next.pendingTree = tree;
    return savePolicy(next);
}

bool Protection::finishBackup() {
    if (!ready() || !backupPending() || !ninefold()) return false;
    begin(Task::Resume);
    return true;
}

void Protection::dismissPending() {
    if (!ready() || !backupPending()) return;
    auto next = m_policy;
    next.pendingTree.clear();
    if (savePolicy(next)) message(tr("Reminder dismissed. Files and existing backups are unchanged."));
}

QString Protection::externalStatus() const {
    if (!enrolled()) return {};
    QStringList lines;
    if (m_waitingDrive) lines << tr("Waiting for the approved drive. Keep the app running and lock the vault to catch up.");
    if (!m_externalCheck.isEmpty()) lines << tr("Last verified this session: %1").arg(m_externalCheck);
    for (const auto &v : m_history) {
        if (v.key != m_key) continue;
        const auto bytes = BackupSpace::estimate(v.bytes,ninefold());
        if (bytes && bytes <= quint64(std::numeric_limits<qint64>::max()))
            lines << tr("Estimated space for a full backup including reserve: %1. Based on the latest listed version.")
                .arg(QLocale().formattedDataSize(qint64(bytes)));
        break;
    }
    return lines.join(' ');
}

void Protection::setGuard(bool value) {
    if (value == enabled()) return;
    if ((value && !ready()) || (!value && (!m_app->canBrowse() || m_app->m_selectedKey != m_key))) return;
    auto next = m_policy;
    next.guard = value;
    if (value) {
        // A rejected preflight must not disable subsequent authenticated opens.
        begin(Task::Guard);
        return;
    }
    if (savePolicy(next)) {
        m_guarded = false;
        message(tr("Read-only protection is off for future locks."));
    }
}

void Protection::setAutomatic(bool value) {
    if (!ready() || automatic() == value) return;
    auto next = m_policy;
    next.automatic = value;
    if (!savePolicy(next)) return;
    if (value) begin(Task::Automatic);
    else message(tr("Automatic local copies are off. Existing versions are kept."));
}

void Protection::chooseNinefold() {
    if (ready() && !backupPending()) choose(Kit);
}
void Protection::exportVerification() { if (ready()) choose(Verify); }
void Protection::standard() {
    if (!ready() || !ninefold() || backupPending()) return;
    auto next = m_policy;
    next.recipient.clear();
    if (savePolicy(next)) message(tr("New snapshots use Standard. Keep the private recovery file for older Ninefold versions."));
}
bool Protection::snapshot() {
    if (!ready()) return false;
    begin(Task::Manual);
    return true;
}
QList<Location> Protection::drives(bool writable) const {
    QList<Location> result;
    for (const auto &entry : m_app->drives()) {
        const auto drive = entry.toMap();
        if (writable && !drive["writable"].toBool()) continue;
        const Location loc{drive["path"].toString(),drive["id"].toString()};
        if (loc.current() && m_app->m_volumes.contains(loc.root)) result.append(loc);
    }
    return result;
}
void Protection::enroll(const QString &id) {
    if (!ready() || backupPending()) return;
    const auto list = drives(true);
    for (const auto &drive : list) {
        if (drive.mountId != id || drive.mountId == m_app->m_selected.mountId) continue;
        begin(Task::Enroll, drive);
        return;
    }
    message(tr("Choose a different, connected writable drive."), true);
}
void Protection::forgetDrive() {
    if (!ready()) return;
    auto next = m_policy;
    next.target.clear();
    if (savePolicy(next)) {
        m_waitingDrive = false;
        m_externalCheck.clear();
        message(tr("External copies stopped. Previous backups are kept."));
    }
}

void Protection::schedule() {
    m_due = true;
    if (!m_defer.isActive()) m_defer.start(150);
}

void Protection::runScheduled() {
    if (!m_due || m_app->mounted()) return;
    if (m_pendingLock && !m_app->busy()) return onLock();
    if (m_app->busy() || m_app->compute()->busy()) {
        m_defer.start(1500);
        return;
    }
    m_due = false;
    if (!m_app->known() || !QFileInfo::exists(m_repo.root())) return;
    if (!m_hour.isActive()) m_hour.start();
    if ((ready() && m_policy.enabled()) || !drives(true).isEmpty() || !m_app->m_catalog.folders().isEmpty()
        || m_app->m_home.root != m_app->m_selected.root) begin(Task::Automatic);
}

void Protection::onLock() {
    m_pendingLock = m_policy.enabled() && !m_app->mounted();
    if (m_pendingLock && !m_app->busy() && m_app->known()) {
        // Protection has priority over a cancelled computation winding down.
        m_pendingLock = false;
        m_due = false;
        begin(Task::Automatic);
    } else if (m_pendingLock || m_due) schedule();
}

void Protection::updateList() {
    m_listing = true;
    const auto generation = ++m_generation;
    emit changed();
    auto *scan = new QFutureWatcher<QList<RecoveryStore::Version>>(this);
    connect(scan, &QFutureWatcherBase::finished, this, [this, scan, generation] {
        scan->deleteLater();
        if (generation != m_generation) return;
        m_listing = false;
        m_history = scan->result();
        emit changed();
    });
    scan->setFuture(QtConcurrent::run([store=m_repo, key=m_key, available=drives(false)] {
        auto entries = store.history(key);
        for (const auto &drive : available) entries.append(store.history(key,drive));
        std::sort(entries.begin(),entries.end(),[](const auto &a,const auto &b){return a.id > b.id;});
        return entries;
    }));
}
void Protection::refresh() { if (!m_app->lockdown() && !busy()) updateList(); }
QVariantList Protection::history() const {
    QVariantList entries;
    for (const auto &v : m_history) {
        auto entry = v.display();
        entry.insert("selectedVault", !m_key.isEmpty() && m_key == v.key);
        entries.append(entry);
    }
    return entries;
}

void Protection::choose(Pick kind) {
    m_pick = kind;
    emit changed();
    switch (kind) {
    case Verify: m_picker.open(false,true,tr("Save the public verification key in a separate folder")); break;
    case Kit: m_picker.open(false,true,tr("Save the private recovery file in a separate private folder")); break;
    case Package: m_picker.open(false,true,tr("Choose a version folder named v1-…")); break;
    case Secret: m_picker.open(false,false,tr("Choose the original .prokyon-key file")); break;
    case Destination: m_picker.open(false,true,tr("Choose where to create a separate restored vault")); break;
    case Idle: break;
    }
}
void Protection::clearRequest() {
    m_drill = {};
    m_kit.clear();
    m_expected.clear();
    m_package.clear();
}
void Protection::cancelPicker() {
    if (m_pick == Idle) return;
    m_pick = Idle;
    const bool cancelledDrill = !m_drill.id.isEmpty();
    clearRequest();
    m_picker.cancel();
    if (cancelledDrill) message(tr("Recovery check cancelled. No archive was verified."));
    emit changed();
    emit settled();
}
bool Protection::recover(const QString &id) {
    if (!ready(false)) return false;
    resetCheck();
    clearRequest();
    for (const auto &entry : m_history) {
        if (entry.id != id || Storage::identity(entry.path) != entry.mount) continue;
        m_expected = entry.id;
        m_package = entry.path;
        choose(entry.recipient.isEmpty() ? Destination : Secret);
        return true;
    }
    message(tr("That version is unavailable. Refresh the history and try again."),true);
    return false;
}
bool Protection::checkRecovery(const QString &id) {
    if (!ready(false)) return false;
    resetCheck();
    clearRequest();
    for (const auto &entry : m_history) {
        if (entry.id != id || Storage::identity(entry.path) != entry.mount) continue;
        m_drill = entry;
        m_expected = id;
        m_package = entry.path;
        choose(Secret);
        return true;
    }
    message(tr("That version is unavailable. Refresh the history and try again."),true);
    return false;
}
void Protection::importVersion() {
    if (!ready(false)) return;
    resetCheck();
    clearRequest();
    choose(Package);
}
void Protection::picked(const QString &path) {
    const auto choice = m_pick;
    if (choice == Idle) return;
    m_pick = Idle;
    if (!ready(choice == Kit || choice == Verify)) {
        clearRequest();
        message(tr("The vault changed. Select it again."),true);
        return;
    }
    if (choice == Package) {
        m_package = path;
        choose(Secret);
        return;
    }
    if (choice == Secret) {
        m_kit = path;
        choose(Destination);
        return;
    }
    const auto folder = Backend::folderAt(path, m_app->m_tools.runtime);
    if (!folder.inode) {
        clearRequest();
        message(tr("Choose a private folder outside the vault and its backups."),true);
        return;
    }
    if (choice == Verify) return begin(Task::Export,folder);
    if (choice == Kit && enrolled()) {
        for (const auto &disk : drives(true)) {
            if (disk.mountId == folder.mountId && BackupDevice::matches(disk,m_policy.target)) {
                message(tr("Save the private recovery file away from the backup drive."),true);
                return;
            }
        }
    }
    begin(choice == Kit ? Task::Setup : m_drill.id.isEmpty() ? Task::Restore : Task::Drill,folder);
}
bool Protection::openRestored() {
    if (!ready(false) || m_restored.isEmpty()) return false;
    if (!m_check.version.isEmpty()) {
        const auto root = m_check.root;
        const auto key = m_check.key;
        if (m_check.cipher.current() && m_app->selectFolder(root,key) && selectedRestore()) return true;
        resetCheck();
        message(tr("Could not confirm the restored vault. Run Test recovery again."), true);
        return false;
    }
    const auto location = m_restored;
    return m_app->selectFolder(location);
}

void Protection::begin(Task task, Location folder) {
    if (busy()) return;
    const auto loc = m_app->m_selected;
    const auto key = m_key;
    const auto versions = drives(true);
    QList<Location> otherSources;
    if (task == Task::Automatic) {
        // A registered destination can arrive while a different vault is
        // selected. Consult only the desktop and explicitly saved locations.
        auto add = [&](const Location &source) {
            if (!source.root.isEmpty() && source.root != loc.root) otherSources.append(source);
        };
        add(m_app->m_home);
        for (const auto &path : m_app->m_catalog.folders().keys()) {
            const auto id = Storage::identity(path);
            if (!id.isEmpty()) add({path,id});
        }
        for (const auto &drive : versions) add(drive);
    }
    m_task = task;
    m_jobFailed = false;
    m_jobKey = key;
    m_jobSource = loc;
    m_working = true;
    if (task != Task::Automatic) m_keepNotice = false;
    if (task == Task::Restore || task == Task::Drill) resetCheck();
    if (m_keepNotice) emit changed();
    else if (task == Task::Guard) message(tr("Checking Linux file permissions…"));
    else if (task == Task::Restore || task == Task::Drill) message(tr("Verifying and restoring a separate vault…"));
    else message(tr("Checking protected copies. Keep the drives connected."));
    const auto tree = task == Task::FileBackup || task == Task::Resume ? m_policy.pendingTree : QByteArray{};
    m_job.setFuture(QtConcurrent::run([task, store=m_repo, folder, loc, key, versions, otherSources, tree,
                                     policy=m_policy, package=m_package, kit=m_kit, expected=m_expected,
                                     tools=m_app->m_tools, drill=m_drill]() mutable {
        Outcome outcome;
        auto fail = [&](Result result) { outcome.result = result; return outcome; };
        const auto closed = Storage::view(tools);
        if (!closed.known || closed.open()) return fail(Result::Changed);
        if (task == Task::FileBackup || task == Task::Resume) {
            const auto live = store.policy(loc,key);
            if (tree.isEmpty() || !live.valid || live.pendingTree != tree || policy.recipient.size()!=32
                || live.recipient != policy.recipient || live.guard != policy.guard
                || live.target != policy.target || live.automatic != policy.automatic) return fail(Result::Changed);
        }
        if (task == Task::Export) {
            outcome.path = store.exportVerification(folder);
            return fail(outcome.path.isEmpty() ? Result::Key : Result::Saved);
        }
        if (task == Task::Restore) {
            outcome.result = store.recover(package,kit,folder,outcome.path,expected,&outcome.pieces);
            return outcome;
        }
        if (task == Task::Drill) {
            // Require portable credentials even on the original PC. Pin the
            // chosen record too, so a different import cannot earn its badge.
            if (kit.isEmpty() || expected.isEmpty() || drill.verifiedBy.size()!=32) return fail(Result::Key);
            if (expected != drill.id || drill.key.isEmpty() || drill.hash.size()!=32
                || package != drill.path || Storage::identity(package) != drill.mount) return fail(Result::Changed);
            QTemporaryDir clean;
            if (!clean.isValid()) return fail(Result::Io);
            RecoveryStore profile(clean.path());
            outcome.result = profile.recover(package,kit,folder,outcome.path,expected,&outcome.pieces,drill.verifiedBy);
            if (outcome.result != Result::Saved) return outcome;
            outcome.root = Backend::folderAt(outcome.path,tools.runtime);
            struct stat info{};
            if (!outcome.root.inode || outcome.root.mountId != folder.mountId
                || ::lstat(QFile::encodeName(outcome.root.cipher()),&info) || !S_ISDIR(info.st_mode) || !info.st_ino)
                return fail(Result::Changed);
            outcome.cipher = {outcome.root.cipher(),folder.mountId,info.st_ino,info.st_dev};
            return outcome;
        }
        if (task != Task::Automatic || policy.enabled()) {
            if (!policy.valid || key.isEmpty() || Storage::inspect(loc) != Storage::State::Ready
                || VaultCatalog::keyFor(loc) != key) return fail(Result::Changed);
            if (task == Task::Guard || policy.guard) {
                if (!VaultGuard::protect(loc.cipher()) || !VaultGuard::isProtected(loc.cipher()))
                    return fail(Result::Guard);
                outcome.protectedTree = true;
            }
            if (task == Task::Guard) {
                policy.guard = true;
                if (!store.configure(loc,key,policy)) {
                    (void)VaultGuard::allowWrites(loc.cipher());
                    return fail(Result::Guard);
                }
                return outcome;
            }
            if (task == Task::Setup) {
                outcome.path = store.makeKit(folder,policy.recipient);
                if (outcome.path.isEmpty() || !store.configure(loc,key,policy)) return fail(Result::Key);
            }
            if (task == Task::Enroll) {
                policy.target = BackupDevice::enroll(folder);
                if (policy.target.isEmpty() || !store.configure(loc,key,policy)) return fail(Result::Invalid);
            }
        }
        auto save = [&](const Location &source, const QString &vaultKey, const RecoveryStore::Policy &prefs,
                        const Location &target, bool force) {
            auto result = store.save(source,vaultKey,prefs,target,force,tree);
            if (source.root == loc.root && (result == Result::Saved || result == Result::Current)) {
                if (target.root.isEmpty()) outcome.localVerified = true;
                else outcome.externalVerified = true;
            }
            if (result == Result::Saved) {
                if (target.root.isEmpty()) outcome.savedLocal = true;
                else outcome.savedExternal = true;
            } else if (result != Result::Current) outcome.result = result;
        };
        auto external = [&](const Location &source, const QString &vaultKey, const RecoveryStore::Policy &prefs) {
            if (prefs.target.isEmpty()) return;
            for (const auto &drive : versions) {
                if (drive.mountId != source.mountId && BackupDevice::matches(drive,prefs.target)) {
                    if (source.root == loc.root) outcome.externalAttempted = true;
                    save(source,vaultKey,prefs,drive,false);
                    return;
                }
            }
            if (source.root == loc.root) outcome.missingDrive = true;
        };
        if (task != Task::Automatic || policy.enabled()) {
            const bool force = task == Task::Manual || task == Task::FileBackup;
            if (policy.automatic || force || task == Task::Setup || task == Task::Resume)
                save(loc,key,policy,{},force);
            external(loc,key,policy);
        }
        for (const auto &other : otherSources) {
            if (Storage::inspect(other) != Storage::State::Ready) continue;
            const auto id = VaultCatalog::keyFor(other);
            if (id.isEmpty()) continue;
            const auto prefs = store.policy(other,id);
            if (!prefs.valid || !prefs.enabled()) continue;
            if (prefs.guard && !VaultGuard::protect(other.cipher())) {
                outcome.result = Result::Guard;
                continue;
            }
            if (prefs.automatic) save(other,id,prefs,{},false);
            external(other,id,prefs);
        }
        return outcome;
    }));
}

void Protection::finish() {
    auto outcome = m_job.result();
    if (m_task != Task::Export && m_task != Task::Restore && m_task != Task::Drill && !m_jobKey.isEmpty()
        && (m_jobKey != m_key || m_jobSource.root != m_root || !m_jobSource.current()
            || VaultCatalog::keyFor(m_jobSource) != m_jobKey)) {
        outcome.protectedTree = false;
        outcome.savedLocal = false;
        outcome.localVerified = outcome.externalVerified = false;
        outcome.missingDrive = outcome.externalAttempted = false;
        outcome.result = Result::Changed;
    }
    m_working = false;
    if (m_task == Task::Drill && outcome.result == Result::Saved) {
        if (m_jobSource.root != m_root || m_jobKey != m_key || !outcome.cipher.current()
            || VaultCatalog::keyFor(outcome.root) != m_drill.key) {
            outcome.result = Result::Changed;
        } else {
            m_check.version = m_drill.id;
            m_check.at = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
            m_check.root = outcome.root;
            m_check.cipher = outcome.cipher;
            m_check.key = m_drill.key;
            m_check.tree = m_drill.hash;
        }
    }
    clearRequest();
    const auto previous = m_policy;
    m_policy = m_repo.policy(m_app->m_selected,m_key);
    if (m_policy.configured) m_previous.clear();
    if (enabled() && m_task != Task::Restore && m_task != Task::Drill && m_task != Task::Export)
        m_guarded = outcome.protectedTree && !m_app->mounted();
    if (previous.target != m_policy.target) {
        m_externalCheck.clear();
        m_waitingDrive = false;
    }
    if (outcome.externalAttempted) m_waitingDrive = false;
    if (outcome.missingDrive) m_waitingDrive = true;
    if (outcome.externalVerified) {
        m_waitingDrive = false;
        m_externalCheck = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
    }
    bool reminderFailed = false;
    if (outcome.localVerified && backupPending() && (m_task == Task::FileBackup || m_task == Task::Resume)
        && m_policy.pendingTree == previous.pendingTree && m_policy.recipient == previous.recipient) {
        auto next = m_policy;
        next.pendingTree.clear();
        if (m_repo.configure(m_app->m_selected,m_key,next)) m_policy = next;
        else reminderFailed = true;
    }
    if (m_policy.enabled() && !m_hour.isActive()) m_hour.start();
    QString text;
    bool error = true;
    switch (outcome.result) {
    case Result::Saved:
    case Result::Current:
        error = false;
        if (m_task == Task::Restore || m_task == Task::Drill) {
            m_restored = outcome.path;
            text = tr("Restored a separate vault at %1. Unlock it with the original passphrase.").arg(m_restored);
            if (m_task == Task::Drill) text = tr("Signed backup restored using your saved key in a clean profile on this PC. Choose Open restored vault to test the vault passphrase.");
        } else if (m_task == Task::Export) text = tr("Public verification key saved at %1. Keep it separately.").arg(outcome.path);
        else if (m_task == Task::Guard) text = tr("Linux read-only permissions verified.");
        else if (m_task == Task::Resume && outcome.localVerified) text = tr("Ninefold backup verified. The readable original remains outside.");
        else if (outcome.savedExternal && outcome.savedLocal) text = tr("Local and external versions saved and verified.");
        else if (outcome.savedExternal) text = tr("External backup saved and verified. Eject the drive before disconnecting it.");
        else if (outcome.savedLocal) text = tr("Local version saved and verified.");
        else text = tr("Checked for changes. No new version needed.");
        if (outcome.missingDrive) text += ' ' + tr("Connect the approved drive for its next backup.");
        break;
    case Result::Invalid: text = tr("Check the vault and choose a supported Linux drive with private permissions."); break;
    case Result::Changed: text = tr("The vault or drive changed. Check the connection and retry."); break;
    case Result::NoSpace: text = tr("Backup paused. Make more space on the destination."); break;
    case Result::Key: text = tr("Check the recovery key file and private folder permissions."); break;
    case Result::Guard: text = tr("Read-only protection could not be verified. Check permissions and filesystem support."); break;
    case Result::Damaged: text = tr("Version could not be verified. Check the key and backup or try another version."); break;
    case Result::Io: text = tr("Copy could not be verified. Check available space and drive permissions."); break;
    }
    if (m_task == Task::Resume && outcome.result == Result::Changed)
        text = tr("The vault or backup settings changed. Check the encrypted copy before approving a new snapshot.");
    if (outcome.externalAttempted && !outcome.externalVerified && m_task != Task::FileBackup && m_task != Task::Resume)
        text = tr("External backup not verified.") + ' ' + text;
    if (outcome.pieces.degraded()) {
        const auto describe = [](const QList<int> &indices) {
            QStringList list;
            for (int i : indices) list << QString::number(i);
            return list.join(", ");
        };
        if (!error) text += ' ' + tr("Reduced redundancy. At least %1 of 9 pieces verified per stripe. Keep a new independent backup.").arg(outcome.pieces.minimum);
        if (!outcome.pieces.missing.isEmpty()) text += ' ' + tr("Missing pieces: %1.").arg(describe(outcome.pieces.missing));
        if (!outcome.pieces.unreadable.isEmpty()) text += ' ' + tr("Unreadable pieces: %1.").arg(describe(outcome.pieces.unreadable));
        if (!outcome.pieces.wrongLength.isEmpty()) text += ' ' + tr("Unexpected size: %1.").arg(describe(outcome.pieces.wrongLength));
    }
    // FileBackup saves the local version first. Only a subsequent external
    // copy can fail after that commit while the source is still current.
    const bool externalFailed = (m_task == Task::FileBackup || m_task == Task::Resume) && outcome.localVerified && error;
    if (externalFailed)
        text = tr("Local Ninefold backup verified. External backup failed. The readable original remains outside.") + ' ' + text;
    if (m_task == Task::Setup && !outcome.path.isEmpty())
        text += ' ' + tr("Keep this private recovery file offline and separate from backups: %1").arg(outcome.path);
    if (reminderFailed) {
        text += ' ' + tr("Backup verified, but the reminder could not be cleared.");
        error = true;
    }
    m_jobFailed = error;
    if (!m_policy.valid && m_task == Task::Automatic)
        message(tr("Protection settings could not be verified."), true);
    else if (m_keepNotice && !error) emit changed();
    else {
        m_keepNotice = m_task == Task::Setup || m_task == Task::Restore || m_task == Task::Drill || m_task == Task::Export || m_task == Task::Resume;
        message(text,error);
    }
    updateList();
    if (m_task == Task::FileBackup) {
        // A local signed Ninefold version is required even when an external
        // backup is also configured. An external failure remains visible.
        m_app->m_single.snapshotFinished(outcome.savedLocal, externalFailed);
    }
    emit settled();
    if (m_due) schedule();
}
