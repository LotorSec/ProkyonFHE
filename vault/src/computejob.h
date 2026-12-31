#pragma once
#include "activity.h"
#include "picker.h"
#include <QProcess>

class ComputeJob final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool allowed READ allowed NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool selection READ selection WRITE setSelection NOTIFY changed)
    Q_PROPERTY(bool ninefold READ ninefold WRITE setNinefold NOTIFY changed)
    Q_PROPERTY(int mode READ mode WRITE setMode NOTIFY changed)
    Q_PROPERTY(QString device READ device NOTIFY capabilitiesChanged)
    Q_PROPERTY(bool probing READ probing NOTIFY capabilitiesChanged)
    Q_PROPERTY(bool linearProbing READ linearProbing NOTIFY capabilitiesChanged)
    Q_PROPERTY(bool linearGpu READ linearGpu NOTIFY capabilitiesChanged)
    Q_PROPERTY(bool saveFailed READ saveFailed NOTIFY changed)
    Q_PROPERTY(bool calibratedGpu READ calibratedGpu NOTIFY capabilitiesChanged)
    Q_PROPERTY(QString progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString file READ file NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QVariantMap result READ result NOTIFY changed)

public:
    explicit ComputeJob(Activity *activity, const QString &testHome = {});
    ~ComputeJob() override;
    bool allowed() const { return m_allowed; }
    bool busy() const { return m_process || m_picking; }
    bool selection() const { return m_selection; }
    bool ninefold() const { return m_ninefold; }
    void setSelection(bool enabled);
    void setNinefold(bool enabled);
    enum Mode { Auto, Local, Accelerated };
    int mode() const { return m_mode; }
    void setMode(int mode);
    bool loadLocalJob(const QString &path);
    QString device() const { return m_device; }
    bool probing() const { return m_probe; }
    bool linearProbing() const { return m_linearProbe; }
    bool linearGpu() const { return m_linearGpu; }
    bool saveFailed() const { return m_saveFailed; }
    bool calibratedGpu() const { return m_calibratedGpu; }
    QString progress() const { return m_progress; }
    QString file() const { return m_file; }
    QVariantMap result() const { return m_result; }
    QString message() const;
    void setLockdown(bool active);
    Q_INVOKABLE void setAllowed(bool enable);
    Q_INVOKABLE void pick();
    Q_INVOKABLE void run(bool gpu, bool remote, const QString &host);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void clearResult();
signals:
    void changed();
    void cleared();
    void capabilitiesChanged();
    void progressChanged();

private:
    friend class LifecycleTests;
    void stop();
    void stopProcess(QProcess *&process);
    void receive();
    void setProgress(const QString &step);
    void selected(const QString &path);
    void finish(bool successful);
    void detectGpu(bool linear = false);
    Activity *m_activity;
    Picker m_picker;
    bool m_lockdown = false, m_allowed = false, m_picking = false;
    bool m_selection = false, m_ninefold = false;
    QString m_settings;
    int m_mode = Auto;
    bool m_probed = false, m_calibratedGpu = false, m_autoRequested = false;
    QString m_device;
    QProcess *m_probe = nullptr;
    QProcess *m_linearProbe = nullptr;
    bool m_linearGpu = false, m_saveFailed = false;
    QProcess *m_process = nullptr;
    QString m_file, m_error, m_progress;
    QByteArray m_log;
    QVariantMap m_result;
};
