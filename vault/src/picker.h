#pragma once

#include <QObject>
#include <QTimer>
#include <QVariantMap>

class QDBusMessage;
class QDBusServiceWatcher;

class Picker final : public QObject {
    Q_OBJECT

public:
    explicit Picker(QObject *parent = nullptr);
    ~Picker() override;
    void open(bool job = false, bool directory = false, const QString &caption = {});
    void cancel();

signals:
    void chosen(const QString &localPath);
    void cancelled();
    void failed();

private slots:
    void response(uint code, const QVariantMap &results, const QDBusMessage &message);

private:
    bool subscribe(const QString &path);
    void unsubscribe();
    void reset();
    void fail();

    QString m_path;
    bool m_directory = false;
    quint64 m_generation = 0;
    QTimer m_timeout;
    QDBusServiceWatcher *m_portal = nullptr;
};
