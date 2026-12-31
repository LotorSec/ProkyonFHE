#pragma once
#include "inbox.h"
class Backend;
class SecretBuffer;

class Workspace final : public QObject {
    Q_OBJECT
    Q_PROPERTY(Inbox *inbox READ inbox CONSTANT)
    Q_PROPERTY(QString requestPath READ requestPath NOTIFY requestChanged)
    Q_PROPERTY(bool requestFolder READ requestFolder NOTIFY requestChanged)
    Q_PROPERTY(FileBrowser *local READ local CONSTANT)
    Q_PROPERTY(FileBrowser *vault READ vault CONSTANT)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    Q_PROPERTY(bool error READ error NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QVariantMap matches READ matches NOTIFY changed)
    Q_PROPERTY(QVariantList plan READ plan NOTIFY changed)
    Q_PROPERTY(bool exporting READ exporting NOTIFY changed)
public:
    Workspace(Backend *backend, const Storage::Tools &tools);
    Inbox *inbox() { return &m_inbox; }
    Q_INVOKABLE bool startInbox();
    Q_INVOKABLE bool startProtectedInbox();
    Q_INVOKABLE bool protectSelection(bool inside, const QVariantList &indices);
    Q_INVOKABLE bool sendProtected(bool lockAfter);
    Q_INVOKABLE bool protectRequest();
    Q_INVOKABLE void stopInbox();
    bool offer(const QString &absolutePath);
    QString requestPath() const { return m_requestPath; }
    bool requestFolder() const { return m_requestFolder; }
    Q_INVOKABLE void dismissRequest();
    Q_INVOKABLE bool acceptRequest(bool standalone);
    FileBrowser *local() { return &m_local; }
    FileBrowser *vault() { return &m_vault; }
    QString notice() const { return m_notice; }
    bool error() const { return m_error; }
    bool running() const { return bool(m_work); }
    QVariantMap matches() const { return m_matches; }
    QVariantList plan() const { return m_plan; }
    bool exporting() const { return m_export; }
    Q_INVOKABLE void visit(int place);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool openFolder();
    Q_INVOKABLE void protect(bool inside, int index, int level);
    Q_INVOKABLE bool prepare(const QVariantList &indices, bool exporting);
    Q_INVOKABLE void discardPlan();
    Q_INVOKABLE bool transfer(const QVariantList &levels, bool lockAfter, const QString &password, const QString &repeat);
    Q_INVOKABLE void compare();
    Q_INVOKABLE bool beginDraft();
    Q_INVOKABLE bool saveProtected(const QString &name, const QString &type, const QString &text);
    Q_INVOKABLE bool save(const QString &name, const QString &type, const QString &text);
    Q_INVOKABLE bool addFolders(const QStringList &folders);
    Q_INVOKABLE bool validSetup(const QString &label, const QStringList &folders);
    bool setup(const QString &label, const QStringList &folders);
    Q_INVOKABLE void createVault(const QString &label, const QStringList &folders,
                                 const QString &password, const QString &repeat, bool xchacha = false);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void dismiss();
    Q_INVOKABLE void activate(bool active);
signals:
    void changed();
    void requestChanged();
    void automaticCopyStarting();
    void automaticCopyFinished();
    void offerRejected();
    void reset();
    void saved();
    void vaultPicked();
    void created();
private:
    friend class Backend;
    friend class SingleFile;
    struct WatchKeys {
        Storage::Location directory;
        std::shared_ptr<SecretBuffer> owner, recovery;
        qsizetype ownerLength = 0, recoveryLength = 0;
    };
    std::shared_ptr<WatchKeys> m_watchKeys;
    bool armWatch(const Storage::Location &from, const Storage::Location &to, const WatchKeys &keys);
    bool inboxLocations();
    bool reviewCopies(FileBrowser &source, const QVariantList &indices,
                      const Storage::Location &target, bool lockAfter);
    friend class VaultEditor;
    friend class Sharing;
    struct Work;
    void setView(const QString &path);
    void clear();
    void initialized(bool ok);
    void locked(bool ok);
    void finished(bool ok);
    bool fail(const QString &reason);
    bool authorized(const Storage::Location &folder) const;
    bool locations();
    void run(const std::shared_ptr<Work> &work, const QString &message);
    Backend *m_backend;
    FileBrowser m_local, m_vault;
    Inbox m_inbox;
    QString m_requestPath, m_requestStamp;
    Storage::Location m_requestSource;
    bool m_requestFolder = false;
    Storage::Location m_from, m_to, m_draft, m_setupTarget;
    QString m_view, m_mount, m_key, m_notice, m_label, m_starterKey;
    QStringList m_starters;
    QVariantMap m_matches;
    QVariantList m_plan;
    std::shared_ptr<Work> m_work;
    // The lock path clears both listings. Keep only anonymous counts and
    // direction until the backend has checked the actual mount state.
    struct LockSummary {
        int verified = 0, total = 0;
        bool exporting = false, interrupted = false, postQuantum = false;
    } m_lockSummary;
    bool m_active = false, m_error = false, m_export = false, m_setup = false;
};
