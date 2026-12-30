#include "recoverystore.h"
#include "vaultcatalog.h"
#include <QDir>
#include <QFile>
#include <QMap>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using namespace Storage;
using Policy = RecoveryStore::Policy;
using Records = QMap<QString, QByteArray>;

// One disposable vault. Each test configures it at "original" with a fresh
// recovery store, then moves it to "restored" as a user would.
class ReconnectTests : public QObject {
    Q_OBJECT
    QTemporaryDir runtime, disk;
    std::unique_ptr<QTemporaryDir> home;
    std::unique_ptr<RecoveryStore> repo;
    const QString original = disk.path() + "/original";
    const QString restored = disk.path() + "/restored";
    Location moved;
    Policy approved;
    QString key;

    static Location at(const QString &path) { return {path, identity(path)}; }

    // Every file in the recovery store, so a refusal cannot silently add,
    // remove or rewrite a record.
    Records records() const {
        Records result;
        const QDir dir(repo->root());
        for (const auto &name : dir.entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::Name)) {
            QFile file(dir.filePath(name));
            result.insert(name, file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("unreadable"));
        }
        return result;
    }
    static void compare(const Policy &a, const Policy &b) {
        QCOMPARE(a.valid, b.valid);
        QCOMPARE(a.configured, b.configured);
        QCOMPARE(a.guard, b.guard);
        QCOMPARE(a.automatic, b.automatic);
        QCOMPARE(a.recipient, b.recipient);
        QCOMPARE(a.target, b.target);
        QCOMPARE(a.pendingTree, b.pendingTree);
    }
    // Proves the refusals came from the condition under test: the same
    // selection still works once that condition is gone.
    void verifyMoves() {
        QVERIFY(repo->reconnect(original, moved, key, approved));
        compare(repo->policy(moved, key), approved);
        QVERIFY(!repo->policy({original, {}}, key).configured);
    }

private slots:
    void initTestCase() {
        QVERIFY(runtime.isValid() && disk.isValid());
        QVERIFY(QDir().mkdir(original));
        const Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
        QVERIFY(initialize(tools, at(original), "just temporary input for reconnect"));
        key = VaultCatalog::keyFor(at(original));
        QCOMPARE(key.size(), 64);
    }
    void init() {
        home = std::make_unique<QTemporaryDir>();
        QVERIFY(home->isValid());
        repo = std::make_unique<RecoveryStore>(home->path());
        Policy settings;
        settings.guard = true;
        settings.target = QByteArray(32, 't');
        QVERIFY(repo->configure(at(original), key, settings));
        approved = repo->policy(at(original), key);
        QVERIFY(approved.valid && approved.configured);
        QVERIFY(QDir().rename(original, restored));
        moved = at(restored);
        QCOMPARE(VaultCatalog::keyFor(moved), key);
    }
    void cleanup() {
        if (!QFileInfo::exists(restored)) return;
        // Only remove what a test put in place of the moved folder.
        const QFileInfo leftover(original);
        if (leftover.isSymLink() || leftover.isFile()) QVERIFY(QFile::remove(original));
        else if (leftover.isDir()) QVERIFY(QDir().rmdir(original));
        QVERIFY(QDir().rename(restored, original));
    }

    void movesApprovedSettings() { verifyMoves(); }

    void refusesExistingOldFolder_data() {
        QTest::addColumn<QString>("kind");
        QTest::newRow("directory") << "directory";
        QTest::newRow("file") << "file";
        QTest::newRow("dangling link") << "link";
    }
    void refusesExistingOldFolder() {
        QFETCH(QString, kind);
        if (kind == "directory") {
            QVERIFY(QDir().mkdir(original));
        } else if (kind == "file") {
            QFile file(original);
            QVERIFY(file.open(QIODevice::WriteOnly));
        } else {
            QVERIFY(QFile::link(disk.path() + "/nowhere", original));
        }
        const auto before = records();
        QVERIFY(!repo->reconnect(original, moved, key, approved));
        QCOMPARE(records(), before);
        compare(repo->policy({original, {}}, key), approved);
        QVERIFY(!repo->policy(moved, key).configured);
        if (kind == "directory") QVERIFY(QDir().rmdir(original));
        else QVERIFY(QFile::remove(original));
        verifyMoves();
    }

    void refusesExistingNewSettings_data() {
        QTest::addColumn<bool>("identical");
        QTest::newRow("different") << false;
        QTest::newRow("identical") << true;
    }
    void refusesExistingNewSettings() {
        QFETCH(bool, identical);
        Policy settings = approved;
        if (!identical) {
            settings.guard = false;
            settings.automatic = true;
            settings.target = QByteArray(32, 'n');
        }
        QVERIFY(repo->configure(moved, key, settings));
        const auto existing = repo->policy(moved, key);
        QVERIFY(existing.valid && existing.configured);
        const auto before = records();
        QVERIFY(!repo->reconnect(original, moved, key, approved));
        QCOMPARE(records(), before);
        compare(repo->policy({original, {}}, key), approved);
        compare(repo->policy(moved, key), existing);
    }

    void refusesInvalidSelection() {
        const auto before = records();
        const auto refuses = [&](const QString &previous, const Location &source, const QString &id,
                                 const Policy &plan) {
            return !repo->reconnect(previous, source, id, plan) && records() == before;
        };
        QVERIFY(refuses({}, moved, key, approved));
        QVERIFY(refuses(disk.path() + "/unknown", moved, key, approved));
        QVERIFY(refuses(restored, moved, key, approved));
        QVERIFY(refuses(original, {}, key, approved));
        QVERIFY(refuses(original, {disk.path() + "/missing", moved.mountId}, key, approved));
        QVERIFY(refuses(original, {restored, moved.mountId + "-stale"}, key, approved));
        QVERIFY(refuses(original, at(disk.path()), key, approved)); // Not a vault.
        QVERIFY(refuses(original, moved, {}, approved));
        QVERIFY(refuses(original, moved, "not-a-vault-id", approved));
        QVERIFY(refuses(original, moved, QString(64, key.startsWith('0') ? '1' : '0'), approved));
        QVERIFY(refuses(original, moved, key, Policy{}));

        // An approval must match every setting the user was shown.
        for (int field = 0; field < 7; ++field) {
            Policy plan = approved;
            if (field == 0) plan.valid = false;
            if (field == 1) plan.configured = false;
            if (field == 2) plan.guard = !plan.guard;
            if (field == 3) plan.automatic = !plan.automatic;
            if (field == 4) plan.target = QByteArray(32, 'x');
            if (field == 5) plan.recipient = QByteArray(32, 'r');
            if (field == 6) plan.pendingTree = QByteArray(32, 'p');
            QVERIFY2(refuses(original, moved, key, plan), qPrintable(QString::number(field)));
        }
        compare(repo->policy({original, {}}, key), approved);
        QVERIFY(!repo->policy(moved, key).configured);
        verifyMoves();
    }
};

QTEST_GUILESS_MAIN(ReconnectTests)
#include "reconnect_tests.moc"
