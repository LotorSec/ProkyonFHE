#pragma once
#include "filebrowser.h"
#include <QTimer>
#include <QSet>
#include <QDeadlineTimer>
#include <QMap>

// A session grant. Pane navigation cannot redirect or widen the watch.
class Inbox final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool suspended MEMBER m_suspended NOTIFY suspendedChanged)
    Q_PROPERTY(QStringList issues READ issues NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(QString source READ source NOTIFY changed)
    Q_PROPERTY(QString destination READ destination NOTIFY changed)
    Q_PROPERTY(int verified READ verified NOTIFY changed)
    Q_PROPERTY(int skipped READ skipped NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
public:
    explicit Inbox(const Storage::Tools &tools);
    bool active() const { return m_timer.isActive(); }
    bool ready() const { return active() && !m_initial; }
    bool postQuantum() const { return active() && m_postQuantum; }
    QString source() const { return m_from.root; }
    QString destination() const { return m_label; }
    int verified() const { return m_verified; }
    int skipped() const { return m_issues.size(); }
    QStringList issues() const;
    QString notice() const { return m_notice; }
    void start(const Storage::Location &from, const Storage::Location &to, const QString &view, const QString &label, bool postQuantum = false);
    void stop(const QString &reason = {});
    void accept(const QString &name) { m_inFlight = name; }
    void complete(bool ok, const QString &reason = {});
    const Storage::Location &from() const { return m_from; }
    const Storage::Location &to() const { return m_to; }
signals:
    void changed();
    void suspendedChanged();
    void candidate(const QVariantMap &row);
private:
    void scanned();
    FileBrowser m_scan;
    QTimer m_timer;
    Storage::Location m_from, m_to;
    QString m_label, m_notice, m_inFlight;
    struct Pending {
        QString stamp;
        QDeadlineTimer quiet;
    };
    QHash<QString, Pending> m_seen;
    QHash<QString, QString> m_copied, m_failed;
    QMap<QString, QString> m_issues;
    QSet<QString> m_excluded;
    bool m_initial = true, m_suspended = false, m_postQuantum = false;
    int m_verified = 0;
};
