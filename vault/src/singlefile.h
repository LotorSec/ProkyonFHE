#pragma once

#include "individualfile.h"
#include "picker.h"
#include "storage.h"
#include "unlocklimit.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>

class Backend;
class FileBrowser;
class SecretBuffer;

// The desktop owns the confirmation and the short-lived receipt. The CLI
// can request a review, but cannot submit a secret or confirm removal.
class SingleFile final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int level READ level NOTIFY changed)
    Q_PROPERTY(QString description READ description NOTIFY changed)
    Q_PROPERTY(bool pqAvailable READ pqAvailable CONSTANT)
    Q_PROPERTY(bool resilient READ resilient NOTIFY changed)
    Q_PROPERTY(bool watchSetup READ watchSetup NOTIFY changed)
    Q_PROPERTY(bool privateRead READ privateRead NOTIFY changed)
    Q_PROPERTY(bool verifiedPair READ verifiedPair WRITE setVerifiedPair NOTIFY changed)
    Q_PROPERTY(bool canPairKeys READ canPairKeys NOTIFY changed)
    Q_PROPERTY(bool requireTouch READ requireTouch WRITE setRequireTouch NOTIFY changed)
    Q_PROPERTY(bool recoveryPrompt READ recoveryPrompt NOTIFY changed)
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(bool sealing READ sealing NOTIFY changed)
    Q_PROPERTY(QString phase READ phase NOTIFY changed)
    Q_PROPERTY(QString path READ path NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    Q_PROPERTY(QString lockNotice READ lockNotice NOTIFY changed)
    Q_PROPERTY(bool lowSpace READ lowSpace NOTIFY changed)
    Q_PROPERTY(int waitSeconds READ waitSeconds NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString progressText READ progressText NOTIFY progressChanged)
    Q_PROPERTY(QString timeRemaining READ timeRemaining NOTIFY progressChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY progressChanged)
    Q_PROPERTY(bool pausePending READ pausePending NOTIFY progressChanged)
    Q_PROPERTY(bool canPause READ canPause NOTIFY progressChanged)
    Q_PROPERTY(bool canCancel READ canCancel NOTIFY progressChanged)

public:
    SingleFile(Backend *backend, const QString &runtime);
    ~SingleFile() override;
    int level() const { return m_level; }
    QString description() const;
    bool pqAvailable() const { return available() && m_pqAvailable; }
    // The level stays PostQuantum throughout, so progress and prompts match.
    bool watchSetup() const { return m_watchFrom.inode; }
    bool resilient() const { return m_resilient; }
    bool requireTouch() const { return m_portable.requireTouch; }
    void setRequireTouch(bool value);
    bool verifiedPair() const { return m_portable.verifiedPair; }
    bool canPairKeys() const { return m_more.isEmpty() && !watchSetup(); }
    void setVerifiedPair(bool value);
    bool privateRead() const { return m_readMode != Export; }
    Q_INVOKABLE void openPrivate(bool inside, int index, bool recovery, bool isolate);
    void setShield(class ShieldController *shield) { m_shield = shield; }
    bool recoveryPrompt() const { return m_step == Prompt && bool(m_primary); }
    bool available() const { return !m_helper.isEmpty(); }
    bool busy() const { return m_step != Idle; }
    bool failed() const { return m_failed; }
    bool sealing() const { return m_seal; }
    QString phase() const;
    QString path() const { return m_path; }
    QString note() const { return m_note; }
    QString lockNotice() const { return m_interrupted && !busy() ? m_note : QString{}; }
    bool lowSpace() const { return m_lowSpace; }
    int waitSeconds() const { return m_wait; }
    double progress() const { return m_stream.fraction; }
    QString progressText() const;
    QString timeRemaining() const;
    bool paused() const { return m_stream.paused; }
    bool pausePending() const { return m_stream.pending; }
    bool canPause() const { return interruptible() && !m_stream.touch; }
    // A Resilient job can also stop while copying to the vault, after the
    // local archive and keys are saved. That stage cannot be paused.
    bool canCancel() const { return interruptible() || (!m_more.isEmpty() && !m_stream.cancelling) || (m_resilient && m_stream.stage >= Importing && !m_stream.cancelling); }
    bool review(const QString &path, bool seal, bool postQuantum);
    Q_INVOKABLE void choose(bool seal);
    Q_INVOKABLE void choosePostQuantum();
    Q_INVOKABLE void applyLevel(int index, int level);
    Q_INVOKABLE bool submit(const QString &passphrase, const QString &repeat);
    Q_INVOKABLE void keepBoth();
    Q_INVOKABLE void removeOriginal();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearNotice();

signals:
    void changed();
    void progressChanged();
    void privateTextReady(const QString &title, const QString &text);
    void privateShieldReady();
    void settled();

private:
    friend class Backend;
    friend class Workspace;
    friend class FileLevelsTests;
    friend class WorkspaceTests;
    void applyFrom(FileBrowser *files, int index, int level, const Storage::Location &target = {});
    friend class Protection;
    enum ReadMode { Export, Text, Check, Isolate };
    enum Step { Idle, Picking, Destination, Credential, Prompt, Working, Confirm, Removing, Saving };
    enum Level { Unlock, FileLock, DoubleLock, WithRecovery, PostQuantum, Resilient };
    // Continue the portable helper's phases 1 to 7.
    enum Stage { Publishing = 7, Importing, Binding };
    struct Work {
        IndividualFile::Receipt receipt;
        IndividualFile::Snapshot snapshot;
        QString recovery;
        QByteArray tree;
        bool pending = false;
        // Resilient only. Set once the vault copy matches the verified archive.
        bool imported = false;
        std::atomic<qint64> copied{0}, copyTotal{0};
        std::atomic_bool cancel{false};
        std::atomic_int verified{0};
        IndividualFile::StreamControl control;
        UnlockLimit::Reservation attempt;
    };
    struct StreamProgress {
        int stage = -1, touch = 0;
        bool paused = false, pending = false, cancelling = false;
        bool lockRequested = false;
        double fraction = -1, firstFraction = -1;
        QElapsedTimer clock;
        qint64 activeMs = 0;
        int samples = 0;
    };
    bool interruptible() const { return m_stream.stage >= 0 && m_stream.stage < 7 && !m_stream.cancelling; }
    void cancelForLock();
    void updateStreamPhase();
    void pollProgress();
    void finish(const QString &text, bool error, bool interrupted = false);
    void completed();
    void completePrivate(IndividualFile::Result result);
    void checkDelay();
    bool reviewPortable(const QString &path, bool seal);
    bool reviewCopies(QList<IndividualFile::PortableFile> files, bool lockAfter);
    bool bindVault(const Storage::Location &folder);
    bool beginWatch(const Storage::Location &source, const Storage::Location &target);
    void askForKey();
    void chooseCredential(const QString &path);
    void chooseDestination(const QString &path);
    bool preparePrompt();
    QString vaultName(const QString &folder) const;
    QString vaultCopy() const;
    QString keyReminder() const;
    static IndividualFile::Result importArchive(Work &work, const Storage::Location &local, const QString &name,
                                                const QString &stamp, const Storage::Location &folder,
                                                const Storage::Location &vault);
    void lockForBackup();
    void importFinished(IndividualFile::Result result);
    bool sameVault(bool open) const;
    void startSnapshot();
    void snapshotFinished(bool saved, bool externalFailed = false);
    Backend *m_backend;
    class ShieldController *m_shield = nullptr;
    ReadMode m_readMode = Export;
    Step m_step = Idle;
    Level m_level = FileLock;
    const bool m_pqAvailable = IndividualFile::portableAvailable();
    IndividualFile::PortableFile m_portable;
    QList<IndividualFile::PortableFile> m_more;
    bool m_closeAfter = false;
    Storage::Location m_watchFrom;
    std::shared_ptr<SecretBuffer> m_primary;
    qsizetype m_primarySize = 0;
    Storage::Location m_destination;
    QString m_view, m_mount, m_key, m_output;
    QByteArray m_recipient;
    bool m_inside = false, m_resilient = false;
    Storage::Location m_vaultFolder; // Destination of the Resilient vault copy.
    bool m_seal = true, m_failed = false;
    bool m_lowSpace = false, m_interrupted = false;
    int m_wait = 0;
    QString m_path, m_token, m_note, m_helper, m_runtime;
    Picker m_picker;
    QTimer m_tick;
    QTimer m_progressTimer;
    StreamProgress m_stream;
    std::shared_ptr<Work> m_work;
    QFutureWatcher<IndividualFile::Result> m_job;
};
