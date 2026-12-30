#include "answerpreview.h"
#include "backend.h"
#include "brand.h"
#include "desktop.h"
#include "driveidentity.h"
#include "recoveryguide.h"
#include "theme.h"
#include "translator.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

// Only the mount table and USB device record are fixtures. Real files,
// settings, Qt controls and worker tasks run inside temporary directories.
class DrivePairingTests : public QObject {
    Q_OBJECT
    QTemporaryDir run, metadata;
    const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), run.path()};
    const QString table = metadata.filePath("mountinfo");
    const QString sys = metadata.filePath("sys");
    QScopedPointer<QTemporaryDir> home, media;
    QString root, id;
    static QByteArray read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    QString marker() const { return root + "/.prokyon-drive"; }
    QString records() const { return home->filePath(".config/prokyon-personal/drives.json"); }
    void connected(bool attached, bool writable = true) {
        QFile file(table);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        if (attached) {
            const auto mode = writable ? "rw" : "ro";
            QVERIFY(file.write("82 81 8:1 / " + root.toUtf8().replace(" ", "\\040") + " " + mode
                               + " - ext4 /dev/sdz1 " + mode + "\n") > 0);
        }
    }
    void attach(Backend &app) {
        auto &volumes = app.m_volumes;
        volumes.m_mountInfo = table;
        volumes.m_sysRoot = sys;
        volumes.m_inspect = [this](const QString &path, quint64, bool *) {
            return path == root ? id : QString();
        };
        app.refresh();
        QCOMPARE(app.drives().size(), 1);
        app.select(id);
        QTRY_VERIFY(!app.scanning());
        QVERIFY(app.external() && app.selectedId() == id);
    }
    static QString status(const Backend &app) { return app.currentVault()["driveStatus"].toString(); }
    void pair(Backend &app) {
        QVERIFY(app.canPairDrive());
        app.pairDrive(id, status(app), app.driveRevision());
        QVERIFY(app.driveWorking());
        // Refocusing can refresh while the worker holds the catalog lock.
        app.refresh(false);
        QVERIFY(!app.terminalBlocked());
        QTRY_VERIFY(!app.busy() && !app.scanning());
        QVERIFY(!app.terminalBlocked());
        QCOMPARE(status(app), "paired");
        QVERIFY(!app.canPairDrive() && app.canForgetDrive());
    }
private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        QVERIFY(run.isValid() && metadata.isValid());
        const auto node = sys + "/devices/test/usb4/storage";
        QVERIFY(QDir().mkpath(node) && QDir().mkpath(sys + "/dev/block"));
        QVERIFY(QFile::link(node, sys + "/dev/block/8:1"));
    }

    void init() {
        home.reset(new QTemporaryDir);
        media.reset(new QTemporaryDir(QDir::currentPath() + "/Field drive-XXXXXX"));
        QVERIFY(home->isValid() && media->isValid());
        root = media->path();
        id = Storage::identity(root);
        QVERIFY(!id.isEmpty());
        connected(true);
    }

    void firstPairReconnectForgetAndRelink() {
        QByteArray token;
        const auto original = root + "/notes.txt";
        QFile file(original);
        QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QCOMPARE(file.write("test content"), 12);
        file.close();
        {
            Backend app(tools, home->path());
            attach(app);
            QCOMPARE(status(app), "unpaired");
            QVERIFY(!QFileInfo::exists(marker()) && !QFileInfo::exists(records()));
            const auto previous = app.driveRevision();
            app.refresh();
            QTRY_VERIFY(!app.scanning());
            QCOMPARE(app.driveRevision(), previous);
            connected(true, false);
            app.refresh();
            QTRY_VERIFY(!app.scanning());
            connected(true);
            app.refresh();
            QTRY_VERIFY(!app.scanning());
            QVERIFY(app.driveRevision() != previous);
            app.pairDrive(id, status(app), previous);
            QTRY_VERIFY(!app.scanning());
            QVERIFY(!app.busy() && !QFileInfo::exists(marker()));
            pair(app);
            token = read(marker());
            QVERIFY(token.size() > 32);
            QCOMPARE(app.currentVault()["status"].toString(), "empty");
            QVERIFY(!app.exists() && !app.mounted());
            QCOMPARE(read(original), "test content");
            const auto pins = read(records());
            QVERIFY(!pins.isEmpty() && !pins.contains(root.toUtf8()) && !pins.contains(token.right(32)));
            const auto fingerprint = DriveIdentity::inspect({root, id}).fingerprint;
            QVERIFY(pins.contains(fingerprint.toHex()));
            QVERIFY(!QJsonDocument::fromVariant(app.vaults()).toJson().contains(fingerprint.toHex()));
            connected(false);
            app.refresh();
            QCOMPARE(status(app), "offline");
            QVERIFY(!app.canPairDrive() && !app.canForgetDrive());
        }
        // Same volume, different path, fresh controller and read-only mount.
        const auto moved = root + "-moved";
        QVERIFY(QDir().rename(root, moved));
        const auto restore = qScopeGuard([&] { QDir().rename(moved, media->path()); });
        root = moved;
        connected(true, false);
        {
            Backend app(tools, home->path());
            attach(app);
            QCOMPARE(status(app), "paired");
            QCOMPARE(app.currentVault()["status"].toString(), "readonly");
            app.forgetDrive(id, app.driveRevision());
            QTRY_VERIFY(!app.busy() && !app.scanning());
            QCOMPARE(status(app), "unfamiliar");
            QCOMPARE(read(marker()), token);
            pair(app);
            QCOMPARE(read(marker()), token);
        }
        QTemporaryDir other;
        Backend otherPc(tools, other.path());
        attach(otherPc);
        QCOMPARE(status(otherPc), "unfamiliar");
        QVERIFY(!otherPc.exists() && !otherPc.mounted());
    }

    void vaultLifecycleIsIndependent() {
        Backend app(tools, home->path());
        const auto cleanup = qScopeGuard([&] { if (app.mounted()) Storage::lock(tools); });
        attach(app);
        pair(app);
        const auto token = read(marker());
        const QString pw = "only synthetic data 471";
        app.submit(true, pw, pw);
        QTRY_VERIFY(!app.busy() && app.exists());
        QCOMPARE(app.currentVault()["status"].toString(), "locked");
        app.submit(false, pw, {});
        QTRY_VERIFY(app.canBrowse());
        QCOMPARE(status(app), "paired");
        QCOMPARE(app.currentVault()["status"].toString(), "open");
        QVERIFY(!app.canForgetDrive());
        QFile fixture(Storage::view(tools).path + "/test.txt");
        QVERIFY(fixture.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QCOMPARE(fixture.write("drive test"), 10);
        fixture.close();
        app.lock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
        QTRY_VERIFY(!app.scanning() && app.canForgetDrive());
        app.forgetDrive(id, app.driveRevision());
        QTRY_VERIFY(!app.busy() && !app.scanning());
        QCOMPARE(status(app), "unfamiliar");
        QCOMPARE(app.currentVault()["status"].toString(), "locked");
        QCOMPARE(read(marker()), token);
        app.submit(false, pw, {});
        QTRY_VERIFY(app.canBrowse());
        QCOMPARE(read(Storage::view(tools).path + "/test.txt"), "drive test");
        app.lock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
    }

    void fullListLeavesUnpairedDriveUntouched() {
        Backend app(tools, home->path());
        attach(app);
        QVERIFY(app.canPairDrive());
        const auto revision = app.driveRevision();
        // A separate process fills the catalog after the prompt opened.
        QVERIFY(QDir().mkpath(QFileInfo(records()).path()));
        QJsonArray rows;
        for (int i = 0; i < 256; ++i)
            rows.append(QString::number(i, 16).rightJustified(64, '0'));
        const auto serialized = QJsonDocument(QJsonObject{{"version", 1}, {"entries", rows}}).toJson();
        QFile settings(records());
        QVERIFY(settings.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QVERIFY(settings.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QCOMPARE(settings.write(serialized), serialized.size());
        settings.close();
        app.pairDrive(id, status(app), revision);
        QTRY_VERIFY(!app.busy() && !app.scanning());
        QCOMPARE(status(app), "full");
        QVERIFY(!app.driveNotice().isEmpty());
        app.refresh(false);
        QTRY_VERIFY(!app.scanning());
        QVERIFY(!app.driveNotice().isEmpty());
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        QVERIFY(app.driveNotice().isEmpty());
        QVERIFY(!app.canPairDrive() && !QFileInfo::exists(marker()));
        QCOMPARE(read(records()), serialized);
    }

    void replacementAndUnavailableSettings() {
        Backend app(tools, home->path());
        connected(true, false);
        attach(app);
        QCOMPARE(status(app), "unpaired");
        QVERIFY(!app.canPairDrive());
        connected(true);
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        pair(app);
        const auto saved = read(records());
        const auto prior = read(marker());
        QVERIFY(QFile::rename(marker(), root + "/previous"));
        const Storage::Location location{root, id};
        QCOMPARE(DriveIdentity::create(location).state, DriveIdentity::State::Present);
        // The visible prompt still describes the previous ID. Never act on
        // the replacement, even before a queued refresh has run.
        app.forgetDrive(id, app.driveRevision());
        QTRY_VERIFY(!app.busy() && !app.scanning());
        QCOMPARE(status(app), "unfamiliar");
        QCOMPARE(read(records()), saved);
        QVERIFY(read(marker()) != prior);
        QVERIFY(QFile::rename(marker(), root + "/second"));
        QVERIFY(QFile::rename(root + "/previous", marker()));
        app.pairDrive(id, status(app), app.driveRevision());
        QTRY_VERIFY(!app.busy() && !app.scanning());
        QCOMPARE(status(app), "paired");
        QCOMPARE(read(records()), saved);
        QFile settings(records());
        QVERIFY(settings.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(settings.write("bad"), 3);
        settings.close();
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        QCOMPARE(status(app), "unavailable");
        QVERIFY(!app.canForgetDrive() && !app.canPairDrive());
        QCOMPARE(read(records()), "bad");
        QVERIFY(QFile::rename(marker(), root + "/saved"));
        QVERIFY(QFile::link(root + "/saved", marker()));
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        QCOMPARE(status(app), "invalid");
        QVERIFY(!app.canPairDrive());
        QCOMPARE(read(root + "/saved"), prior);
    }

    void driveSheet() {
        Backend app(tools, home->path());
        attach(app);
        QTemporaryDir prefs;
        Translator translator(prefs.filePath("language"));
        Desktop desktop;
        Theme theme(prefs.path());
        AnswerPreview answer;
        RecoveryGuide guide;
        QStringList warnings;
        QQmlApplicationEngine engine;
        auto *context = engine.rootContext();
        context->setContextProperty("translator", &translator);
        context->setContextProperty("theme", &theme);
        context->setContextProperty("backend", &app);
        context->setContextProperty("desktop", &desktop);
        context->setContextProperty("answerPreview", &answer);
        context->setContextProperty("recoveryExport", &guide);
        engine.addImageProvider("brand", new Brand);
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto *dialog = window->findChild<QObject *>("driveDialog");
        auto *target = window->findChild<QQuickItem *>("driveTarget");
        auto *badge = window->findChild<QQuickItem *>("driveIdentity");
        auto *start = window->findChild<QQuickItem *>("pairDrive");
        auto *confirm = window->findChild<QQuickItem *>("confirmDrive");
        auto *cancel = window->findChild<QQuickItem *>("cancelDrive");
        auto *forget = window->findChild<QQuickItem *>("forgetDrive");
        QVERIFY(dialog && target && badge && start && confirm && cancel && forget);
        const auto click = [window](QQuickItem *item) {
            const auto pt = item->mapToScene(item->boundingRect().center()).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, pt);
        };
        const auto capture = [window](const QString &name) {
            if (!qEnvironmentVariableIsSet("PROKYON_TEST_CAPTURE")) return true;
            QTest::qWait(240);
            return window->grabWindow().save("test-drive-" + name + ".png");
        };
        QTRY_VERIFY(start->isVisible() && start->isEnabled());
        QTRY_COMPARE(badge->property("text").toString(), "Not paired");
        QVERIFY(capture("before"));
        click(start);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QCOMPARE(target->property("text").toString(), root);
        QVERIFY(capture("review"));
        QVERIFY(!QFileInfo::exists(marker()));
        app.refresh();
        QVERIFY(!app.canPairDrive());
        QTRY_VERIFY(!app.scanning());
        QTRY_VERIFY(confirm->isEnabled());
        connected(true, false);
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        connected(true);
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        QVERIFY(!confirm->isEnabled());
        click(cancel);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!QFileInfo::exists(marker()));
        click(start);
        QTRY_VERIFY(dialog->property("opened").toBool() && confirm->isEnabled());
        click(confirm);
        QTRY_COMPARE(badge->property("text").toString(), "Prokyon drive");
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(forget->isVisible() && !start->isVisible());
        QVERIFY(capture("paired"));
        const auto bytes = read(marker());
        QVERIFY(!bytes.isEmpty() && !app.exists() && !app.mounted());
        click(forget);
        QTRY_VERIFY(dialog->property("opened").toBool() && confirm->isEnabled());
        click(confirm);
        QTRY_COMPARE(badge->property("text").toString(), "Not paired here");
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(read(marker()), bytes);
        click(start);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(status(app), "unfamiliar");
        QCOMPARE(read(marker()), bytes);
        // Unlike a refocus, a new marker with the same status invalidates
        // the outstanding review even though the displayed path is identical.
        click(start);
        QTRY_VERIFY(dialog->property("opened").toBool() && confirm->isEnabled());
        QVERIFY(QFile::rename(marker(), root + "/previous"));
        QCOMPARE(DriveIdentity::create({root, id}).state, DriveIdentity::State::Present);
        app.refresh();
        QTRY_VERIFY(!app.scanning());
        QCOMPARE(status(app), "unfamiliar");
        QVERIFY(!confirm->isEnabled());
        click(cancel);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
};

QTEST_MAIN(DrivePairingTests)
#include "drivepairing_tests.moc"
