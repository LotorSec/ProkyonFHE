#pragma once

#include <QObject>
#include <QTimer>

class QProcess;
class QJsonObject;

// One owner-driven, temporary example. No paths, keys, or caller-defined queries
// cross the QML boundary. The bridge is responsible for authorizing every step.
class UnifiedController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool configured READ configured CONSTANT)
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
    Q_INVOKABLE void close();

signals:
    void changed();

private:
    bool start();
    void receive();
    bool accept(const QJsonObject &response);
    void endSession(const QString &message);

    const QString m_python;
    const QString m_script;
    QProcess *m_bridge = nullptr;
    QTimer m_deadline;
    QByteArray m_line;
    QString m_action;
    QString m_operation = "sum";
    QString m_phase = "empty";
    QString m_generation, m_codec, m_note, m_preview, m_result;
    qint64 m_bytes = 0, m_stored = 0;
    int m_pieces = 0;
    bool m_private = false;
    bool m_releaseUsed = false;
};
