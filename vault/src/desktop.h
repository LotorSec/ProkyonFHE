#pragma once

#include <QIcon>
#include <QObject>

class TrayItem;

class Desktop final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY changed)

public:
    explicit Desktop(QObject *parent = nullptr);
    bool trayAvailable() const { return m_trayAvailable; }
    QIcon windowIcon() const;
    void start();

public slots:
    void setVaultStatus(const QString &status);
    void setUnlocked(bool unlocked);
    void refreshTitle();

signals:
    void changed();
    void iconChanged();
    void showRequested();
    void lockRequested();

private slots:
    void onSessionLock() { emit lockRequested(); }
    void onLockEvent(bool active);

private:
    void watchOmarchy();
    void registerTray();
    void setTrayAvailable(bool available);

    TrayItem *m_item;
    unsigned m_registration = 0;
    bool m_started = false;
    bool m_trayAvailable = false;
};
