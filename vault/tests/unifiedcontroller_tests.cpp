#include "unifiedcontroller.h"
#include "fixtureportal.h"

#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

class UnifiedControllerTests : public QObject {
    Q_OBJECT

    QTemporaryDir dir;
    QString fixture;
    static constexpr auto python = "/usr/bin/python3";

    // Protocol tests intentionally isolate transport and presentation from the
    // real cryptographic engine. The final opt-in test runs the build's bridge.
    QString makeFixture(const QByteArray &change = {}) {
        const QString path = dir.filePath("example bridge.py");
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
        const QByteArray source = R"PY(
import json, os, sys, time
assert sys.flags.isolated and sys.dont_write_bytecode
assert sys.argv[1] == '--bin-dir' and os.path.isabs(sys.argv[2])
assert os.environ['CUDA_VISIBLE_DEVICES'] == ''
active = False
formulas = {'preview':'sum(value)', 'preview-count':'sum(flag)',
            'preview-weighted':'sum(0.75 × value + 0.25 × other)', 'preview-average':'mean(value)'}
scope = ''
for line in sys.stdin:
    req = json.loads(line)
    assert list(req) == ['action']
    a = req['action']
    if a == 'create':
        assert not active
        active = True
    assert active
    if a in formulas:
        scope = formulas[a] + ' · 32 rows'
    state = 'pending' if a in formulas else {'approve':'approved','release':'released'}.get(a, 'ready')
    reply = dict(ok=True, state=state, generation='doc1', bytes=9000, stored=9900,
                 pieces=9, codec='zstd', note=a, preview=scope if state != 'ready' else '',
                 result='450' if a == 'release' else '')
    )PY" + change + R"PY(
    print(json.dumps(reply), flush=True)
)PY";
        return file.write(source) == source.size() ? path : QString();
    }

private slots:
    void init() {
        QVERIFY(dir.isValid());
        fixture = makeFixture();
        QVERIFY(!fixture.isEmpty());
    }

    void unavailable() {
        UnifiedController c("relative-python", fixture);
        QVERIFY(!c.request("create"));
        QVERIFY(!c.note().isEmpty());
        QVERIFY(!c.busy());
    }

    void stateAndCancellation() {
        UnifiedController c(python, fixture);
        QVERIFY(!c.request("release"));
        QVERIFY(!c.request("custom"));
        QVERIFY(c.request("create"));
        QVERIFY(!c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        QVERIFY(!c.request("preview"));
        QVERIFY(!c.request("create"));
        QCOMPARE(c.bytes(), 9000);
        QCOMPARE(c.stored(), 9900);
        QCOMPARE(c.codec(), QString("zstd"));
        QCOMPARE(c.pieces(), 9);
        c.setOperation("average");
        QCOMPARE(c.operation(), QString("sum"));
        c.setPrivateMode(true);
        c.setOperation("select");
        QCOMPARE(c.operation(), QString("sum"));
        QVERIFY(!c.request("preview-count"));
        QVERIFY(c.request("preview"));
        c.setOperation("average");
        QCOMPARE(c.operation(), QString("sum"));
        QTRY_COMPARE(c.phase(), QString("pending"));
        c.setOperation("count");
        QCOMPARE(c.operation(), QString("sum"));
        QVERIFY(!c.request("verify"));
        QVERIFY(!c.request("release"));
        QVERIFY(!c.preview().isEmpty());
        QVERIFY(c.result().isEmpty());
        QVERIFY(c.request("approve"));
        QTRY_COMPARE(c.phase(), QString("approved"));
        c.setOperation("weighted");
        QCOMPARE(c.operation(), QString("sum"));
        QVERIFY(c.result().isEmpty());
        c.setPrivateMode(false);
        QVERIFY(c.preview().isEmpty());
        QVERIFY(!c.request("release"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        QCOMPARE(c.note(), QString("revoke"));
        QCOMPARE(c.generation(), QString("doc1"));
        c.setPrivateMode(true);
        QVERIFY(!c.request("release"));
        c.setOperation("count");
        QCOMPARE(c.operation(), QString("count"));
        c.close();
        QVERIFY(!c.privateMode());
        QCOMPARE(c.operation(), QString("sum"));
        QCOMPARE(c.phase(), QString("empty"));
        QVERIFY(c.generation().isEmpty());
    }

    void mismatchedPreview() {
        UnifiedController c(python, makeFixture("if a=='preview-count': reply['preview']='sum(value) · 32 rows'"));
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        c.setPrivateMode(true);
        c.setOperation("count");
        QVERIFY(c.request("preview"));
        QTRY_COMPARE(c.phase(), QString("empty"));
        QVERIFY(!c.request("approve"));
        QVERIFY(c.preview().isEmpty());
    }

    void failClosed_data() {
        QTest::addColumn<QByteArray>("change");
        QTest::newRow("changed generation") << QByteArray("if a=='approve': reply['generation']='other'");
        QTest::newRow("different request") << QByteArray("if a=='approve': reply['preview']='count'");
        QTest::newRow("out of order") << QByteArray("if a=='approve': reply['state']='ready'");
        QTest::newRow("early answer") << QByteArray("if a=='approve': reply['result']='450'");
        QTest::newRow("declined") << QByteArray("if a=='approve': reply={'ok':False,'note':'declined'}");
        QTest::newRow("worker exited") << QByteArray("if a=='approve': sys.exit(1)");
        QTest::newRow("malformed") << QByteArray("if a=='approve': print('{', flush=True)");
        QTest::newRow("too large") << QByteArray("if a=='approve': reply['note']='x'*17000");
    }

    void failClosed() {
        QFETCH(QByteArray, change);
        UnifiedController c(python, makeFixture(change));
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        c.setPrivateMode(true);
        QVERIFY(c.request("preview"));
        QTRY_COMPARE(c.phase(), QString("pending"));
        QVERIFY(c.request("approve"));
        QTRY_COMPARE(c.phase(), QString("empty"));
        QVERIFY(!c.request("release"));
        QVERIFY(!c.busy());
        QVERIFY(!c.note().isEmpty());
        QVERIFY(c.result().isEmpty());
        QVERIFY(c.preview().isEmpty());
    }

    void lateReleaseDiscarded() {
        UnifiedController c(python, makeFixture("if a=='release': time.sleep(.1)"));
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        c.setPrivateMode(true);
        QVERIFY(c.request("preview"));
        QTRY_COMPARE(c.phase(), QString("pending"));
        QVERIFY(c.request("approve"));
        QTRY_COMPARE(c.phase(), QString("approved"));
        QVERIFY(c.request("release"));
        c.setPrivateMode(false);
        QCOMPARE(c.phase(), QString("empty"));
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        QTest::qWait(200);
        QCOMPARE(c.phase(), QString("ready"));
        QVERIFY(c.result().isEmpty());
        QVERIFY(c.preview().isEmpty());
    }

    void lockdownDropsConsentAndPicker() {
        UnifiedController c(python, makeFixture("if a=='approve': time.sleep(.1)"));
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        c.setPrivateMode(true);
        QVERIFY(c.request("preview"));
        QTRY_COMPARE(c.phase(), QString("pending"));
        QVERIFY(c.request("approve"));
        c.setLockdown(true);
        QVERIFY(c.lockdown());
        QVERIFY(!c.busy() && !c.privateMode());
        QVERIFY(!c.request("create") && !c.request("release"));
        c.setPrivateMode(true);
        c.chooseFile();
        QVERIFY(!c.busy() && !c.privateMode());
        QTest::qWait(150);
        QCOMPARE(c.phase(), QString("empty"));
        QVERIFY(c.preview().isEmpty() && c.result().isEmpty());
        c.setLockdown(false);
        c.setPrivateMode(true);
        c.m_action = "pick";
        c.setLockdown(true);
        c.setLockdown(false);
        c.selected(dir.filePath("late.json"));
        QVERIFY(!c.busy() && c.fileName().isEmpty());
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
    }

    void expiry_data() {
        QTest::addColumn<QString>("phase");
        QTest::newRow("review") << QString("pending");
        QTest::newRow("before release") << QString("approved");
        QTest::newRow("visible result") << QString("released");
    }

    void expiry() {
        QFETCH(QString, phase);
        UnifiedController c(python, fixture);
        QVERIFY(c.request("create"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        c.setPrivateMode(true);
        QVERIFY(c.request("preview"));
        QTRY_COMPARE(c.phase(), QString("pending"));
        const auto end = c.m_until;
        if (phase != "pending") {
            QVERIFY(c.request("approve"));
            QTRY_COMPARE(c.phase(), QString("approved"));
        }
        if (phase == "released") {
            QVERIFY(c.request("release"));
            QTRY_COMPARE(c.phase(), QString("released"));
            QVERIFY(!c.result().isEmpty());
        }
        QCOMPARE(c.m_until, end);
        if (phase == "released") {
            c.m_lifetime.setRemainingTime(0);
            QTRY_COMPARE_WITH_TIMEOUT(c.phase(), QString("empty"), 2000);
        } else {
            c.m_until = 1;
            QVERIFY(!c.request(phase == "pending" ? "approve" : "release"));
        }
        QCOMPARE(c.phase(), QString("empty"));
        QVERIFY(c.preview().isEmpty() && c.result().isEmpty() && !c.privateMode());
        QVERIFY(!c.request("release"));
    }

    void fileNeedsOwnerPickerAndPinnedBridge() {
        UnifiedController c(python, fixture);
        c.setPrivateMode(true);
        QVERIFY(!c.request("import"));
        c.selected(dir.filePath("unrequested.json"));
        QVERIFY(!c.busy() && c.fileName().isEmpty());
        c.m_action = "pick";
        c.selected(dir.filePath("numbers.json"));
        QVERIFY(!c.busy() && c.fileName().isEmpty());
        QVERIFY(!c.note().isEmpty());
        QVERIFY(!c.request("approve"));
    }

    void panel_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<QString>("op");
        QTest::newRow("compact-sum") << 420 << QString("sum");
        QTest::newRow("compact-weighted") << 420 << QString("weighted");
        QTest::newRow("wide-count") << 740 << QString("count");
        QTest::newRow("wide-average") << 740 << QString("average");
    }

    void panel() {
        QFETCH(int, width);
        QFETCH(QString, op);
        UnifiedController c(python, fixture);
        QQmlEngine engine;
        QQmlComponent main(&engine, QUrl("qrc:/Main.qml"));
        QVERIFY2(main.isReady(), qPrintable(main.errorString()));
        QQmlComponent component(&engine, QUrl("qrc:/UnifiedPanel.qml"));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        const QVariantMap colors{{"accent", "#006d40"}, {"canvas", "white"}, {"outline", "#dfe6e2"},
                                 {"buttonInk", "white"}, {"ink", "black"}, {"quiet", "#606060"},
                                 {"surface", "#eeeeee"}, {"accentFill", "#def2e7"}, {"danger", "#ab231d"}};
        QScopedPointer<QObject> panel(component.createWithInitialProperties({
            {"shell", colors}, {"session", QVariant::fromValue(&c)}, {"width", width}}));
        QVERIFY2(panel, qPrintable(component.errorString()));
        auto *root = qobject_cast<QQuickItem *>(panel.data());
        QVERIFY(root);
        QQuickWindow window;
        root->setParentItem(window.contentItem());
        window.resize(width, 1000);
        window.show(); // Offscreen software platform enforced before application startup.
        auto fits = [&] {
            root->setHeight(root->implicitHeight());
            for (auto *item : root->findChildren<QQuickItem *>()) {
                if (!item->isVisible() || !item->objectName().startsWith("unified")) continue;
                auto rect = item->mapRectToItem(root, QRectF(QPointF(), item->size()));
                if (rect.left() < -1 || rect.right() > width + 1 || rect.width() < 60
                    || rect.height() < 10 || rect.bottom() > root->height() + 1)
                    return false;
            }
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(fits(), 750);
        auto click = [&](const char *name) {
            auto *item = panel->findChild<QObject *>(name);
            return item && item->property("visible").toBool() && item->property("enabled").toBool()
                && QMetaObject::invokeMethod(item, "clicked");
        };
        QVERIFY(!panel->findChild<QObject *>("unifiedChooseFile")->property("visible").toBool());
        QVERIFY(click("unifiedPrivate"));
        QVERIFY(panel->findChild<QObject *>("unifiedChooseFile")->property("visible").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(fits(), 750);
        QVERIFY(click("unifiedStandard"));
        QVERIFY(!click("unifiedRelease"));
        QVERIFY(click("unifiedCreate"));
        QTRY_COMPARE(c.phase(), QString("ready"));
        QTRY_VERIFY_WITH_TIMEOUT(fits(), 750);
        QVERIFY(click("unifiedVerify"));
        QTRY_COMPARE(c.note(), QString("verify"));
        QVERIFY(click("unifiedRecover"));
        QTRY_COMPARE(c.note(), QString("recover"));
        QVERIFY(click("unifiedPrivate"));
        QTRY_VERIFY_WITH_TIMEOUT(fits(), 750);
        const auto choice = "unifiedOp-" + op.toLatin1();
        QVERIFY(click(choice.constData()));
        QCOMPARE(c.operation(), op);
        QCOMPARE(panel->findChild<QObject *>("unifiedFormula")->property("text").toString(), c.formula());
        QVERIFY(click("unifiedPreview"));
        QTRY_COMPARE(c.phase(), QString("pending"));
        QCOMPARE(c.note(), op == "sum" ? QString("preview") : "preview-" + op);
        QVERIFY(!click(choice.constData()));
        QVERIFY(!click("unifiedRelease"));
        QVERIFY(click("unifiedApprove"));
        QTRY_COMPARE(c.phase(), QString("approved"));
        QTRY_VERIFY_WITH_TIMEOUT(fits(), 750);
        QVERIFY(c.result().isEmpty());
        QVERIFY(click("unifiedRelease"));
        QTRY_COMPARE(c.phase(), QString("released"));
        QTRY_VERIFY_WITH_TIMEOUT(fits(), 750);
        QCOMPARE(c.result(), QString("450"));
        QVERIFY(!click("unifiedRelease"));
        QVERIFY(click("unifiedRevoke"));
        QVERIFY(c.result().isEmpty());
        QTRY_COMPARE(c.phase(), QString("ready"));
        QVERIFY(c.releaseUsed());
        c.setOperation(op == "sum" ? "count" : "sum");
        QCOMPARE(c.operation(), op);
        QVERIFY(!click(choice.constData()));
        QVERIFY(!click("unifiedPreview"));
        QVERIFY(!c.request("preview"));
        QVERIFY(click("unifiedStandard"));
        QVERIFY(click("unifiedReset"));
        QVERIFY(!c.releaseUsed());
        QCOMPARE(c.phase(), QString("empty"));
    }

    void integratedFileTotal() {
        if (qEnvironmentVariableIntValue("PROKYON_TEST_UNIFIED_BRIDGE") != 1)
            QSKIP("Set PROKYON_TEST_UNIFIED_BRIDGE=1 with the CPU bridge and worker installed.");
        UnifiedController c;
        QVERIFY(c.configured());
        QTemporaryDir input;
        QVERIFY(input.isValid());
        QFile numbers(input.filePath("chosen file.json"));
        QVERIFY(numbers.open(QIODevice::WriteOnly));
        const QByteArray raw = "[1,2,3,4,5,6,7,65535]";
        QCOMPARE(numbers.write(raw), raw.size());
        numbers.close();
        const auto link = dir.filePath("indirect");
        QVERIFY(QFile::link(input.path(), link));
        c.setPrivateMode(true);
        c.m_action = "pick";
        c.selected(link + "/chosen file.json");
        QTRY_VERIFY_WITH_TIMEOUT(!c.busy(), 65000);
        QVERIFY(!c.note().isEmpty() && c.fileName().isEmpty());
        QVERIFY(!c.request("approve"));
        c.setPrivateMode(true);
        FixturePortal portal;
        if (qEnvironmentVariableIntValue("PROKYON_PRIVATE_BUS") == 1) {
            auto peer = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "totals-test-portal");
            QVERIFY(peer.registerService("org.freedesktop.portal.Desktop"));
            QVERIFY(peer.registerObject("/org/freedesktop/portal/desktop", &portal, QDBusConnection::ExportAllSlots));
            portal.source = numbers.fileName();
            // A late portal response must not authorize input after lockdown.
            portal.delay = true;
            c.chooseFile();
            QTRY_COMPARE(portal.calls, 1);
            c.setLockdown(true);
            QTRY_VERIFY(portal.request.closed);
            QVERIFY(!c.busy() && c.fileName().isEmpty() && !c.request("approve"));
            c.setLockdown(false);
            c.setPrivateMode(true);
            portal.delay = false;
            c.chooseFile();
            QTRY_COMPARE(portal.calls, 2);
        } else {
            // Running this binary by hand never contacts the desktop portal.
            c.m_action = "pick";
            c.selected(numbers.fileName());
        }
        QTRY_VERIFY_WITH_TIMEOUT(!c.busy(), 65000);
        QVERIFY2(c.phase() == "pending", qPrintable(c.note()));
        QCOMPARE(c.fileName(), QString("chosen file.json"));
        QCOMPARE(c.bytes(), raw.size());
        QVERIFY(c.preview().startsWith("sum(value) · 8 rows"));
        QVERIFY(c.result().isEmpty());
        QVERIFY(!c.request("release") && !c.request("preview"));
        c.setOperation("count");
        QCOMPARE(c.operation(), QString("sum"));
        QVERIFY(numbers.open(QIODevice::ReadOnly));
        QCOMPARE(numbers.readAll(), raw);
        numbers.close();
        QVERIFY(numbers.remove());
        QVERIFY(c.request("approve"));
        QTRY_VERIFY_WITH_TIMEOUT(!c.busy(), 65000);
        QVERIFY2(c.phase() == "approved", qPrintable(c.note()));
        QVERIFY(c.result().isEmpty());
        QVERIFY(c.request("release"));
        QTRY_COMPARE_WITH_TIMEOUT(c.result(), QString("65563"), 65000);
        QVERIFY(!c.request("release"));
        QVERIFY(c.request("revoke"));
        QVERIFY(c.result().isEmpty() && c.preview().isEmpty() && c.fileName().isEmpty());
        QCOMPARE(c.phase(), QString("empty"));
    }

    void integratedBridge_data() {
        // Independent reference for the desktop's fixed 4096-row table.
        constexpr int rows = 4096;
        int sum = 0, flags = 0, quarters = 0;
        for (int i = 0; i < rows; ++i) {
            const int value = (17 * i + 7) % 101;
            sum += value;
            flags += i % 3 == 0;
            quarters += 3 * value + (37 * i + 3) % 101;
        }
        QTest::addColumn<QString>("op");
        QTest::addColumn<double>("expected");
        QTest::newRow("sum") << QString("sum") << double(sum);
        QTest::newRow("count") << QString("count") << double(flags);
        QTest::newRow("weighted") << QString("weighted") << quarters / 4.0;
        QTest::newRow("average") << QString("average") << double(sum) / rows;
    }

    void integratedBridge() {
        if (qEnvironmentVariableIntValue("PROKYON_TEST_UNIFIED_BRIDGE") != 1)
            QSKIP("Set PROKYON_TEST_UNIFIED_BRIDGE=1 with the CPU bridge and worker installed.");
        QFETCH(QString, op);
        QFETCH(double, expected);
        UnifiedController c;
        QVERIFY(c.configured());
        for (const QString &action : QStringList{"create", "verify", "recover", "preview", "approve", "release", "revoke"}) {
            if (action == "preview") {
                c.setPrivateMode(true);
                c.setOperation(op);
                QCOMPARE(c.operation(), op);
            }
            QVERIFY(c.request(action));
            QTRY_VERIFY_WITH_TIMEOUT(!c.busy(), 65000);
            QVERIFY2(c.phase() != "empty", qPrintable(c.note()));
            QCOMPARE(!c.result().isEmpty(), action == "release");
            if (action == "release") {
                bool parsed = false;
                const double actual = c.result().toDouble(&parsed);
                QVERIFY(parsed);
                QCOMPARE(actual, expected);
            }
        }
        QVERIFY(c.releaseUsed());
        QVERIFY(!c.request("preview"));
        c.close();
        QVERIFY(c.preview().isEmpty());
        QVERIFY(c.result().isEmpty());
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    UnifiedControllerTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "unifiedcontroller_tests.moc"
