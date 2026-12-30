#include "recoveryguide.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class RecoveryGuideTests : public QObject {
    Q_OBJECT
    static QByteArray guide(int steps) {
        const QStringList list(steps, "Open the documents you need & check <their> contents.");
        return RecoveryGuide::render("Guide", "Intro", {QVariantMap{{"heading", "Recover"}, {"steps", list}}}, "Footer");
    }
    static int pages(const QByteArray &pdf) {
        const auto match = QRegularExpression("/Count (\\d+)").match(QString::fromLatin1(pdf));
        return match.hasMatch() ? match.captured(1).toInt() : 0;
    }
private slots:
    void keepsShortGuideOnOnePage() {
        const QByteArray pdf = guide(3);
        QVERIFY(pdf.startsWith("%PDF-"));
        QCOMPARE(pages(pdf), 1);
    }
    void paginatesLongGuide() {
        QVERIFY(pages(guide(200)) > 1);
    }
    void paginatesLongMultilingualText() {
        const QString text = QString::fromUtf8("Открой документы. 打开文件。 افتح المستندات. ").repeated(20)
                             + QString(600, 'x');
        const QVariantList sections{QVariantMap{{"heading", text.left(40)}, {"steps", QStringList(30, text)}}};
        for (const bool rtl : {false, true})
            QVERIFY(pages(RecoveryGuide::render(text.left(40), text, sections, text, rtl)) > 1);
    }
    void neverReplacesAnExistingFile() {
        QTemporaryDir dir;
        QFile existing(dir.filePath("Prokyon recovery guide.pdf"));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        existing.write("mine");
        existing.close();
        QCOMPARE(RecoveryGuide::save(dir.path(), guide(1)), QString("Prokyon recovery guide 2.pdf"));
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArray("mine"));
    }
    void reportsFailure() {
        QTemporaryDir dir;
        QVERIFY(RecoveryGuide::save(dir.filePath("absent"), guide(1)).isEmpty());
        QVERIFY(RecoveryGuide::save(dir.path(), {}).isEmpty());
    }
};

QTEST_MAIN(RecoveryGuideTests)
#include "recoveryguide_tests.moc"
