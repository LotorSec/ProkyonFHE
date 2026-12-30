#pragma once
#include "picker.h"
#include <QFutureWatcher>
#include <QObject>
#include <QVariantList>

// Saves the offline recovery guide as a one-page PDF in a folder the owner picks.
// The page holds only the generic text passed in, never vault or file details.
class RecoveryGuide final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    explicit RecoveryGuide(QObject *parent = nullptr);
    ~RecoveryGuide() override;
    bool busy() const { return m_busy; }

    // Each section is {"heading": string, "steps": [string]}.
    Q_INVOKABLE void exportPdf(const QString &caption, const QString &title, const QString &intro,
                               const QVariantList &sections, const QString &footer);
    Q_INVOKABLE void cancel();

    static QByteArray render(const QString &title, const QString &intro, const QVariantList &sections,
                             const QString &footer, bool rtl = false);
    // Never replaces an existing file. Returns the new file name, or nothing on failure.
    static QString save(const QString &folder, const QByteArray &pdf);

signals:
    void busyChanged();
    void saved(const QString &fileName);
    void failed();

private:
    void setBusy(bool busy);

    Picker m_picker;
    QFutureWatcher<QString> m_write;
    QByteArray m_pdf;
    bool m_busy = false;
};
