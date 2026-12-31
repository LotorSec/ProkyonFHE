#pragma once

#include "picker.h"
#include <QDeadlineTimer>
#include <QObject>
#include <QTimer>

class QProcess;
class QJsonObject;

// One temporary owner session. Only the desktop picker supplies a file.
// QML gets its display name, never the path, contents, keys or query handles.
class UnifiedController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool configured READ configured CONSTANT)
    Q_PROPERTY(bool lockdown READ lockdown NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool privateMode READ privateMode WRITE setPrivateMode NOTIFY changed)
    Q_PROPERTY(bool releaseUsed READ releaseUsed NOTIFY changed)
    Q_PROPERTY(QString operation READ operation WRITE setOperation NOTIFY changed)
    Q_PROPERTY(QString formula READ formula NOTIFY changed)
    Q_PROPERTY(QString phase READ phase NOTIFY changed)
    Q_PROPERTY(QString generation READ generation NOTIFY changed)
    Q_PROPERTY(QString codec READ codec NOTIFY changed)
    Q_PROPERTY(qint64 bytes READ bytes NOTIFY changed)
    Q_PROPERTY(qint64 stored READ stored NOTIFY changed)
    Q_PROPERTY(int pieces READ pieces NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    Q_PROPERTY(QString preview READ preview NOTIFY changed)
    Q_PROPERTY(QString result READ result NOTIFY changed)
public:
    explicit UnifiedController(QObject *parent = nullptr);
    UnifiedController(QString python, QString script, QObject *parent = nullptr);
    ~UnifiedController() override;

    bool configured() const { return !m_python.isEmpty() && !m_script.isEmpty(); }
    bool lockdown() const { return m_lockdown; }
    void setLockdown(bool enabled);
    QString fileName() const { return m_fileName; }
    bool busy() const { return !m_action.isEmpty(); }
    bool privateMode() const { return m_private; }
    bool releaseUsed() const { return m_releaseUsed; }
    QString operation() const { return m_operation; }
    void setOperation(const QString &operation);
    QString formula() const;
    void setPrivateMode(bool enabled);
    QString phase() const { return m_phase; }
    QString generation() const { return m_generation; }
    QString codec() const { return m_codec; }
    qint64 bytes() const { return m_bytes; }
    qint64 stored() const { return m_stored; }
    int pieces() const { return m_pieces; }
    QString note() const { return m_note; }
    QString preview() const { return m_preview; }
    QString result() const { return m_result; }

    Q_INVOKABLE bool request(const QString &action);
    Q_INVOKABLE void chooseFile();
    Q_INVOKABLE void close();

signals:
    void changed();

private:
    friend class UnifiedControllerTests;
    void selected(const QString &path);
    bool start(const QString &path = {});
    bool send(const QString &action);
    bool expireIfNeeded();
    void receive();
    bool accept(const QJsonObject &response);
    void endSession(const QString &message);

    const QString m_python;
    const QString m_script;
    Picker m_picker;
    QProcess *m_bridge = nullptr;
    QTimer m_deadline, m_expiry;
    QDeadlineTimer m_lifetime;
    qint64 m_until = 0;
    QByteArray m_line;
    QString m_action;
    QString m_operation = "sum";
    QString m_phase = "empty";
    QString m_generation, m_codec, m_note, m_preview, m_result, m_fileName;
    qint64 m_bytes = 0, m_stored = 0;
    int m_pieces = 0, m_rows = 0;
    bool m_lockdown = false;
    bool m_private = false;
    bool m_releaseUsed = false;
};
