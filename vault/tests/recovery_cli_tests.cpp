// Runs the real prokyon-recover program on disposable, made-up vaults.
// RECOVERY_CLI, ENGINE and WORKER name the programs under test.
#include "recoverystore.h"
#include "snapshot.h"
#include "vaultcatalog.h"
#include "vaultguard.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

using namespace Storage;
using Result = RecoveryStore::Result;

namespace {
struct Run {
    int code = -1;
    QByteArray out, err;
};
Location location(const QString &path) { return {path, identity(path)}; }
bool put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}
QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
bool mode(const QString &path, mode_t bits) { return !::chmod(QFile::encodeName(path).constData(), bits); }
QStringList entries(const QString &path) {
    return QDir(path).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
}
// Names, modes, modification times and contents of everything in a package.
QByteArray state(const QString &root) {
    QStringList names{root};
    QDirIterator it(root, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) names.append(it.next());
    names.sort();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &name : names) {
        struct stat st{};
        if (::lstat(QFile::encodeName(name).constData(), &st)) return {};
        hash.addData(name.toUtf8() + '\0' + QByteArray::number(st.st_mode) + '\0'
                     + QByteArray::number(qint64(st.st_mtim.tv_sec)) + '.'
                     + QByteArray::number(qint64(st.st_mtim.tv_nsec)) + '\0');
        if (S_ISREG(st.st_mode)) hash.addData(QCryptographicHash::hash(read(name), QCryptographicHash::Sha256));
    }
    return hash.result();
}
} // namespace

class RecoveryCliTests : public QObject {
    Q_OBJECT
    QTemporaryDir base;
    QString cli, standard, nine, verifyKey, recoveryKey, otherVerify, otherRecovery;
    QByteArray standardHash, nineHash;
    Tools tools;
    const QByteArray pass = "just synthetic input for this command";
    int folders = 0;

    QString folder() {
        const auto path = base.filePath("folder-" + QString::number(++folders));
        return QDir().mkdir(path) && mode(path, 0700) ? path : QString{};
    }
    // A fresh, empty profile with no display, bus or session directory.
    Run run(const QStringList &args, const QString &directory = {}) {
        Run result;
        QProcess child;
        QProcessEnvironment env;
        const auto home = folder();
        env.insert("HOME", home);
        env.insert("LANG", "C.UTF-8");
        child.setProcessEnvironment(env);
        if (!directory.isEmpty()) child.setWorkingDirectory(directory);
        child.start(cli, args);
        child.closeWriteChannel();
        if (!child.waitForFinished(60000) || child.exitStatus() != QProcess::NormalExit) {
            child.kill();
            child.waitForFinished();
            return result;
        }
        result = {child.exitCode(), child.readAllStandardOutput(), child.readAllStandardError()};
        if (home.isEmpty() || !entries(home).isEmpty()) result.code = -2; // The profile must stay untouched.
        return result;
    }
    static QStringList args(const QString &package, const QString &key, const QString &to) {
        return {"--package", package, "--key", key, "--to", to};
    }
    // Copies only our own fixture, retaining the private layout.
    QString copyPackage(const QString &source) {
        const auto parent = folder(), target = parent + '/' + QFileInfo(source).fileName();
        QProcess copy;
        copy.start("cp", {"-a", "--", source, target});
        return copy.waitForFinished() && !copy.exitCode() && VaultGuard::allowWrites(target) ? target : QString{};
    }
    // The program must have made exactly one vault, locked and unmodified.
    QString restored(const Run &result, const QString &to, const QByteArray &hash) {
        const auto names = entries(to);
        if (names.size() != 1 || !names.first().startsWith("Prokyon restored ")) return {};
        const auto path = to + '/' + names.first();
        return result.out == path.toUtf8() + '\n' && entries(path) == QStringList{".prokyon-vault"}
            && inspect(location(path)) == State::Ready
            && vaultFingerprint(path + "/.prokyon-vault", identity(path)) == hash ? path : QString{};
    }
    bool holds(const QString &path, const QByteArray &draft) {
        if (unlock(tools, location(path), "wrong synthetic input") || !unlock(tools, location(path), pass)) return false;
        const auto same = read(view(tools).path + "/Draft") == draft
            && read(view(tools).path + "/Folder/Note") == "nested synthetic note";
        return lock(tools) && same;
    }

private slots:
    void initTestCase() {
        cli = qEnvironmentVariable("RECOVERY_CLI");
        QVERIFY2(QFileInfo(cli).isAbsolute() && QFileInfo(cli).isExecutable(), "Set RECOVERY_CLI to prokyon-recover");
        QVERIFY(base.isValid());
        tools = {qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), folder()};
        QVERIFY(available(tools));
        // Do not recursively clean up the runtime unless unmount is confirmed.
        base.setAutoRemove(false);
        const auto source = folder(), profile = folder(), keys = folder(), foreign = folder();
        const auto vault = location(source);
        QVERIFY(initialize(tools, vault, pass));
        QVERIFY(unlock(tools, vault, pass));
        QVERIFY(put(view(tools).path + "/Draft", "revision one"));
        QVERIFY(QDir().mkdir(view(tools).path + "/Folder"));
        QVERIFY(put(view(tools).path + "/Folder/Note", "nested synthetic note"));
        QVERIFY(lock(tools));
        const auto id = VaultCatalog::keyFor(vault);

        const RecoveryStore repo(profile);
        RecoveryStore::Policy policy;
        QCOMPARE(repo.save(vault, id, policy, {}, true), Result::Saved);
        QCOMPARE(repo.history(id).size(), 1);
        standard = repo.history(id).first().path;
        standardHash = repo.history(id).first().hash;
        verifyKey = repo.exportVerification(location(keys));
        QVERIFY(!verifyKey.isEmpty());

        QVERIFY(unlock(tools, vault, pass));
        QVERIFY(put(view(tools).path + "/Draft", "revision two"));
        QVERIFY(lock(tools));
        recoveryKey = repo.makeKit(location(keys), policy.recipient);
        QVERIFY(!recoveryKey.isEmpty());
        QCOMPARE(repo.save(vault, id, policy, {}, true), Result::Saved);
        QCOMPARE(repo.history(id).size(), 2);
        for (const auto &version : repo.history(id)) {
            if (version.recipient.isEmpty()) continue;
            nine = version.path;
            nineHash = version.hash;
        }
        QVERIFY(!nine.isEmpty() && nineHash != standardHash);

        const RecoveryStore other(foreign);
        QByteArray unused;
        otherVerify = other.exportVerification(location(keys));
        otherRecovery = other.makeKit(location(keys), unused);
        QVERIFY(!otherVerify.isEmpty() && !otherRecovery.isEmpty());
    }
    void cleanupTestCase() {
        QVERIFY(Storage::lock(tools));
        base.setAutoRemove(true);
        for (const auto &path : {standard, nine})
            if (!path.isEmpty()) QVERIFY(VaultGuard::allowWrites(path));
    }

    void restoresStandard() {
        const auto to = folder();
        const auto before = state(standard);
        QVERIFY(!before.isEmpty());
        const auto result = run(args(standard, verifyKey, to));
        QVERIFY2(result.code == 0, result.err);
        const auto path = restored(result, to, standardHash);
        QVERIFY(!path.isEmpty());
        QCOMPARE(state(standard), before);
        QVERIFY(holds(path, "revision one"));
        QVERIFY(!result.err.contains("reduced redundancy"));
    }
    void restoresNinefold() {
        const auto to = folder();
        const auto before = state(nine);
        const auto result = run(args(nine, recoveryKey, to));
        QVERIFY2(result.code == 0, result.err);
        const auto path = restored(result, to, nineHash);
        QVERIFY(!path.isEmpty());
        QCOMPARE(state(nine), before);
        QVERIFY(holds(path, "revision two"));
        QVERIFY(!result.err.contains("reduced redundancy"));
    }
    void restoresXChaCha() {
        const auto vault = location(folder());
        QVERIFY(initialize(tools, vault, pass, Cipher::XChaCha20Poly1305));
        const auto close = qScopeGuard([&] { (void)lock(tools); });
        QVERIFY(unlock(tools, vault, pass));
        const auto draft = QByteArray("synthetic xchacha data").repeated(421);
        QVERIFY(put(view(tools).path + "/Draft", draft));
        QVERIFY(QDir().mkdir(view(tools).path + "/Folder"));
        QVERIFY(put(view(tools).path + "/Folder/Note", "nested synthetic note"));
        QVERIFY(lock(tools));
        const auto id = VaultCatalog::keyFor(vault);
        for (const bool ninefold : {false, true}) {
            const RecoveryStore repo(folder());
            RecoveryStore::Policy policy;
            const auto keys = location(folder());
            const auto key = ninefold ? repo.makeKit(keys, policy.recipient) : repo.exportVerification(keys);
            QVERIFY(!key.isEmpty());
            QCOMPARE(repo.save(vault, id, policy, {}, true), Result::Saved);
            const auto versions = repo.history(id);
            QCOMPARE(versions.size(), 1);
            const auto version = versions.first();
            const auto cleanup = qScopeGuard([&] { (void)VaultGuard::allowWrites(version.path); });
            const auto package = ninefold ? copyPackage(version.path) : version.path;
            QVERIFY(!package.isEmpty());
            if (ninefold) {
                for (int i = 1; i <= 4; ++i) {
                    QVERIFY(QFile::remove(package + "/data/store-" + QString::number(i)));
                    QVERIFY(QFile::remove(package + "/record-" + QString::number(i)));
                }
            }
            const auto to = folder();
            const auto result = run(args(package, key, to));
            QVERIFY2(result.code == 0, result.err);
            const auto path = restored(result, to, version.hash);
            QVERIFY(!path.isEmpty());
            QCOMPARE(cipherProfile(location(path).cipher()), Cipher::XChaCha20Poly1305);
            QVERIFY(holds(path, draft));
        }
    }
    void recoveryFileAlsoVerifiesStandard() {
        const auto to = folder();
        const auto result = run(args(standard, recoveryKey, to));
        QVERIFY2(result.code == 0, result.err);
        QVERIFY(!restored(result, to, standardHash).isEmpty());
    }
    void neverOverwrites() {
        const auto to = folder();
        QVERIFY(put(to + "/Existing", "keep this"));
        const auto one = run(args(standard, verifyKey, to));
        QCOMPARE(one.code, 0);
        const auto first = QString::fromUtf8(one.out.trimmed());
        const auto before = state(first);
        const auto two = run(args(standard, verifyKey, to));
        QCOMPARE(two.code, 0);
        QVERIFY(one.out != two.out);
        QCOMPARE(entries(to).size(), 3);
        QCOMPARE(read(to + "/Existing"), QByteArray("keep this"));
        QCOMPARE(state(first), before);
    }
    void relativePaths() {
        const auto to = folder();
        const auto result = run(args("../" + QDir(base.path()).relativeFilePath(standard) + '/',
                                     "../" + QDir(base.path()).relativeFilePath(verifyKey), "."), to);
        QVERIFY2(result.code == 0, result.err);
        QVERIFY(!restored(result, to, standardHash).isEmpty());
    }
    void wrongKeys_data() {
        QTest::addColumn<QString>("package");
        QTest::addColumn<QString>("key");
        QTest::addColumn<int>("code");
        QTest::newRow("standard, other verification") << standard << otherVerify << 4;
        QTest::newRow("ninefold, public file") << nine << verifyKey << 3;
        QTest::newRow("ninefold, other recovery") << nine << otherRecovery << 4;
    }
    void wrongKeys() {
        QFETCH(QString, package);
        QFETCH(QString, key);
        QFETCH(int, code);
        const auto to = folder();
        const auto result = run(args(package, key, to));
        QCOMPARE(result.code, code);
        QVERIFY(result.out.isEmpty() && !result.err.isEmpty());
        QVERIFY(entries(to).isEmpty());
    }
    void unsafeKeyFiles() {
        const auto to = folder(), keys = folder();
        const auto open = keys + "/Open.prokyon-key", renamed = keys + "/Renamed.txt",
                   shortened = keys + "/Short.prokyon-key";
        QVERIFY(put(open, read(verifyKey)) && mode(open, 0644));
        QCOMPARE(run(args(standard, open, to)).code, 3);
        QVERIFY(mode(open, 0600));
        QCOMPARE(run(args(standard, open, to)).code, 0);
        QVERIFY(put(renamed, read(verifyKey)) && mode(renamed, 0600));
        QVERIFY(put(shortened, read(verifyKey).chopped(1)) && mode(shortened, 0600));
        const auto other = folder();
        QCOMPARE(run(args(standard, renamed, other)).code, 3);
        QCOMPARE(run(args(standard, shortened, other)).code, 3);
        QVERIFY(entries(other).isEmpty());
    }
    void damagedStandard() {
        const auto copy = copyPackage(standard);
        QVERIFY(!copy.isEmpty());
        QVERIFY(put(copy + "/data/gocryptfs.diriv", QByteArray(16, 'x')));
        const auto to = folder();
        const auto result = run(args(copy, verifyKey, to));
        QCOMPARE(result.code, 4);
        QVERIFY(result.out.isEmpty());
        QVERIFY(QDir(to).entryList({"Prokyon restored *"}, QDir::Dirs).isEmpty());
    }
    void missingNinefoldPieces() {
        const auto copy = copyPackage(nine);
        QVERIFY(!copy.isEmpty());
        for (int i = 1; i <= 4; ++i) {
            QVERIFY(QFile::remove(copy + "/data/store-" + QString::number(i)));
            QVERIFY(QFile::remove(copy + "/record-" + QString::number(i)));
        }
        const auto to = folder();
        const auto result = run(args(copy, recoveryKey, to));
        QVERIFY2(result.code == 0, result.err);
        const auto path = restored(result, to, nineHash);
        QVERIFY(!path.isEmpty() && holds(path, "revision two"));
        QVERIFY(result.err.contains("reduced redundancy"));
        QVERIFY(result.err.contains("Missing pieces: 1 2 3 4\n"));

        QVERIFY(QFile::remove(copy + "/data/store-5"));
        const auto empty = folder();
        const auto failed = run(args(copy, recoveryKey, empty));
        QCOMPARE(failed.code, 4);
        QVERIFY(failed.out.isEmpty() && failed.err.contains("Missing pieces: 1 2 3 4 5\n"));
        QVERIFY(QDir(empty).entryList({"Prokyon restored *"}, QDir::Dirs).isEmpty());
    }
    void silentlyChangedNinefoldPiece() {
        const auto copy = copyPackage(nine);
        QVERIFY(!copy.isEmpty());
        auto bytes = read(copy + "/data/store-1");
        QVERIFY(!bytes.isEmpty());
        bytes[bytes.size() / 2] = char(bytes[bytes.size() / 2] ^ 1);
        QVERIFY(put(copy + "/data/store-1", bytes));
        const auto to = folder();
        const auto result = run(args(copy, recoveryKey, to));
        QVERIFY2(result.code == 0, result.err);
        QVERIFY(!restored(result, to, nineHash).isEmpty());
        QVERIFY(result.err.contains("reduced redundancy"));
    }
    void unsafeLocations() {
        const auto to = folder(), links = folder();
        const auto copy = copyPackage(standard);
        QVERIFY(!copy.isEmpty());

        const auto carried = copy + "/Verify.prokyon-key";
        QVERIFY(QFile::copy(verifyKey, carried));
        auto result = run(args(copy, carried, to));
        QVERIFY(result.code == 2 && result.err.contains("inside the backup"));
        QVERIFY(QFile::remove(carried));

        const auto before = state(copy);
        QCOMPARE(run(args(copy, verifyKey, copy)).code, 2);
        QCOMPARE(run(args(copy, verifyKey, copy + "/data")).code, 2);
        QCOMPARE(state(copy), before);

        QVERIFY(QFile::link(to, links + "/destination"));
        QVERIFY(QFile::link(verifyKey, links + "/Link.prokyon-key"));
        QVERIFY(QFile::link(copy, links + '/' + QFileInfo(copy).fileName()));
        QCOMPARE(run(args(copy, verifyKey, links + "/destination")).code, 2);
        QCOMPARE(run(args(copy, links + "/Link.prokyon-key", to)).code, 2);
        QCOMPARE(run(args(links + '/' + QFileInfo(copy).fileName(), verifyKey, to)).code, 2);

        QCOMPARE(run(args(copy, verifyKey, to + "/absent")).code, 2);
        QCOMPARE(run(args(copy, verifyKey, verifyKey)).code, 2);
        QCOMPARE(run(args(copy, verifyKey, "/proc/self")).code, 2);
        const auto recovery = folder() + "/Prokyon Recovery";
        QVERIFY(QDir().mkdir(recovery) && mode(recovery, 0700));
        QCOMPARE(run(args(copy, verifyKey, recovery)).code, 2);
        QVERIFY(entries(recovery).isEmpty());

        QVERIFY(mode(to, 0777));
        QCOMPARE(run(args(copy, verifyKey, to)).code, 2);
        QVERIFY(mode(to, 0700));
        QVERIFY(mode(copy, 0755));
        QCOMPARE(run(args(copy, verifyKey, to)).code, 2);
        QVERIFY(mode(copy, 0700));

        const auto renamed = QFileInfo(copy).path() + "/renamed";
        QVERIFY(QDir().rename(copy, renamed));
        QCOMPARE(run(args(renamed, verifyKey, to)).code, 4);
        QVERIFY(entries(to).isEmpty());
    }
    void refusesOpenVaultDestination() {
        const auto to = folder();
        auto result = run(args(standard, verifyKey, to));
        QCOMPARE(result.code, 0);
        const auto vault = QString::fromUtf8(result.out.trimmed());
        QCOMPARE(run(args(standard, verifyKey, vault + "/.prokyon-vault")).code, 2);
        QVERIFY(unlock(tools, location(vault), pass));
        const auto close = qScopeGuard([&] { (void)lock(tools); });
        const auto open = view(tools).path;
        const auto before = entries(open);
        result = run(args(standard, verifyKey, open));
        QCOMPARE(result.code, 2);
        QVERIFY(result.err.contains("open vault"));
        QCOMPARE(entries(open), before);
    }
    void warnsAboutKeyBesideBackup() {
        const auto copy = copyPackage(standard);
        QVERIFY(!copy.isEmpty());
        const auto beside = QFileInfo(copy).path() + "/Verify.prokyon-key";
        QVERIFY(QFile::copy(verifyKey, beside));
        const auto result = run(args(copy, beside, folder()));
        QCOMPARE(result.code, 0);
        QVERIFY(result.err.contains("beside the backup"));
    }
    void argumentsAndHelp() {
        const auto to = folder();
        QCOMPARE(run({}).code, 2);
        QCOMPARE(run({"--package", standard, "--to", to}).code, 2);
        QCOMPARE(run({"--package", standard, "--key", "--to", to}).code, 2);
        QCOMPARE(run(args(standard, verifyKey, to) + QStringList{"--to", to}).code, 2);
        QCOMPARE(run(args(standard, verifyKey, "")).code, 2);
        const auto secret = run(args(standard, verifyKey, to) + QStringList{"--passphrase", "synthetic-word"});
        QCOMPARE(secret.code, 2);
        QVERIFY(!secret.err.contains("synthetic-word") && secret.out.isEmpty());
        QVERIFY(entries(to).isEmpty());
        const auto help = run({"--help"});
        QVERIFY(help.code == 0 && help.out.startsWith("Usage: prokyon-recover") && help.err.isEmpty());
        const auto version = run({"--version"});
        QVERIFY(version.code == 0 && version.out == "prokyon-recover " PROKYON_VERSION "\n");
    }
};
QTEST_GUILESS_MAIN(RecoveryCliTests)
#include "recovery_cli_tests.moc"
