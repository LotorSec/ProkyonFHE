#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QtTest>

#include <memory>

#include "answerpreview.h"

namespace {
const QString untouched = QStringLiteral("untouched");
QString iso(int days) { return QDate::currentDate().addDays(days).toString(Qt::ISODate); }
QString clipboard() { return QGuiApplication::clipboard()->text(); }
}

class AnswerPreviewTests : public QObject {
    Q_OBJECT

private slots:
    void answers_data() {
        QTest::addColumn<QString>("date");
        QTest::addColumn<QDate>("today");
        QTest::addColumn<QString>("expected");
        const QDate today(2026, 12, 27);
        QTest::newRow("today") << "2026-12-27" << today << "Yes";
        QTest::newRow("tomorrow") << "2026-12-28" << today << "Yes";
        QTest::newRow("29 days, new year") << "2027-01-25" << today << "Yes";
        QTest::newRow("30 days") << "2027-01-26" << today << "Yes";
        QTest::newRow("31 days") << "2027-01-27" << today << "No";
        QTest::newRow("far") << "2030-06-01" << today << "No";
        QTest::newRow("leap day inside") << "2028-03-01" << QDate(2028, 1, 31) << "Yes";
        QTest::newRow("leap day outside") << "2028-03-02" << QDate(2028, 1, 31) << "No";
        QTest::newRow("spring clock change") << "2027-04-14" << QDate(2027, 3, 15) << "Yes";
        QTest::newRow("autumn clock change") << "2027-11-15" << QDate(2027, 10, 15) << "No";
        QTest::newRow("past") << "2026-12-26" << today << "";
        for (const char *bad : {"", "2027-1-05", "05-01-2027", "01/05/2027", "2027/01/05", "2027-02-29",
                                "2027-13-01", "0000-01-01", " 2027-01-05", "2027-01-05 ", "2027-01-05\n",
                                "2027-01-05T00:00", "+2027-01-05"})
            QTest::addRow("rejects '%s'", bad) << QString::fromLatin1(bad) << today << "";
        QTest::newRow("non-ASCII digits") << QString::fromUtf8("٢٠٢٧-٠١-٠٥") << today << "";
    }
    void answers() {
        QFETCH(QString, date);
        QFETCH(QDate, today);
        QFETCH(QString, expected);
        QCOMPARE(AnswerPreview::answerOn(date, today), expected);
    }

    void pastBoundaries_data() {
        QTest::addColumn<QString>("date");
        QTest::addColumn<QDate>("today");
        QTest::addColumn<bool>("expected");
        const QDate today(2027, 1, 1);
        QTest::newRow("yesterday, old year") << "2026-12-31" << today << true;
        QTest::newRow("today") << "2027-01-01" << today << false;
        QTest::newRow("tomorrow") << "2027-01-02" << today << false;
        QTest::newRow("leap day passed") << "2028-02-29" << QDate(2028, 3, 1) << true;
        QTest::newRow("leap day today") << "2028-02-29" << QDate(2028, 2, 29) << false;
        QTest::newRow("invalid date") << "2026-02-29" << today << false;
    }
    void pastBoundaries() {
        QFETCH(QString, date);
        QFETCH(QDate, today);
        QFETCH(bool, expected);
        QCOMPARE(AnswerPreview::isPast(date, today), expected);
    }

    void onlyThePreviewIsCopied() {
        AnswerPreview preview;
        QGuiApplication::clipboard()->setText(untouched);
        QVERIFY(preview.answer(iso(5)) == "Yes" && preview.answer(iso(60)) == "No");
        QCOMPARE(clipboard(), untouched);
        QVERIFY(!preview.copy(iso(5), "No"));
        QVERIFY(!preview.copy(iso(-1), ""));
        QVERIFY(!preview.copy("nonsense", "Yes"));
        QCOMPARE(clipboard(), untouched);
        QVERIFY(preview.copy(iso(5), "Yes"));
        QCOMPARE(clipboard(), QString("Yes"));
        QVERIFY(preview.copy(iso(60), "No"));
        QCOMPARE(clipboard(), QString("No"));
    }

    void dialogCopiesOnlyWhenAskedAndForgetsOnClose() {
        AnswerPreview preview;
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("answerPreview", &preview);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                id: win
                width: 680; height: 540; visible: true
                property color ink: "#18231d"
                property color canvas: "#ffffff"
                property color outline: "#dfe6e2"
                property color accent: "#006d40"
                property color buttonInk: "#ffffff"
                property color quiet: "#5c6a63"
                property color surface: "#f7f9f8"
                property bool rtl: false
                property alias dialog: answers
                AnswerDialog { id: answers; shell: win }
            })",
            QUrl::fromLocalFile(QFileInfo(QFINDTESTDATA("../src/AnswerDialog.qml")).absolutePath() + "/Host.qml"));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto *dialog = root->property("dialog").value<QObject *>();
        QVERIFY(dialog);
        auto *date = dialog->findChild<QQuickItem *>("answerDate");
        auto *copy = dialog->findChild<QQuickItem *>("answerCopy");
        QVERIFY(date && copy);
        const auto open = [&] {
            QMetaObject::invokeMethod(dialog, "open");
            QTRY_VERIFY(dialog->property("opened").toBool() && date->hasActiveFocus());
        };

        QGuiApplication::clipboard()->setText(untouched);
        open();
        QVERIFY(!copy->isEnabled());
        date->setProperty("text", iso(10));
        QCOMPARE(dialog->property("answer").toString(), QString("Yes"));
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(clipboard(), untouched);
        QCOMPARE(date->property("text").toString(), QString());

        open();
        for (const QChar c : iso(90)) QTest::keyClick(window, c.toLatin1());
        QCOMPARE(dialog->property("answer").toString(), QString("No"));
        QVERIFY(copy->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(copy, "clicked"));
        QCOMPARE(clipboard(), QString("No"));
        QVERIFY(dialog->property("copied").toBool());
        QMetaObject::invokeMethod(dialog, "close");
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(date->property("text").toString(), QString());
        QVERIFY(!date->property("canUndo").toBool());
        QVERIFY(!dialog->property("copied").toBool());

        open();
        date->setProperty("text", iso(1));
        window->hide();
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(date->property("text").toString(), QString());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
};

// Always offscreen: the clipboard under test must never be the desktop's.
int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QPA_PLATFORMTHEME", "generic");
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle("Material");
    AnswerPreviewTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "answerpreview_tests.moc"
