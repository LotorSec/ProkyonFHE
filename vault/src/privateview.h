#pragma once

#include "storage.h"
#include <QObject>
#include <QTimer>
#include <QVariantList>

class Backend;
class QJsonObject;
class QProcess;

// The caller can select only a row in the current directory. It cannot
// supply a location, send arbitrary commands or access a mounted view.
class PrivateView final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool prompting READ prompting NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString folder READ folder NOTIFY changed)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(QStringList blocks READ blocks NOTIFY changed)
public:
    explicit PrivateView(Backend *backend);
    ~PrivateView() override;

    bool available() const { return m_available; }
    bool active() const { return m_step != Closed; }
    bool busy() const { return m_step == Opening || m_step == Listing || m_step == Reading; }
    bool prompting() const { return m_step == Prompt || m_step == Opening; }
    QString error() const { return m_error; }
    QString folder() const { return m_dir.join(" / "); }
    QVariantList entries() const { return m_entries; }
    QString fileName() const { return m_name; }
    QStringList blocks() const { return m_blocks; }

    Q_INVOKABLE bool begin();
    Q_INVOKABLE void unlock(const QString &password);
    Q_INVOKABLE void choose(int index);
    Q_INVOKABLE void back();
    Q_INVOKABLE void stop();

signals:
    void changed();

private:
    friend class PrivateViewTests;
    enum Step { Closed, Prompt, Opening, Listing, Browsing, Reading, Showing };
    bool current() const;
    void check();
    void release();
    void fail(const QString &error);
    void send(Step step, const QJsonObject &request);
    void list();
    void receive();
    bool loadEntries(const QJsonObject &reply);
    bool loadText(const QJsonObject &reply);

    Backend *const m_app;
    bool m_available = false;
    Step m_step = Closed;
    Storage::Location m_target, m_cipher;
    QString m_key, m_error;
    QProcess *m_process = nullptr;
    QByteArray m_output;
    QTimer m_watch;
    qint64 m_expires = 0, m_deadline = 0;
    QStringList m_dir, m_blocks;
    QString m_name;
    QVariantList m_entries;
};
