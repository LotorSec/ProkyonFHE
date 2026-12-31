#include "answerpreview.h"
#include "recoveryguide.h"
#include "backend.h"
#include "brand.h"
#include "desktop.h"
#include "theme.h"
#include "translator.h"
#include <QQuickWindow>
#include <QQuickItem>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/resource.h>

class LifecycleTests : public QObject {
    Q_OBJECT
    // The external device record is a fixture. All filesystem operations,
    // checks and gocryptfs mounts are real and restricted to temporary paths.
    QTemporaryDir run, home, media{QDir::currentPath() + "/USB-long-volume-name-for-backup-layout-XXXXXX"}, metadata;
    Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), run.path()};
    const QString mountInfo = metadata.filePath("mountinfo");
    const QString sys = metadata.filePath("sys");
    const QString externalId = Storage::identity(media.path());
    const QString pw = "only synthetic data 471";
    Backend backend{tools, home.path()};

    void attach(Backend &app) {
        auto &volumes = app.m_volumes;
        volumes.m_mountInfo = mountInfo;
        volumes.m_sysRoot = sys;
        volumes.m_inspect = [this](const QString &path, quint64, bool *) {
            return path == media.path() ? externalId : QString();
        };
        app.refresh();
        QCOMPARE(app.drives().size(), 1);
    }
    void connected(bool yes) {
        QFile table(mountInfo);
        QVERIFY(table.open(QIODevice::WriteOnly | QIODevice::Truncate));
        if (yes)
            QVERIFY(table.write("82 81 8:1 / " + media.path().toUtf8().replace(" ", "\\040")
                                + " rw - ext4 /dev/sdz1 rw\n") > 0);
        table.close();
        backend.refresh();
    }

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        const rlimit noCore{0, 0};
        QVERIFY(::setrlimit(RLIMIT_CORE, &noCore) == 0);
        QVERIFY(run.isValid() && home.isValid() && media.isValid() && metadata.isValid());
        run.setAutoRemove(false);
        home.setAutoRemove(false);
        media.setAutoRemove(false);
        const auto usb = sys + "/devices/test/usb4/storage";
        QVERIFY(QDir().mkpath(usb));
        QVERIFY(QDir().mkpath(sys + "/dev/block"));
        QVERIFY(QFile::link(usb, sys + "/dev/block/8:1"));
        connected(true);
        attach(backend);
    }

    void folderVaults() {
        QTemporaryDir local;
        QVERIFY(local.isValid());
        const auto first = local.filePath("Projects"), other = local.filePath("Photos");
        QVERIFY(QDir().mkdir(first) && QDir().mkdir(other));
        QFile file(first + "/demo.txt");
        QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QCOMPARE(file.write("fixture"), 7);
        file.close();
        QString firstId, otherId;
        {
            Backend app(tools, local.path());
            QVERIFY(QFile::link(first, local.filePath("alias")));
            QVERIFY(!app.selectFolder(local.filePath("alias")));
            QVERIFY(app.selectFolder(first));
            firstId = app.selectedId();
            QVERIFY(app.ready() && !app.exists() && app.folderVault());
            app.submit(true, pw, pw);
            QTRY_VERIFY(!app.busy() && app.exists());
            QVERIFY(!app.selectFolder(app.location()));
            // Rebinding a closed folder requires the same vault metadata.
            ++app.m_selected.inode;
            app.refresh();
            QVERIFY(app.ready() && app.m_selected.current());
            app.submit(false, "incorrect synthetic fixture", {});
            QTRY_VERIFY(!app.busy() && app.failed());
            QCOMPARE(app.attemptsRemaining(), 4);
            app.select(firstId);
            QVERIFY(app.ready() && !app.failed());
            QCOMPARE(app.attemptsRemaining(), 4);
            app.submit(false, pw, {});
            QTRY_VERIFY(app.canBrowse());
            QVERIFY(!app.selectFolder(other) && !app.forgetFolder(firstId));
            QCOMPARE(app.attemptsRemaining(), 5);
            app.files()->chooseLocalFolder(first);
            QTRY_VERIFY(app.files()->hasFolder() && !app.files()->busy());
            app.reviewFolder(true);
            QCOMPARE(app.folderSource(), first);
            QVERIFY(app.confirmFolder());
            QTRY_VERIFY(!app.busy() && app.copied());
            QCOMPARE(app.files()->preview().root, first);
            app.reviewFolder(false);
            QVERIFY(app.confirmFolder());
            QTRY_VERIFY(!app.busy() && app.failed() && !app.copied());
            app.autoLock();
            QTRY_VERIFY(!app.busy() && !app.mounted());
            QVERIFY(app.selectFolder(other));
            otherId = app.selectedId();
            QVERIFY(otherId != firstId && !app.exists());
            // A fresh directory at the same path needs an explicit selection.
            QVERIFY(QDir().rename(other, other + "-moved") && QDir().mkdir(other));
            app.refresh();
            QVERIFY(!app.ready() && !app.m_selected.current());
            QVERIFY(app.selectFolder(other));
            app.submit(true, pw, pw);
            QTRY_VERIFY(!app.busy() && app.exists());
        }
        // Seed the policy with four synthetic records. The next rejected
        // terminal unlock must suspend pairing even in a new app instance.
        VaultCatalog records(local.path());
        const auto key = VaultCatalog::keyFor({first, Storage::identity(first)});
        for (int i = 0; i < 4; ++i) QVERIFY(records.reserveTerminal(key));
        {
            Backend limited(tools, local.path());
            limited.select(firstId);
            limited.submitFromTerminal(false, "test only wrong input");
            QTRY_VERIFY(!limited.busy() && limited.terminalBlocked());
            QVERIFY(!limited.terminalNotice().isEmpty());
            const auto events = QJsonDocument::fromVariant(limited.activity()->lines()).toJson();
            QVERIFY(events.contains("Terminal control suspended") && !events.contains("test only wrong input")
                    && !events.contains(first.toUtf8()));
            QVERIFY(!limited.mounted());
        }
        Backend reopened(tools, local.path());
        QVERIFY(reopened.terminalBlocked());
        reopened.select(firstId);
        reopened.submitFromTerminal(false, pw);
        QVERIFY(!reopened.busy() && !reopened.mounted());
        reopened.select(otherId);
        reopened.submit(false, pw, {});
        QTRY_VERIFY(reopened.canBrowse());
        QVERIFY(reopened.terminalBlocked());
        reopened.autoLock();
        QTRY_VERIFY(!reopened.busy() && !reopened.mounted());
        reopened.select(firstId);
        QCOMPARE(reopened.folderRoot(), first);
        QVERIFY(reopened.exists());
        reopened.submit(false, pw, {});
        QTRY_VERIFY(reopened.canBrowse());
        QVERIFY(!reopened.terminalBlocked());
        QCOMPARE(records.terminalGuard().failures, 0);
        QFile copy(Storage::view(tools).path + "/Projects/demo.txt");
        QVERIFY(copy.open(QIODevice::ReadOnly) && file.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), QByteArray("fixture"));
        QCOMPARE(file.readAll(), QByteArray("fixture"));
        copy.close();
        file.close();
        reopened.autoLock();
        QTRY_VERIFY(!reopened.busy() && !reopened.mounted());
        reopened.select(otherId);
        QCOMPARE(reopened.folderRoot(), other);
        // A different vault at the same directory must never inherit the
        // selected identity, even while both parent folders remain in place.
        const auto firstStore = first + "/.prokyon-vault", otherStore = other + "/.prokyon-vault";
        const auto parked = local.filePath("parked");
        QVERIFY(QDir().rename(otherStore, parked) && QDir().rename(firstStore, otherStore));
        reopened.refresh();
        QVERIFY(!reopened.ready() && !reopened.exists());
        QVERIFY(QDir().rename(otherStore, firstStore) && QDir().rename(parked, otherStore));
        reopened.refresh();
        QVERIFY(reopened.ready() && reopened.exists());
        QVERIFY(reopened.forgetFolder(otherId) && !reopened.folderVault());
        QVERIFY(QFileInfo::exists(other + "/.prokyon-vault/gocryptfs.conf"));
        reopened.select(otherId);
        QVERIFY(!reopened.folderVault());
    }

    void emergencyLockdown() {
        QTemporaryDir local, session;
        QVERIFY(local.isValid() && session.isValid());
        Backend app({tools.engine, tools.worker, session.path()}, local.path());
        QSignalSpy transitions(&app, &Backend::lockdownChanged);
        const bool initiallyReady = app.ready();
        const auto folder = local.filePath("Fixture");
        QVERIFY(QDir().mkdir(folder));
        app.files()->chooseLocalFolder(folder);
        QTRY_VERIFY(app.files()->hasFolder());

        // Exercise termination and result clearing without starting a worker
        // or detecting hardware. The sleep process stands in for a running job.
        auto *job = app.compute();
        job->m_allowed = job->m_selection = true;
        job->m_file = "fixture.prokyon";
        job->m_progress = "running";
        job->m_result.insert("verified", true);
        job->m_process = new QProcess(job);
        QSignalSpy stopped(job->m_process, &QProcess::finished);
        job->m_process->start("/usr/bin/sleep", {"30"});
        QVERIFY(job->m_process->waitForStarted());
        app.emergencyLock();
        QVERIFY(app.lockdown() && app.terminalBlocked() && !app.ready());
        QVERIFY(!job->busy() && !job->allowed() && !job->selection());
        QVERIFY(job->result().isEmpty() && job->file().isEmpty() && job->progress().isEmpty());
        QTRY_COMPARE(stopped.size(), 1);
        job->setAllowed(true);
        job->pick();
        QVERIFY(!job->allowed() && !job->busy() && !job->linearProbing());
        app.files()->chooseLocalFolder(folder);
        app.desk()->visit(0);
        QVERIFY(!app.files()->hasFolder() && !app.files()->busy());
        QVERIFY(!app.desk()->local()->busy() && !app.desk()->offer(folder));
        QVERIFY(!app.selectFolder(folder));
        QVERIFY(!app.protection()->snapshot());
        app.submit(true, pw, pw);
        app.submitFromTerminal(true, pw);
        QVERIFY(!app.busy() && !app.exists());
        app.emergencyLock();
        app.autoLock();
        QCOMPARE(transitions.size(), 1);
        QVERIFY(app.lockdown());

        // A stale 'locked' view cannot permit resumption if the real mount
        // state became unverifiable since the last refresh.
        const auto runtime = app.m_tools.runtime;
        app.m_tools.runtime = session.filePath("absent");
        QVERIFY(!app.resumeAccess());
        QVERIFY(!app.known() && app.lockdown());
        app.m_tools.runtime = runtime;
        QVERIFY(app.resumeAccess());
        QCOMPARE(transitions.size(), 2);
        QVERIFY(!app.lockdown() && !app.terminalBlocked() && !app.mounted());
        QVERIFY(!job->allowed() && !app.files()->hasFolder());
        QCOMPARE(app.ready(), initiallyReady);
        QVERIFY(app.selectFolder(folder));
        app.autoLock();
        QVERIFY(!app.lockdown());
    }

    void emergencyDuringUnlock() {
        QTemporaryDir local;
        QVERIFY(local.isValid());
        Backend app(tools, local.path());
        app.submit(true, pw, pw);
        QTRY_VERIFY(!app.busy() && app.exists());
        app.submit(false, pw, {});
        QVERIFY(app.busy());
        bool exposed = false, mounted = false;
        QObject observer;
        connect(&app, &Backend::changed, &observer, [&] {
            mounted |= app.mounted();
            exposed |= app.canBrowse() || !app.m_browsableView.isEmpty();
        });
        app.emergencyLock();
        QCOMPARE(app.lockState(), QString("locking"));
        QVERIFY(!app.resumeAccess());
        QTRY_VERIFY_WITH_TIMEOUT(!app.busy() && !app.mounted(), 15000);
        QVERIFY(mounted && !exposed && app.known() && app.lockdown());
        QCOMPARE(app.lockState(), QString("locked"));
        QVERIFY(app.resumeAccess() && !app.mounted() && app.ready());
    }

    void busyLockAndRetry() {
        QTemporaryDir local;
        QVERIFY(local.isValid());
        Backend app(tools, local.path());
        QVERIFY(!app.setLockRetry(true)); // Nothing is in use.
        app.submit(true, pw, pw);
        QTRY_VERIFY(!app.busy() && app.exists());
        QCOMPARE(app.lockState(), QString("locked"));
        app.submit(false, pw, {});
        QTRY_VERIFY(app.canBrowse());
        QCOMPARE(app.lockState(), QString("open"));
        QCOMPARE(app.statusKey(), QString("open"));
        QFile held(Storage::view(tools).path + "/held.txt");
        QVERIFY(held.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QSignalSpy raised(&app, &Backend::attention);
        app.lock();
        QCOMPARE(app.lockState(), QString("locking"));
        QTRY_VERIFY(!app.busy());
        QCOMPARE(app.lockState(), QString("busy"));
        QCOMPARE(app.statusKey(), QString("busy"));
        QVERIFY(app.mounted() && !app.lockRetry()); // Never retries unasked.
        QCOMPARE(raised.size(), 1);
        QVERIFY(app.setLockRetry(true));
        QVERIFY(app.message().contains("Retrying until"));
        app.m_lockRetryUntil.setRemainingTime(0);
        app.retryLock();
        QVERIFY(!app.lockRetry() && app.mounted() && app.message().contains("Retries ended"));
        QCOMPARE(raised.size(), 2);
        raised.clear();

        const auto lines = app.activity()->lines().size();
        app.m_lockRetryTimer.setInterval(50);
        QVERIFY(app.setLockRetry(true));
        QSignalSpy attempts(&app.m_job, &QFutureWatcher<bool>::finished);
        QStringList seen;
        const auto watch = connect(&app, &Backend::changed, this, [&] { seen << app.lockState(); });
        QTRY_VERIFY(attempts.size() >= 2);
        QVERIFY(app.lockRetry() && app.mounted());
        QVERIFY(seen.count("busy") == seen.size()); // No flicker or false "locked".
        QCOMPARE(raised.size(), 0);
        QCOMPARE(app.activity()->lines().size(), lines);
        disconnect(watch);
        held.close();
        QTRY_VERIFY(!app.busy() && !app.mounted());
        QCOMPARE(app.lockState(), QString("locked"));
        QCOMPARE(app.statusKey(), QString("locked"));
        QVERIFY(!app.lockRetry());

        app.m_view = {false, {}};
        QCOMPARE(app.lockState(), QString("unknown"));
        QCOMPARE(app.statusKey(), QString("unknown"));
    }

    void backupRecover() {
        backend.submit(true, pw, pw);
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.exists());
        backend.submit(false, pw, {});
        QTRY_VERIFY(backend.canBrowse());
        const auto file = Storage::view(tools).path + "/test.txt";
        QFile original(file);
        QVERIFY(original.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        const QByteArray testData("blue 786 synthetic");
        QCOMPARE(original.write(testData), testData.size());
        original.close();
        QTRY_VERIFY(backend.activity()->writing());
        const auto feed = QJsonDocument::fromVariant(backend.activity()->lines()).toJson();
        QVERIFY(!feed.contains("test.txt") && !feed.contains(pw.toUtf8()));
        QVERIFY(!feed.contains(testData) && !feed.contains(home.path().toUtf8()));
        QVERIFY(feed.contains("I/O"));
        backend.select(externalId);
        QVERIFY(!backend.external());
        backend.lock();
        QTRY_VERIFY(!backend.busy() && !backend.mounted());
        backend.select(externalId);
        QVERIFY(backend.external() && backend.canBackup());
        backend.transfer(false, {});
        QTRY_VERIFY(!backend.busy());
        QVERIFY2(!backend.failed(), qPrintable(backend.message()));
        QVERIFY(backend.backupVerified());
        QTRY_VERIFY(!backend.backupName().isEmpty());
        QVERIFY(!backend.canRestore());

        QTemporaryDir fresh;
        Backend restore(tools, fresh.path());
        attach(restore);
        restore.select(externalId);
        QTRY_VERIFY(restore.canRestore());
        restore.transfer(true, "different target");
        QVERIFY(restore.failed());
        restore.transfer(true, restore.backupName());
        QTRY_VERIFY(!restore.busy());
        QVERIFY2(!restore.failed(), qPrintable(restore.message()));
        QVERIFY(restore.restoreVerified());
        QVERIFY(!restore.canRestore());
        restore.m_writable = false;
        QVERIFY(restore.failed());
        QVERIFY(!restore.messageIsError());
        QVERIFY(restore.message().contains("restored"));
        restore.m_connected = false;
        QVERIFY(restore.messageIsError());
        restore.m_connected = true;
        restore.m_writable = true;
        restore.select({});
        QVERIFY(restore.exists());
        restore.submit(false, pw, {});
        QTRY_VERIFY(restore.canBrowse());
        QFile recovered(Storage::view(tools).path + "/test.txt");
        QVERIFY(recovered.open(QIODevice::ReadOnly));
        QCOMPARE(recovered.readAll(), testData);
        recovered.close();
        restore.lock();
        QTRY_VERIFY(!restore.busy() && !restore.mounted());
    }

    void backupDialog() {
        QTemporaryDir prefs;
        Translator translator(prefs.filePath("language"));
        Desktop desktop;
        Theme theme(prefs.path());
        AnswerPreview answerPreview;
        RecoveryGuide recoveryGuideExport;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("answerPreview", &answerPreview);
        engine.rootContext()->setContextProperty("recoveryExport", &recoveryGuideExport);
        engine.addImageProvider("brand", new Brand);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        backend.select(externalId);
        QVERIFY(backend.canBackup());
        auto *context = engine.rootContext();
        context->setContextProperty("translator", &translator);
        context->setContextProperty("theme", &theme);
        context->setContextProperty("backend", &backend);
        context->setContextProperty("desktop", &desktop);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto *button = window->findChild<QQuickItem *>("copyButton");
        auto *dialog = window->findChild<QObject *>("copyDialog");
        QVERIFY(button && dialog && button->isVisible());
        // Long mount paths must not push the action underneath the activity panel.
        auto *terminal = window->findChild<QQuickItem *>("terminalRows");
        QVERIFY(terminal);
        QTRY_VERIFY(button->mapToScene(button->boundingRect().bottomRight()).y()
                    <= terminal->parentItem()->mapToScene(QPointF()).y());
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, button->mapToScene(button->boundingRect().center()).toPoint());
        QTRY_VERIFY(dialog->property("opened").toBool());
        if (qEnvironmentVariableIsSet("PROKYON_TEST_CAPTURE")) {
            QTest::qWait(120);
            QVERIFY(window->grabWindow().save("test-copy.png"));
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!backend.busy());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void createExternalAndDisconnect() {
        backend.select({});
        const auto desktopKey = backend.currentVault()["key"].toString();
        QVERIFY(!desktopKey.isEmpty());
        QVERIFY(backend.labelVault(desktopKey, "Home library", "Personal", false));
        backend.select(externalId);
        QVERIFY(backend.external());
        QCOMPARE(backend.currentVault()["status"].toString(), QString("empty"));
        backend.submit(true, pw, pw);
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.exists());
        const auto archive = backend.currentVault()["key"].toString();
        QVERIFY(!archive.isEmpty() && archive != desktopKey);
        QVERIFY(backend.labelVault(archive, "Field archive", "Travel", true));
        QCOMPARE(backend.vaults().size(), 2);
        QCOMPARE(backend.vaults().first().toMap()["key"].toString(), archive);
        QCOMPARE(backend.vaults().last().toMap()["status"].toString(), QString("locked"));
        QVERIFY(!backend.labelVault(QString(64, 'a'), "Missing", {}, false));
        backend.submit(false, pw, {});
        QTRY_VERIFY(backend.canBrowse());
        QCOMPARE(backend.vaults().first().toMap()["status"].toString(), QString("open"));
        backend.files()->showVault();
        QTRY_VERIFY(backend.files()->inVault() && !backend.files()->busy());
        connected(false);
        QTRY_VERIFY(!backend.busy() && !backend.mounted());
        QVERIFY(!backend.ready() && !backend.canBackup());
        QVERIFY(!backend.files()->hasFolder() && !backend.files()->inVault());
        QCOMPARE(backend.currentVault()["status"].toString(), QString("offline"));
        QCOMPARE(backend.vaults().first().toMap()["status"].toString(), QString("offline"));
        QCOMPARE(backend.vaults().first().toMap()["name"].toString(), QString("Field archive"));
        backend.submit(true, pw, pw);
        QVERIFY(!backend.busy());
        connected(true);
        backend.select(externalId);
        QVERIFY(backend.exists());
        QCOMPARE(backend.currentVault()["name"].toString(), QString("Field archive"));
        QCOMPARE(backend.currentVault()["status"].toString(), QString("locked"));
        QCOMPARE(backend.vaults().size(), 2);
        backend.submit(false, pw, {});
        QTRY_VERIFY(backend.canBrowse());
        // Emulate gocryptfs idle unmount outside the GUI.
        QVERIFY(Storage::lock(tools));
        QVERIFY(backend.requestClose());
        QVERIFY(!backend.mounted());
        QVERIFY(!backend.m_closing);
        backend.select({});
        QTRY_COMPARE(backend.vaults().first().toMap()["key"].toString(), archive);
        QCOMPARE(backend.vaults().first().toMap()["status"].toString(), QString("locked"));
        QTRY_VERIFY(!backend.scanning());
        backend.refresh();
        QVERIFY(backend.scanning());
        QCOMPARE(backend.vaults().size(), 2);
        QCOMPARE(backend.vaults().first().toMap()["status"].toString(), QString("locked"));
        QTRY_VERIFY(!backend.scanning());
        QCOMPARE(backend.currentVault()["name"].toString(), QString("Home library"));
        QVERIFY(backend.labelVault(archive, {}, {}, false));
        QVERIFY(VaultCatalog(home.path()).entry(archive).isEmpty());
        QVERIFY(backend.exists());
    }

    void closingDuringFailure() {
        backend.select(externalId);
        QSignalSpy focus(&backend, &Backend::attention);
        QSignalSpy stopped(&backend, &Backend::closeReady);
        backend.submit(false, "the wrong passphrase", {});
        QVERIFY(!backend.requestClose());
        QTRY_COMPARE(focus.size(), 1);
        QVERIFY(backend.failed());
        QCOMPARE(stopped.size(), 0);
        QVERIFY(!backend.m_closing);
    }

    void cleanupTestCase() {
        QVERIFY(Storage::lock(tools));
        run.setAutoRemove(true);
        media.setAutoRemove(true);
        home.setAutoRemove(true);
    }
};

QTEST_MAIN(LifecycleTests)
#include "lifecycle_tests.moc"
