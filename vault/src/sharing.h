// Copyright (c) 2026 LotorSec. Licensed under the MIT license.
#pragma once

#include "individualfile.h"
#include "picker.h"

#include <QFutureWatcher>

class Backend;
class Workspace;

// Single operation per review. Selections and fingerprints live only while
// this sheet is open. The app neither transmits the file nor imports contacts.
class Sharing final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(bool done READ done NOTIFY changed)
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    Q_PROPERTY(QString source READ source NOTIFY changed)
    Q_PROPERTY(QString keyPath READ keyPath NOTIFY changed)
    Q_PROPERTY(QString output READ output NOTIFY changed)
    Q_PROPERTY(QString fingerprint READ fingerprint NOTIFY changed)
    Q_PROPERTY(bool hybrid READ hybrid NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    Q_PROPERTY(QString report READ report NOTIFY changed)

public:
    explicit Sharing(Backend *backend = nullptr);
    ~Sharing() override;
    bool available() const { return !m_helper.isEmpty(); }
    bool busy() const { return m_picking != Nothing || bool(m_work); }
    bool ready() const;
    bool failed() const { return m_failed; }
    bool done() const { return m_done; }
    QString mode() const;
    QString source() const { return m_request.source; }
    QString keyPath() const { return m_request.identity; }
    QString output() const { return m_request.output; }
    QString fingerprint() const { return m_fingerprint; }
    bool hybrid() const { return m_request.recipient.startsWith("age1pq1"); }
    QString note() const { return m_note; }
    QString report() const { return m_report; }

    Q_INVOKABLE void clear();
    Q_INVOKABLE void dismissReport();
    Q_INVOKABLE void begin(const QString &mode);
    Q_INVOKABLE void selectFile(QObject *browser, int index, bool receive = false);
    Q_INVOKABLE void chooseSource();
    Q_INVOKABLE void chooseKey();
    Q_INVOKABLE void chooseDestination();
    Q_INVOKABLE bool submit(const QString &confirmedFingerprint, const QString &password, const QString &repeat);

signals:
    void changed();

private:
    friend class SharingTests;
    using Action = IndividualFile::ShareAction;
    enum Choice { Nothing, Source, Key, Destination };
    struct Work {
        std::atomic_bool cancel{false};
        Action action = Action::None;
        QString identityToken, outputName, generatedFingerprint;
    };
    void choose(Choice choice, const QString &caption);
    void chosen(const QString &path);
    void completed();
    void fail(const QString &message);
    Workspace *const m_workspace;
    const QString m_runtime, m_helper;
    Picker m_picker;
    Choice m_picking = Nothing;
    bool m_done = false, m_failed = false;
    QString m_note, m_fingerprint, m_report;
    IndividualFile::ShareRequest m_request;
    std::shared_ptr<Work> m_work;
    QFutureWatcher<IndividualFile::Result> m_job;
};
