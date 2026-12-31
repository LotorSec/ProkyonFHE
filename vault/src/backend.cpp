#include "backend.h"
#include "snapshot.h"
#include "secretbuffer.h"
#include <QStringEncoder>
#include "terminalclient.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QRegularExpression>
#include <QUrl>
#include <QtConcurrentRun>
#include <sys/stat.h>
#include <utility>
#include <unistd.h>

using namespace Storage;

namespace {
QString lastBackup(const QString &root) {
    static const QRegularExpression pattern("^Prokyon Backup [0-9]{8}-[0-9]{6}-[0-9]{3}Z$");
    const auto dirs = QDir(root).entryList({"Prokyon Backup *"}, QDir::Dirs | QDir::NoSymLinks,
                                          QDir::Name | QDir::Reversed);
    for (const auto &item : dirs)
        if (pattern.match(item).hasMatch())
            return item;
    return {};
}
}

Backend::Backend(Tools tools, QString home)
    : m_tools(std::move(tools)), m_compute(&m_activity, home), m_catalog(home), m_files(m_tools), m_desk(this, m_tools), m_single(this, m_tools.runtime), m_privateView(this),
      m_protection(this, home) {
    if (home.isEmpty())
        home = QDir::homePath();
    m_home = m_selected = Location{home, identity(home)};
    connect(this, &Backend::lockdownChanged, &m_compute, &ComputeJob::setLockdown);
    for (auto *browser : {&m_files, m_desk.local(), m_desk.vault()})
        connect(this, &Backend::lockdownChanged, browser, &FileBrowser::setLockdown);
    connect(&m_protection, &Protection::changed, this, &Backend::changed);
    connect(&m_protection, &Protection::settled, this, [this] {
        if (m_lockAfter && !busy()) {
            m_lockAfter = false;
            if (mounted()) lock();
        }
        if (!m_closing || busy()) return;
        m_closing = false;
        if (known() && !mounted() && !m_protection.m_jobFailed) emit closeReady();
        else emit attention();
    });
    m_terminalGuard = m_catalog.terminalGuard();
    m_lockRetryTimer.setInterval(5000);
    connect(&m_lockRetryTimer, &QTimer::timeout, this, &Backend::retryLock);
    m_retryTimer.setInterval(1000);
    connect(&m_retryTimer, &QTimer::timeout, this, [this] {
        refreshLimit();
        emit changed();
    });
    m_available = available(m_tools);
    m_activity.append(m_available ? Activity::Online : Activity::NoEngine);
    m_activity.append(Activity::CheckDrive);
    connect(this, &Backend::changed, this, [this] {
        const bool viewing = !lockdown() && mounted() && m_ours && m_connected && m_action != Close && m_report != ErrorClose;
        const QString path = viewing ? m_view.path : QString();
        if (path != m_browsableView) {
            if (path.isEmpty()) emit accessEnding();
            m_browsableView = path;
            m_files.setView(path);
            m_desk.setView(path);
        }
    });
    connect(this, &Backend::clearFields, &m_files, &FileBrowser::clear);
    connect(&m_privateView, &PrivateView::changed, this, &Backend::changed);
    connect(&m_single, &SingleFile::changed, this, &Backend::changed);
    connect(&m_single, &SingleFile::settled, this, [this] {
        if (m_lockAfter) {
            m_lockAfter = false;
            lock();
            if (m_closing && !busy()) {
                m_closing = false;
                if (known() && !mounted()) emit closeReady();
                else emit attention();
            }
        }
    });
    connect(&m_picker, &Picker::chosen, this, &Backend::addSelected);
    connect(&m_picker, &Picker::cancelled, this, &Backend::dismissPicker);
    connect(&m_picker, &Picker::failed, this, [this] {
        if (m_action == Pick) {
            clearPick();
            report(ErrorPicker);
        }
    });
    connect(&m_job, &QFutureWatcher<bool>::finished, this, &Backend::finished);
    connect(&m_volumes, &Volumes::changed, this, [this] {
        m_protection.schedule();
        if ((external() || folderVault()) && !present()) {
            m_activity.append(Activity::Disconnected);
            autoLock();
        }
        scanVaults();
        update();
    });
    // gocryptfs can idle-unmount independently of our own lock command.
    m_events.setFileName("/proc/self/mounts");
    if (m_events.open(QIODevice::ReadOnly)) {
        connect(&m_notifier, &QSocketNotifier::activated, this, [this] { update(); });
        m_notifier.setSocket(m_events.handle());
        m_notifier.setEnabled(true);
    }
    scanVaults();
    update();
    if (mounted()) m_activity.append(Activity::StillOpen);
    else m_protection.schedule();
}
bool Backend::present() const {
    return m_selected.current() && (!external() || m_volumes.contains(m_selected.root));
}
QString Backend::terminalHelp() const { return terminalCommandHelp(); }
void Backend::refresh(bool clearDriveNotice) {
    if (clearDriveNotice) m_driveNotice.clear();
    if (m_action != Open && !driveWorking()) {
        m_terminalGuard = m_catalog.terminalGuard();
        if (terminalBlocked()) m_access.revoke();
    }
    const auto generation = m_inventoryGeneration;
    m_volumes.refresh();
    if (generation == m_inventoryGeneration) scanVaults();
    m_available = available(m_tools);
    update();
    scanBackups();
}
void Backend::update() {
    const auto before = m_view;
    m_view = Storage::view(m_tools);
    if (before.open() && !mounted()) {
        if (!m_single.m_view.isEmpty() && m_single.m_step != SingleFile::Saving)
            m_single.cancel();
        cancelFolder();
        m_access.revoke();
        m_compute.reset();
    }
    if (before.open() && m_view.known && !mounted()) {
        ::rmdir(QFile::encodeName(before.path));
        m_ours = false;
        if (m_action == Pick) {
            clearPick();
            m_picker.cancel();
        }
        m_activity.stop();
        if (!busy()) {
            m_report = Locked;
            m_activity.append(Activity::Locked);
        }
    }
    // Some removable filesystems may renumber inodes. Only reattach a
    // closed, existing vault on the same mount with its original identity.
    if (folderVault() && !busy() && !mounted() && !m_expectedKey.isEmpty() && !m_selected.current()) {
        const auto fresh = folderAt(m_selected.root, m_tools.runtime);
        if (fresh.mountId == m_selected.mountId && inspect(fresh) == State::Ready
            && VaultCatalog::keyFor(fresh) == m_expectedKey)
            m_selected = fresh;
    }
    m_connected = present();
    m_writable = m_connected && QFileInfo(m_selected.root).isWritable();
    if (external()) {
        if (!m_connected) m_driveNotice.clear();
        for (const auto &drive : drives()) {
            const auto row = drive.toMap();
            if (row["id"] == selectedId()) {
                m_writable = m_writable && row["writable"].toBool();
                break;
            }
        }
    }
    m_localState = inspect(m_home);
    m_state = m_connected ? inspect(m_selected) : State::Invalid;
    updateVaultKeys();
    if (folderVault() && !m_expectedKey.isEmpty() && m_selectedKey != m_expectedKey) {
        m_connected = false;
        m_state = State::Invalid;
        m_selectedKey.clear();
    }
    m_protection.sync();
    if (before.open() && known() && !mounted() && m_action != Close) {
        m_protection.onLock();
    }
    if (known() && !mounted()) {
        m_lockRetryTimer.stop();
        m_retryExpired = false;
    }
    refreshLimit();
    if (!external() || !m_connected || mounted()) {
        ++m_scan;
        m_scanningBackups = false;
        m_backup.clear();
    }
    if (before.open() && !mounted())
        scanBackups();
    emit changed();
}
void Backend::scanBackups() {
    if (!external() || !m_connected || mounted())
        return;
    const auto generation = ++m_scan;
    m_scanningBackups = true;
    auto *scan = new QFutureWatcher<QString>(this);
    connect(scan, &QFutureWatcher<QString>::finished, this, [this, scan, generation] {
        scan->deleteLater();
        if (generation != m_scan || !m_connected || mounted())
            return;
        m_scanningBackups = false;
        m_backup = scan->result();
        emit changed();
    });
    scan->setFuture(QtConcurrent::run([target=m_selected] {
        return target.current() ? lastBackup(target.root) : QString();
    }));
}

QString Backend::label() const {
    return external() || folderVault() ? QFileInfo(m_selected.root).fileName() : tr("This computer");
}
void Backend::report(Report result) {
    m_report = result;
    if (result >= BadPassword && result <= ErrorSample) m_activity.append(Activity::Failed);
    emit changed();
}
void Backend::refreshLimit() {
    m_limit = {};
    if (exists() && m_connected && !mounted())
        m_limit = UnlockLimit::check(m_tools.runtime, m_selectedKey);
    if (m_limit.seconds > 0 || !m_limit.available) {
        if (!m_retryTimer.isActive()) m_retryTimer.start();
    } else {
        m_retryTimer.stop();
    }
}

bool Backend::ready() const {
    return known() && acceptsActions() && !mounted() && !unlockPaused() && m_available && m_writable && m_state != State::Invalid;
}
bool Backend::canBackup() const {
    return known() && acceptsActions() && !mounted() && external() && m_writable && m_localState == State::Ready;
}
bool Backend::canRestore() const {
    return known() && acceptsActions() && !mounted() && external() && m_connected && !m_backup.isEmpty()
           && m_localState == State::Missing;
}
bool Backend::failed() const {
    return (!busy() || m_retrying) && (unlockPaused() || !known() || !m_connected || !m_available || !m_writable || m_state == State::Invalid
        || (mounted() && !m_ours) || (m_report >= BadPassword && m_report <= ErrorSample));
}
bool Backend::messageIsError() const {
    // A verified restore can succeed even when its source is read-only.
    // Keep device health separate, and respect message()'s higher-priority warnings.
    if (known() && m_connected && (!mounted() || m_ours)
        && (backupVerified() || restoreVerified() || sampleVerified()))
        return false;
    return failed();
}
QString Backend::message() const {
    switch (m_action) {
    case DeskJob: return m_desk.notice();
    case Pick:
        if (m_pickMode == ProtectedFile) return tr("Choose one local file for a post-quantum copy in the vault.");
        if (m_pickMode != File) return tr("Choose a folder");
        return tr("Choose one file to encrypt. Your original will stay where it is.");
    case Import:
        if (folderImport()) return tr("Encrypting and verifying the folder. Keep the drive connected.");
        return tr("Encrypting and checking the copy. Keep the drive connected.");
    case PairDrive: return tr("Pairing this drive…");
    case ForgetDrive: return tr("Removing this pairing…");
    case Init: return tr("Creating the encrypted folder…");
    case Open: return tr("Unlocking…");
    case Close:
        if (m_retrying) break; // Still open until the view is gone.
        return tr("Locking…");
    case Sample: return tr("Running the ProkyonFHE self-check…");
    case Backup: case Restore: return tr("Copying and verifying encrypted files. Keep the drive connected.");
    default: break;
    }
    if (!known()) return tr("Could not verify the mount state. Check the user session before continuing.");
    if (m_report == ErrorClose) {
        if (lockRetry())
            return tr("Still open. Retrying until %1. Close files and terminals in the vault.")
                .arg(QTime::currentTime().addMSecs(int(m_lockRetryUntil.remainingTime())).toString("HH:mm"));
        if (m_retryExpired)
            return tr("Retries ended. The vault is still open. Close files and terminals, then lock it again.");
        return tr("Still open. Close files and terminals in the vault, then try locking again.");
    }
    if (mounted() && !m_ours) return tr("A previous session is still mounted. Lock it before continuing.");
    if (!m_limit.available || (m_report == ErrorLimit && !m_limit.seconds))
        return tr("Could not verify the attempt limit. Check your login session before retrying.");
    if (m_limit.seconds > 0)
        return tr("Unlock failed. Try again in %1 s. Attempts remaining: %2 of 5.").arg(m_limit.seconds).arg(attemptsRemaining());
    if (m_report == ErrorInvalidFolder) return tr("An existing folder could not be verified. Nothing will be replaced.");
    if (m_report == ErrorLocation) return tr("Choose a local folder outside encrypted storage. Check permissions and avoid symbolic links.");
    if (folderSaveWarning()) return tr("Vault available, but the folder could not be saved to your list. Choose the folder again next time.");
    if (m_report == ErrorFolder) return tr("Folder copy not verified. Check space, links, nested vaults, private key files and file access. The original is unchanged.");
    if (m_report == FolderImported && m_connected) return tr("Folder copy verified. The original folder is still outside the vault.");
    if (!m_connected) return tr("Drive disconnected or changed. Select the drive again.");
    if (m_report == Verified) return tr("ProkyonFHE self-check passed. No vault files were read.");
    if (m_report == ErrorSample) return tr("The ProkyonFHE check failed. Check the installed worker.");
    if (m_report == ErrorCopy) return tr("Copy could not be verified. Check the drive, free space and folder contents.");
    if (m_report == Saved) return tr("Backup bytes match. Eject, reconnect and test a restore.");
    if (m_report == Restored) return tr("Desktop vault restored. Select This computer to unlock it.");
    if (!m_available) return tr("Check the installed gocryptfs helper, FUSE and session directory.");
    if (!m_writable) return tr("This location is read-only. Choose a writable drive.");
    if (m_state == State::Invalid) return tr("An existing folder could not be verified. Nothing will be replaced.");
    switch (m_report) {
    case ErrorFile: return tr("Could not verify the copy. Check free space and access. The original is unchanged.");
    case ErrorProtectedFile: return tr("Could not start post-quantum review. Check the local file, vault and post-quantum tools.");
    case ErrorPicker: return tr("File picker unavailable. Check the desktop file chooser and try again.");
    case NameTaken: return tr("This name is already in the vault. Nothing was replaced.");
    case Imported: return tr("Copy matches the original. The original is still outside the vault.");
    case BadPassword: return exists() ? tr("Enter your existing passphrase on one line, up to 255 bytes.")
                                        : tr("Use at least 15 characters, at most 255 bytes, on one line.");
    case Mismatch: return tr("The passphrases do not match.");
    case ErrorInit: return tr("Could not confirm creation. Refresh before retrying. Existing files are preserved.");
    case ErrorBrowse: return tr("Could not open the file manager.");
    case ErrorOpen: return tr("Unlock failed. Check the passphrase and drive. Attempts remaining: %1 of 5.").arg(attemptsRemaining());
    case Created: return tr("Vault created. Unlock it with your passphrase to check access.");
    case Locked: return tr("The private view is closed. Eject external drives in your file manager before unplugging.");
    default: return {};
    }
}
void Backend::select(const QString &id) {
    if (!acceptsActions() || mounted() || !known()) return;
    refresh();
    if (mounted() || !known()) return;
    if (id.startsWith("folder-")) {
        if (folderVault() && id == selectedId() && m_connected) {
            emit clearFields();
            report(Idle);
            if (exists() && !m_catalog.folders().contains(m_selected.root)) rememberCurrentFolder();
            return;
        }
        const auto folders = m_catalog.folders();
        for (auto it = folders.cbegin(); it != folders.cend(); ++it) {
            if (folderId(it.key()) != id) continue;
            selectFolder(folderAt(it.key(), m_tools.runtime), it.value());
            return;
        }
        return;
    }
    Location next;
    if (id.isEmpty()) {
        next = m_home;
    } else {
        bool found = false;
        for (const auto &drive : drives()) {
            const auto d = drive.toMap();
            if (d["id"] == id) {
                next = {d["path"].toString(), id};
                found = true;
                break;
            }
        }
        if (!found) return;
    }
    switchLocation(next);
}
void Backend::switchLocation(const Location &location, const QString &key) {
    m_driveNotice.clear();
    m_selected = location;
    m_expectedKey = key;
    cancelFolder();
    m_compute.reset();
    emit clearFields();
    m_report = Idle;
    m_copied = false;
    m_activity.append(folderVault() ? Activity::FolderSelected : external() ? Activity::Selected : Activity::Manual);
    m_backup.clear();
    update();
    scanBackups();
}
void Backend::launch(Action action, std::function<bool()> task) {
    m_driveNotice.clear();
    m_action = action;
    switch (action) {
    case Import: m_activity.append(Activity::Encrypt); break;
    case Init: m_activity.append(Activity::New); break;
    case Open: m_activity.append(Activity::Open); break;
    case Close: m_activity.append(Activity::Close); break;
    case Backup: m_activity.append(Activity::BackUp); break;
    case Restore: m_activity.append(Activity::Recover); break;
    case Sample: m_activity.append(Activity::Test); break;
    default: break;
    }
    report(Idle);
    m_job.setFuture(QtConcurrent::run(std::move(task)));
}
QString Backend::terminalNotice() const {
    if (lockdown()) return tr("Emergency lockdown. Resume access in the desktop app before pairing again.");
    if (!m_terminalGuard.available)
        return tr("Terminal access paused. Check the permissions and integrity of the local settings.");
    if (!terminalBlocked()) {
        if (m_terminalGuard.failures)
            return tr("Unsuccessful terminal unlocks: %1 of 5. Disconnect any terminal you do not recognize.")
                .arg(m_terminalGuard.failures);
        return {};
    }
    if (m_selectedKey == m_terminalGuard.key)
        return tr("Terminal access suspended after five attempts. Unlock this vault in the desktop app, then pair again.");
    for (const auto &item : vaults()) {
        const auto vault = item.toMap();
        if (vault["key"].toString() != m_terminalGuard.key) continue;
        const auto label = vault["name"].toString().isEmpty() ? vault["label"].toString() : vault["name"].toString();
        if (!label.isEmpty()) return tr("Terminal access suspended. Unlock %1 in the desktop app to restore pairing.").arg(label);
    }
    return tr("Terminal access suspended. Select the vault used for the last terminal attempt and unlock it here.");
}

QString Backend::vaultCipher() const {
    return exists() && m_connected ? cipherName(cipherProfile(m_selected.cipher())) : QString{};
}

void Backend::submit(bool create, const QString &password, const QString &repeat, bool xchacha) {
    submitPassphrase(create, password, repeat, false, xchacha);
}

void Backend::submitFromTerminal(bool create, const QString &password) {
    if (!terminalBlocked()) submitPassphrase(create, password, password, true);
}

void Backend::submitPassphrase(bool create, const QString &password, const QString &repeat, bool terminal, bool xchacha) {
    if (!acceptsActions()) return;
    refresh();
    if (!ready() || create == exists()) return;
    if (password.size() > 255 || QStringView(password).trimmed().isEmpty() || !password.isValidUtf16())
        return report(BadPassword);
    if (create && password != repeat)
        return report(Mismatch);
    auto bytes = std::make_shared<SecretBuffer>();
    QStringEncoder encoder(QStringEncoder::Utf8, QStringConverter::Flag::Stateless);
    if (!bytes->data() || encoder.requiredSpace(password.size()) > SecretBuffer::Capacity)
        return report(create ? ErrorInit : ErrorOpen);
    const auto length = encoder.appendToBuffer(bytes->data(), password) - bytes->data();
    if (encoder.hasError() || !validPassphrase(QByteArrayView(bytes->data(), length), create))
        return report(BadPassword);
    if (!create) {
        if (!UnlockLimit::reserve(m_tools.runtime, m_selectedKey)) {
            refreshLimit();
            return report(ErrorLimit);
        }
        // Record the attempt before handing off to the helper. A disconnected
        // terminal or a closed window must not erase a pending attempt.
        if (terminal && !m_catalog.reserveTerminal(m_selectedKey)) {
            m_terminalGuard = m_catalog.terminalGuard();
            m_access.revoke();
            refreshLimit();
            return report(ErrorLimit);
        }
        m_terminalAttempt = terminal;
        m_attemptKey = m_selectedKey;
    }
    m_writeIssue = std::make_shared<bool>(false);
    launch(create ? Init : Open, [tools=m_tools, target=m_selected, create, bytes, length, xchacha,
                                  issue=m_writeIssue, guarded=m_protection.enabled()]() mutable {
        auto pw = QByteArray::fromRawData(bytes->data(), length);
        const bool ok = create ? initialize(tools, target, std::move(pw), xchacha ? Cipher::XChaCha20Poly1305 : Cipher::Aes256Gcm)
                               : unlock(tools, target, std::move(pw), guarded,issue.get());
        ::explicit_bzero(bytes->data(), SecretBuffer::Capacity);
        return ok;
    });
}
bool Backend::beginProtectedFile() {
    update();
    if (!canBrowse() || m_compute.busy()) return false;
    // Pin the open vault root before asking for a source. A picker may outlive
    // the mount, and the current Files or Workspace folder is unrelated.
    struct stat info{};
    if (!m_single.pqAvailable() || m_selectedKey.isEmpty()
        || ::lstat(QFile::encodeName(m_view.path), &info) || !S_ISDIR(info.st_mode) || !info.st_ino || !info.st_dev) {
        report(ErrorProtectedFile);
        return false;
    }
    const Location target{m_view.path, identity(m_view.path), info.st_ino, info.st_dev};
    if (!target.current() || target.mountId == identity(m_tools.runtime)) {
        report(ErrorProtectedFile);
        return false;
    }
    m_pickTarget = target;
    m_pickVaultKey = m_selectedKey;
    m_pickMode = ProtectedFile;
    m_action = Pick;
    m_copied = false;
    report(Idle);
    return true;
}

void Backend::chooseProtectedFile() {
    if (beginProtectedFile())
        m_picker.open(false, false, tr("Choose a file for post-quantum protection in the vault"));
}

bool Backend::reviewProtectedFile(const QString &path) {
    if (m_action != Pick || m_pickMode != ProtectedFile) return false;
    IndividualFile::PortableFile file;
    file.source = path;
    file.seal = true;
    file.vaultFolder = m_pickTarget;
    const auto key = m_pickVaultKey;
    clearPick();
    update();
    if (!canBrowse() || key != m_selectedKey || !file.vaultFolder.inode
        || file.vaultFolder.root != m_view.path || !file.vaultFolder.current()
        || !IndividualFile::identify(path, file.token) || !m_single.reviewCopies({file}, false)) {
        report(ErrorProtectedFile);
        return false;
    }
    return true;
}

void Backend::chooseFile() {
    update();
    if (!canBrowse()) return;
    m_pickMode = File;
    m_action = Pick;
    report(Idle);
    m_picker.open();
}

bool Backend::copyFromTerminal(const QString &path, bool vaultOnly) {
    if (!vaultOnly) return beginProtectedFile() && reviewProtectedFile(path);
    update();
    if (!canBrowse() || !path.startsWith('/') || QDir::cleanPath(path) != path) return false;
    const QFileInfo source(path);
    if (source.isSymLink() || !source.isFile()) return false;
    // Keep the picker and CLI on the same copy, validation and verification path.
    m_pickMode = File;
    m_action = Pick;
    addSelected(path);
    return importing();
}

void Backend::clearPick() {
    m_action = None;
    m_pickTarget = {};
    m_pickVaultKey.clear();
}

void Backend::dismissPicker() {
    if (m_action == Pick) {
        clearPick();
        report(Idle);
    }
}

void Backend::addSelected(const QString &path) {
    if (m_action != Pick) return;
    if (m_pickMode == ProtectedFile) {
        reviewProtectedFile(path);
        return;
    }
    if (m_pickMode != File) {
        m_action = None;
        if (m_pickMode == VaultRoot) {
            if (selectFolder(path)) emit m_desk.vaultPicked();
        } else {
            update();
            if (stageFolder(folderAt(path, m_tools.runtime))) emit reviewFolderRequested();
            else report(ErrorFolder);
        }
        return;
    }
    m_copied = false;
    m_action = None;
    const auto expected = m_view.path;
    update();
    if (!canBrowse() || m_view.path != expected || path.isEmpty())
        return report(ErrorFile);
    const auto mountId = identity(expected);
    // Never write through a stale mount path. The worker also validates the
    // opened target descriptor, including after a screen or idle lock.
    if (mountId.isEmpty() || view(m_tools).path != expected || mountId == identity(m_tools.runtime))
        return report(ErrorFile);
    const QString source = QFileInfo(path).canonicalFilePath();
    if (source.isEmpty() || source.startsWith(expected + '/') || source.startsWith(location() + '/'))
        return report(ErrorFile);

    m_transfer = std::make_shared<Transfer>();
    m_progress = 0;
    emit progressChanged();
    launch(Import, [this, path, expected, mountId, transfer=m_transfer] {
        const auto progress = [this, transfer](qint64 done, qint64 total) {
            if (total <= 0) return;
            const auto percent = qBound(0, int(100.0 * double(done) / double(total)), 99);
            QMetaObject::invokeMethod(this, [this, transfer, percent] {
                if (m_transfer != transfer || !importing() || percent <= m_progress) return;
                if (m_progress < 50 && percent >= 50)
                    m_activity.append(Activity::Compare);
                m_progress = percent;
                emit progressChanged();
            }, Qt::QueuedConnection);
        };
        transfer->result = importFile(path, expected, mountId, progress, &transfer->cancel);
        return transfer->result == ImportResult::Ok;
    });
}

void Backend::emergencyLock() {
    if (!m_lockdown) {
        // Revoke first, even if the unmount must wait for an active job or
        // an external application keeps the mount busy.
        m_lockdown = true;
        m_access.revoke();
        emit lockdownChanged(true);
        emit changed();
    }
    autoLock();
}

bool Backend::resumeAccess() {
    if (!lockdown() || busy() || m_closing) return false;
    // Only the desktop offers this action. Recheck the live mount table
    // before admitting new requests. No previous grants are restored.
    update();
    if (!known() || mounted() || busy() || m_lockAfter) return false;
    m_lockdown = false;
    emit lockdownChanged(false);
    emit changed();
    return true;
}

void Backend::lock() {
    emit accessEnding();
    m_desk.stopInbox();
    m_desk.clear();
    m_protection.cancelPicker();
    m_single.cancelForLock();
    cancelFolder();
    m_access.revoke();
    m_files.clear();
    if (!lockdown()) m_compute.reset();
    if (m_action == Pick) {
        dismissPicker();
        m_picker.cancel();
    }
    // With recovery already has explicit consent for this exact mount.
    // Keep the file operation busy throughout the lock and snapshot so
    // neither a picker nor another command can switch the selected vault.
    if (m_single.m_step == SingleFile::Saving) {
        if (m_action != None || m_protection.busy()) return;
        launch(Close, [tools=m_tools, path=m_single.m_view, mount=m_single.m_mount] {
            return Storage::view(tools).path == path && identity(path) == mount && Storage::lock(tools);
        });
        return;
    }
    if (busy()) {
        if (m_action == Open || m_action == DeskJob || importing() || m_single.busy()
            || (lockdown() && mounted() && m_action != Close)) m_lockAfter = true;
        return;
    }
    update();
    if (mounted())
        launch(Close, [t=m_tools] { return Storage::lock(t); });
    else {
        // The mount can disappear between a deferred request and lock().
        m_desk.locked(known());
        if (m_protection.m_pendingLock) m_protection.onLock();
    }
}
QString Backend::lockState() const {
    if (!known()) return QStringLiteral("unknown");
    if (lockdown() && m_action == Open) return QStringLiteral("locking");
    if (!mounted()) return QStringLiteral("locked");
    if (!m_retrying && (m_action == Close || m_lockAfter)) return QStringLiteral("locking");
    return m_report == ErrorClose ? QStringLiteral("busy") : QStringLiteral("open");
}
QString Backend::statusKey() const {
    const auto state = lockState();
    return state == "locked" ? currentVault().value("status").toString() : state;
}
bool Backend::setLockRetry(bool enabled) {
    if (enabled) {
        if (lockState() != "busy") return false;
        m_retryExpired = false;
        m_lockRetryUntil.setRemainingTime(10 * 60 * 1000);
        m_lockRetryTimer.start();
    } else {
        m_lockRetryTimer.stop();
    }
    emit changed();
    return true;
}
void Backend::retryLock() {
    if (!lockRetry() || busy()) return;
    update();
    if (!lockRetry()) return;
    if (m_lockRetryUntil.hasExpired()) {
        m_lockRetryTimer.stop();
        m_retryExpired = mounted();
        if (mounted()) {
            report(ErrorClose);
            emit attention();
        } else emit changed();
        return;
    }
    if (!mounted()) return; // Closed elsewhere, or unknown: never guess.
    // lock() already cleared fields and access. Don't repeat that, the
    // activity entries or the window raise on every attempt.
    m_retrying = true;
    m_action = Close;
    emit changed();
    m_job.setFuture(QtConcurrent::run([t=m_tools] { return Storage::lock(t); }));
}
void Backend::autoLock() {
    if (importing()) m_transfer->cancel.store(true);
    emit clearFields();
    lock();
}
bool Backend::browse() {
    update();
    if (!canBrowse()) return false;
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(m_view.path))) {
        if (m_report == ErrorBrowse) report(Idle);
        return true;
    }
    report(ErrorBrowse);
    return false;
}
void Backend::runSample() {
    if (acceptsActions() && !mounted())
        launch(Sample, [t=m_tools] { return sample(t); });
}
void Backend::transfer(bool restore, const QString &name) {
    if (!acceptsActions()) return;
    refresh();
    if (restore ? (!canRestore() || name != m_backup) : !canBackup())
        return report(ErrorCopy);
    const auto stamp = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz'Z'");
    const auto snapshot = m_selected.root + '/' + (restore ? name : "Prokyon Backup " + stamp);
    launch(restore ? Restore : Backup, [local=m_home, drive=m_selected, snapshot, restore, t=m_tools] {
        const auto v = view(t);
        if (!v.known || v.open() || !local.current() || !drive.current())
            return false;
        if (restore && (drive.root + '/' + lastBackup(drive.root) != snapshot || !validConfig(snapshot)))
            return false;
        if (!restore && inspect(local) != State::Ready)
            return false;
        const auto status = restore ? copyVault(snapshot, local.cipher(), drive.mountId, local.mountId)
                                    : copyVault(local.cipher(), snapshot, local.mountId, drive.mountId);
        return status == CopyResult::Ok && local.current() && drive.current();
    });
}
bool Backend::requestClose() {
    m_compute.reset();
    emit clearFields();
    update();
    if (!busy() && !mounted() && !m_protection.m_pendingLock)
        return known();
    lock();
    // An idle timeout may remove the view before lock() schedules a job.
    m_closing = busy();
    return !m_closing && known() && !mounted();
}
void Backend::finished() {
    const bool ok = m_job.result();
    const auto task = m_action;
    if (task == Open) {
        if (ok) {
            UnlockLimit::clear(m_tools.runtime, m_attemptKey);
            // Before the threshold any successful unlock clears the streak.
            // At the threshold the catalog requires the same vault. Further
            // terminal attempts are blocked until a desktop unlock succeeds.
            m_catalog.clearTerminal(m_attemptKey);
        }
        m_terminalGuard = m_catalog.terminalGuard();
        if (terminalBlocked()) m_access.revoke();
        if (m_terminalAttempt && !ok) {
            m_activity.append(terminalBlocked() ? Activity::TerminalSuspended : Activity::TerminalFailed);
            emit attention();
        }
        m_terminalAttempt = false;
        m_attemptKey.clear();
    }
    update();
    m_action = None;
    if (std::exchange(m_retrying, false) && !ok && !m_closing && mounted()) {
        emit changed();
        return;
    }
    if (task == Backup || task == Restore) scanBackups();
    switch (task) {
    case DeskJob:
        m_desk.finished(ok);
        break;
    case Import:
        if (ok && mounted() && m_connected && m_ours) {
            m_progress = 100;
            emit progressChanged();
            m_copied = true;
            m_report = m_transfer->folder ? FolderImported : Imported;
        } else {
            m_report = m_transfer->result == ImportResult::Exists ? NameTaken : m_transfer->folder ? ErrorFolder : ErrorFile;
        }
        m_transfer.reset();
        break;
    case PairDrive:
    case ForgetDrive:
        // The worker may have published a marker even if saving its local
        // fingerprint failed. Show Checking until the new scan completes.
        m_driveRecords.remove(selectedId());
        scanVaults();
        // The refreshed identity row announces success. Keep failures visible
        // across window activation until another action or selection.
        if (m_connected && !ok)
            m_driveNotice = tr("Drive pairing could not be confirmed. Refresh and check the drive and local settings.");
        break;
    case Init:
        m_report = ok && exists() ? Created : ErrorInit;
        if (m_report == Created && folderVault()) rememberCurrentFolder();
        m_desk.initialized(ok && exists());
        break;
    case Open:
        m_copied = false;
        m_ours = ok && mounted() && m_connected;
        m_report = m_ours ? Idle : ErrorOpen;
        if (m_ours && m_writeIssue && *m_writeIssue)
            m_protection.message(tr("Unlocked, but write permissions could not be restored. Copy your files to safety before editing."), true);
        break;
    case Close:
        m_retryExpired = false;
        m_report = ok && known() && !mounted() ? Locked : ErrorClose;
        m_desk.locked(m_report == Locked);
        break;
    case Backup: m_report = ok ? Saved : ErrorCopy; break;
    case Restore: m_report = ok ? Restored : ErrorCopy; break;
    case Sample: m_report = ok ? Verified : ErrorSample; break;
    default: break;
    }
    if (task != DeskJob) switch (m_report) {
    case FolderImported: case Imported: m_activity.append(Activity::Imported); break;
    case ErrorRemember: case Created: m_activity.append(Activity::Created); break;
    case Locked: m_activity.append(Activity::Locked); break;
    case Saved: m_activity.append(Activity::Saved); break;
    case Restored: m_activity.append(Activity::Restored); break;
    case Verified: m_activity.append(Activity::Verified); break;
    case ErrorClose: m_activity.append(Activity::StillOpen); break;
    case Idle:
        if (m_ours && !lockdown()) {
            m_activity.append(Activity::Unlocked);
            m_activity.watch(m_selected.cipher());
        }
        break;
    default: m_activity.append(Activity::Failed); break;
    }
    if (task == Close && m_single.m_step == SingleFile::Saving) {
        if (m_report == Locked) m_single.startSnapshot();
        else m_single.snapshotFinished(false);
        if (m_protection.busy()) return;
    }
    if ((task == Close && m_report == Locked) || m_protection.m_pendingLock)
        m_protection.onLock();
    emit changed();
    if (m_protection.busy()) return;
    if ((task == Import || task == DeskJob) && m_lockAfter && mounted()) {
        // Closing deliberately cancels workspace jobs. Still wait for a
        // confirmed unmount before allowing the window to disappear.
        if (task == Import && !ok) m_closing = false;
        m_lockAfter = false;
        lock();
        return;
    }
    if ((task == Close && m_report == ErrorClose) || (m_closing && ((!ok && task != DeskJob) || !known()))) {
        m_closing = false;
        m_lockAfter = false;
        emit attention();
        return;
    }
    const bool lockNow = m_lockAfter || m_closing || (task == Open && !m_ours);
    m_lockAfter = false;
    if (lockNow && mounted())
        lock();
    else if (m_closing) {
        m_closing = false;
        emit closeReady();
    }
}
