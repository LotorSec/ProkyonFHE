#pragma once

#include "picker.h"
#include "storage.h"

#include <QHash>
#include <QVariantList>
#include <atomic>
#include <memory>

// A transient, read-only snapshot. Only setView() and the private folder
// picker establish roots. QML can navigate by row, never by arbitrary path.
class FileBrowser final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(QString breadcrumb READ breadcrumb NOTIFY changed)
    Q_PROPERTY(QString folder READ folder NOTIFY changed)
    Q_PROPERTY(bool canGoUp READ canGoUp NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool inVault READ inVault NOTIFY changed)
    Q_PROPERTY(bool hasFolder READ hasFolder NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(bool truncated READ truncated NOTIFY changed)
    // Entries of this folder left out of rows (hidden or unprintable names).
    // The source root's reserved .prokyon-vault is never counted.
    Q_PROPERTY(int hiddenCount READ hiddenCount NOTIFY changed)
    Q_PROPERTY(bool hiddenPartial READ hiddenPartial NOTIFY changed)

public:
    explicit FileBrowser(Storage::Tools tools);
    ~FileBrowser() override;
    void setLockdown(bool active) { m_lockdown = active; if (active) setView({}); }
    void setView(const QString &path);
    void chooseLocalFolder(const QString &path) { if (!busy()) start(path); }
    Storage::Location preview() const;
    Storage::Location fileDirectory() const;

    QVariantList rows() const { return m_current.rows; }
    QString folder() const;
    QString breadcrumb() const {
        if (!inVault()) return m_current.root + (canGoUp() ? '/' + m_current.steps.join('/') : QString());
        return m_current.steps.join('/');
    }
    bool canGoUp() const { return !m_current.steps.isEmpty(); }
    bool busy() const { return m_picking || m_scan; }
    bool inVault() const { return m_current.inside; }
    bool hasFolder() const { return !m_current.root.isEmpty(); }
    bool failed() const { return m_failed; }
    bool truncated() const { return m_current.truncated; }
    int hiddenCount() const { return m_current.hidden; }
    bool hiddenPartial() const { return m_current.partial; }

    Q_INVOKABLE void showVault();
    Q_INVOKABLE void chooseFolder();
    Q_INVOKABLE void enter(int index);
    Q_INVOKABLE void up();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void clear();
    // Whether a listed regular file still has the metadata it was listed with.
    Q_INVOKABLE bool unchanged(int index) const;

signals:
    void changed();
    // The listing was left or lost, not merely refreshed. Drop pending choices.
    void discarded();

private:
    friend class FileBrowserTests;
    struct Snapshot {
        QString root, mount;
        QStringList steps;
        struct Node {
            quint64 inode, device;
            bool matches(quint64 ino, quint64 dev) const { return inode == ino && device == dev; }
        };
        QList<Node> nodes;
        QHash<QString, Node> children;
        QVariantList rows;
        bool inside = false;
        bool truncated = false;
        bool partial = false;
        int hidden = 0;
    };
    using Cancellation = std::shared_ptr<std::atomic_bool>;
    static Snapshot readFolder(Snapshot folder, const Cancellation &cancel);
    void start(const QString &root);
    void scan(Snapshot next);
    bool currentView() const;
    void fail();

    Storage::Tools m_tools;
    Picker m_picker;
    QString m_view, m_viewMount;
    Snapshot m_current;
    Cancellation m_scan;
    bool m_lockdown = false;
    bool m_picking = false;
    bool m_failed = false;
};
