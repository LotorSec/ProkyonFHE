#pragma once

#include "activity.h"
#include "computejob.h"
#include "picker.h"
#include "protection.h"
#include "importfile.h"
#include <atomic>
#include <memory>
#include "storage.h"
#include "singlefile.h"
#include "privateview.h"
#include "unlocklimit.h"
#include <QDeadlineTimer>
#include <QTimer>
#include "volumes.h"
#include "vaultcatalog.h"
#include "filebrowser.h"
#include "workspace.h"
#include "terminalaccess.h"
#include <QFutureWatcher>
#include <functional>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(PrivateView *privateView READ privateView CONSTANT)
    Q_PROPERTY(QString vaultCipher READ vaultCipher NOTIFY changed)
    Q_PROPERTY(Protection *protection READ protection CONSTANT)
    Q_PROPERTY(bool importing READ importing NOTIFY changed)
    Q_PROPERTY(bool copied READ copied NOTIFY changed)
    Q_PROPERTY(bool completed READ completed NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(ComputeJob *compute READ compute CONSTANT)
    Q_PROPERTY(Activity *activity READ activity CONSTANT)
    Q_PROPERTY(TerminalAccess *terminalAccess READ terminalAccess CONSTANT)
    Q_PROPERTY(QString terminalNotice READ terminalNotice NOTIFY changed)
    Q_PROPERTY(int unlockWait READ unlockWait NOTIFY changed)
    Q_PROPERTY(Workspace *desk READ desk CONSTANT)
    Q_PROPERTY(FileBrowser *files READ files CONSTANT)
    Q_PROPERTY(SingleFile *singleFile READ singleFile CONSTANT)
    Q_PROPERTY(QVariantList drives READ drives NOTIFY changed)
    Q_PROPERTY(bool canPairDrive READ canPairDrive NOTIFY changed)
    Q_PROPERTY(bool canForgetDrive READ canForgetDrive NOTIFY changed)
    Q_PROPERTY(bool driveWorking READ driveWorking NOTIFY changed)
    Q_PROPERTY(QString driveNotice READ driveNotice NOTIFY changed)
    Q_PROPERTY(bool driveChecking READ driveChecking NOTIFY changed)
    Q_PROPERTY(QString driveRevision READ driveRevision NOTIFY changed)
    Q_PROPERTY(QVariantList vaults READ vaults NOTIFY changed)
    Q_PROPERTY(QVariantMap currentVault READ currentVault NOTIFY changed)
    Q_PROPERTY(QString location READ location NOTIFY changed)
    Q_PROPERTY(QString selectedId READ selectedId NOTIFY changed)
    Q_PROPERTY(QString label READ label NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool messageIsError READ messageIsError NOTIFY changed)
    Q_PROPERTY(QString backupName READ backupName NOTIFY changed)
    Q_PROPERTY(bool canBackup READ canBackup NOTIFY changed)
    Q_PROPERTY(bool canRestore READ canRestore NOTIFY changed)
    Q_PROPERTY(bool external READ external NOTIFY changed)
    Q_PROPERTY(bool folderVault READ folderVault NOTIFY changed)
    Q_PROPERTY(bool folderImport READ folderImport NOTIFY changed)
    Q_PROPERTY(QString folderSource READ folderSource NOTIFY folderSourceChanged)
    Q_PROPERTY(QString folderRoot READ folderRoot NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool mounted READ mounted NOTIFY changed)
    Q_PROPERTY(bool exists READ exists NOTIFY changed)
    Q_PROPERTY(bool known READ known NOTIFY changed)
    Q_PROPERTY(bool canBrowse READ canBrowse NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(QString lockState READ lockState NOTIFY changed)
    Q_PROPERTY(QString statusKey READ statusKey NOTIFY changed)
    Q_PROPERTY(bool lockRetry READ lockRetry NOTIFY changed)
    Q_PROPERTY(bool lockdown READ lockdown NOTIFY lockdownChanged)

public:
    explicit Backend(Storage::Tools tools = Storage::Tools::local(), QString home = {});
    bool importing() const { return m_action == Import; }
    bool copied() const { return m_copied; }
    bool completed() const { return known() && !mounted() && m_report == Locked && m_copied; }
    int progress() const { return m_progress; }
    Q_INVOKABLE void chooseProtectedFile();
    Q_INVOKABLE void chooseFile();
    Q_INVOKABLE QString terminalHelp() const;
    ComputeJob *compute() { return &m_compute; }
    Activity *activity() { return &m_activity; }
    TerminalAccess *terminalAccess() { return &m_access; }
    Workspace *desk() { return &m_desk; }
    FileBrowser *files() { return &m_files; }
    Protection *protection() { return &m_protection; }
    PrivateView *privateView() { return &m_privateView; }
    QString vaultCipher() const;
    SingleFile *singleFile() { return &m_single; }
    QVariantList drives() const { return m_volumes.drives(); }
    bool canPairDrive() const;
    bool canForgetDrive() const;
    bool driveWorking() const { return m_action == PairDrive || m_action == ForgetDrive; }
    QString driveNotice() const { return m_driveNotice; }
    bool driveChecking() const { return m_scanningDrives; }
    QString driveRevision() const { return QString::number(m_driveRecords.value(selectedId()).revision); }
    Q_INVOKABLE void pairDrive(const QString &id, const QString &status, const QString &revision);
    Q_INVOKABLE void forgetDrive(const QString &id, const QString &revision);
    QVariantList vaults() const;
    QVariantMap currentVault() const;
    Q_INVOKABLE bool labelVault(const QString &key, const QString &name, const QString &group, bool pinned);
    QString location() const { return m_selected.cipher(); }
    QString selectedId() const;
    QString label() const;
    QString message() const;
    bool messageIsError() const;
    QString backupName() const { return m_backup; }
    QString folderIdentity() const {
        return folderVault() ? m_selected.mountId + ':' + QString::number(m_selected.device) + ':'
                             + QString::number(m_selected.inode) : QString();
    }
    bool folderVault() const { return m_selected.inode != 0; }
    bool external() const { return !folderVault() && m_selected.root != m_home.root; }
    bool folderImport() const { return importing() && m_transfer && m_transfer->folder; }
    QString folderSource() const { return m_reviewSource.root; }
    QString folderRoot() const { return folderVault() ? m_selected.root : QString(); }
    Q_INVOKABLE void chooseVaultFolder();
    Q_INVOKABLE void usePreviewFolder();
    Q_INVOKABLE void chooseImportFolder();
    Q_INVOKABLE void reviewFolder(bool fromPreview);
    Q_INVOKABLE void cancelFolder();
    Q_INVOKABLE bool confirmFolder();
    Q_INVOKABLE bool forgetFolder(const QString &id);
    bool selectFolder(const QString &path);
    bool copyFolderFromTerminal(const QString &path);
    bool canBackup() const;
    bool canRestore() const;
    bool busy() const { return m_action != None || m_single.busy() || m_protection.busy() || m_privateView.active(); }
    bool lockdown() const { return m_lockdown; }
    bool acceptsActions() const { return !lockdown() && !busy(); }
    Q_INVOKABLE void emergencyLock();
    Q_INVOKABLE bool resumeAccess();
    bool ready() const;
    bool terminalBlocked() const { return lockdown() || !m_terminalGuard.available || m_terminalGuard.failures >= 5; }
    QString terminalNotice() const;
    void submitFromTerminal(bool create, const QString &password);
    bool unlockPaused() const { return !m_limit.available || m_limit.seconds > 0; }
    int unlockWait() const { return m_limit.seconds; }
    int attemptsRemaining() const { return 5 - m_limit.failures; }
    bool mounted() const { return m_view.open(); }
    bool exists() const { return m_state == Storage::State::Ready; }
    bool known() const { return m_view.known; }
    bool canBrowse() const { return mounted() && m_ours && m_connected && acceptsActions() && m_report != ErrorClose; }
    bool failed() const;
    // The mounted view, not the last request, decides this: "locked", "open",
    // "locking", "busy" (lock refused, still mounted) or "unknown".
    QString lockState() const;
    // What the badge and tray show: lockState, or while nothing is mounted the
    // selected vault's own status, so a missing vault never looks locked.
    QString statusKey() const;
    // Opt-in. Retries the ordinary, unforced lock for up to ten minutes.
    bool lockRetry() const { return m_lockRetryTimer.isActive(); }
    Q_INVOKABLE bool setLockRetry(bool enabled);
    bool folderSaveWarning() const { return m_report == ErrorRemember && ready() && exists(); }
    bool backupVerified() const { return m_report == Saved && !busy(); }
    bool restoreVerified() const { return m_report == Restored && !busy(); }
    bool scanning() const { return m_scanningDrives || m_scanningBackups; }
    bool engineReady() const { return m_available; }
    bool sampleVerified() const { return m_report == Verified && !busy(); }
    bool copyFromTerminal(const QString &path, bool vaultOnly = false);
    Q_INVOKABLE void select(const QString &id);
    Q_INVOKABLE void submit(bool create, const QString &password, const QString &repeat, bool xchacha = false);
    Q_INVOKABLE void lock();
    Q_INVOKABLE bool browse();
    void runSample();
    Q_INVOKABLE void refresh(bool clearDriveNotice = true);
    Q_INVOKABLE void transfer(bool restore, const QString &name);
    Q_INVOKABLE bool requestClose();
    Q_INVOKABLE void autoLock();

signals:
    void changed();
    void lockdownChanged(bool active);
    void progressChanged();
    void accessEnding();
    void clearFields();
    void closeReady();
    void attention();
    void reviewFolderRequested();
    void folderSourceChanged();

private:
    friend class LifecycleTests;
    friend class DrivePairingTests;
    friend class FileLevelsTests;
    friend class WorkspaceTests;
    friend class VaultEditorTests;
    friend class Protection;
    friend class SingleFile;
    friend class PrivateView;
    friend class PrivateViewTests;
    friend class Workspace;
    friend class RecoveryTests;
    enum Action { None, Init, Open, Close, Backup, Restore, Sample, Pick, Import, DeskJob, PairDrive, ForgetDrive };
    enum PickMode { File, ProtectedFile, VaultRoot, FolderCopy };
    PickMode m_pickMode = File;
    enum Report { Idle, BadPassword, Mismatch, ErrorInit, ErrorOpen, ErrorClose, ErrorBrowse,
                  ErrorCopy, ErrorPicker, ErrorFile, ErrorProtectedFile, NameTaken, ErrorFolder, ErrorLocation,
                  ErrorInvalidFolder, ErrorLimit, ErrorSample, ErrorRemember, Created, Saved, Restored, Verified, Locked, Imported, FolderImported };
    void switchLocation(const Storage::Location &location, const QString &key = {});
    bool selectFolder(const Storage::Location &location, const QString &expectedKey);
    static Storage::Location folderAt(const QString &path, const QString &runtime);
    static QString folderId(const QString &path);
    void rememberCurrentFolder();
    bool stageFolder(const Storage::Location &source);
    void beginFolderPick(PickMode mode);
    Storage::Location m_reviewSource;
    QString m_reviewMount, m_expectedKey;
    bool beginProtectedFile();
    bool reviewProtectedFile(const QString &path);
    Storage::Location m_pickTarget;
    QString m_pickVaultKey;
    void clearPick();
    void addSelected(const QString &path);
    void dismissPicker();
    struct Transfer {
        std::atomic_bool cancel{false};
        bool folder = false;
        ImportResult result = ImportResult::Io;
    };
    Picker m_picker;
    bool m_copied = false;
    int m_progress = 0;
    std::shared_ptr<Transfer> m_transfer;
    void launch(Action action, std::function<bool()> task);
    void finished();
    void update();
    void scanBackups();
    void scanVaults();
    void updateVaultKeys();
    QString driveStatus(const QString &id) const;
    void changeDrive(const QString &id, const QString &status, const QString &revision, bool pair);
    QVariantMap vaultRecord(const QString &key, const QString &status) const;
    QString vaultStatus(Storage::State state, bool selected, bool writable) const;
    void report(Report result);
    bool present() const;
    Storage::Tools m_tools;
    Storage::Location m_home, m_selected;
    Storage::View m_view{false, {}};
    Storage::State m_state = Storage::State::Invalid, m_localState = Storage::State::Invalid;
    Activity m_activity;
    ComputeJob m_compute;
    Volumes m_volumes;
    VaultCatalog m_catalog;
    FileBrowser m_files;
    Workspace m_desk;
    SingleFile m_single;
    PrivateView m_privateView;
    Protection m_protection;
    TerminalAccess m_access;
    QString m_browsableView;
    struct InventoryItem {
        Storage::State state;
        QString key;
        bool writable = false;
    };
    QHash<QString, InventoryItem> m_inventory;
    struct DriveRecord {
        Storage::Location root;
        QByteArray fingerprint;
        QString status;
        bool writable = false;
        quint64 revision = 0;
    };
    QHash<QString, DriveRecord> m_driveRecords;
    QString m_driveNotice;
    QString m_homeKey, m_selectedKey;
    bool m_scanningDrives = false, m_scanningBackups = false;
    quint64 m_inventoryGeneration = 0;
    QString m_backup;
    quint64 m_scan = 0;
    bool m_available = false, m_connected = false, m_writable = false, m_ours = false;
    bool m_closing = false, m_lockAfter = false;
    bool m_lockdown = false;
    bool m_retrying = false;
    bool m_retryExpired = false;
    QTimer m_lockRetryTimer;
    QDeadlineTimer m_lockRetryUntil;
    void retryLock();
    Action m_action = None;
    void refreshLimit();
    void submitPassphrase(bool create, const QString &password, const QString &repeat, bool terminal, bool xchacha = false);
    VaultCatalog::TerminalGuard m_terminalGuard;
    UnlockLimit::Status m_limit;
    QTimer m_retryTimer;
    QString m_attemptKey;
    bool m_terminalAttempt = false;
    std::shared_ptr<bool> m_writeIssue;
    Report m_report = Idle;
    QFutureWatcher<bool> m_job;
    QFile m_events;
    QSocketNotifier m_notifier{QSocketNotifier::Exception};
};
