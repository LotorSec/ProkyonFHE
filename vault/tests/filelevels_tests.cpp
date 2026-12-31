#include "backend.h"
#include "fixtureportal.h"
#include "individualfile.h"
#include "recoverystore.h"
#include "vaultguard.h"
#include "vaultwrite.h"

#include <QRandomGenerator>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QStorageInfo>
#include <unistd.h>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <memory>
#include <sys/stat.h>

namespace {
Storage::Location location(const QString &path) {
    return {path, Storage::identity(path)};
}

bool put(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
} // namespace

class FileLevelsTests : public QObject {
    Q_OBJECT
    QTemporaryDir home, runtime;
    FixturePortal picker;
    const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
    const QByteArray vaultPass = "temporary vault passphrase";
    const QString filePass = "separate disposable file passphrase";
    const QString name = "Report 42.bin";
    const QByteArray bytes = QByteArray(70001, '\0') + "synthetic report end";
    QString source;
    Storage::Location vault;
    std::unique_ptr<Backend> app;
    SingleFile *single = nullptr;
    FileBrowser *files = nullptr;

    int row(const QString &filename) const {
        if (files->busy()) return -1;
        const auto rows = files->rows();
        for (int i = 0; i < rows.size(); ++i)
            if (rows[i].toMap()["name"] == filename) return i;
        return -1;
    }

    bool openVault() {
        if (!QTest::qWaitFor([&] { return !files->busy(); })) return false;
        app->submit(false, QString::fromUtf8(vaultPass), {});
        return QTest::qWaitFor([&] { return !app->busy() && !files->busy(); }, 30000)
            && app->canBrowse();
    }

    bool seal(int level) {
        const int index = row(name);
        if (index < 0) return false;
        single->applyLevel(index, level);
        return single->phase() == "prompt" && single->level() == level
            && single->sealing() && single->submit(filePass, filePass);
    }

    // Only the folder chooser is substituted. Exercise the live desktop
    // routing, prompt, attempt limit and export on the re-opened vault.
    void checkExport(const QString &relative, const QByteArray &expected) {
        QTemporaryDir output;
        QVERIFY(output.isValid());
        const auto view = Storage::view(tools);
        QVERIFY(view.open());
        const auto encrypted = view.path + '/' + relative + ".age";
        const auto ciphertext = read(encrypted);
        QVERIFY(ciphertext.startsWith("age-encryption.org/v1\n"));
        files->showVault();
        if (relative.contains('/')) {
            const auto folder = relative.section('/', 0, 0);
            QTRY_VERIFY(row(folder) >= 0);
            files->enter(row(folder));
        }
        const auto ageName = name + ".age";
        QTRY_VERIFY(files->inVault() && row(ageName) >= 0);
        const auto exported = output.filePath(name);
        picker.source = output.path();
        QString token;
        QVERIFY(IndividualFile::identifyVault(encrypted, Storage::identity(view.path), token));
        const auto attempts = UnlockLimit::check(runtime.path(), token);
        QVERIFY(attempts.available);
        QVERIFY(!::chmod(QFile::encodeName(output.path()), 0775));
        single->applyLevel(row(ageName), 0);
        QTRY_VERIFY(!single->busy() && single->failed());
        QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, attempts.failures);
        QVERIFY(!QFileInfo::exists(exported));
        QVERIFY(!::chmod(QFile::encodeName(output.path()), 0700));
        const int calls = picker.folderCalls;
        single->applyLevel(row(ageName), 0);
        QTRY_COMPARE(picker.folderCalls, calls + 1);
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(!single->sealing() && single->description().contains(exported));
        QVERIFY(!QFileInfo::exists(exported));
        QVERIFY(single->submit(filePass, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy() && !files->busy(), 30000);
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QCOMPARE(read(exported), expected);
        QCOMPARE(read(encrypted), ciphertext);
        single->applyLevel(row(ageName), 0);
        QTRY_VERIFY(!single->busy() && single->failed());
        QCOMPARE(read(exported), expected);
    }

    // Resilient always takes its vault folder from the workspace.
    const QString recoveryPass = "independent disposable recovery passphrase";
    struct Ninefold {
        QString id, kit;
        RecoveryStore::Policy policy;
    };

    bool ninefoldVault(const QString &offline, Ninefold &out) {
        if (!Storage::initialize(tools, vault, vaultPass)) return false;
        out.id = VaultCatalog::keyFor(vault);
        RecoveryStore store(vault.root);
        out.kit = store.makeKit(location(offline), out.policy.recipient);
        return !out.kit.isEmpty() && store.configure(vault, out.id, out.policy) && openVault()
            && QDir(Storage::view(tools).path).mkdir("Archive");
    }

    // The same pinned identity FileBrowser::fileDirectory() supplies.
    Storage::Location vaultFolder() const {
        auto folder = location(Storage::view(tools).path + "/Archive");
        struct stat st{};
        if (::stat(QFile::encodeName(folder.root).constData(), &st)) return {};
        folder.inode = st.st_ino;
        folder.device = st.st_dev;
        return folder;
    }

    bool promptResilient(const QString &keys) {
        picker.source = keys;
        if (!QTest::qWaitFor([&] { return row(name) >= 0; })) return false;
        single->applyFrom(files, row(name), 5, vaultFolder());
        return QTest::qWaitFor([&] { return single->phase() == "prompt" || !single->busy(); })
            && single->phase() == "prompt" && single->resilient() && single->level() == 4;
    }

    bool submitResilient() {
        return single->submit(filePass, filePass) && single->recoveryPrompt()
            && single->submit(recoveryPass, recoveryPass);
    }

    bool untouched(const QString &keys) const {
        return read(source) == bytes && QDir(keys).isEmpty() && !QFileInfo::exists(source + ".pqk")
            && !QFileInfo::exists(source + ".age");
    }

    // More than 64 MiB that cannot compress, so that copying takes a while.
    bool growSource() {
        QFile input(source);
        if (!input.open(QIODevice::Append)) return false;
        QRandomGenerator random(42);
        QList<quint32> block(256 * 1024);
        for (int n = 0; n < 65; ++n) {
            random.fillRange(block.data(), block.size());
            const auto size = block.size() * qsizetype(sizeof(quint32));
            if (input.write(reinterpret_cast<const char *>(block.constData()), size) != size) return false;
        }
        input.close();
        files->refresh();
        return QTest::qWaitFor([&] { return row(name) >= 0; });
    }

    bool openDesk() {
        if (!Storage::initialize(tools, vault, vaultPass) || !openVault()) return false;
        auto *desk = app->desk();
        desk->activate(true);
        desk->local()->chooseLocalFolder(QFileInfo(source).path());
        return QTest::qWaitFor([&] {
            return desk->vault()->inVault() && !desk->vault()->busy() && !desk->local()->busy()
                && desk->local()->preview().root == QFileInfo(source).path() && app->canBrowse();
        });
    }

private slots:
    void initTestCase() {
        QVERIFY(home.isValid() && runtime.isValid());
        QCOMPARE(qEnvironmentVariable("PROKYON_PRIVATE_BUS"), QString("1"));
        auto peer = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "level-folder-picker");
        QVERIFY(peer.registerService("org.freedesktop.portal.Desktop"));
        QVERIFY(peer.registerObject("/org/freedesktop/portal/desktop", &picker, QDBusConnection::ExportAllSlots));
        ::umask(0077);
        QVERIFY(qputenv("HOME", QFile::encodeName(home.path())));
        QVERIFY(qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path())));
        QVERIFY(put(runtime.filePath("empty-mountinfo"), {}));
        home.setAutoRemove(false);
        runtime.setAutoRemove(false);
        QVERIFY(Storage::available(tools));
        QVERIFY(!Storage::fileHelper().isEmpty());
    }

    void init() {
        // Each test, including each data row, starts with a fresh home and document.
        const auto root = home.filePath(QUuid::createUuid().toString(QUuid::Id128));
        QVERIFY(QDir().mkpath(root + "/home") && QDir().mkdir(root + "/documents"));
        vault = location(root + "/home");
        source = root + "/documents/" + name;
        QVERIFY(put(source, bytes));
        app = std::make_unique<Backend>(tools, vault.root);
        // Disable drive actions before processing any scheduled events.
        app->m_volumes.m_mountInfo = runtime.filePath("empty-mountinfo");
        app->refresh();
        QVERIFY(app->drives().isEmpty() && !app->exists() && app->ready());
        single = app->singleFile();
        files = app->files();
        files->chooseLocalFolder(root + "/documents");
        QTRY_VERIFY(row(name) >= 0);
        QVERIFY(!files->inVault());
    }

    void cleanup() {
        app.reset();
        QVERIFY(Storage::lock(tools));
        if (!vault.root.isEmpty()) {
            if (VaultGuard::isProtected(vault.cipher()))
                QVERIFY(VaultGuard::allowWrites(vault.cipher()));
            for (const auto &version : RecoveryStore(vault.root).history({}))
                QVERIFY(VaultGuard::allowWrites(version.path));
        }
    }

    void cleanupTestCase() {
        QVERIFY(Storage::lock(tools));
        QDBusConnection::disconnectFromBus("level-folder-picker");
        runtime.setAutoRemove(true);
        home.setAutoRemove(true);
    }

    void localFileLockAndUnlock() {
        QVERIFY2(seal(1), qPrintable(single->note()));
        QTRY_COMPARE_WITH_TIMEOUT(single->phase(), QString("confirm"), 30000);
        QCOMPARE(read(source), bytes);
        const auto encrypted = read(source + ".age");
        QVERIFY(encrypted.startsWith("age-encryption.org/v1\n"));
        single->removeOriginal();
        QTRY_VERIFY(!app->busy() && !files->busy());
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QVERIFY(!QFileInfo::exists(source));
        const int index = row(name + ".age");
        QVERIFY(index >= 0);
        single->applyLevel(index, 0);
        QVERIFY(single->phase() == "prompt" && !single->sealing());
        QVERIFY(single->submit(filePass, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy(), 30000);
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QCOMPARE(read(source), bytes);
        QCOMPARE(read(source + ".age"), encrypted);
        QVERIFY(!app->exists());
    }

    void oversizedPrivateReadPreservesAttempts() {
        const auto path = source + ".age";
        QFile archive(path);
        QVERIFY(archive.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QVERIFY(archive.resize(IndividualFile::maxPrivateAgeSize + 1));
        archive.close();
        QString token;
        QVERIFY(IndividualFile::identify(path, token));
        app->desk()->activate(true);
        files = app->desk()->local();
        files->chooseLocalFolder(QFileInfo(path).path());
        QTRY_VERIFY(row(name + ".age") >= 0);
        single->openPrivate(false, row(name + ".age"), false, false);
        QVERIFY(!single->busy() && single->failed());
        QVERIFY(single->note().contains("64 MiB"));
        QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 0);
    }

    void authenticatedClassicReadOverLimit() {
        QVERIFY(QFile::resize(source, IndividualFile::snapshotLimit + 1));
        QString token;
        QVERIFY(IndividualFile::identify(source, token));
        IndividualFile::Receipt receipt;
        QCOMPARE(IndividualFile::process(Storage::fileHelper(), source, true, filePass.toUtf8(),
                                         nullptr, receipt, token), IndividualFile::Result::Ok);
        QVERIFY(QFileInfo(receipt.output).size() <= IndividualFile::maxPrivateAgeSize);
        QVERIFY(IndividualFile::identify(receipt.output, token));
        app->desk()->activate(true);
        files = app->desk()->local();
        files->chooseLocalFolder(QFileInfo(source).path());
        QTRY_VERIFY(row(name + ".age") >= 0);
        single->openPrivate(false, row(name + ".age"), false, false);
        QCOMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->submit(filePass, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy(), 30000);
        QVERIFY2(single->failed() && single->note().contains("64 MiB"), qPrintable(single->note()));
        QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 0);
    }

    void authenticatedPrivateReadOverLimit() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        // Only the authenticated length reveals the size of this compressed document.
        QVERIFY(QFile::resize(source, IndividualFile::snapshotLimit + 1));
        picker.source = keys.path();
        QVERIFY(single->review(source, true, true));
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->submit(filePass, filePass));
        QVERIFY(single->submit(recoveryPass, recoveryPass));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy(), 30000);
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QString token;
        QVERIFY(IndividualFile::identify(source + ".pqk", token));
        app->desk()->activate(true);
        files = app->desk()->local();
        files->chooseLocalFolder(QFileInfo(source).path());
        QTRY_VERIFY(row(name + ".pqk") >= 0);
        // Force the helper to finish before the first progress poll.
        single->m_progressTimer.setInterval(60000);
        picker.source = keys.filePath(name + ".recovery.pqkey");
        single->openPrivate(false, row(name + ".pqk"), true, false);
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->submit(recoveryPass, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy(), 30000);
        QVERIFY2(single->failed() && single->note().contains("64 MiB"), qPrintable(single->note()));
        QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 0);
        QVERIFY(!QFileInfo::exists(QFileInfo(source).path() + "/Restored " + name));
    }

    void privateDocument_data() {
        QTest::addColumn<bool>("pq");
        QTest::newRow("classic") << false;
        QTest::newRow("post-quantum") << true;
    }

    void privateDocument() {
        QFETCH(bool, pq);
        if (pq && !single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        const QString title = "Journal.txt";
        const QString note = "Résumé <i>literal markup</i>\nSecond line";
        const auto folder = QFileInfo(source).path();
        const auto path = folder + '/' + title;
        const auto archive = title + (pq ? ".pqk" : ".age");
        QVERIFY(put(path, note.toUtf8()));
        picker.source = keys.path();
        QVERIFY(single->review(path, true, pq));
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->submit(filePass, filePass));
        if (pq) {
            QVERIFY(single->recoveryPrompt());
            QVERIFY(single->submit(recoveryPass, recoveryPass));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy() || single->phase() == "confirm", 30000);
        if (single->phase() == "confirm") single->keepBoth();
        QTRY_VERIFY(!single->busy());
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QVERIFY(QFileInfo::exists(folder + '/' + archive));
        QCOMPARE(read(path), note.toUtf8());
        app->desk()->activate(true);
        files = app->desk()->local();
        files->chooseLocalFolder(folder);
        QTRY_VERIFY(row(archive) >= 0);
        const auto before = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden);
        QSignalSpy viewed(single, &SingleFile::privateTextReady);
        QSignalSpy offered(single, &SingleFile::privateShieldReady);
        for (const bool verify : {false, true}) {
            if (verify && !pq) continue;
            picker.source = keys.filePath(title + (verify ? ".recovery.pqkey" : ".pqkey"));
            single->openPrivate(false, row(archive), verify, false);
            QTRY_COMPARE(single->phase(), QString("prompt"));
            QVERIFY(single->privateRead() && !single->sealing());
            QVERIFY(single->submit(verify ? recoveryPass : filePass, {}));
            QTRY_VERIFY_WITH_TIMEOUT(!single->busy(), 30000);
            QVERIFY2(!single->failed(), qPrintable(single->note()));
            QVERIFY(!single->privateRead());
            if (!verify) {
                QCOMPARE(viewed.size(), 1);
                const auto shown = viewed.takeFirst();
                QCOMPARE(shown[0].toString(), title);
                QCOMPARE(shown[1].toString(), note);
            }
            QVERIFY(viewed.isEmpty() && offered.isEmpty());
            QCOMPARE(QDir(folder).entryList(QDir::AllEntries | QDir::Hidden), before);
            QCOMPARE(read(path), note.toUtf8());
            QVERIFY(!app->exists());
        }
    }

    void postQuantumPortableCredentials() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        const QString recoveryPass = "independent disposable recovery passphrase";
        const auto archive = source + ".pqk";
        const auto ownerKey = keys.filePath(name + ".pqkey");
        const auto recoveryKey = keys.filePath(name + ".recovery.pqkey");
        picker.source = keys.path();
        const int folders = picker.folderCalls;
        single->applyLevel(row(name), 4);
        QTRY_COMPARE(picker.folderCalls, folders + 1);
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QCOMPARE(single->level(), 4);
        QVERIFY(single->sealing() && !single->recoveryPrompt());
        QVERIFY(!single->submit(filePass, recoveryPass));
        QVERIFY(single->submit(filePass, filePass));
        QCOMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->recoveryPrompt());
        QVERIFY(!single->submit(filePass, filePass));
        QVERIFY(!QFileInfo::exists(archive) && QDir(keys.path()).isEmpty());
        QVERIFY(single->submit(recoveryPass, recoveryPass));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy() && !files->busy(), 60000);
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        const auto ciphertext = read(archive);
        const auto owner = read(ownerKey);
        const auto recovery = read(recoveryKey);
        QVERIFY(!ciphertext.isEmpty() && !owner.isEmpty() && !recovery.isEmpty());
        QVERIFY(owner != recovery);
        QCOMPARE(read(source), bytes);
        QVERIFY(!QFileInfo::exists(source + ".age") && !app->exists());

        // A new controller sees only a copy of the archive and one selected
        // credential. Neither the original nor the other key is needed.
        for (const bool recover : {false, true}) {
            QTemporaryDir documents, credential;
            QVERIFY(documents.isValid() && credential.isValid());
            const auto encryptedName = name + ".pqk";
            const auto copy = documents.filePath(encryptedName);
            const auto restored = documents.filePath("Restored " + name);
            const auto key = recover ? recoveryKey : ownerKey;
            const auto pass = recover ? recoveryPass : filePass;
            const auto otherPass = recover ? filePass : recoveryPass;
            picker.source = credential.filePath(QFileInfo(key).fileName());
            QVERIFY(QFile::copy(archive, copy) && QFile::copy(key, picker.source));
            app.reset();
            app = std::make_unique<Backend>(tools, vault.root);
            app->m_volumes.m_mountInfo = runtime.filePath("empty-mountinfo");
            app->refresh();
            single = app->singleFile();
            files = app->files();
            files->chooseLocalFolder(documents.path());
            QTRY_VERIFY(row(encryptedName) >= 0);

            if (recover) {
                // The helper asks for a touch only after verifying the outer
                // passphrase. Repeated cancelled touches leave recovery usable.
                QString token;
                QVERIFY(IndividualFile::identify(copy, token));
                single->m_token = token;
                single->m_seal = false;
                for (int i = 0; i < 6; ++i) {
                    single->m_work = std::make_shared<SingleFile::Work>();
                    QVERIFY(UnlockLimit::reserve(runtime.path(), token, -1, &single->m_work->attempt));
                    single->m_work->control.touch = 3;
                    single->updateStreamPhase();
                    QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 0);
                }
                single->m_work.reset();
                single->m_stream = {};
            }

            // The other route's passphrase cannot open this credential.
            for (const bool correct : {false, true}) {
                const int calls = picker.calls;
                single->applyLevel(row(encryptedName), 0);
                QTRY_COMPARE(picker.calls, calls + 1);
                QTRY_COMPARE(single->phase(), QString("prompt"));
                QCOMPARE(single->level(), 4);
                QVERIFY(!single->sealing());
                QVERIFY(single->submit(correct ? pass : otherPass, {}));
                QTRY_VERIFY_WITH_TIMEOUT(!single->busy() && !files->busy(), 30000);
                QCOMPARE(read(copy), ciphertext);
                if (!correct) {
                    QVERIFY(single->failed());
                    QVERIFY(!QFileInfo::exists(restored));
                    QString token;
                    QVERIFY(IndividualFile::identify(copy, token));
                    QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 1);
                } else {
                    QVERIFY2(!single->failed(), qPrintable(single->note()));
                    QCOMPARE(read(restored), bytes);
                }
            }
            // A second restore must leave the readable copy untouched.
            single->applyLevel(row(encryptedName), 0);
            QTRY_VERIFY(!single->busy() && single->failed());
            QCOMPARE(read(restored), bytes);
            QCOMPARE(read(picker.source), recover ? recovery : owner);
        }
        QCOMPARE(read(source), bytes);
        QCOMPARE(read(archive), ciphertext);
    }

    void refundPreservesFailedAttempts() {
        const auto token = QString(64, 'b');
        UnlockLimit::Reservation reservation;
        QVERIFY(UnlockLimit::reserve(runtime.path(), token, 1));
        QVERIFY(UnlockLimit::reserve(runtime.path(), token, 2, &reservation));
        UnlockLimit::refund(runtime.path(), token, reservation);
        QCOMPARE(UnlockLimit::check(runtime.path(), token, 3).failures, 1);
        QVERIFY(UnlockLimit::reserve(runtime.path(), token, 4, &reservation));
        QVERIFY(UnlockLimit::reserve(runtime.path(), token, 5));
        UnlockLimit::refund(runtime.path(), token, reservation);
        QCOMPARE(UnlockLimit::check(runtime.path(), token, 6).failures, 3);
        QVERIFY(!UnlockLimit::reserve(runtime.path(), token, 6));
        UnlockLimit::clear(runtime.path(), token);
    }

    void securityKeyChoiceIsPerOperation() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        picker.source = keys.path();
        single->setRequireTouch(true);
        QVERIFY(!single->requireTouch());
        QVERIFY(single->review(source, true, true));
        QTRY_COMPARE(single->phase(), QString("prompt"));
        single->setVerifiedPair(true);
        QVERIFY(!single->verifiedPair());
        single->setRequireTouch(true);
        QVERIFY(single->requireTouch());
        single->setVerifiedPair(true);
        QVERIFY(single->verifiedPair());
        single->setRequireTouch(false);
        QVERIFY(!single->verifiedPair());
        single->setRequireTouch(true);
        single->setVerifiedPair(true);
        QVERIFY(single->submit(filePass, filePass));
        QVERIFY(single->recoveryPrompt());
        single->setRequireTouch(false);
        single->setVerifiedPair(false);
        QVERIFY(single->requireTouch() && single->verifiedPair());
        single->cancel();
        QVERIFY(!single->requireTouch() && !single->verifiedPair());
        QVERIFY(untouched(keys.path()));
    }

    void postQuantumSpaceWarning() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        const auto free = QStorageInfo(source).bytesAvailable();
        QVERIFY(free > 0);
        // A sparse test file triggers the estimate without using up the disk.
        // Stop at the prompt. The test never reads or encrypts the hole.
        QFile input(source);
        QVERIFY(input.open(QIODevice::ReadWrite));
        if (::ftruncate(input.handle(), free - free / 4) != 0)
            QSKIP("Test filesystem cannot represent a sufficiently large sparse file");
        input.close();
        picker.source = keys.path();
        QVERIFY(single->review(source, true, true));
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->lowSpace());
        single->cancel();
        QVERIFY(!single->lowSpace() && !single->busy());
        QVERIFY(!QFileInfo::exists(source + ".pqk") && QDir(keys.path()).isEmpty());
    }

    void postQuantumStreaming_data() {
        QTest::addColumn<bool>("cancel");
        QTest::addColumn<bool>("autoLock");
        QTest::newRow("resume and restore with recovery key") << false << false;
        QTest::newRow("cancel paused encryption") << true << false;
        QTest::newRow("auto-lock during pause") << true << true;
    }

    void postQuantumStreaming() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QFETCH(bool, cancel);
        QFETCH(bool, autoLock);
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        // Extend the fixture past 64 MiB. Vary each block so reordering and
        // a lost partial final chunk both show up in the byte comparison.
        constexpr int blockSize = 1024 * 1024;
        QFile input(source);
        QVERIFY(input.open(QIODevice::Append));
        for (int n = 0; n < 64; ++n)
            QCOMPARE(input.write(QByteArray(blockSize, char(n))), blockSize);
        QVERIFY(input.flush());
        input.close();
        const auto matches = [this](const QString &path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.read(bytes.size()) != bytes) return false;
            for (int n = 0; n < 64; ++n)
                if (file.read(blockSize) != QByteArray(blockSize, char(n))) return false;
            return file.atEnd() && file.error() == QFileDevice::NoError;
        };
        files->refresh();
        QTRY_VERIFY(row(name) >= 0);

        double previous = -1;
        bool monotone = true;
        QObject observer;
        connect(single, &SingleFile::progressChanged, &observer, [&] {
            const auto fraction = single->progress();
            if (fraction == -1) return; // Startup or controller reset.
            monotone = monotone && fraction >= previous && fraction <= 1;
            previous = fraction;
        });
        const auto pause = [this] {
            // Queue the request before key setup finishes, even on fast CPUs.
            if (!single->canPause()) return false;
            single->togglePause();
            if (!QTest::qWaitFor([this] { return single->paused() || !single->busy(); }, 30000)
                || !single->paused() || single->pausePending()) return false;
            const auto fraction = single->progress();
            QSignalSpy tick(single, &SingleFile::progressChanged);
            return fraction >= 0 && fraction < 1 && tick.wait(3000) && single->paused()
                && single->progress() == fraction && single->timeRemaining().isEmpty();
        };
        const QString recoveryPass = "independent disposable recovery passphrase";
        const auto archive = source + ".pqk";
        picker.source = keys.path();
        single->applyLevel(row(name), 4);
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->submit(filePass, filePass) && single->recoveryPrompt());
        QVERIFY(single->submit(recoveryPass, recoveryPass));
        QVERIFY2(pause(), qPrintable(single->note()));
        QVERIFY(!QFileInfo::exists(archive) && QDir(keys.path()).isEmpty());
        if (autoLock) app->autoLock();
        else if (cancel) single->cancel();
        else single->togglePause();
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !files->busy(), 60000);
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QVERIFY(monotone && previous >= 0 && !single->paused() && !single->canPause());
        QVERIFY(matches(source));
        if (cancel) {
            QVERIFY(!QFileInfo::exists(archive) && QDir(keys.path()).isEmpty());
            QVERIFY(single->note().contains("No encrypted copy or keys were saved."));
            if (autoLock) {
                QVERIFY(!files->hasFolder());
                QCOMPARE(single->lockNotice(), single->note());
                QVERIFY(single->lockNotice().contains("Locking cancelled"));
                QVERIFY(single->lockNotice().contains("Retry in Files"));
                QVERIFY(!single->lockNotice().contains(name));
                single->clearNotice();
                QVERIFY(single->lockNotice().isEmpty());
            } else QVERIFY(single->lockNotice().isEmpty());
            return;
        }

        QFile ciphertext(archive);
        QVERIFY(ciphertext.open(QIODevice::ReadOnly));
        QCOMPARE(ciphertext.read(13), QByteArray("Prokyon-PC1\x00\x02", 13));
        ciphertext.close();
        const auto restored = QFileInfo(source).dir().filePath("Restored " + name);
        picker.source = keys.filePath(name + ".recovery.pqkey");
        QString token;
        QVERIFY(IndividualFile::identify(archive, token));
        for (bool stop : {true, false}) {
            previous = -1;
            QTRY_VERIFY(row(name + ".pqk") >= 0);
            single->applyLevel(row(name + ".pqk"), 0);
            QTRY_COMPARE(single->phase(), QString("prompt"));
            QVERIFY(!single->sealing() && single->submit(recoveryPass, {}));
            QVERIFY2(pause(), qPrintable(single->note()));
            QVERIFY(!QFileInfo::exists(restored));
            const auto limit = UnlockLimit::check(runtime.path(), token);
            QVERIFY(limit.available && !limit.failures);
            if (stop) single->cancel();
            else single->togglePause();
            QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !files->busy(), 60000);
            QVERIFY2(!single->failed(), qPrintable(single->note()));
            QVERIFY(monotone && previous >= 0 && !single->paused() && !single->canPause());
            if (stop) {
                QVERIFY(!QFileInfo::exists(restored));
                QVERIFY(single->note().contains("No restored file was saved."));
                QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 0);
            }
        }
        QVERIFY(matches(restored) && matches(source) && QFileInfo::exists(archive));
    }

    void postQuantumCancellationAndPlacement() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid());
        picker.source = keys.path();
        {
            QScopedValueRollback<bool> cancel(picker.cancel, true);
            const int folders = picker.folderCalls;
            single->applyLevel(row(name), 4);
            QTRY_COMPARE(picker.folderCalls, folders + 1);
            QTRY_VERIFY(!single->busy());
        }
        single->applyLevel(row(name), 4);
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(single->submit(filePass, filePass));
        QVERIFY(single->recoveryPrompt());
        single->cancel();
        QVERIFY(!single->busy() && QDir(keys.path()).isEmpty());
        QVERIFY(!QFileInfo::exists(source + ".pqk"));

        picker.source = QFileInfo(source).path();
        single->applyLevel(row(name), 4);
        QTRY_VERIFY(!single->busy() && single->failed());
        QVERIFY(!QFileInfo::exists(source + ".pqkey"));
        QVERIFY(!QFileInfo::exists(source + ".recovery.pqkey"));

        picker.source = keys.path();
        const auto occupied = keys.filePath(name + ".recovery.pqkey");
        QVERIFY(put(occupied, "existing credential"));
        single->clearNotice();
        single->applyLevel(row(name), 4);
        QTRY_VERIFY(!single->busy() && single->failed());
        QCOMPARE(read(occupied), QByteArray("existing credential"));
        QVERIFY(!QFileInfo::exists(keys.filePath(name + ".pqkey")));
        QVERIFY(!QFileInfo::exists(source + ".pqk"));
        QCOMPARE(read(source), bytes);
    }

    void missingRequirementsNeverDowngrade() {
        for (bool created : {false, true}) {
            if (created) {
                QVERIFY(Storage::initialize(tools, vault, vaultPass));
                app->refresh();
            }
            QCOMPARE(app->exists(), created);
            QVERIFY(!app->mounted());
            for (int level : {2, 3}) {
                QTRY_VERIFY(row(name) >= 0);
                single->clearNotice();
                single->applyLevel(row(name), level);
                QVERIFY(!single->busy() && single->failed());
                QVERIFY2(single->note().contains("vault", Qt::CaseInsensitive), qPrintable(single->note()));
                QCOMPARE(read(source), bytes);
                QVERIFY(!QFileInfo::exists(source + ".age"));
            }
        }
        QVERIFY2(openVault(), qPrintable(app->message()));
        QVERIFY(!app->protection()->ninefold());
        QTRY_VERIFY(row(name) >= 0);
        single->clearNotice();
        single->applyLevel(row(name), 3);
        QVERIFY(!single->busy() && single->failed() && app->canBrowse());
        QVERIFY2(single->note().contains("Ninefold", Qt::CaseInsensitive)
                 || single->note().contains("recover", Qt::CaseInsensitive), qPrintable(single->note()));
        QCOMPARE(read(source), bytes);
        QVERIFY(!QFileInfo::exists(source + ".age"));
        QVERIFY(QDir(Storage::view(tools).path).isEmpty());
        QVERIFY(RecoveryStore(vault.root).history({}).isEmpty());
    }

    void existingVaultOutput() {
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        QVERIFY2(openVault(), qPrintable(app->message()));
        const auto occupied = Storage::view(tools).path + '/' + name + ".age";
        QVERIFY(put(occupied, "existing document"));
        QTRY_VERIFY(row(name) >= 0);
        single->applyLevel(row(name), 2);
        QVERIFY(!single->busy() && single->failed() && !single->note().isEmpty());
        QCOMPARE(read(occupied), QByteArray("existing document"));
        QCOMPARE(read(source), bytes);
        QVERIFY(!QFileInfo::exists(source + ".age"));
    }

    void doubleLock_data() {
        QTest::addColumn<bool>("inside");
        QTest::addColumn<bool>("keep");
        QTest::newRow("outside, remove after confirmation") << false << false;
        QTest::newRow("vault subfolder, keep both") << true << true;
        QTest::newRow("vault subfolder, remove after confirmation") << true << false;
    }

    void doubleLock() {
        QFETCH(bool, inside);
        QFETCH(bool, keep);
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        QVERIFY2(openVault(), qPrintable(app->message()));
        const auto view = Storage::view(tools).path;
        const auto relative = inside ? "Drafts/" + name : name;
        const auto original = inside ? view + '/' + relative : source;
        const auto expected = inside ? bytes + " inside" : bytes;
        if (inside) {
            QVERIFY(QDir(view).mkdir("Drafts") && put(original, expected));
            files->showVault();
            QTRY_VERIFY(files->inVault() && row("Drafts") >= 0);
            files->enter(row("Drafts"));
            QTRY_VERIFY(files->inVault() && row(name) >= 0);
        }
        QVERIFY2(seal(2), qPrintable(single->note()));
        QTRY_COMPARE_WITH_TIMEOUT(single->phase(), QString("confirm"), 30000);
        QCOMPARE(read(original), expected);
        const auto encrypted = view + '/' + relative + ".age";
        QVERIFY(read(encrypted).startsWith("age-encryption.org/v1\n"));
        QVERIFY(!QFileInfo::exists(source + ".age"));
        if (keep) single->keepBoth();
        else single->removeOriginal();
        QTRY_VERIFY(!app->busy() && !files->busy());
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QCOMPARE(QFileInfo::exists(original), keep);
        QVERIFY(!QFileInfo::exists(source + ".age"));
        app->lock();
        QTRY_VERIFY(!app->busy() && !app->mounted());
        QVERIFY2(openVault(), qPrintable(app->message()));
        const auto plain = Storage::view(tools).path + '/' + relative;
        if (keep) QCOMPARE(read(plain), expected);
        else QVERIFY(!QFileInfo::exists(plain));
        checkExport(relative, expected);
    }

    void recoveryPolicyChangedAfterReview() {
        QTemporaryDir offline;
        QVERIFY(offline.isValid());
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        const auto id = VaultCatalog::keyFor(vault);
        RecoveryStore store(vault.root);
        RecoveryStore::Policy policy;
        QVERIFY(!store.makeKit(location(offline.path()), policy.recipient).isEmpty());
        QVERIFY(store.configure(vault, id, policy));
        QVERIFY2(openVault(), qPrintable(app->message()));
        single->applyLevel(row(name), 3);
        QCOMPARE(single->phase(), QString("prompt"));
        // A settings change while the confirmation is open requires fresh review.
        policy.recipient.clear();
        QVERIFY(store.configure(vault, id, policy));
        QVERIFY(!single->submit(filePass, filePass));
        QVERIFY(single->failed() && app->canBrowse());
        QCOMPARE(read(source), bytes);
        QVERIFY(!QFileInfo::exists(source + ".age"));
        QVERIFY(QDir(Storage::view(tools).path).isEmpty());
        QVERIFY(store.history(id).isEmpty());
    }

    void withRecovery_data() {
        QTest::addColumn<bool>("blockLock");
        QTest::addColumn<bool>("changed");
        QTest::newRow("recover from five stores") << false << false;
        QTest::newRow("open document, finish backup after restart") << true << false;
        QTest::newRow("open document, changed vault blocks finish") << true << true;
    }

    void withRecovery() {
        QFETCH(bool, blockLock);
        QFETCH(bool, changed);
        QTemporaryDir offline, replacement;
        QVERIFY(offline.isValid() && replacement.isValid());
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        const auto id = VaultCatalog::keyFor(vault);
        RecoveryStore store(vault.root);
        RecoveryStore::Policy policy;
        const auto kit = store.makeKit(location(offline.path()), policy.recipient);
        policy.guard = !blockLock;
        QVERIFY(!kit.isEmpty() && store.configure(vault, id, policy));
        if (policy.guard) QVERIFY(VaultGuard::protect(vault.cipher()));
        QVERIFY2(openVault(), qPrintable(app->message()));
        auto *protection = app->protection();
        QVERIFY(protection->ninefold() && !protection->automatic() && !protection->enrolled());
        QVERIFY(store.history(id).isEmpty());
        QFile held(Storage::view(tools).path + "/In use");
        if (blockLock) {
            QVERIFY(put(held.fileName(), "open document"));
            QVERIFY(held.open(QIODevice::ReadOnly));
        }
        QVERIFY2(seal(3), qPrintable(single->note()));
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 30000);
        QCOMPARE(read(source), bytes);
        QVERIFY(!QFileInfo::exists(source + ".age"));
        if (blockLock) {
            QVERIFY(app->mounted() && app->failed());
            QVERIFY2(single->failed() && !single->note().isEmpty(), qPrintable(single->note()));
            const auto ciphertext = read(Storage::view(tools).path + '/' + name + ".age");
            QVERIFY(ciphertext.startsWith("age-encryption.org/v1\n"));
            QVERIFY(store.history(id).isEmpty());
            QVERIFY2(single->note().contains("Backup pending"), qPrintable(single->note()));
            QVERIFY(protection->backupPending());
            QVERIFY(!protection->finishBackup()); // The vault is still open.
            held.close();
            app->lock();
            QTRY_VERIFY(!app->busy() && !app->mounted() && !protection->busy());
            QVERIFY(store.history(id).isEmpty());
            QVERIFY(protection->backupPending());

            // The pending record survives a restart of the application.
            app.reset();
            app = std::make_unique<Backend>(tools, vault.root);
            app->m_volumes.m_mountInfo = runtime.filePath("empty-mountinfo");
            app->refresh();
            single = app->singleFile();
            files = app->files();
            protection = app->protection();
            QTRY_VERIFY(!app->busy() && !protection->busy() && protection->backupPending());

            if (changed) {
                QVERIFY2(openVault(), qPrintable(app->message()));
                QVERIFY(put(Storage::view(tools).path + "/Later edit", "changed after approval"));
                app->lock();
                QTRY_VERIFY(!app->busy() && !app->mounted() && !protection->busy());
            }
            QVERIFY(protection->finishBackup());
            QTRY_VERIFY_WITH_TIMEOUT(!protection->busy(), 30000);
            if (changed) {
                QVERIFY(protection->failed());
                QVERIFY(store.history(id).isEmpty());
            } else {
                QVERIFY2(!protection->failed(), qPrintable(protection->note()));
                QVERIFY(!protection->backupPending());
                QCOMPARE(store.history(id).size(), 1);
                QCOMPARE(store.history(id).first().recipient, policy.recipient);
                QVERIFY(!protection->finishBackup());
                QCOMPARE(store.history(id).size(), 1);
            }
            // Finishing never encrypts again or touches the original.
            QVERIFY2(openVault(), qPrintable(app->message()));
            QCOMPARE(read(Storage::view(tools).path + '/' + name + ".age"), ciphertext);
            QCOMPARE(read(source), bytes);
            QVERIFY(!QFileInfo::exists(source + ".age"));
            return;
        }
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QVERIFY2(!protection->failed(), qPrintable(protection->note()));
        QVERIFY(app->known() && !app->mounted() && !Storage::view(tools).open());
        QVERIFY(protection->guarded() && VaultGuard::isProtected(vault.cipher()));
        QVERIFY(!protection->backupPending());
        const auto versions = store.history(id);
        QCOMPARE(versions.size(), 1);
        const auto version = versions.first();
        QCOMPARE(version.recipient, policy.recipient);
        // The exact tree approved before locking is required for a file backup.
        auto otherTree = version.hash;
        QVERIFY(!otherTree.isEmpty());
        otherTree[0] ^= 1;
        QCOMPARE(store.save(vault, id, policy, {}, true, otherTree), RecoveryStore::Result::Changed);
        QCOMPARE(store.history(id).size(), 1);
        QVERIFY(!version.receipt.isEmpty() && VaultGuard::isProtected(version.path));
        QCOMPARE(QDir(version.path + "/data").entryList({"store-*"}, QDir::Files).size(), 9);

        // A new machine gets one signed manifest, five stores and the offline kit.
        const auto package = replacement.filePath(version.id);
        QVERIFY(QDir().mkpath(package + "/data"));
        QVERIFY(QFile::copy(version.path + "/record-3", package + "/record-3"));
        for (int n : {2, 3, 5, 7, 9}) {
            const auto suffix = "/data/store-" + QString::number(n);
            QVERIFY(QFile::copy(version.path + suffix, package + suffix));
        }
        RecoveryStore fresh(replacement.path());
        // Keep the backing directory alive through cleanup() even if an assertion fails.
        const auto destination = home.filePath("restored");
        QVERIFY(QDir().mkpath(destination));
        QString restored;
        QCOMPARE(fresh.recover(package, kit, location(destination), restored), RecoveryStore::Result::Saved);
        QVERIFY(restored.startsWith(destination + '/'));
        QVERIFY(app->selectFolder(restored));
        QVERIFY2(openVault(), qPrintable(app->message()));
        QCOMPARE(app->folderRoot(), restored);
        QVERIFY(!QFileInfo::exists(Storage::view(tools).path + '/' + name));
        checkExport(name, bytes);
    }

    void resilientNeverDowngrades() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys, offline;
        QVERIFY(keys.isValid() && offline.isValid());
        picker.source = keys.path();
        const int folders = picker.folderCalls;
        const auto refused = [&](const Storage::Location &target, const QString &reason) {
            single->clearNotice();
            if (!QTest::qWaitFor([&] { return row(name) >= 0; })) return false;
            single->applyFrom(files, row(name), 5, target);
            return !single->busy() && single->failed() && !single->resilient()
                && single->note().contains(reason, Qt::CaseInsensitive)
                && picker.folderCalls == folders && untouched(keys.path());
        };
        QVERIFY2(refused({}, "vault"), qPrintable(single->note()));
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        app->refresh();
        QVERIFY2(refused({}, "Unlock"), qPrintable(single->note()));
        QVERIFY2(openVault(), qPrintable(app->message()));
        const auto view = Storage::view(tools).path;
        QVERIFY(QDir(view).mkdir("Archive"));
        QVERIFY2(refused(vaultFolder(), "Ninefold"), qPrintable(single->note()));

        const auto id = VaultCatalog::keyFor(vault);
        RecoveryStore store(vault.root);
        RecoveryStore::Policy policy;
        QVERIFY(!store.makeKit(location(offline.path()), policy.recipient).isEmpty());
        app->lock();
        QTRY_VERIFY(!app->busy() && !app->mounted());
        QVERIFY(store.configure(vault, id, policy));
        // Settings written outside the app are read by a new controller.
        app.reset();
        app = std::make_unique<Backend>(tools, vault.root);
        app->m_volumes.m_mountInfo = runtime.filePath("empty-mountinfo");
        app->refresh();
        single = app->singleFile();
        files = app->files();
        QVERIFY2(openVault(), qPrintable(app->message()));
        files->chooseLocalFolder(QFileInfo(source).path());
        QTRY_VERIFY(row(name) >= 0 && !files->inVault());
        // No target, a local folder, or a stale folder is never replaced by a default.
        QVERIFY2(refused({}, "destination vault folder"), qPrintable(single->note()));
        QVERIFY2(refused(Backend::folderAt(offline.path(), runtime.path()), "destination vault folder"), qPrintable(single->note()));
        auto stale = vaultFolder();
        ++stale.inode;
        QVERIFY2(refused(stale, "destination vault folder"), qPrintable(single->note()));

        // An existing vault name stops the job before any key is created.
        const auto occupied = vaultFolder().root + '/' + name + ".pqk";
        QVERIFY(put(occupied, "existing archive"));
        single->clearNotice();
        single->applyFrom(files, row(name), 5, vaultFolder());
        QTRY_VERIFY(!single->busy());
        QVERIFY(single->failed() && untouched(keys.path()));
        QCOMPARE(read(occupied), QByteArray("existing archive"));
        QVERIFY(store.history(id).isEmpty() && app->canBrowse());
    }

    void resilientReviewIsHonestAndCancellable() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys, offline;
        QVERIFY(keys.isValid() && offline.isValid());
        Ninefold nine;
        QVERIFY2(ninefoldVault(offline.path(), nine), qPrintable(app->message()));
        QVERIFY2(promptResilient(keys.path()), qPrintable(single->note()));
        const auto first = single->description();
        for (const auto &part : {"Experimental", "original stays", "extra copy", "/Archive", "lock that vault",
                                 "entire vault", "Ninefold", "keys are not included"})
            QVERIFY2(first.contains(part), part);
        QVERIFY(first.contains(keys.path()));
        QVERIFY(single->submit(filePass, filePass) && single->recoveryPrompt());
        QVERIFY(single->description().contains(name + ".recovery.pqkey"));
        QVERIFY(!single->submit(filePass, filePass));
        single->cancel();
        QVERIFY(!single->busy() && !single->resilient() && untouched(keys.path()) && app->canBrowse());

        // A plain post-quantum lock must not inherit any Resilient step.
        single->applyLevel(row(name), 4);
        QTRY_COMPARE(single->phase(), QString("prompt"));
        QVERIFY(!single->resilient() && !single->description().contains("Ninefold"));
        single->cancel();

        // Changed settings during the review need a new review.
        QVERIFY2(promptResilient(keys.path()), qPrintable(single->note()));
        nine.policy.recipient.clear();
        QVERIFY(RecoveryStore(vault.root).configure(vault, nine.id, nine.policy));
        QVERIFY(!single->submit(filePass, filePass));
        QVERIFY(single->failed() && !single->busy() && untouched(keys.path()));
        QVERIFY(QDir(vaultFolder().root).isEmpty());
    }

    void resilient_data() {
        QTest::addColumn<bool>("blockLock");
        QTest::newRow("verified backup, recover five stores") << false;
        QTest::newRow("open document, finish backup later") << true;
    }

    void resilient() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QFETCH(bool, blockLock);
        QTemporaryDir keys, offline, replacement;
        QVERIFY(keys.isValid() && offline.isValid() && replacement.isValid());
        Ninefold nine;
        QVERIFY2(ninefoldVault(offline.path(), nine), qPrintable(app->message()));
        RecoveryStore store(vault.root);
        auto *protection = app->protection();
        QFile held(Storage::view(tools).path + "/In use");
        if (blockLock) {
            QVERIFY(put(held.fileName(), "open document"));
            QVERIFY(held.open(QIODevice::ReadOnly));
        }
        double previous = -1;
        bool monotone = true;
        QObject observer;
        connect(single, &SingleFile::progressChanged, &observer, [&] {
            const auto fraction = single->progress();
            if (fraction == -1) return;
            monotone = monotone && fraction >= previous && fraction <= 1;
            previous = fraction;
        });
        QVERIFY2(promptResilient(keys.path()), qPrintable(single->note()));
        QVERIFY2(submitResilient(), qPrintable(single->note()));
        QVERIFY(single->phase() == "working" && single->level() == 4 && single->resilient());
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 90000);
        QVERIFY(monotone && !single->resilient());

        const auto archive = read(source + ".pqk");
        QVERIFY(archive.startsWith("Prokyon-PC1"));
        QCOMPARE(read(source), bytes);
        QVERIFY(!QFileInfo::exists(source + ".age"));
        QCOMPARE(QDir(keys.path()).entryList(QDir::Files).size(), 2);
        QVERIFY(single->note().contains(keys.path()));
        if (blockLock) {
            QVERIFY(app->mounted() && single->failed());
            QVERIFY2(single->note().contains("Backup pending"), qPrintable(single->note()));
            QCOMPARE(read(vaultFolder().root + '/' + name + ".pqk"), archive);
            QVERIFY(store.history(nine.id).isEmpty() && protection->backupPending());
            QVERIFY(!app->canBrowse()); // The lock attempt revoked access.
            held.close();
            app->lock();
            QTRY_VERIFY(!app->busy() && !app->mounted() && !protection->busy());

            // After unlocking, a second job must not replace the pending record.
            QVERIFY2(openVault(), qPrintable(app->message()));
            files->chooseLocalFolder(QFileInfo(source).path());
            QTRY_VERIFY(row(name) >= 0);
            single->applyFrom(files, row(name), 5, vaultFolder());
            QVERIFY(!single->busy() && single->failed() && single->note().contains("pending backup"));
            app->lock();
            QTRY_VERIFY(!app->busy() && !app->mounted() && !protection->busy());
            QVERIFY(store.history(nine.id).isEmpty() && protection->backupPending());
            QVERIFY(protection->finishBackup());
            QTRY_VERIFY_WITH_TIMEOUT(!protection->busy(), 30000);
            QVERIFY2(!protection->failed(), qPrintable(protection->note()));
        } else {
            QVERIFY2(!single->failed(), qPrintable(single->note()));
            QVERIFY(single->note().contains("Ninefold backup verified"));
        }
        QVERIFY(!protection->backupPending() && !app->mounted() && !Storage::view(tools).open());
        const auto versions = store.history(nine.id);
        QCOMPARE(versions.size(), 1);
        QCOMPARE(versions.first().recipient, nine.policy.recipient);

        // Recover the vault from five stores. It holds the same archive, no
        // readable original and neither key.
        const auto package = replacement.filePath(versions.first().id);
        QVERIFY(QDir().mkpath(package + "/data"));
        QVERIFY(QFile::copy(versions.first().path + "/record-3", package + "/record-3"));
        for (int n : {1, 2, 4, 6, 8}) {
            const auto suffix = "/data/store-" + QString::number(n);
            QVERIFY(QFile::copy(versions.first().path + suffix, package + suffix));
        }
        const auto destination = home.filePath(QUuid::createUuid().toString(QUuid::Id128));
        QVERIFY(QDir().mkpath(destination));
        QString restored;
        QCOMPARE(RecoveryStore(replacement.path()).recover(package, nine.kit, location(destination), restored),
                 RecoveryStore::Result::Saved);
        QVERIFY(app->selectFolder(restored));
        QVERIFY2(openVault(), qPrintable(app->message()));
        QCOMPARE(QDir(vaultFolder().root).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList{name + ".pqk"});
        QCOMPARE(read(vaultFolder().root + '/' + name + ".pqk"), archive);
    }

    void resilientStops_data() {
        QTest::addColumn<QString>("when");
        QTest::addColumn<bool>("autoLock");
        QTest::newRow("cancel during encryption") << "encrypting" << false;
        QTest::newRow("auto-lock during encryption") << "encrypting" << true;
        QTest::newRow("cancel after local save") << "saved" << false;
        QTest::newRow("auto-lock after local save") << "saved" << true;
        QTest::newRow("vault name taken after review") << "occupied" << false;
    }

    void resilientStops() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QFETCH(QString, when);
        QFETCH(bool, autoLock);
        QTemporaryDir keys, offline;
        QVERIFY(keys.isValid() && offline.isValid());
        Ninefold nine;
        QVERIFY2(ninefoldVault(offline.path(), nine), qPrintable(app->message()));
        QVERIFY(growSource());
        const auto archive = source + ".pqk";
        const auto copy = vaultFolder().root + '/' + name + ".pqk";
        QVERIFY2(promptResilient(keys.path()), qPrintable(single->note()));
        QVERIFY2(submitResilient(), qPrintable(single->note()));
        single->togglePause();
        QTRY_VERIFY_WITH_TIMEOUT(single->paused(), 30000);
        QVERIFY(!QFileInfo::exists(archive) && single->canCancel());
        if (when == "occupied") QVERIFY(put(copy, "existing archive"));
        if (when != "encrypting") {
            single->togglePause();
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(archive), 90000);
        }
        if (autoLock) app->autoLock();
        else if (when != "occupied") single->cancel();
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 60000);
        QVERIFY(!single->resilient() && !app->protection()->backupPending());
        QCOMPARE(app->mounted(), !autoLock);
        QCOMPARE(!single->lockNotice().isEmpty(), autoLock);
        if (autoLock) QVERIFY(!single->lockNotice().contains(name) && !single->lockNotice().contains(keys.path()));
        const bool saved = when != "encrypting";
        QCOMPARE(QFileInfo::exists(archive), saved);
        QCOMPARE(QDir(keys.path()).entryList(QDir::Files).size(), saved ? 2 : 0);
        QVERIFY2(single->note().contains(saved ? "no Ninefold backup was made" : "No encrypted copy or keys were saved."),
                 qPrintable(single->note()));
        QCOMPARE(single->failed(), when == "occupied");
        QVERIFY(QFileInfo(source).size() > 64 * 1024 * 1024);
        QVERIFY(RecoveryStore(vault.root).history(nine.id).isEmpty());
        if (autoLock) QVERIFY2(openVault(), qPrintable(app->message()));
        const auto contents = QDir(vaultFolder().root).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
        if (when == "occupied") {
            QCOMPARE(read(copy), QByteArray("existing archive"));
            QCOMPARE(contents.size(), 1);
        } else QVERIFY2(contents.isEmpty(), qPrintable(contents.join(' ')));
    }

    void protectedBatch() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys, fresh;
        const QString other = "Second.bin", folder = QFileInfo(source).path();
        QVERIFY(keys.isValid() && fresh.isValid() && put(folder + '/' + other, bytes));
        QVERIFY(openDesk());
        auto *desk = app->desk();
        const auto view = Storage::view(tools).path + '/';
        QCOMPARE(desk->local()->rows().size(), 2);
        picker.source = keys.path();
        QVERIFY(desk->prepare({0, 1}, false));
        QVERIFY(desk->sendProtected(true));
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY(single->submit(filePass, filePass));
        single->cancel();
        QVERIFY(!single->busy() && app->mounted() && untouched(keys.path()));
        const auto clash = keys.filePath(other + ".recovery.pqkey");
        QVERIFY(put(clash, "already saved"));
        QVERIFY(desk->prepare({0, 1}, false));
        QVERIFY(desk->sendProtected(true));
        QTRY_VERIFY(!single->busy());
        QVERIFY(single->failed() && read(clash) == "already saved");
        QVERIFY(!QFileInfo::exists(view + name + ".pqk"));
        picker.source = fresh.path();
        QVERIFY(desk->prepare({0, 1}, false));
        QVERIFY(desk->sendProtected(true));
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY2(submitResilient(), qPrintable(single->note()));
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !app->mounted(), 60000);
        QVERIFY2(desk->notice().contains("Back up") && desk->notice().contains("2"), qPrintable(desk->notice()));
        QVERIFY(openVault());
        const auto root = Storage::view(tools).path + '/';
        for (const auto &leaf : {name, other}) {
            QCOMPARE(read(folder + '/' + leaf), bytes);
            QVERIFY(!QFileInfo::exists(root + leaf));
            QVERIFY(!read(root + leaf + ".pqk").isEmpty());
            QVERIFY(!read(fresh.filePath(leaf + ".pqkey")).isEmpty());
            QVERIFY(!read(fresh.filePath(leaf + ".recovery.pqkey")).isEmpty());
        }
        QVERIFY(read(root + name + ".pqk") != read(root + other + ".pqk"));
        QVERIFY(read(fresh.filePath(name + ".pqkey")) != read(fresh.filePath(other + ".pqkey")));
    }

    void protectedDocument_data() {
        QTest::addColumn<bool>("disconnect");
        QTest::newRow("lock after restore") << false;
        QTest::newRow("unmount before cancellation notice") << true;
    }

    void protectedDocument() {
        QFETCH(bool, disconnect);
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys, output;
        QVERIFY(keys.isValid() && output.isValid() && openDesk());
        auto *desk = app->desk();
        const auto path = Storage::view(tools).path + "/New.txt";
        QSignalSpy saved(desk, &Workspace::saved);
        picker.source = keys.path();
        QVERIFY(desk->beginDraft());
        QVERIFY(desk->saveProtected("New.txt", "txt", "draft"));
        QTRY_VERIFY(single->phase() == "prompt");
        single->cancel();
        QVERIFY(!saved.size() && !QFileInfo::exists(path));
        QVERIFY(desk->saveProtected("New.txt", "txt", "final text"));
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY2(submitResilient(), qPrintable(single->note()));
        QTRY_VERIFY_WITH_TIMEOUT(!single->busy() && !desk->vault()->busy(), 30000);
        QCOMPARE(saved.size(), 1);
        QVERIFY(!QFileInfo::exists(path) && !read(path + ".pqk").isEmpty());
        QCOMPARE(desk->vault()->rows().size(), 1);
        picker.source = output.path();
        picker.nextSource = keys.filePath("New.txt.recovery.pqkey");
        desk->protect(true, 0, 0);
        QTRY_VERIFY(single->phase() == "prompt");
        if (disconnect) {
            // Request cancellation before the worker launches, then unmount the
            // disposable view before the queued result reaches the desktop.
            QObject listener;
            connect(single, &SingleFile::changed, &listener, [&] {
                if (single->phase() == "working") single->cancel();
            });
            QVERIFY(single->submit(recoveryPass, {}));
            single->m_job.waitForFinished();
            QCOMPARE(single->m_job.result(), IndividualFile::Result::Cancelled);
            QVERIFY(Storage::lock(tools));
            QTRY_VERIFY(!single->busy());
            QVERIFY(single->lockNotice().contains("No restored file was saved"));
            QVERIFY(!single->lockNotice().contains("New.txt") && QDir(output.path()).isEmpty());
            return;
        }
        QVERIFY(single->submit(recoveryPass, {}));
        single->m_job.waitForFinished();
        QCOMPARE(single->m_job.result(), IndividualFile::Result::Ok);
        app->autoLock();
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy() && !app->mounted(), 30000);
        QVERIFY2(!single->failed(), qPrintable(single->note()));
        QVERIFY(single->lockNotice().contains("readable") && !single->lockNotice().contains("New.txt"));
        QVERIFY(!single->lockNotice().contains(output.path()));
        QCOMPARE(read(output.filePath("Restored New.txt")), QByteArray("final text"));
    }

    void protectedInbox() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid() && openDesk());
        auto *desk = app->desk();
        const auto folder = QFileInfo(source).path() + '/';
        const auto view = Storage::view(tools).path + '/';
        picker.source = keys.path();
        QVERIFY2(desk->startProtectedInbox(), qPrintable(desk->notice()));
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY2(submitResilient(), qPrintable(single->note()));
        auto *inbox = desk->inbox();
        QTRY_VERIFY(inbox->ready());
        QVERIFY(put(folder + "New.bin", bytes));
        QVERIFY(put(folder + "Skip.pqk", bytes) && put(folder + "Skip.age", bytes));
        QVERIFY(put(folder + "Conflict", bytes) && put(keys.filePath("Conflict.pqkey"), "keep"));
        QVERIFY(put(folder + "Shared", bytes));
        QVERIFY(!::chmod(QFile::encodeName(folder + "Shared"), 0664));
        QTRY_VERIFY_WITH_TIMEOUT(inbox->verified() == 1 && inbox->skipped() >= 2 && !desk->running(), 45000);
        QCOMPARE(inbox->skipped(), 2);
        QVERIFY(inbox->issues().join(' ').contains("write access"));
        QVERIFY(inbox->issues().join(' ').contains("already exists"));
        QCOMPARE(read(keys.filePath("Conflict.pqkey")), QByteArray("keep"));
        QCOMPARE(read(folder + "New.bin"), bytes);
        QVERIFY(!read(view + "New.bin.pqk").isEmpty() && !QFileInfo::exists(view + "New.bin"));
        QVERIFY(!QFileInfo::exists(view + name + ".pqk"));
        QVERIFY(!read(keys.filePath("New.bin.recovery.pqkey")).isEmpty());
        // Deliver a stable synthetic candidate without another quiet-window delay.
        // Let the real worker publish it, then lock before it reports completion.
        QVERIFY(put(folder + "Pending.bin", bytes));
        desk->local()->refresh();
        QTRY_VERIFY(!desk->local()->busy());
        QVariantMap pending;
        for (const auto &row : desk->local()->rows())
            if (row.toMap().value("name") == "Pending.bin") pending = row.toMap();
        QVERIFY(!pending.isEmpty());
        emit inbox->candidate(pending);
        QVERIFY(desk->running());
        app->m_job.waitForFinished();
        QVERIFY(app->m_job.result());
        app->autoLock();
        QTRY_VERIFY(!app->mounted() && !inbox->active() && !app->busy());
        QVERIFY2(desk->notice().contains("Back up") && desk->notice().contains("1 of 1"), qPrintable(desk->notice()));
        QVERIFY(!desk->notice().contains("Pending.bin") && !desk->notice().contains(keys.path()));
        QVERIFY(!read(keys.filePath("Pending.bin.recovery.pqkey")).isEmpty());
    }

    void protectedEntryPoints() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid() && openDesk());
        auto *desk = app->desk();
        picker.source = keys.path();
        QVERIFY(desk->protectSelection(false, {0}));
        QTRY_VERIFY(single->phase() == "prompt");
        QCOMPARE(single->level(), 4);
        single->cancel();
        QVERIFY(desk->offer(source));
        QVERIFY(desk->protectRequest());
        QTRY_VERIFY(single->phase() == "prompt");
        QCOMPARE(single->level(), 4);
        single->cancel();
        desk->activate(false);
        picker.source = source;
        picker.nextSource = keys.path();
        app->chooseProtectedFile();
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY(untouched(keys.path()));
        QVERIFY2(submitResilient(), qPrintable(single->note()));
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 30000);
        QVERIFY2(app->copied(), qPrintable(single->note()));
        QVERIFY(!desk->vault()->hasFolder());
        const auto dest = Storage::view(tools).path + '/' + name;
        QVERIFY(!QFileInfo::exists(dest) && !read(dest + ".pqk").isEmpty());
        QCOMPARE(read(source), bytes);
        QVERIFY(put(Storage::view(tools).path + "/Later.txt", "later"));
        desk->activate(true);
        QTRY_VERIFY(!desk->vault()->busy() && desk->vault()->rows().size() == 2);
    }

    void protectedBatchChangedBeforeStart() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        const auto extra = QFileInfo(source).path() + "/Second.txt";
        QVERIFY(keys.isValid() && put(extra, "initial") && openDesk());
        auto *desk = app->desk();
        picker.source = keys.path();
        QVERIFY(desk->prepare({0, 1}, false) && desk->sendProtected(true));
        QTRY_VERIFY(single->phase() == "prompt");
        QCOMPARE(single->m_more.size(), 1);
        QFile changed(single->m_more.first().source);
        QVERIFY(changed.open(QIODevice::Append) && changed.write(" edited") == 7);
        changed.close();
        QVERIFY(submitResilient());
        QTRY_VERIFY_WITH_TIMEOUT(!app->busy(), 10000);
        QVERIFY(single->failed() && single->note().contains("0 of 2") && app->mounted());
        QVERIFY(QDir(keys.path()).isEmpty());
        QVERIFY(QDir(Storage::view(tools).path).entryList(QDir::Files).isEmpty());
    }

    void protectedBatchCancelAfterPublication() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid() && put(QFileInfo(source).path() + "/Second.txt", bytes) && openDesk());
        auto *desk = app->desk();
        picker.source = keys.path();
        QVERIFY(desk->prepare({0, 1}, false) && desk->sendProtected(true));
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY(submitResilient());
        // Deliver cancel after publication but before the queued finished handler.
        single->m_job.waitForFinished();
        QCOMPARE(single->m_job.result(), IndividualFile::Result::Ok);
        single->cancel();
        QTRY_VERIFY(!app->busy());
        QVERIFY(!single->failed() && single->note().contains("2 of 2") && app->mounted());
        QCOMPARE(QDir(keys.path()).entryList(QDir::Files).size(), 4);
        QCOMPARE(read(source), bytes);
    }

    void protectedLockDuringPublication() {
        if (!single->pqAvailable()) QSKIP("Post-quantum file runtime unavailable");
        QTemporaryDir keys;
        QVERIFY(keys.isValid() && openDesk());
        auto *desk = app->desk();
        picker.source = keys.path();
        QVERIFY(desk->prepare({0}, false) && desk->sendProtected(false));
        QTRY_VERIFY(single->phase() == "prompt");
        QVERIFY(submitResilient());
        single->m_job.waitForFinished();
        QCOMPARE(single->m_job.result(), IndividualFile::Result::Ok);
        app->autoLock();
        QTRY_VERIFY(!app->busy() && !app->mounted());
        QVERIFY(single->lockNotice().contains("1 of 1") && single->lockNotice().contains("Back up"));
        QVERIFY(!single->lockNotice().contains(name) && !single->lockNotice().contains(keys.path()));
        QCOMPARE(QDir(keys.path()).entryList(QDir::Files).size(), 2);
        QCOMPARE(read(source), bytes);
    }

    void portableVaultWorker_data() {
        QTest::addColumn<bool>("inside");
        QTest::newRow("local source and owner restore") << false;
        QTest::newRow("vault source and recovery restore") << true;
    }

    void portableVaultWorker() {
        if (!IndividualFile::portableAvailable()) QSKIP("Post-quantum file runtime unavailable");
        using IndividualFile::Result;
        QFETCH(bool, inside);
        QTemporaryDir keys, restored;
        QVERIFY(keys.isValid() && restored.isValid());
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        QVERIFY2(openVault(), qPrintable(app->message()));
        QVERIFY(QDir(Storage::view(tools).path).mkdir("Archive"));
        const auto folder = vaultFolder();
        QVERIFY(folder.inode && folder.current());
        IndividualFile::PortableFile job;
        job.seal = true;
        job.vaultFolder = folder;
        job.sourceInVault = inside;
        job.source = inside ? folder.root + '/' + name : source;
        auto expected = bytes;
        if (inside) {
            // Force more than one copy and read-back chunk after compression.
            QRandomGenerator random(42);
            QList<quint32> block(128 * 1024);
            random.fillRange(block.data(), block.size());
            expected.append(reinterpret_cast<const char *>(block.constData()), block.size() * sizeof(quint32));
            QVERIFY(put(job.source, expected));
            QVERIFY(IndividualFile::identifyVault(job.source, folder.mountId, job.token));
        } else {
            QVERIFY(IndividualFile::identify(job.source, job.token));
        }
        job.keyFolder = Backend::folderAt(keys.path(), runtime.path());
        job.keyPath = keys.filePath(name + ".pqkey");
        const auto archive = folder.root + '/' + name + ".pqk";
        QCOMPARE(job.output(), archive);
        QVERIFY(job.ready());
        auto invalid = job;
        invalid.sourceInVault = !inside;
        QVERIFY(!invalid.ready());
        invalid = job;
        ++invalid.vaultFolder.inode;
        QVERIFY(!invalid.ready());
        invalid = job;
        invalid.vaultFolder = Backend::folderAt(restored.path(), runtime.path());
        QVERIFY(!invalid.ready());
        invalid = job;
        invalid.keyFolder = folder;
        invalid.keyPath = folder.root + '/' + name + ".pqkey";
        QVERIFY(!invalid.ready());

        const auto owner = filePass.toUtf8(), recovery = recoveryPass.toUtf8();
        QVERIFY(put(archive, "occupied"));
        QCOMPARE(IndividualFile::processPortable(job, owner, recovery, nullptr), Result::Exists);
        QCOMPARE(read(archive), QByteArray("occupied"));
        QVERIFY(QDir(keys.path()).isEmpty() && QFile::remove(archive));
        IndividualFile::StreamControl control;
        QString stamp;
        QCOMPARE(IndividualFile::processPortable(job, owner, recovery, nullptr, &control, &stamp), Result::Ok);
        QCOMPARE(control.done.load(), control.total.load());
        QVERIFY(!stamp.isEmpty() && !QFileInfo::exists(source + ".pqk"));
        const auto encrypted = read(archive);
        QVERIFY(!encrypted.isEmpty() && encrypted != expected);
        const auto primary = read(job.keyPath), backup = read(job.recoveryPath());
        QVERIFY(!primary.isEmpty() && !backup.isEmpty() && primary != backup);
        const auto entries = QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot;
        QCOMPARE(QDir(keys.path()).entryList(entries).size(), 2);
        QCOMPARE(QDir(folder.root).entryList(entries).size(), inside ? 2 : 1);

        IndividualFile::PortableFile restore;
        restore.sourceInVault = true;
        restore.vaultFolder = folder;
        restore.source = archive;
        QVERIFY(IndividualFile::identifyVault(archive, folder.mountId, restore.token));
        restore.keyFolder = job.keyFolder;
        restore.keyPath = inside ? job.recoveryPath() : job.keyPath;
        QVERIFY(IndividualFile::identify(restore.keyPath, restore.keyToken));
        QVERIFY(restore.output().isEmpty() && !restore.ready());
        restore.restoreFolder = folder;
        QVERIFY(!restore.ready());
        restore.restoreFolder = Backend::folderAt(restored.path(), runtime.path());
        QCOMPARE(restore.output(), restored.filePath("Restored " + name));
        QVERIFY(restore.ready());
        invalid = restore;
        ++invalid.restoreFolder.inode;
        QVERIFY(!invalid.ready());
        invalid = restore;
        invalid.vaultFolder = {};
        QVERIFY(!invalid.ready());

        const auto &pass = inside ? recovery : owner;
        const auto &wrong = inside ? owner : recovery;
        QCOMPARE(IndividualFile::processPortable(restore, wrong, {}, nullptr), Result::Invalid);
        QVERIFY(QDir(restored.path()).entryList(entries).isEmpty());
        QCOMPARE(IndividualFile::processPortable(restore, pass, {}, nullptr), Result::Ok);
        QCOMPARE(IndividualFile::processPortable(restore, pass, {}, nullptr), Result::Exists);
        QCOMPARE(read(restore.output()), expected);
        QCOMPARE(read(job.source), expected);
        QCOMPARE(read(archive), encrypted);
        QCOMPARE(read(job.keyPath), primary);
        QCOMPARE(read(job.recoveryPath()), backup);
        QCOMPARE(QDir(folder.root).entryList(entries).size(), inside ? 2 : 1);
    }

    void documentMemoryFiles() {
        const QString note = "Synthetic text — 雪\n";
        for (const QString type : {"txt", "md", "markdown", "odt", "ods"}) {
            const bool office = type == "odt" || type == "ods";
            const int fd = VaultWrite::sealedDocument("Sample." + type, type, office ? QString{} : note);
            QVERIFY(fd >= 0);
            const auto close = qScopeGuard([&] { ::close(fd); });
            QVERIFY(VaultWrite::isSealedDocument(fd));
            QVERIFY(::pwrite(fd, "x", 1, 0) < 0);
            QVERIFY(::ftruncate(fd, 0) < 0);
            QFile contents;
            QVERIFY(contents.open(fd, QIODevice::ReadOnly));
            const auto data = contents.readAll();
            if (office) {
                const QByteArray kind = type == "ods" ? "spreadsheet" : "text";
                QVERIFY(data.contains("application/vnd.oasis.opendocument." + kind));
            } else QCOMPARE(data, note.toUtf8());
        }
        QCOMPARE(VaultWrite::sealedDocument("Folder", "folder", {}), -1);
        QCOMPARE(VaultWrite::sealedDocument("A.odt", "odt", note), -1);
        QCOMPARE(VaultWrite::sealedDocument("A.txt", "md", note), -1);
        QCOMPARE(VaultWrite::sealedDocument("../A.md", "md", note), -1);
        QCOMPARE(VaultWrite::sealedDocument("A.md", "md", QString(1, QChar::Null)), -1);
        const QString oversized(VaultWrite::MaxTextBytes / 2 + 1, QChar(0xe9));
        QCOMPARE(VaultWrite::sealedDocument("A.md", "md", oversized), -1);
    }

    void portableDocumentWorker() {
        if (!IndividualFile::portableAvailable()) QSKIP("Post-quantum file runtime unavailable");
        using IndividualFile::Result;
        QTemporaryDir keys, restored;
        QVERIFY(keys.isValid() && restored.isValid());
        const QString leaf = "Draft.md", text = "# Synthetic note\n\n雪 — 🔑\n";
        IndividualFile::PortableFile draft;
        draft.vaultFolder = Backend::folderAt(keys.path(), runtime.path());
        QVERIFY(!draft.setDocument(leaf, "md", text));
        QVERIFY(Storage::initialize(tools, vault, vaultPass));
        QVERIFY2(openVault(), qPrintable(app->message()));
        QVERIFY(QDir(Storage::view(tools).path).mkdir("Archive"));
        draft.vaultFolder = vaultFolder();
        QVERIFY(!draft.setDocument(QString(238, 'a') + ".md", "md", text));
        QVERIFY(draft.setDocument(leaf, "md", text));
        QVERIFY(draft.document() && draft.seal && !draft.sourceInVault && !draft.token.isEmpty());
        QCOMPARE(draft.source, draft.vaultFolder.root + '/' + leaf);
        QCOMPARE(draft.output(), draft.source + ".pqk");
        const auto entries = QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot;
        QVERIFY(QDir(draft.vaultFolder.root).entryList(entries).isEmpty());
        auto job = draft;
        QVERIFY(!draft.setDocument(leaf, "txt", text));
        QVERIFY(!draft.document() && draft.token.isEmpty() && draft.source.isEmpty());
        job.keyFolder = Backend::folderAt(keys.path(), runtime.path());
        job.keyPath = keys.filePath(leaf + ".pqkey");
        QVERIFY(job.document() && job.ready());
        auto invalid = job;
        invalid.sourceInVault = true;
        QVERIFY(!invalid.ready());
        invalid = job;
        invalid.token += 'x';
        QVERIFY(!invalid.ready());
        invalid = job;
        invalid.seal = false;
        QVERIFY(!invalid.ready());
        invalid = job;
        invalid.vaultFolder = {};
        invalid.source = source;
        invalid.keyPath = keys.filePath(name + ".pqkey");
        QVERIFY(IndividualFile::identify(source, invalid.token));
        QVERIFY(!invalid.ready());
        invalid = job;
        ++invalid.vaultFolder.inode;
        QVERIFY(!invalid.ready());

        const auto owner = filePass.toUtf8(), recovery = recoveryPass.toUtf8();
        QVERIFY(put(job.output(), "occupied"));
        QCOMPARE(IndividualFile::processPortable(job, owner, recovery, nullptr), Result::Exists);
        QCOMPARE(read(job.output()), QByteArray("occupied"));
        QVERIFY(QDir(keys.path()).entryList(entries).isEmpty() && QFile::remove(job.output()));
        // A file at the virtual name must never supply or receive the document.
        QVERIFY(put(job.source, "unrelated"));
        QCOMPARE(IndividualFile::processPortable(job, owner, recovery, nullptr), Result::Ok);
        QCOMPARE(read(job.source), QByteArray("unrelated"));
        QCOMPARE(QDir(job.vaultFolder.root).entryList(entries).size(), 2);
        QCOMPARE(QDir(keys.path()).entryList(entries).size(), 2);
        IndividualFile::PortableFile restore;
        restore.sourceInVault = true;
        restore.vaultFolder = job.vaultFolder;
        restore.source = job.output();
        restore.keyFolder = job.keyFolder;
        restore.keyPath = job.recoveryPath();
        restore.restoreFolder = Backend::folderAt(restored.path(), runtime.path());
        QVERIFY(IndividualFile::identifyVault(restore.source, restore.vaultFolder.mountId, restore.token));
        QVERIFY(IndividualFile::identify(restore.keyPath, restore.keyToken));
        QCOMPARE(IndividualFile::processPortable(restore, recovery, {}, nullptr), Result::Ok);
        QCOMPARE(read(restore.output()), text.toUtf8());
    }
};

QTEST_GUILESS_MAIN(FileLevelsTests)
#include "filelevels_tests.moc"
