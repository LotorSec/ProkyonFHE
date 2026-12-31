#pragma once
#include "picker.h"
#include "recoverystore.h"
#include <QFutureWatcher>
#include <QObject>
#include <QTimer>

class Backend;

class Protection final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool policyKnown READ policyKnown NOTIFY changed)
    Q_PROPERTY(bool listing READ listing NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool guarded READ guarded NOTIFY changed)
    Q_PROPERTY(bool automatic READ automatic NOTIFY changed)
    Q_PROPERTY(bool ninefold READ ninefold NOTIFY changed)
    Q_PROPERTY(bool enrolled READ enrolled NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    Q_PROPERTY(QString restored READ restored NOTIFY changed)
    Q_PROPERTY(QVariantList history READ history NOTIFY changed)
    Q_PROPERTY(QStringList previousLocations READ previousLocations NOTIFY changed)
    Q_PROPERTY(bool backupPending READ backupPending NOTIFY changed)
    Q_PROPERTY(QString externalStatus READ externalStatus NOTIFY changed)
    Q_PROPERTY(QString checkedAt READ checkedAt NOTIFY changed)
    Q_PROPERTY(QString checkedVersion READ checkedVersion NOTIFY changed)
    Q_PROPERTY(bool checkedUnlock READ checkedUnlock NOTIFY changed)
    Q_PROPERTY(bool checkedDocument READ checkedDocument NOTIFY changed)
    Q_PROPERTY(bool checkingRestore READ checkingRestore NOTIFY changed)

public:
    Protection(Backend *backend, const QString &home);
    ~Protection() override;
    bool policyKnown() const { return !m_key.isEmpty() && m_policy.valid; }
    bool enabled() const { return m_policy.guard; }
    bool guarded() const { return m_guarded; }
    bool automatic() const { return m_policy.automatic; }
    bool ninefold() const { return !m_policy.recipient.isEmpty(); }
    bool enrolled() const { return !m_policy.target.isEmpty(); }
    bool busy() const { return m_working || m_pick != Idle; }
    bool failed() const { return m_error; }
    bool listing() const { return m_listing; }
    QString note() const { return m_note; }
    QString restored() const { return m_restored; }
    QVariantList history() const;
    QStringList previousLocations() const { return m_previous.keys(); }
    bool backupPending() const { return !m_policy.pendingTree.isEmpty(); }
    QString checkedAt() const { return m_check.at; }
    QString checkedVersion() const { return m_check.version; }
    bool checkedUnlock() const { return m_check.unlocked; }
    bool checkedDocument() const { return m_check.document; }
    bool checkingRestore() const { return m_check.pending != Proof::None; }
    QString externalStatus() const;
    Q_INVOKABLE QString planSummary(const QString &path) const;
    Q_INVOKABLE void reconnect(const QString &path);
    Q_INVOKABLE void keepSeparate();
    Q_INVOKABLE bool finishBackup();
    Q_INVOKABLE void dismissPending();
    Q_INVOKABLE bool checkRecovery(const QString &id);
    Q_INVOKABLE void setGuard(bool value);
    Q_INVOKABLE void setAutomatic(bool value);
    Q_INVOKABLE void chooseNinefold();
    Q_INVOKABLE void exportVerification();
    Q_INVOKABLE void standard();
    Q_INVOKABLE bool snapshot();
    Q_INVOKABLE void enroll(const QString &id);
    Q_INVOKABLE void forgetDrive();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool recover(const QString &id);
    Q_INVOKABLE void importVersion();
    Q_INVOKABLE bool openRestored();

    void sync();
    void onLock();
    void schedule();
    void cancelPicker();
    // Only SingleFile can confirm the helper authenticated the independent
    // recovery credential. Neither a filename nor a QML action is evidence.
    void documentCheckStarted();
    void documentVerified(const Storage::Location &folder);

signals:
    void changed();
    void settled();

private:
    friend class RecoveryTests;
    friend class Backend;
    friend class SingleFile;
    enum Pick { Idle, Kit, Verify, Package, Secret, Destination };
    enum class Task { Automatic, Manual, FileBackup, Resume, Guard, Enroll, Setup, Export, Restore, Drill };
    enum class Proof { None, Unlock, Document };
    struct RecoveryCheck {
        QString version, at, key;
        QByteArray tree;
        Storage::Location root, cipher;
        bool unlocked = false, document = false;
        Proof pending = Proof::None;
    };
    struct Outcome {
        RecoveryStore::Result result = RecoveryStore::Result::Current;
        bool protectedTree = false;
        bool savedLocal = false;
        bool savedExternal = false;
        bool missingDrive = false, externalAttempted = false;
        bool localVerified = false, externalVerified = false;
        NineArchive::Report pieces;
        QString path;
        Storage::Location root, cipher;
    };
    void resetCheck();
    void clearRequest();
    bool selectedRestore() const;
    void confirmRestore(Proof proof);
    bool ready(bool needVault = true) const;
    bool savePolicy(const RecoveryStore::Policy &policy);
    bool recordPending(const QByteArray &tree);
    void findPrevious();
    void message(const QString &text, bool error = false);
    void choose(Pick kind);
    void picked(const QString &path);
    void begin(Task task, Storage::Location folder = {});
    void finish();
    void runScheduled();
    void updateList();
    QList<Storage::Location> drives(bool writable) const;

    Backend *m_app;
    RecoveryStore m_repo;
    RecoveryStore::Policy m_policy;
    QMap<QString,RecoveryStore::Policy> m_previous;
    RecoveryStore::Version m_drill;
    RecoveryCheck m_check;
    quint64 m_checkGeneration = 0;
    QString m_externalCheck;
    bool m_waitingDrive = false;
    QString m_key, m_root, m_note, m_restored, m_kit, m_package, m_expected;
    bool m_pendingLock = false, m_keepNotice = false, m_jobFailed = false;
    QString m_jobKey;
    Storage::Location m_jobSource;
    bool m_guarded = false, m_error = false, m_working = false, m_due = false, m_listing = false;
    Pick m_pick = Idle;
    Task m_task = Task::Automatic;
    Picker m_picker;
    QTimer m_hour, m_defer;
    QFutureWatcher<Outcome> m_job;
    QList<RecoveryStore::Version> m_history;
    quint64 m_generation = 0;
};
