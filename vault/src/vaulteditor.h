#pragma once

#include "storage.h"

#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <memory>

class Workspace;

// One editor per desktop session. Only a row in the authenticated vault pane
// may supply content. The UI cannot nominate a file path or a mounted view.
class VaultEditor final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(bool conflict READ conflict NOTIFY changed)
    Q_PROPERTY(QString source READ source NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    explicit VaultEditor(Workspace *desk);
    ~VaultEditor() override;
    bool ready() const { return m_ready && m_document; }
    bool busy() const { return m_read || m_saving; }
    bool dirty() const { return ready() && m_document->isModified(); }
    bool conflict() const { return m_conflict; }
    QString source() const { return m_source; }
    QString error() const { return m_error; }
    Q_INVOKABLE void load(int row, QQuickTextDocument *document);
    Q_INVOKABLE void save(const QString &name);
    Q_INVOKABLE void clear();
signals:
    void changed();
    void loaded(const QString &suggestion);
    void dismissed();
private:
    struct Read;
    bool current() const;
    bool unchanged() const;
    void finish(const std::shared_ptr<Read> &job);
    void fail(const QString &message);
    Workspace *const m_desk;
    QPointer<QTextDocument> m_document;
    Storage::Location m_directory;
    std::shared_ptr<Read> m_read;
    QString m_source, m_stamp, m_type, m_error;
    bool m_ready = false, m_saving = false, m_conflict = false;
    bool m_bom = false, m_crlf = false;
};
