#include "backend.h"
#include "shield.h"
#include "sharing.h"
#include "vaulteditor.h"
#include "answerpreview.h"
#include "brand.h"
#include "desktop.h"
#include "recoveryguide.h"
#include "theme.h"
#include "translator.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include "individualfile.h"
#include "vaultguard.h"

#include <QTemporaryDir>
#include <QProcess>
#include <QScopeGuard>
#include <QtTest>
#include <memory>
#include <sys/stat.h>

namespace {
QQuickItem *visibleItem(QQuickItem *root, const QString &name, const QString &label = {}) {
    if (!root->isVisible()) return nullptr;
    if (root->objectName() == name && (label.isEmpty() || root->property("text").toString().startsWith(label)))
        return root;
    for (auto *item : root->childItems())
        if (auto *found = visibleItem(item, name, label)) return found;
    return nullptr;
}

int row(const FileBrowser *browser, const QString &name) {
    if (browser->busy()) return -1;
    const auto rows = browser->rows();
    for (int i = 0; i < rows.size(); ++i)
        if (rows[i].toMap()["name"].toString() == name) return i;
    return -1;
}

bool put(const QString &name, const QByteArray &bytes) {
    QFile file(name);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
}

QByteArray contents(const QString &name) {
    QFile file(name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
}

class WorkspaceTests final : public QObject {
    Q_OBJECT
    enum class WindowCase { Create, Private, Workflow, Offline, Export, CloseDuringExport, Tools, Panic, BusyLock, EmergencyBusy, LockDropdown };
    QTemporaryDir home, runtime;
    const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
    const QString password = "disposable test vault password";
    const QByteArray sample = QByteArray(700001, '\0') + "sample end";
    Storage::Location vault;
    std::unique_ptr<Backend> app;
    Workspace *desk = nullptr;
    FileBrowser *inside = nullptr, *outside = nullptr;
    QString input, output;

    bool idle() const {
        return !app->busy() && !desk->running() && !inside->busy() && !outside->busy();
    }

    bool unlock() {
        app->submit(false, password, {});
        return QTest::qWaitFor([this] { return idle() && app->canBrowse() && inside->inVault()
                                            && row(inside, "Documents") >= 0; }, 30000);
    }

    void interruptedBatch(bool exporting) {
        if (exporting) {
            const auto view = Storage::view(tools).path;
            QVERIFY(put(view + "/data.bin", sample));
            QVERIFY(put(view + "/note.txt", "outside note"));
            inside->refresh();
            QTRY_VERIFY(idle() && row(inside, "data.bin") >= 0 && row(inside, "note.txt") >= 0);
        }
        for (int done : {0, 1}) {
            const auto local = exporting ? output : input;
            if (outside->preview().root != local) outside->chooseLocalFolder(local);
            QTRY_VERIFY(idle() && outside->preview().root == local);
            const auto *source = exporting ? inside : outside;
            const auto target = exporting ? output : Storage::view(tools).path;
            QVERIFY(desk->prepare({row(source, "data.bin"), row(source, "note.txt")}, exporting));
            app->activity()->clear();

            // Backend announces its busy state synchronously before dispatch.
            // Either lock immediately or occupy the second name after review.
            bool started = false, occupied = false;
            QObject observer;
            connect(app.get(), &Backend::changed, &observer, [&] {
                if (started || !desk->running() || !app->busy()) return;
                started = true;
                if (done) occupied = put(target + "/note.txt", "existing destination");
                else app->autoLock();
            });
            QVERIFY(desk->transfer({1, 1}, !exporting, {}, {}));
            QVERIFY(started);
            if (done) {
                // Wait for the real partial copy without processing the queued
                // completion signal. The UI still owns the active transfer.
                QVERIFY(occupied);
                QVERIFY(!app->m_job.future().result());
                QVERIFY(desk->running() && app->mounted());
                QCOMPARE(contents(target + "/data.bin"), sample);
                QCOMPARE(contents(target + "/note.txt"), QByteArray("existing destination"));
                app->autoLock();
            }
            QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 30000);
            QVERIFY(app->known() && !inside->hasFolder() && !outside->hasFolder());
            QVERIFY(desk->error());
            QVERIFY(!app->completed());
            auto expected = QString("Vault locked. Transfer interrupted. %1 of 2 verified. Originals kept.").arg(done);
            if (exporting) expected += " Exported copies stay readable after locking.";
            QCOMPARE(desk->notice(), expected);

            QStringList details;
            for (const auto &entry : app->activity()->lines()) {
                const auto detail = entry.toMap()["detail"].toString();
                QVERIFY(!detail.contains("data.bin") && !detail.contains("note.txt"));
                details.append(detail);
            }
            Activity messages;
            QCOMPARE(details.count(messages.append(Activity::TransferInterrupted)), 1);
            QCOMPARE(details.count(messages.append(Activity::Imported)), exporting ? 0 : done);
            QCOMPARE(details.count(messages.append(Activity::Exported)), exporting ? done : 0);
            QVERIFY2(unlock(), qPrintable(app->message()));
            const auto view = Storage::view(tools).path;
            const auto original = exporting ? view : input;
            const auto destination = exporting ? output : view;
            QCOMPARE(contents(original + "/data.bin"), sample);
            QCOMPARE(contents(original + "/note.txt"), QByteArray("outside note"));
            if (done) {
                QCOMPARE(contents(destination + "/data.bin"), sample);
                QCOMPARE(contents(destination + "/note.txt"), QByteArray("existing destination"));
            } else {
                QVERIFY(!QFileInfo::exists(destination + "/data.bin"));
                QVERIFY(!QFileInfo::exists(destination + "/note.txt"));
            }
        }
    }

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        QVERIFY(home.isValid() && runtime.isValid());
        ::umask(0077);
        QVERIFY(qputenv("HOME", QFile::encodeName(home.path())));
        QVERIFY(qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path())));
        QVERIFY(put(runtime.filePath("empty-mountinfo"), {}));
        QVERIFY(Storage::available(tools));
        // Never recursively remove the runtime directory while a view is mounted.
        runtime.setAutoRemove(false);
        home.setAutoRemove(false);
    }

    void init() {
        const auto base = home.filePath(QString::fromLatin1(QTest::currentTestFunction()));
        input = base + "/Input";
        output = base + "/Exports";
        QVERIFY(QDir().mkpath(input) && QDir().mkdir(output) && QDir().mkdir(base + "/Home"));
        vault = {base + "/Home", Storage::identity(base + "/Home")};
        QVERIFY(put(input + "/data.bin", sample));
        QVERIFY(put(input + "/note.txt", "outside note"));
        app = std::make_unique<Backend>(tools, vault.root);
        // Keep the desktop's drive actions disconnected from real removable media.
        app->m_volumes.m_mountInfo = runtime.filePath("empty-mountinfo");
        app->refresh();
        QVERIFY(app->drives().isEmpty() && app->ready() && !app->exists());
        desk = app->desk();
        inside = desk->vault();
        outside = desk->local();
        if (QByteArray(QTest::currentTestFunction()) == "desktopCreate") return;
        desk->activate(true);
        QVERIFY(!desk->beginDraft());
        QVERIFY(!desk->setup("Fixture", {"Documents", "Documents"}));
        QVERIFY(!desk->setup("Fixture", {"../outside"}));
        QVERIFY(desk->setup("Fixture", {"Documents", "Photos"}));
        QSignalSpy created(desk, &Workspace::created);
        app->submit(true, password, password);
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 30000);
        QVERIFY2(app->exists() && !app->mounted(), qPrintable(app->message()));
        QCOMPARE(created.size(), 1);
        QCOMPARE(app->currentVault()["name"].toString(), QString("Fixture"));
        QVERIFY2(unlock(), qPrintable(app->message() + ' ' + desk->notice()));
        QVERIFY(row(inside, "Photos") >= 0);
        QVERIFY(!QFileInfo::exists(vault.root + "/Documents"));
        outside->chooseLocalFolder(input);
        QTRY_VERIFY(idle() && row(outside, "data.bin") >= 0 && row(outside, "note.txt") >= 0);
        QVERIFY(!outside->inVault());
    }

    void cleanup() {
        if (app && app->busy()) {
            app->desk()->cancel();
            QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 30000);
        }
        app.reset();
        QVERIFY(Storage::lock(tools));
        if (!vault.root.isEmpty() && VaultGuard::isProtected(vault.cipher()))
            QVERIFY(VaultGuard::allowWrites(vault.cipher()));
    }

    void cleanupTestCase() {
        QVERIFY(Storage::lock(tools));
        runtime.setAutoRemove(true);
        home.setAutoRemove(true);
    }

    void desktopProtectionTools() { runWindow(WindowCase::Tools); }
    void desktopBusyLockRetry() { runWindow(WindowCase::BusyLock); }
    void desktopEmergencyBusy() { runWindow(WindowCase::EmergencyBusy); }
    void desktopPanicLock() { runWindow(WindowCase::Panic); }
    void newFilesOnlyAndPinnedFolders() {
        const auto destination = Storage::view(tools).path;
        QVERIFY(put(destination + "/conflict.txt", "never replace this"));
        QVERIFY(desk->startInbox());
        QTRY_VERIFY(desk->inbox()->ready());
        QVERIFY(put(input + "/fresh.txt", "read back after lock"));
        QVERIFY(put(input + "/conflict.txt", "outside"));
        QVERIFY(put(input + "/private.identity", "identity"));
        QVERIFY(put(input + "/private.pqkey", "credential"));
        QVERIFY(put(input + "/hidden.tmp", "temporary"));
        QVERIFY(put(input + "/.ignore", "hidden"));
        QVERIFY(QDir().mkdir(input + "/nested"));
        QVERIFY(put(input + "/nested/nested.txt", "child"));
        QVERIFY(QFile::link(input + "/fresh.txt", input + "/link.txt"));
        inside->enter(row(inside, "Documents"));
        outside->chooseLocalFolder(output);
        QTRY_VERIFY_WITH_TIMEOUT(idle() && desk->inbox()->verified() == 1 && desk->inbox()->skipped() == 1, 15000);
        QCOMPARE(contents(destination + "/fresh.txt"), "read back after lock");
        QCOMPARE(contents(destination + "/conflict.txt"), "never replace this");
        QCOMPARE(contents(input + "/fresh.txt"), "read back after lock");
        for (auto name : {"/Documents/fresh.txt","/note.txt","/hidden.tmp","/.ignore","/private.identity",
                          "/private.pqkey","/nested","/link.txt"}) QVERIFY(!QFileInfo::exists(destination + name));
        app->autoLock();
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 10000);
        QVERIFY(!desk->inbox()->active() && desk->inbox()->source().isEmpty());
        QVERIFY(put(input + "/later.txt", "not included"));
        QVERIFY(unlock());
        QCOMPARE(contents(Storage::view(tools).path + "/fresh.txt"), "read back after lock");
        QVERIFY(row(inside, "later.txt") < 0);
    }
    void quietWatchPermitsFilesystemIdleUnmount() {
        app->autoLock();
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 10000);
        // A dedicated short-timeout mount tests real gocryptfs inactivity
        // while polling. Production always passes -idle=15m.
        const auto mount = runtime.filePath("Prokyon-watch-idle");
        QVERIFY(QDir().mkdir(mount));
        QProcess engine;
        engine.setWorkingDirectory(vault.cipher());
        engine.start(tools.engine, {"-quiet", "-nosyslog", "-idle=8s", "-noexec", "-nosuid",
                                    "-nodev", "-fsname", "ProkyonPersonal", "--", ".", mount});
        QVERIFY(engine.waitForStarted());
        engine.write(password.toUtf8() + '\n');
        engine.closeWriteChannel();
        QVERIFY(engine.waitForFinished(15000));
        QCOMPARE(engine.exitCode(), 0);
        QCOMPARE(Storage::view(tools).path, mount);
        FileBrowser source(tools), target(tools);
        source.setView(mount);
        source.chooseLocalFolder(input);
        target.setView(mount);
        target.showVault();
        QTRY_VERIFY(!source.busy() && row(&target, "Documents") >= 0);
        target.enter(row(&target, "Documents"));
        QTRY_VERIFY(!target.busy() && target.canGoUp());
        Inbox watcher(tools);
        watcher.start(source.preview(), target.fileDirectory(), mount, "Documents");
        QTRY_VERIFY(watcher.ready());
        QTest::qWait(4200);
        QVERIFY(watcher.ready());
        QTRY_VERIFY_WITH_TIMEOUT(!Storage::view(tools).open(), 14000);
        QTRY_VERIFY(!watcher.active());
        QVERIFY(Storage::view(tools).known);
    }
    void sourceChangeDuringCopy() {
        Inbox watcher(tools);
        const auto target = inside->fileDirectory();
        const auto name = QStringLiteral("stream.txt");
        bool extended = false;
        int attempts = 0;
        connect(&watcher, &Inbox::candidate, this, [&](const QVariantMap &item) {
            QCOMPARE(item.value("name").toString(), name);
            watcher.accept(name);
            ++attempts;
            auto progress = [&](qint64 done, qint64) {
                if (extended || !done) return;
                QFile writer(input + '/' + name);
                QVERIFY(writer.open(QIODevice::Append));
                QCOMPARE(writer.write("tail"), 4);
                extended = true;
            };
            const auto result = importListedFile(watcher.from(), name, item["stamp"].toString(),
                                                  watcher.to(), progress);
            watcher.complete(result == ImportResult::Ok);
            if (attempts == 1) {
                QCOMPARE(result, ImportResult::Changed);
                QVERIFY(!QFile::exists(target.root + '/' + name));
            }
        });
        watcher.start(outside->preview(), target, target.root, "Documents");
        QTRY_VERIFY(watcher.ready());
        QVERIFY(put(input + '/' + name, sample));
        QTRY_VERIFY_WITH_TIMEOUT(extended && watcher.skipped() == 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(watcher.verified() == 1 && watcher.skipped() == 0, 15000);
        QCOMPARE(attempts, 2);
        QCOMPARE(contents(target.root + '/' + name), sample + "tail");
        watcher.stop();
    }
    void downloadFinishesAndChanges() {
        inside->enter(row(inside, "Documents"));
        QTRY_VERIFY(idle() && inside->canGoUp());
        const auto target = inside->fileDirectory().root;
        QVERIFY(desk->startInbox());
        QTRY_VERIFY(desk->inbox()->ready());
        QVERIFY(put(input + "/empty", {}));
        QVERIFY(put(input + "/report", "first"));
        QVERIFY(put(input + "/report.part", "remaining"));
        QVERIFY(put(input + "/ready", "complete"));
        QTRY_VERIFY_WITH_TIMEOUT(idle() && desk->inbox()->verified() == 1, 15000);
        QCOMPARE(contents(target + "/ready"), "complete");
        QVERIFY(!QFile::exists(target + "/empty") && !QFile::exists(target + "/report"));
        QVERIFY(QFile::remove(input + "/report.part"));
        for (auto leaf : {"/ready", "/empty", "/report"}) {
            QFile file(input + leaf);
            QVERIFY(file.open(QIODevice::Append));
            QCOMPARE(file.write("more"), 4);
        }
        QTRY_VERIFY_WITH_TIMEOUT(desk->inbox()->verified() == 0 && desk->inbox()->skipped() == 1, 5000);
        QVERIFY(desk->inbox()->issues().first().startsWith("ready"));
        QTRY_VERIFY_WITH_TIMEOUT(idle() && desk->inbox()->verified() == 2, 15000);
        QCOMPARE(contents(target + "/empty"), "more");
        QCOMPARE(contents(target + "/report"), "firstmore");
        QCOMPARE(contents(target + "/ready"), "complete");
        app->autoLock();
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 10000);
        QVERIFY(desk->inbox()->issues().isEmpty());
    }
    void replacedInboxStops() {
        QVERIFY(desk->startInbox());
        QTRY_VERIFY(desk->inbox()->ready());
        QVERIFY(QDir().rename(input, input + "-old"));
        QVERIFY(QDir().mkdir(input));
        QVERIFY(put(input + "/other.txt", "other"));
        QTRY_VERIFY(!desk->inbox()->active());
        QVERIFY(!desk->inbox()->notice().isEmpty());
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/other.txt"));
    }
    void fileManagerReview() {
        const auto path = input + "/note.txt";
        const auto target = Storage::view(tools).path + "/note.txt";
        QVERIFY(!desk->offer(input + "/../Input/note.txt"));
        QVERIFY(!desk->offer(target));
        QVERIFY(desk->offer(path));
        QVERIFY(!QFileInfo::exists(target));
        QVERIFY(!desk->offer(input));
        QVERIFY(QFile::rename(path, path + ".old"));
        QVERIFY(put(path, "new selection"));
        QVERIFY(!desk->acceptRequest(false));
        QVERIFY(!QFileInfo::exists(target));
        QVERIFY(desk->offer(path));
        QVERIFY(desk->acceptRequest(false));
        QTRY_VERIFY(idle());
        QCOMPARE(contents(target), "new selection");
        QCOMPARE(contents(path), "new selection");
        QVERIFY(desk->offer(input));
        QVERIFY(desk->requestFolder());
        QVERIFY(desk->acceptRequest(false));
        QCOMPARE(app->folderSource(), input);
        QVERIFY(!app->busy());
        app->cancelFolder();
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/Input"));
    }
    void portableExportIsAnExplicitCopy() {
        const auto path = Storage::view(tools).path + "/file.pqk";
        QVERIFY(put(path, sample));
        inside->refresh();
        outside->chooseLocalFolder(output);
        QTRY_VERIFY(idle() && row(inside, "file.pqk") >= 0);
        QVERIFY(desk->prepare({row(inside, "file.pqk")}, true));
        QVERIFY(desk->transfer({1}, false, {}, {}));
        QTRY_VERIFY(idle());
        QCOMPARE(contents(output + "/file.pqk"), sample);
        QCOMPARE(contents(path), sample);
    }
    void desktopCreate() { runWindow(WindowCase::Create); }
    void desktopPrivateArchive() {
        if (Storage::fileHelper().isEmpty()) QSKIP("File helper unavailable");
        const auto path = input + "/note.txt";
        QString token;
        QVERIFY(IndividualFile::identify(path, token));
        IndividualFile::Receipt receipt;
        QCOMPARE(IndividualFile::process(Storage::fileHelper(), path, true,
                     password.toUtf8(), nullptr, receipt, token), IndividualFile::Result::Ok);
        QVERIFY(QFile::rename(receipt.output, input + "/read.txt.age"));
        outside->refresh();
        QTRY_VERIFY(idle() && row(outside, "read.txt.age") >= 0);
        runWindow(WindowCase::Private);
    }
    void desktopWorkflow() { runWindow(WindowCase::Workflow); }
    void desktopExportApproval() { runWindow(WindowCase::Export); }
    void desktopCloseDuringExport() { runWindow(WindowCase::CloseDuringExport); }
    void desktopLockWithDropdown() { runWindow(WindowCase::LockDropdown); }
    void autoLockDuringImport() { interruptedBatch(false); }
    void autoLockDuringExport() { interruptedBatch(true); }

    void desktopOfflineVaults() {
        app->lock();
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 30000);
        // A disconnected device with only a pin has the same empty selection
        // ID as the home vault. A missing folder, by contrast, has a real ID.
        QVERIFY(app->m_catalog.save(QString(64, 'a'), {}, {}, true));
        QVERIFY(app->m_catalog.rememberFolder(home.filePath("Absent"), QString(64, 'b')));
        app->refresh();
        QTRY_VERIFY(!app->scanning());
        QCOMPARE(app->vaults().size(), 3);
        int offline = 0;
        for (const auto &entry : app->vaults())
            if (entry.toMap()["status"].toString() == "offline") ++offline;
        QCOMPARE(offline, 2);
        runWindow(WindowCase::Offline);
    }

private:
    void runWindow(WindowCase scenario) {
        Translator translator(home.filePath("language"));
        Theme theme(home.path());
        Desktop desktop;
        AnswerPreview answer;
        RecoveryGuide recovery;
        ShieldController shield;
        Sharing sharing(app.get());
        VaultEditor vaultEditor(desk);
        connect(app.get(), &Backend::lockdownChanged, &shield, &ShieldController::setLockdown);
        connect(app.get(), &Backend::accessEnding, &shield, &ShieldController::stop);
        connect(app.get(), &Backend::accessEnding, &sharing, &Sharing::clear);
        QStringList warnings;
        QQmlApplicationEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &list) {
            for (const auto &error : list) warnings << error.toString();
        });
        engine.addImageProvider("brand", new Brand);
        auto *ctx = engine.rootContext();
        ctx->setContextProperty("translator", &translator);
        ctx->setContextProperty("shield", &shield);
        ctx->setContextProperty("sharingController", &sharing);
        ctx->setContextProperty("vaultEditor", &vaultEditor);
        ctx->setContextProperty("theme", &theme);
        ctx->setContextProperty("backend", app.get());
        ctx->setContextProperty("desktop", &desktop);
        ctx->setContextProperty("answerPreview", &answer);
        ctx->setContextProperty("recoveryExport", &recovery);
        engine.setInitialProperties({{"auxiliary", QStringLiteral("workspace")}, {"width", 1190}});
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        const auto item = [&](const QString &name) {
            return visibleItem(window->contentItem(), name);
        };
        const auto click = [&](const QString &name) {
            if (!QTest::qWaitFor([&] { return item(name) && item(name)->isEnabled(); }, 2000)) return false;
            QTest::qWait(35);  // Allow deferred layouts to position a newly visible action.
            if (!item(name) || !item(name)->isEnabled()) return false;
            auto *target = item(name);
            QTest::mouseClick(window, Qt::LeftButton, {}, target->mapToScene(target->boundingRect().center()).toPoint());
            return true;
        };
        const auto capture = [&](const QString &name) {
            const auto dir = qEnvironmentVariable("PROKYON_WORKSPACE_SHOTS");
            if (dir.isEmpty()) return;
            QTest::mouseMove(window, QPoint(420, 5));
            QTest::qWait(260);
            QVERIFY(window->grabWindow().save(dir + "/" + name + ".png"));
        };
        if (scenario == WindowCase::Offline) {
            const auto enabledRows = [&](const QString &name) {
                auto *live = visibleItem(window->contentItem(), name, "Fixture");
                auto *device = visibleItem(window->contentItem(), name, "Disconnected vault");
                auto *folder = visibleItem(window->contentItem(), name, "Absent");
                return live && live->isEnabled() && device && !device->isEnabled()
                    && folder && !folder->isEnabled();
            };
            // Test while locked, so that a fully disabled switcher can't pass.
            QTRY_VERIFY(!app->scanning() && enabledRows("workspaceVaultRow"));
            QVERIFY(click("vaultHeading"));
            QTRY_VERIFY(enabledRows("workspaceVaultChoice"));
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!item("workspaceVaultChoice") && enabledRows("workspaceVaultRow"));
            QCOMPARE(app->currentVault()["name"].toString(), QString("Fixture"));
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        if (scenario == WindowCase::Create) {
            QVERIFY(click("vaultCreate"));
            QTRY_VERIFY(item("vaultLabel") && item("customFolder"));
            item("vaultLabel")->setProperty("text", "Work");
            item("customFolder")->setProperty("text", "Receipts");
            capture("folders");
            QVERIFY(click("confirmFolders"));
            QTRY_VERIFY(item("first") && item("second"));
            item("first")->setProperty("text", password);
            item("second")->setProperty("text", password);
            item("second")->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(app->exists() && !app->busy() && item("first") && !item("second"), 15000);
            item("first")->setProperty("text", password);
            item("first")->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(idle() && row(inside, "Receipts") >= 0, 15000);
            QCOMPARE(app->currentVault()["name"].toString(), QString("Work"));
            QVERIFY(row(inside, "Photos") >= 0 && row(inside, "Videos") >= 0 && row(inside, "Documents") >= 0);
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        QTRY_VERIFY(item("vaultNewFile") && item("localRow0"));
        if (scenario == WindowCase::Private) {
            app->singleFile()->setShield(&shield);
            const auto reset = qScopeGuard([&] { app->singleFile()->setShield(nullptr); });
            QVERIFY(click("localRow" + QString::number(row(outside, "read.txt.age"))));
            for (const auto &action : {QString("privateRead"), QString("archiveShield"), QString("archiveExport")}) {
                if (action == "archiveShield" && !shield.available()) continue;
                QVERIFY(click("localProtectFile"));
                QTRY_VERIFY(item("privateRead") && item("archiveExport") && !item("checkRecovery"));
                QVERIFY(click(action));
                QTRY_VERIFY(item("filePassword"));
                QCOMPARE(app->singleFile()->privateRead(), action != "archiveExport");
                if (action == "archiveExport") {
                    QVERIFY(click("cancelFile"));
                    QTRY_VERIFY(idle());
                    break;
                }
                item("filePassword")->setProperty("text", password);
                QVERIFY(click("submitFile"));
                QTRY_VERIFY_WITH_TIMEOUT(idle(), 15000);
                QVERIFY2(!app->singleFile()->failed(), qPrintable(app->singleFile()->note()));
                if (action == "privateRead") {
                    QTRY_VERIFY(item("privateText"));
                    QCOMPARE(item("privateText")->property("text").toString(), QString("outside note"));
                    QTest::keyClick(window, Qt::Key_Escape);
                    QTRY_VERIFY(!item("privateText"));
                } else {
                    QTRY_VERIFY(shield.fromLockedFile() && item("closeShield"));
                    QVERIFY(click("closeShield"));
                    QTRY_VERIFY(!shield.fromLockedFile());
                }
            }
            QVERIFY(!QFileInfo::exists(input + "/read.txt"));
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        if (scenario == WindowCase::BusyLock || scenario == WindowCase::EmergencyBusy) {
            const bool emergency = scenario == WindowCase::EmergencyBusy;
            const auto path = Storage::view(tools).path + "/busy.txt";
            QVERIFY(put(path, "in use"));
            QFile other(path);
            QVERIFY(other.open(QIODevice::ReadOnly));
            QTest::keyClick(window, Qt::Key_L, emergency ? Qt::ControlModifier | Qt::ShiftModifier : Qt::ControlModifier);
            QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && app->lockState() == "busy", 10000);
            QVERIFY(app->mounted());
            QCOMPARE(app->lockdown(), emergency);
            if (emergency) {
                QVERIFY(!app->resumeAccess() && !app->canBrowse());
                QVERIFY(!item("resumeAccess") && item("retryEmergencyLock") && item("lockdownNotice"));
                QVERIFY(item("lockdownNotice")->property("text").toString().contains("Still open"));
                capture("emergency-busy");
            }
            QVERIFY(click(emergency ? "lockdownRetry" : "workspaceLockRetry"));
            QTRY_VERIFY(app->lockRetry());
            other.close();
            QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !app->mounted() && !app->lockRetry(), 12000);
            if (emergency) {
                QVERIFY(app->lockdown() && !app->ready());
                QVERIFY(click("resumeAccess"));
                QTRY_VERIFY(!app->lockdown() && app->ready());
            }
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        if (scenario == WindowCase::Tools || scenario == WindowCase::Panic) {
            capture("workspace-current");
            QVERIFY(click("workspaceAutoProtect"));
            QTRY_VERIFY(item("startAutoProtect"));
            capture("watch");
            QVERIFY(item("watchVaultOnly") && !item("watchVaultOnly")->property("checked").toBool());
            QVERIFY(click("watchVaultOnly"));
            QVERIFY(click("startAutoProtect"));
            QTRY_VERIFY(desk->inbox()->ready() && !window->property("modalOpen").toBool());
            if (scenario == WindowCase::Panic) {
                QVERIFY(click("localRow0"));
                QVERIFY(click("localShield"));
                QTRY_VERIFY(item("closeShield"));
                if (shield.available()) QTRY_VERIFY(!shield.document().isEmpty());
                capture("shield");
                if (shield.available()) {
                    shield.wordCount();
                    shield.grant(30);
                    QVERIFY(shield.active());
                }
                QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
                QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !app->mounted(), 10000);
                QVERIFY(!shield.active() && shield.document().isEmpty());
                QVERIFY(app->lockdown() && shield.lockdown() && !desk->inbox()->active());
                QVERIFY(window->property("modalOpen").toBool() && !item("closeShield"));
                QTest::keyClick(window, Qt::Key_Escape);
                QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
                QVERIFY(app->lockdown() && !app->ready() && !item("splitWorkspace"));
                capture("emergency-locked");
                QVERIFY(click("resumeAccess"));
                QTRY_VERIFY(!app->lockdown() && !shield.lockdown() && item("splitWorkspace"));
                QVERIFY(!app->mounted() && !desk->inbox()->active() && !shield.active());
                QVERIFY(!window->property("modalOpen").toBool());
                QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
                return;
            }
            desk->stopInbox();
            app->autoLock();
            QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !app->mounted(), 10000);
            QVERIFY(desk->offer(input + "/note.txt"));
            QTRY_VERIFY(item("unlockProtectionRequest"));
            QVERIFY(click("unlockProtectionRequest"));
            QTRY_VERIFY(item("first"));
            item("first")->setProperty("text", password);
            item("first")->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(idle() && app->canBrowse(), 10000);
            outside->chooseLocalFolder(input);
            QTRY_VERIFY(idle());
            QTRY_VERIFY(item("confirmProtectionRequest"));
            capture("protect-request");
            QVERIFY(item("confirmProtectionRequest")->property("text").toString().contains("Post-quantum"));
            QVERIFY(click("confirmVaultOnlyRequest"));
            QTRY_VERIFY(idle() && row(inside, "note.txt") >= 0);
            QVERIFY(click("vaultRow" + QString::number(row(inside, "note.txt"))));
            QVERIFY(click("vaultEdit"));
            QTRY_VERIFY(vaultEditor.ready());
            capture("editing");
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!window->property("modalOpen").toBool());
            if (sharing.available()) {
                QVERIFY(click("vaultShare"));
                QTRY_VERIFY(item("sharingClose"));
                QTRY_VERIFY(!sharing.source().isEmpty());
                capture("sharing");
                QVERIFY(click("sharingClose"));
                QTRY_VERIFY(!window->property("modalOpen").toBool() && sharing.source().isEmpty());
            }
            QVERIFY(click("compareFolders"));
            QTRY_VERIFY(idle() && desk->matches()["note.txt"] == "same");
            QVERIFY(click("securityOverview"));
            QTRY_VERIFY(item("securityMatching"));
            QCOMPARE(item("securityMatching")->property("value").toString(), "1");
            capture("security");
            window->resize(680, 540);
            capture("security-narrow");
            window->resize(1190, 806);
            QTest::qWait(150);
            QVERIFY(click("securityRecovery"));
            QTRY_COMPARE(window->property("auxiliary").toString(), "protection");
            capture("recovery");
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        if (scenario == WindowCase::LockDropdown) {
            QVERIFY(click("localRow0"));
            QVERIFY(click("localTransfer"));
            QVERIFY(click("defaultProtection"));
            auto *popup = item("defaultProtection")->property("popup").value<QObject *>();
            QVERIFY(popup);
            QTRY_VERIFY(popup->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
            QTRY_VERIFY(idle() && !app->mounted() && !item("confirmTransfer"));
            QVERIFY(!popup->property("visible").toBool());
            QVERIFY(desk->plan().isEmpty() && !inside->hasFolder());
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        if (scenario == WindowCase::Export || scenario == WindowCase::CloseDuringExport) {
            outside->chooseLocalFolder(output);
            QTRY_VERIFY(idle() && outside->preview().root == output);
            QVERIFY(desk->beginDraft());
            QVERIFY(desk->save("Export.txt", "txt", "readable only after approval"));
            QTRY_VERIFY(idle() && row(inside, "Export.txt") >= 0);
            const auto source = Storage::view(tools).path + "/Export.txt";
            const auto destination = output + "/Export.txt";
            const QByteArray expected = "readable only after approval";
            QCOMPARE(contents(source), expected);
            QVERIFY(click("vaultRow" + QString::number(row(inside, "Export.txt"))));
            for (int attempt = 0; attempt < 2; ++attempt) {
                QVERIFY(click("vaultTransfer"));
                QTRY_VERIFY(item("approveReadableExport") && item("confirmTransfer"));
                QVERIFY(desk->exporting() && desk->plan().size() == 1);
                QVERIFY(!item("approveReadableExport")->property("checked").toBool());
                QVERIFY(!item("confirmTransfer")->isEnabled());
                QVERIFY(QDir(output).isEmpty());
                QVERIFY(click("approveReadableExport"));
                QTRY_VERIFY(item("confirmTransfer") && item("confirmTransfer")->isEnabled());
                if (!attempt) {
                    // Cancelling a review must also revoke its one-time approval.
                    QTest::keyClick(window, Qt::Key_Escape);
                    QTRY_VERIFY(!item("confirmTransfer") && desk->plan().isEmpty());
                    QVERIFY(QDir(output).isEmpty());
                }
            }
            if (scenario == WindowCase::Export) {
                QVERIFY(click("confirmTransfer"));
                QTRY_VERIFY_WITH_TIMEOUT(idle() && !item("confirmTransfer"), 30000);
                QVERIFY2(!desk->error(), qPrintable(desk->notice()));
                QCOMPARE(contents(destination), expected);
                QCOMPARE(contents(source), expected);
            } else {
                QSignalSpy ready(app.get(), &Backend::closeReady);
                QSignalSpy attention(app.get(), &Backend::attention);
                bool requested = false, deferred = false, lockedAtClose = false;
                QObject observer;
                connect(app.get(), &Backend::closeReady, &observer, [&] {
                    lockedAtClose = app->known() && !app->mounted() && !desk->running()
                        && !Storage::view(tools).open();
                });
                // The busy notification is synchronous, before dispatch to the
                // worker pool. Closing here needs no sleeps or large input file.
                connect(app.get(), &Backend::changed, &observer, [&] {
                    if (requested || !desk->running() || !app->busy()) return;
                    requested = true;
                    deferred = !window->close() && window->isVisible() && app->mounted();
                });
                QVERIFY(click("confirmTransfer"));
                QVERIFY(requested && deferred);
                QTRY_VERIFY_WITH_TIMEOUT(idle() && !window->isVisible(), 30000);
                QCOMPARE(ready.size(), 1);
                QCOMPARE(attention.size(), 0);
                QVERIFY(lockedAtClose && !inside->hasFolder() && !outside->hasFolder());
                QVERIFY(QDir(output).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System));
                // The UI can be gone now. Reopen independently of the file list.
                app->submit(false, password, {});
                QTRY_VERIFY_WITH_TIMEOUT(app->canBrowse(), 30000);
                QCOMPARE(contents(Storage::view(tools).path + "/Export.txt"), expected);
            }
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
            return;
        }
        capture("workspace");
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(item("vaultFilename") && item("vaultBody"));
        item("vaultFilename")->setProperty("text", "Notes");
        item("vaultBody")->setProperty("text", "Inside the vault");
        item("vaultBody")->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(item("vaultBody") && item("vaultFilename"));
        QCOMPARE(item("vaultBody")->property("text").toString(), QString("Inside the vault"));
        QCOMPARE(item("vaultFilename")->property("text").toString(), QString("Notes"));
        capture("editor");
        QVERIFY(item("documentVaultOnly") && !item("documentVaultOnly")->property("checked").toBool());
        if (app->singleFile()->pqAvailable()) {
            const auto taken = Storage::view(tools).path + "/Notes.txt.pqk";
            QVERIFY(put(taken, "existing"));
            QVERIFY(click("saveInVault"));
            QTRY_VERIFY(item("editorProblem") && item("editorProblem")->property("text").toString().contains("never replaced"));
            QCOMPARE(contents(taken), QByteArray("existing"));
            QCOMPARE(item("vaultBody")->property("text").toString(), QString("Inside the vault"));
        }
        QVERIFY(click("documentVaultOnly"));
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(idle() && !item("vaultBody") && row(inside, "Notes.txt") >= 0);
        QCOMPARE(contents(Storage::view(tools).path + "/Notes.txt"), QByteArray("Inside the vault"));
        QVERIFY(click("localRow0"));
        QVERIFY(click("localTransfer"));
        QTRY_VERIFY(item("confirmTransfer"));
        capture("review");
        auto *combo = item("defaultProtection");
        QVERIFY(combo);
        QCOMPARE(combo->property("currentIndex").toInt(), 2);
        if (app->singleFile()->pqAvailable()) {
            const auto taken = Storage::view(tools).path + "/data.bin.pqk";
            QVERIFY(put(taken, "earlier archive"));
            QVERIFY(click("confirmTransfer"));
            QTRY_VERIFY(item("reviewProblem") && item("reviewProblem")->property("text").toString().contains("never replaced"));
            QCOMPARE(contents(taken), QByteArray("earlier archive"));
            QCOMPARE(desk->plan().size(), 1);
        }
        QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 1)));
        QTRY_VERIFY(item("batchPass") && item("batchRepeat"));
        capture("double");
        QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 0)));
        QTRY_VERIFY(!item("batchPass"));
        QVERIFY(click("confirmTransfer"));
        QTRY_VERIFY(idle() && row(inside, "data.bin") >= 0);
        QVERIFY(click("compareFolders"));
        QTRY_COMPARE(desk->matches().value("data.bin").toString(), QString("same"));
        theme.setDarkMode(true);
        window->resize(680, 540);
        capture("compact");
        QVERIFY(click("vaultNewFolder"));
        QTRY_VERIFY(item("vaultFilename"));
        item("vaultFilename")->setProperty("text", "New Folder");
        QVERIFY(click("saveInVault"));
        QTRY_VERIFY(idle() && !item("vaultFilename") && row(inside, "New Folder") >= 0);
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(item("vaultBody"));
        item("vaultBody")->setProperty("text", "discarded draft");
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(idle() && !app->mounted() && !item("vaultBody") && item("vaultUnlock"));
        QVERIFY(inside->rows().isEmpty());

        // Start a transfer while locked. Re-identify the chosen item after
        // unlock, then cancel before publication and check both copies.
        outside->chooseLocalFolder(input);
        QTRY_VERIFY(idle() && item("localRow1"));
        QVERIFY(click("localRow1"));
        capture("before-unlock");
        QVERIFY(click("localTransfer"));
        capture("after-unlock");
        QTRY_VERIFY(item("first"));
        item("first")->setProperty("text", password);
        item("first")->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(idle() && app->canBrowse(), 5000);
        capture("resumed");
        QTRY_VERIFY_WITH_TIMEOUT(item("confirmTransfer") && desk->plan().size() == 1, 5000);
        QCOMPARE(item("defaultProtection")->property("currentIndex").toInt(), 2);
        QCOMPARE(desk->plan().first().toMap()["name"].toString(), QString("note.txt"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!item("confirmTransfer") && desk->plan().isEmpty());
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/note.txt"));
        QCOMPARE(contents(input + "/note.txt"), QByteArray("outside note"));

        // Switching to the original controls drops both directory snapshots.
        QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(item("returnWorkspace") && inside->rows().isEmpty() && outside->rows().isEmpty());
        QVERIFY(click("returnWorkspace"));
        QTRY_VERIFY(idle() && item("vaultNewFile") && row(inside, "Notes.txt") >= 0);
        QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(item("returnWorkspace"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(idle() && item("vaultNewFile") && row(inside, "Notes.txt") >= 0);

        // Reproduce the idle-unmount notification without changing the timeout.
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(item("vaultBody"));
        item("vaultBody")->setProperty("text", "Unsaved before external unmount");
        QVERIFY(Storage::lock(tools));
        QTRY_VERIFY(!app->mounted() && !item("vaultBody") && inside->rows().isEmpty());
        QVERIFY2(unlock(), qPrintable(app->message()));
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(item("vaultBody"));
        QVERIFY(item("vaultBody")->property("text").toString().isEmpty());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

private slots:
    void draftFollowsReviewedFolder() {
        const auto view = Storage::view(tools).path;
        QVERIFY(desk->beginDraft());
        inside->enter(row(inside, "Documents"));
        QTRY_VERIFY(idle() && inside->canGoUp() && inside->folder() == "Documents");
        QVERIFY(!desk->save("stale.txt", "txt", "old destination"));
        QVERIFY(!QFileInfo::exists(view + "/stale.txt") && !QFileInfo::exists(view + "/Documents/stale.txt"));
        const QString text = "# Résumé\nLine two\n";
        QVERIFY(desk->beginDraft());
        QVERIFY(!desk->save("../escape.md", "md", text));
        QVERIFY(desk->save("Draft.md", "md", text));
        QTRY_VERIFY(idle() && row(inside, "Draft.md") >= 0);
        const auto draft = view + "/Documents/Draft.md";
        QCOMPARE(contents(draft), text.toUtf8());
        QVERIFY(!QFileInfo::exists(input + "/Draft.md"));
        QVERIFY(desk->beginDraft());
        QVERIFY(desk->save("Draft.md", "md", "replacement"));
        QTRY_VERIFY(idle() && desk->error());
        QCOMPARE(contents(draft), text.toUtf8());
        QVERIFY(desk->beginDraft());
        QVERIFY(desk->addFolders({"Archive", "Notes"}));
        QTRY_VERIFY(idle() && row(inside, "Archive") >= 0 && row(inside, "Notes") >= 0);
        inside->up();
        QTRY_VERIFY(idle() && !inside->canGoUp() && row(inside, "Documents") >= 0);
        QVERIFY(row(inside, "Draft.md") < 0);
        app->lock();
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 30000);
        QVERIFY(!inside->hasFolder() && !outside->hasFolder());
        QVERIFY2(unlock(), qPrintable(app->message()));
        QCOMPARE(contents(Storage::view(tools).path + "/Documents/Draft.md"), text.toUtf8());
    }

    void reviewInvalidation() {
        const int i = row(outside, "data.bin");
        QVERIFY(!desk->prepare({}, false));
        QVERIFY(!desk->prepare({i, i}, false));
        QVERIFY(!desk->prepare({row(inside, "Photos")}, true));
        QVERIFY(desk->prepare({i}, false));
        QCOMPARE(desk->plan().first().toMap()["name"].toString(), QString("data.bin"));
        desk->discardPlan();
        QVERIFY(!desk->transfer({1}, false, {}, {}));
        QVERIFY(desk->prepare({i}, false));
        inside->enter(row(inside, "Documents"));
        QTRY_VERIFY(idle() && inside->canGoUp() && desk->plan().isEmpty());
        QVERIFY(!desk->transfer({1}, false, {}, {}));
        QVERIFY(desk->prepare({i}, false));
        QVERIFY(!desk->transfer({3}, false, {}, {}));
        QVERIFY(QFile::rename(input + "/data.bin", input + "/prior.bin"));
        QVERIFY(put(input + "/data.bin", sample));
        QVERIFY(!desk->transfer({1}, false, {}, {}));
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/Documents/data.bin"));
        desk->refresh();
        QTRY_VERIFY(idle() && desk->plan().isEmpty() && row(outside, "data.bin") >= 0);
        QVERIFY(desk->prepare({row(outside, "data.bin")}, false));
        app->lock();
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 30000);
        QVERIFY(desk->plan().isEmpty() && desk->matches().isEmpty());
        QVERIFY(!desk->transfer({1}, false, {}, {}));
    }

    void nonFilesAndRecoveryCredentials() {
        const auto view = Storage::view(tools).path;
        QVERIFY(put(input + "/Photos", "regular file"));
        QVERIFY(put(input + "/backup.prokyon-key", "fixture only"));
        QVERIFY(put(input + "/owner.pqkey", "fixture only"));
        QVERIFY(put(view + "/link.txt", "vault file"));
        QVERIFY(QFile::link(input + "/note.txt", input + "/link.txt"));
        desk->refresh();
        QTRY_VERIFY(idle() && row(outside, "link.txt") >= 0 && row(inside, "link.txt") >= 0);
        for (const auto name : {"backup.prokyon-key", "owner.pqkey"}) {
            const auto index = row(outside, name);
            QVERIFY(index >= 0 && !desk->prepare({index}, false));
            QVERIFY(desk->plan().isEmpty());
        }
        desk->compare();
        QTRY_VERIFY(idle());
        QCOMPARE(desk->matches().value("Photos").toString(), QString("unknown"));
        QCOMPARE(desk->matches().value("link.txt").toString(), QString("unknown"));
    }

    void verifiedRoundTrip() {
        inside->enter(row(inside, "Documents"));
        QTRY_VERIFY(idle() && inside->canGoUp());
        const auto folder = Storage::view(tools).path + "/Documents/";
        QVERIFY(desk->prepare({row(outside, "data.bin"), row(outside, "note.txt")}, false));
        QVERIFY(!desk->exporting() && desk->plan().size() == 2);
        QVERIFY(!desk->transfer({1}, false, {}, {}));
        QVERIFY(desk->transfer({1, 1}, false, {}, {}));
        QTRY_VERIFY_WITH_TIMEOUT(idle(), 30000);
        QVERIFY2(!desk->error(), qPrintable(desk->notice()));
        QCOMPARE(contents(folder + "data.bin"), sample);
        QCOMPARE(contents(folder + "note.txt"), QByteArray("outside note"));
        QCOMPARE(contents(input + "/data.bin"), sample);
        QVERIFY(desk->plan().isEmpty());
        QVERIFY(desk->prepare({row(outside, "data.bin")}, false));
        QVERIFY(!desk->transfer({1}, false, {}, {}));
        desk->discardPlan();
        // Compare equal-length files with different bytes as well as equal data.
        QVERIFY(QFile::rename(input + "/note.txt", input + "/prior.txt"));
        QVERIFY(put(input + "/note.txt", "outside edit"));
        desk->refresh();
        QTRY_VERIFY(idle() && row(outside, "note.txt") >= 0 && row(inside, "note.txt") >= 0);
        desk->compare();
        QTRY_VERIFY(idle());
        QVERIFY2(!desk->error(), qPrintable(desk->notice()));
        QCOMPARE(desk->matches()["data.bin"].toString(), QString("same"));
        QCOMPARE(desk->matches()["note.txt"].toString(), QString("different"));
        QCOMPARE(desk->matches()["prior.txt"].toString(), QString("missing"));
        outside->chooseLocalFolder(output);
        QTRY_VERIFY(idle() && outside->preview().root == output);
        QVERIFY(desk->matches().isEmpty());
        QVERIFY(desk->prepare({row(inside, "data.bin"), row(inside, "note.txt")}, true));
        QVERIFY(desk->exporting());
        QVERIFY(!desk->transfer({1, 2}, false, {}, {}));
        QVERIFY(QDir(output).isEmpty());
        QVERIFY(desk->transfer({1, 1}, false, {}, {}));
        QTRY_VERIFY_WITH_TIMEOUT(idle(), 30000);
        QVERIFY2(!desk->error(), qPrintable(desk->notice()));
        QCOMPARE(contents(output + "/data.bin"), sample);
        QCOMPARE(contents(output + "/note.txt"), QByteArray("outside note"));
        QCOMPARE(contents(folder + "data.bin"), sample);
        QCOMPARE(contents(input + "/note.txt"), QByteArray("outside edit"));
        QVERIFY(desk->prepare({row(inside, "data.bin")}, true));
        QVERIFY(!desk->transfer({1}, false, {}, {}));
        QCOMPARE(contents(output + "/data.bin"), sample);
    }

    void mixedLevelsAndLockAfter() {
        const QString filePass = "independent temporary file password";
        const auto helper = Storage::fileHelper();
        QVERIFY(desk->prepare({row(outside, "note.txt"), row(outside, "data.bin")}, false));
        QVERIFY(!desk->transfer({1, 2}, true, filePass, "mismatch"));
        QVERIFY(app->canBrowse());
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/note.txt"));
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/data.bin.age"));
        if (helper.isEmpty()) {
            QVERIFY(!desk->transfer({1, 2}, true, filePass, filePass));
            QVERIFY(!QFileInfo::exists(Storage::view(tools).path + "/note.txt"));
            QSKIP("File helper unavailable. Verified that mixed transfers are refused.");
        }
        QVERIFY2(desk->transfer({1, 2}, true, filePass, filePass), qPrintable(desk->notice()));
        QTRY_VERIFY_WITH_TIMEOUT(idle() && !app->mounted(), 30000);
        QVERIFY(!inside->hasFolder() && !outside->hasFolder() && desk->plan().isEmpty());
        QVERIFY(desk->notice().contains("Vault locked") && desk->notice().contains("2"));
        QCOMPARE(contents(input + "/data.bin"), sample);
        QVERIFY(!QFileInfo::exists(input + "/data.bin.age"));
        QVERIFY2(unlock(), qPrintable(app->message()));
        const auto view = Storage::view(tools).path;
        QCOMPARE(contents(view + "/note.txt"), QByteArray("outside note"));
        QVERIFY(!QFileInfo::exists(view + "/data.bin"));
        const auto sealed = view + "/data.bin.age";
        QVERIFY(contents(sealed).startsWith("age-encryption.org/v1\n"));
        outside->chooseLocalFolder(output);
        QTRY_VERIFY(idle() && outside->preview().root == output);
        const auto ageIndex = row(inside, "data.bin.age");
        QVERIFY(ageIndex >= 0 && !desk->prepare({ageIndex}, true));
        QVERIFY(QDir(output).isEmpty());
        QString token;
        const auto mount = Storage::identity(view);
        QVERIFY(IndividualFile::identifyVault(sealed, mount, token));
        IndividualFile::Receipt receipt;
        const auto restored = output + "/data.bin";
        QCOMPARE(IndividualFile::processVault(helper, sealed, restored, mount, false, filePass.toUtf8(),
                 nullptr, receipt, token, outside->preview()), IndividualFile::Result::Ok);
        QCOMPARE(contents(restored), sample);
    }
};

QTEST_MAIN(WorkspaceTests)
#include "workspace_tests.moc"
