#include "shield.h"
#include "filebrowser.h"

#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

// This executable doubles as a tiny synthetic command-line tool. Exercise
// the actual sandbox and exit before any Qt application starts in the guest.
static int runTool() {
    const int input = open("/input/document", O_RDONLY);
    char value[256]{};
    if (input < 0 || read(input, value, sizeof value - 1) <= 0) return 1;
    close(input);
    if (!strcmp(value, "wait")) {
        if (write(1, "pending", 7) != 7) return 2;
        sleep(10);
        return 0;
    }
    if (!strcmp(value, "spam")) {
        char output[8193];
        memset(output, 'a', sizeof output);
        return write(1, output, sizeof output) == sizeof output ? 0 : 3;
    }
    if (!strcmp(value, "failure")) return 4;
    if (!strcmp(value, "markup")) {
        constexpr char output[] = "<b>sample</b>\033";
        return write(1, output, sizeof output - 1) == sizeof output - 1 ? 0 : 5;
    }
    if (access(value, F_OK) == 0 || !access("/home", F_OK) || !access("/run", F_OK)
        || !access("/etc", F_OK) || !access("/proc", F_OK) || !access("/dev", F_OK)
        || open("/input/document", O_WRONLY) >= 0 || open("/copy", O_WRONLY | O_CREAT, 0600) >= 0)
        return 6;
    if (getenv("SHIELD_FIXTURE") || getenv("DBUS_SESSION_BUS_ADDRESS") || getenv("SSH_AUTH_SOCK")
        || !getenv("HOME") || strcmp(getenv("HOME"), "/tmp")) return 7;
    if (socket(AF_INET, SOCK_STREAM, 0) >= 0 || errno != EPERM ||
        socket(AF_UNIX, SOCK_STREAM, 0) >= 0 || errno != EPERM) return 8;
    for (int i = 3; i < 128; ++i) if (fcntl(i, F_GETFD) != -1 || errno != EBADF) return 9;
    return write(1, "isolated", 8) == 8 ? 0 : 10;
}

class LockControl final : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE void autoLock() { emit accessEnding(); }
signals:
    void accessEnding();
};

class ShieldTests final : public QObject {
    Q_OBJECT
    QTemporaryDir fixture{"/tmp/prokyon-shield-XXXXXX"};
    const QString file = fixture.filePath("input.txt");
    bool writeFixture(const QByteArray &bytes) const {
        QFile f(file);
        return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size() && f.flush();
    }
    void setup(ShieldController &shield, const QByteArray &data, bool custom = true) {
        QVERIFY(writeFixture(data));
        shield.choose(file, false);
        QTRY_VERIFY(!shield.busy());
        QCOMPARE(shield.document(), file);
        if (custom) {
            shield.choose(QCoreApplication::applicationFilePath(), true);
            QTRY_VERIFY(!shield.busy());
            QCOMPARE(shield.program(), QCoreApplication::applicationFilePath());
        }
    }

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        QVERIFY(fixture.isValid());
        qputenv("SHIELD_FIXTURE", "fixture");
    }
    void noApprovalOrWorker() {
        ShieldController shield;
        QVERIFY(!shield.canGrant());
        shield.grant(30);
        QVERIFY(!shield.busy());
        shield.selectRow(nullptr, 0);
        QVERIFY(shield.document().isEmpty());
        shield.stop();
        QVERIFY(shield.status().isEmpty() && shield.result().isEmpty());
    }
    void rejectsInvalidDocuments() {
        ShieldController shield;
        QVERIFY(writeFixture("fixture"));
        const auto link = file + ".symlink";
        QVERIFY(QFile::link(file, link));
        const auto large = file + ".big";
        QFile oversized(large);
        QVERIFY(oversized.open(QIODevice::WriteOnly));
        QVERIFY(oversized.resize(64 * 1024 * 1024 + 1));
        oversized.close();
        const auto key = file + ".pqkey";
        QVERIFY(QFile::copy(file, key));
        for (const auto &item : {fixture.path(), link, large, key}) {
            shield.choose(item, false);
            QTRY_VERIFY(!shield.busy());
            QVERIFY(shield.error() && shield.document().isEmpty());
        }
        shield.choose(file, true);
        QTRY_VERIFY(!shield.busy());
        QVERIFY(shield.error());
        QVERIFY(QFile::remove(link));
    }
    void stopWhileChoosing() {
        ShieldController shield;
        QVERIFY(writeFixture("fixture"));
        shield.choose(file, false);
        QVERIFY(shield.busy() && shield.m_read);
        const auto pending = static_cast<QFutureWatcher<ShieldController::Inspection> *>(shield.m_read)->future();
        shield.stop();
        QVERIFY(pending.isFinished());
        QVERIFY(!shield.busy() && !shield.m_read);
        QCoreApplication::processEvents();
        QVERIFY(shield.document().isEmpty() && shield.status().isEmpty());
    }
    void pendingExpiry() {
        ShieldController shield;
        setup(shield, "fixture");
        QVERIFY(!shield.active() && !shield.m_grant && shield.result().isEmpty());
        QCOMPARE(shield.m_timer.interval(), 60000);
        const auto deadline = shield.m_deadline.deadline();
        shield.wordCount();
        QCOMPARE(shield.m_deadline.deadline(), deadline);
        // Approval can arrive before the event loop delivers the timeout.
        shield.m_deadline = QDeadlineTimer(0, Qt::PreciseTimer);
        QVERIFY(!shield.canGrant());
        shield.grant(30);
        QVERIFY(!shield.busy() && shield.error() && shield.document().isEmpty());
        setup(shield, "fixture");
        shield.m_timer.start(5);
        QTRY_VERIFY(shield.document().isEmpty());
        QCOMPARE(shield.program(), "/usr/bin/wc");
        QVERIFY(!shield.canGrant() && !shield.busy() && shield.error());
        QVERIFY(!shield.m_timer.isActive() && !shield.m_countdown.isActive());
    }
    void lockdown() {
        ShieldController shield;
        const bool available = shield.available();
        setup(shield, "fixture");
        shield.setLockdown(true);
        QVERIFY(shield.lockdown() && !shield.available() && !shield.canGrant());
        QVERIFY(shield.document().isEmpty() && shield.status().isEmpty());
        shield.pick(false);
        shield.choose(file, false);
        shield.selectRow(nullptr, 0);
        shield.grant(30);
        QVERIFY(!shield.busy() && !shield.m_read && !shield.m_grant);
        shield.setLockdown(false);
        QCOMPARE(shield.available(), available);
        shield.grant(30);
        QVERIFY(!shield.busy() && !shield.canGrant());
        // A queued inspection must not restore its selection on release.
        shield.choose(file, false);
        QVERIFY(shield.busy());
        shield.setLockdown(true);
        shield.setLockdown(false);
        QCoreApplication::processEvents();
        QVERIFY(!shield.busy() && !shield.canGrant() && shield.document().isEmpty());
    }
    void stopBeforeLaunch() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield disabled");
        setup(shield, "wait");
        shield.grant(30);
        QVERIFY(shield.active() && shield.m_read);
        // The worker finished but its launch callback has not run yet.
        auto *pending = static_cast<QFutureWatcher<bool> *>(shield.m_read);
        pending->waitForFinished();
        QVERIFY(pending->result());
        QVERIFY(shield.m_grant);
        shield.stop();
        QVERIFY(!shield.m_read && !shield.m_grant && !shield.busy());
        QCoreApplication::processEvents();
        QVERIFY(!shield.busy() && shield.document().isEmpty() && shield.status().isEmpty());
    }
    void grantWordCount() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield requires a non-root account, Bubblewrap and libseccomp");
        setup(shield, "one two\n", false);
        QVERIFY(shield.canGrant() && !shield.m_program.stamp.isEmpty());
        for (int duration : {0, -1, 299, 301}) {
            shield.grant(duration);
            QVERIFY(!shield.busy());
        }
        shield.grant(30);
        QVERIFY(!shield.canGrant() && shield.m_document.stamp.isEmpty() && shield.m_program.stamp.isEmpty());
        QCOMPARE(shield.m_timer.interval(), 30000);
        QTRY_VERIFY(!shield.busy());
        QVERIFY2(!shield.error(), qPrintable(shield.status()));
        QCOMPARE(shield.result().simplified(), "1 2 8 /input/document");
        QVERIFY(!shield.canGrant());
        shield.grant(30);
        QVERIFY(!shield.busy());
        QCOMPARE(shield.m_timer.interval(), 60000);
        QCOMPARE(shield.result().simplified(), "1 2 8 /input/document");
        shield.m_deadline = QDeadlineTimer(0, Qt::PreciseTimer);
        QVERIFY(shield.result().isEmpty());
        shield.m_timer.start(5);
        QTRY_VERIFY(shield.m_result.isEmpty() && shield.document().isEmpty());
        QVERIFY(!shield.m_timer.isActive() && !shield.m_countdown.isActive());
    }
    void changedTool() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield disabled");
        setup(shield, "fixture", false);
        const auto tool = fixture.filePath("fixture-tool");
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), tool));
        if (!QFileInfo(tool).isExecutable()) QSKIP("Fixture directory does not allow executables");
        shield.choose(tool, true);
        QTRY_VERIFY(!shield.busy());
        QCOMPARE(shield.program(), tool);
        QVERIFY(shield.canGrant());
        QVERIFY(QFile::resize(tool, QFileInfo(tool).size() + 1));
        QSignalSpy started(&shield.m_process, &QProcess::started);
        shield.grant(30);
        QTRY_VERIFY(!shield.busy());
        QVERIFY(shield.error() && !shield.canGrant());
        QVERIFY(shield.document().isEmpty() && shield.result().isEmpty());
        shield.grant(30);
        QVERIFY(!shield.busy());
        QCOMPARE(started.count(), 0);
    }
    void workspaceSelection() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield disabled");
        QVERIFY(writeFixture("sample"));
        FileBrowser browser({"", "", fixture.path()});
        browser.chooseLocalFolder(fixture.path());
        QTRY_VERIFY(!browser.busy());
        const auto rows = browser.rows();
        int selected = -1;
        for (int i = 0; i < rows.size(); ++i)
            if (rows[i].toMap()["name"].toString() == "input.txt") selected = i;
        QVERIFY(selected >= 0);
        shield.selectRow(&browser, selected);
        QTRY_VERIFY(!shield.busy());
        QCOMPARE(shield.document(), file);
        QVERIFY(writeFixture("changed fixture"));
        shield.grant(30);
        QTRY_VERIFY(!shield.busy());
        QVERIFY(shield.error() && shield.result().isEmpty());
        shield.selectRow(&browser, selected);
        QVERIFY(shield.error() && shield.document().isEmpty());
    }
    void realIsolation() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield disabled");
        QFile other(fixture.filePath("other.txt"));
        QVERIFY(other.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const int extra = fcntl(other.handle(), F_DUPFD, 95);
        QVERIFY(extra >= 95);
        setup(shield, other.fileName().toUtf8());
        shield.grant(120);
        QTRY_VERIFY(!shield.busy());
        close(extra);
        QVERIFY2(!shield.error(), qPrintable(shield.status()));
        QCOMPARE(shield.result(), "isolated");
        shield.stop();
        QCOMPARE(shield.program(), "/usr/bin/wc");
        QVERIFY(shield.document().isEmpty() && shield.result().isEmpty());
    }
    void mountedVaultFile() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield disabled");
        QTemporaryDir run("/tmp/prokyon-shield-run-XXXXXX"), owner("/tmp/prokyon-shield-owner-XXXXXX");
        QVERIFY(run.isValid() && owner.isValid());
        const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), run.path()};
        const Storage::Location location{owner.path(), Storage::identity(owner.path())};
        if (tools.engine.isEmpty()) QSKIP("Set ENGINE to the verified gocryptfs helper");
        QVERIFY(Storage::available(tools));
        const QByteArray passphrase = "disposable test vault password";
        QVERIFY(Storage::initialize(tools, location, passphrase));
        // Never recursively remove a directory with a live mount.
        run.setAutoRemove(false);
        owner.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                run.setAutoRemove(true);
                owner.setAutoRemove(true);
            }
        });
        QVERIFY(Storage::unlock(tools, location, passphrase));
        const auto view = Storage::view(tools);
        QVERIFY(view.open());
        QFile text(view.path + "/words.txt");
        QVERIFY(text.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(text.write("one two\n"), 8);
        text.close();
        FileBrowser browser(tools);
        browser.setView(view.path);
        browser.showVault();
        QTRY_VERIFY(!browser.busy());
        QCOMPARE(browser.rows().size(), 1);
        shield.selectRow(&browser, 0);
        QTRY_VERIFY(!shield.busy());
        QCOMPARE(shield.document(), text.fileName());
        shield.grant(30);
        QTRY_VERIFY(!shield.busy());
        QCOMPARE(shield.result().simplified(), "1 2 8 /input/document");
        shield.stop();
        QVERIFY(Storage::lock(tools));
        QVERIFY(!Storage::view(tools).open());
        QVERIFY(shield.result().isEmpty() && shield.document().isEmpty());
    }
    void cancellationAndLimits() {
        ShieldController shield;
        if (!shield.available()) QSKIP("Shield disabled");
        setup(shield, "wait");
        shield.grant(30);
        QVERIFY(shield.m_read);
        const auto preparing = static_cast<QFutureWatcher<bool> *>(shield.m_read)->future();
        shield.setLockdown(true);
        QVERIFY(preparing.isFinished());
        QVERIFY(!shield.busy() && !shield.m_grant);
        QVERIFY(shield.document().isEmpty() && shield.status().isEmpty());
        shield.setLockdown(false);
        for (const bool timeout : {true, false}) {
            setup(shield, "wait");
            shield.grant(300);
            QTRY_COMPARE(shield.m_stdout, QByteArray("pending"));
            QVERIFY(shield.result().isEmpty());
            if (timeout) shield.m_timer.start(5);
            else shield.stop();
            QTRY_VERIFY(!shield.busy());
            QVERIFY(shield.result().isEmpty());
            QCOMPARE(shield.error(), timeout);
            QVERIFY(!shield.canGrant() && shield.document().isEmpty());
            shield.stop();
        }
        for (const auto &mode : {"spam", "failure", "markup"}) {
            setup(shield, mode);
            shield.grant(30);
            QTRY_VERIFY(!shield.busy());
            if (!strcmp(mode, "markup")) {
                QVERIFY(!shield.error());
                QCOMPARE(shield.result(), QStringLiteral("<b>sample</b>\uFFFD"));
            } else {
                QVERIFY(shield.error());
                QVERIFY(shield.result().isEmpty());
            }
        }
    }
    void panel() {
        ShieldController session;
        LockControl lock;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("shield", &session);
        engine.rootContext()->setContextProperty("backend", &lock);
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                id: win
                width: 680
                height: 540
                visible: true
                property color ink: "black"
                property color canvas: "white"
                property color outline: "gray"
                property color quiet: "gray"
                property color surface: "white"
                property color accent: "green"
                property color danger: "red"
                property color buttonInk: "white"
                property string mono: "monospace"
                property bool rtl: false
                ShieldPanel { id: panel; shell: win }
                Component.onCompleted: panel.open()
            })", QUrl("qrc:/ShieldTest.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        auto *panel = window->findChild<QObject *>("shieldPanel");
        QVERIFY(panel);
        QTRY_VERIFY(panel->property("opened").toBool());
        auto *run = window->findChild<QQuickItem *>("runShield");
        QVERIFY(run && !run->isEnabled());
        if (!session.available()) return;
        setup(session, "one two\n", false);
        QTRY_VERIFY(run->isEnabled() && run->isVisible());
        auto *clear = window->findChild<QQuickItem *>("stopShield");
        QVERIFY(clear && clear->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, clear->mapToScene(clear->boundingRect().center()).toPoint());
        QTRY_VERIFY(!run->isEnabled() && session.document().isEmpty());
        setup(session, "one two\n", false);
        QTRY_VERIFY(run->isEnabled() && run->isVisible());
        const auto point = run->mapToScene(run->boundingRect().center()).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
        QTRY_VERIFY(!session.busy());
        QTRY_VERIFY(!run->isEnabled() && !run->isVisible());
        QCOMPARE(session.result().simplified(), "1 2 8 /input/document");
        const auto *output = window->findChild<QObject *>("shieldOutput");
        QVERIFY(output);
        QCOMPARE(output->property("text").toString().simplified(), "Lines 1 · Words 2 · Bytes 8");
        auto *duration = window->findChild<QQuickItem *>("shieldTimeLimit");
        QVERIFY(duration);
        auto *dropdown = duration->property("popup").value<QObject *>();
        QVERIFY(dropdown && QMetaObject::invokeMethod(dropdown, "open"));
        QTRY_VERIFY(dropdown->property("visible").toBool());
        QSignalSpy locked(&lock, &LockControl::accessEnding);
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_COMPARE(locked.count(), 1);
        QTRY_VERIFY(!panel->property("visible").toBool() && !dropdown->property("visible").toBool());
        QTRY_VERIFY(session.result().isEmpty() && session.document().isEmpty());
    }
};

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[0], "/tool") && !strcmp(argv[1], "/input/document")) return runTool();
    QGuiApplication app(argc, argv);
    ShieldTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "shield_tests.moc"
