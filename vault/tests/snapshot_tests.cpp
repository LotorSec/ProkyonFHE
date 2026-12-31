#include "snapshot.h"
#include "storage.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <future>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
bool put(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool makeFixture(const QString &path) {
    return QDir().mkdir(path) && put(path + "/gocryptfs.conf", "synthetic-config")
           && put(path + "/gocryptfs.diriv", QByteArray(16, 'i'));
}

bool noStaging(const QTemporaryDir &dir) {
    return QDir(dir.path()).entryList({".prokyon-copy-*"}, QDir::AllEntries | QDir::Hidden).isEmpty();
}

struct stat nodeInfo(const QString &path) {
    struct stat info{};
    if (::lstat(QFile::encodeName(path), &info)) return {};
    return info;
}
} // namespace

class SnapshotTests : public QObject {
    Q_OBJECT
private slots:
    void roundTrip() {
        QTemporaryDir dir;
        const auto input = dir.filePath("One Vault");
        const auto copy = dir.filePath("Prokyon Backup");
        const auto restored = dir.filePath("Restored");
        QVERIFY(makeFixture(input));
        QVERIFY(QDir().mkpath(input + "/a/b"));
        QVERIFY(put(input + "/a/zero", ""));
        const QByteArray payload = QByteArray(800001, '\0') + "last bytes";
        QVERIFY(put(input + "/a/.cipher", payload));

        quint64 required = 0;
        QVERIFY(!vaultFingerprint(input, Storage::identity(input), &required).isEmpty());
        QVERIFY(required > quint64(payload.size()));
        QVERIFY(vaultFingerprint(input, "stale-mount", &required).isEmpty());
        QCOMPARE(required, quint64(0));
        QCOMPARE(copyVault(input, copy), CopyResult::Ok);
        QCOMPARE(copyVault(copy, restored), CopyResult::Ok);
        for (const auto &path : {input, copy, restored}) {
            QCOMPARE(read(path + "/gocryptfs.conf"), QByteArray("synthetic-config"));
            QCOMPARE(read(path + "/gocryptfs.diriv"), QByteArray(16, 'i'));
            QCOMPARE(read(path + "/a/.cipher"), payload);
            QVERIFY(QFileInfo(path + "/a/b").isDir());
            QVERIFY(QFileInfo(path + "/a/zero").isFile());
            QCOMPARE(QFileInfo(path + "/a/zero").size(), 0);
        }
        QVERIFY(noStaging(dir));
    }

    void snapshotRemainsIndependent() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto mount = Storage::identity(dir.path());
        const auto input = dir.filePath("Source"), copy = dir.filePath("Version");
        const QByteArray payload(800003, 'v');
        QVERIFY(makeFixture(input));
        QVERIFY(put(input + "/cipher", payload));
        const auto original = vaultFingerprint(input, mount);
        QCOMPARE(original.size(), 32);
        QCOMPARE(copyVault(input, copy, mount, mount), CopyResult::Ok);
        QCOMPARE(vaultFingerprint(copy, mount), original);

        // Write in place so this exercises copy-on-write on reflink filesystems.
        QFile source(input + "/cipher");
        QVERIFY(source.open(QIODevice::ReadWrite));
        QVERIFY(source.seek(512 * 1024));
        QVERIFY(source.putChar('w'));
        source.close();
        const auto changed = vaultFingerprint(input, mount);
        QCOMPARE(changed.size(), 32);
        QVERIFY(changed != original);
        QCOMPARE(read(copy + "/cipher"), payload);
        QCOMPARE(vaultFingerprint(copy, mount), original);
        QVERIFY(noStaging(dir));
    }

    void fingerprintIsCanonical() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto mount = Storage::identity(dir.path());
        const auto a = dir.filePath("A"), b = dir.filePath("B");
        const QByteArray bytes("a\0b", 3);
        QVERIFY(makeFixture(a));
        QVERIFY(QDir().mkpath(a + "/nested/empty"));
        QVERIFY(put(a + "/nested/.blob", bytes));
        QVERIFY(put(a + "/nested/zero", {}));

        // Same contents, reversed creation order and a different root name.
        QVERIFY(QDir().mkpath(b + "/nested"));
        QVERIFY(put(b + "/nested/zero", {}));
        QVERIFY(put(b + "/nested/.blob", bytes));
        QVERIFY(QDir().mkdir(b + "/nested/empty"));
        QVERIFY(put(b + "/gocryptfs.diriv", QByteArray(16, 'i')));
        QVERIFY(put(b + "/gocryptfs.conf", "synthetic-config"));

        // Pin the v1 wire format so existing signed records stay readable.
        const auto digest = QByteArray::fromHex("8e3b46db4910a72f62d69835679549678e15d0d639ef25d1e5a1bcb38dae8e01");
        QCOMPARE(vaultFingerprint(a, mount), digest);
        QCOMPARE(vaultFingerprint(b, mount), digest);
        QVERIFY(vaultFingerprint(a, {}).isEmpty());
        QVERIFY(vaultFingerprint(a, mount + "0").isEmpty());
        QVERIFY(QFile::rename(b + "/nested/.blob", b + "/nested/.data"));
        const auto renamed = vaultFingerprint(b, mount);
        QCOMPARE(renamed.size(), 32);
        QVERIFY(renamed != digest);
        QVERIFY(QDir().rmdir(b + "/nested/empty"));
        QVERIFY(put(b + "/nested/empty", {}));
        const auto retyped = vaultFingerprint(b, mount);
        QCOMPARE(retyped.size(), 32);
        QVERIFY(retyped != renamed);
    }

    void rejectsMissingMarkersAndSpecialFiles() {
        QTemporaryDir dir;
        const auto input = dir.filePath("Vault");
        const auto copy = dir.filePath("Backup");
        QVERIFY(QDir().mkdir(input));
        QCOMPARE(copyVault(input, copy), CopyResult::Invalid);
        QVERIFY(put(input + "/gocryptfs.conf", "config"));
        QCOMPARE(copyVault(input, copy), CopyResult::Invalid);
        QVERIFY(vaultFingerprint(input, Storage::identity(input)).isEmpty());
        QVERIFY(put(input + "/gocryptfs.diriv", "iv"));
        QVERIFY(QDir().mkdir(input + "/sub"));
        QCOMPARE(mkfifo(QFile::encodeName(input + "/sub/pipe").constData(), 0600), 0);
        QCOMPARE(copyVault(input, copy), CopyResult::Invalid);
        QVERIFY(vaultFingerprint(input, Storage::identity(input)).isEmpty());
        QVERIFY(!QFileInfo::exists(copy));
        QVERIFY(noStaging(dir));
    }

    void rejectsOverlapsAndInvalidPaths() {
        QTemporaryDir dir;
        const auto input = dir.filePath("Vault");
        const auto copy = dir.filePath("Backup");
        QVERIFY(makeFixture(input));
        QCOMPARE(copyVault(input, input), CopyResult::Invalid);
        QCOMPARE(copyVault(input, input + "/Backup"), CopyResult::Invalid);
        QCOMPARE(copyVault(input, input + "/../Backup"), CopyResult::Invalid);
        QCOMPARE(copyVault(input, "relative"), CopyResult::Invalid);
        QCOMPARE(copyVault(input, copy + QChar::Null + "ignored"), CopyResult::Invalid);
        QCOMPARE(copyVault("relative", copy), CopyResult::Invalid);
        QCOMPARE(copyVault(input, dir.filePath("missing/Backup")), CopyResult::Io);
        QVERIFY(!QFileInfo::exists(copy));
        QVERIFY(noStaging(dir));
    }

    void refusesSymlinksAndHardLinks() {
        QTemporaryDir dir;
        const auto input = dir.filePath("Vault");
        const auto copy = dir.filePath("Backup");
        const auto alias = dir.filePath("Alias");
        const auto outside = dir.filePath("Other");
        QVERIFY(makeFixture(input));
        QVERIFY(put(outside, "never copy"));
        QVERIFY(QFile::link(input, alias));
        QCOMPARE(copyVault(alias, copy), CopyResult::Invalid);
        QCOMPARE(copyVault(input, alias + "/Backup"), CopyResult::Invalid);
        QCOMPARE(copyVault(input, alias), CopyResult::Exists);
        QVERIFY(QFile::link(outside, input + "/ref"));
        QCOMPARE(copyVault(input, copy), CopyResult::Invalid);
        QVERIFY(QFile::remove(input + "/ref"));
        QCOMPARE(::link(QFile::encodeName(outside).constData(), QFile::encodeName(input + "/twin").constData()), 0);
        QCOMPARE(copyVault(input, copy), CopyResult::Invalid);
        QCOMPARE(read(outside), QByteArray("never copy"));
        QVERIFY(!QFileInfo::exists(copy));
        QVERIFY(noStaging(dir));
    }

    void neverReplacesFilesOrDirectories() {
        QTemporaryDir dir;
        const auto input = dir.filePath("Vault");
        const auto file = dir.filePath("File");
        const auto folder = dir.filePath("Folder");
        QVERIFY(makeFixture(input));
        QVERIFY(put(file, "untouched"));
        QVERIFY(QDir().mkdir(folder));
        QCOMPARE(copyVault(input, file), CopyResult::Exists);
        QCOMPARE(copyVault(input, folder), CopyResult::Exists);
        QCOMPARE(read(file), QByteArray("untouched"));
        QVERIFY(QDir(folder).isEmpty());
        QVERIFY(noStaging(dir));
    }

    void competingPublishersNeverClobber() {
        QTemporaryDir dir;
        const auto first = dir.filePath("Vault 1"), second = dir.filePath("Vault 2");
        const auto output = dir.filePath("New copy");
        QVERIFY(makeFixture(first));
        QVERIFY(makeFixture(second));
        QVERIFY(put(first + "/only1", "first"));
        QVERIFY(put(second + "/only2", "second"));

        auto pending = std::async(std::launch::async, [=] { return copyVault(first, output); });
        const auto b = copyVault(second, output);
        const auto a = pending.get();
        QVERIFY((a == CopyResult::Ok && b == CopyResult::Exists) ||
                (b == CopyResult::Ok && a == CopyResult::Exists));
        QCOMPARE(QFileInfo::exists(output + "/only1"), a == CopyResult::Ok);
        QCOMPARE(QFileInfo::exists(output + "/only2"), b == CopyResult::Ok);
        QVERIFY(noStaging(dir));
    }

    void importIntoPrivateView() {
        QTemporaryDir files, runtime;
        QVERIFY(files.isValid() && runtime.isValid());
        const QString name = "My archive ą";
        const QString source = files.filePath(name);
        QVERIFY(QDir().mkpath(source + "/Sub/Empty"));
        const QByteArray contents = QByteArray(820003, 'q') + "synthetic fixture";
        QVERIFY(put(source + "/Sub/data", contents));
        QVERIFY(put(source + "/.hidden", "fixture"));
        QVERIFY(put(source + "/zero", {}));
        const Storage::Location location{source, Storage::identity(source)};
        const auto node = nodeInfo(source);
        const auto id = node.st_ino;
        const auto dev = node.st_dev;
        QVERIFY(id && dev);
        const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
        const QByteArray password("test fixture only 1234");
        QVERIFY(Storage::initialize(tools, location, password));
        runtime.setAutoRemove(false);
        files.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                runtime.setAutoRemove(true);
                files.setAutoRemove(true);
            }
        });
        QVERIFY(Storage::unlock(tools, location, password));
        const auto view = Storage::view(tools).path;
        const auto viewId = Storage::identity(view);
        QVERIFY(!view.isEmpty() && !viewId.isEmpty());
        const auto destination = view + '/' + name;
        const auto copy = [&](const std::atomic_bool *cancel = nullptr) {
            return importFolder(source, view, location.mountId, id, dev, viewId, cancel);
        };
        QCOMPARE(importFolder(source, view, location.mountId, id + 1, dev, viewId, nullptr), CopyResult::Changed);
        QCOMPARE(importFolder(source, view, location.mountId, id, 0, viewId, nullptr), CopyResult::Invalid);
        QCOMPARE(importFolder(source, view, location.mountId, id, dev + 1, viewId, nullptr), CopyResult::Changed);
        QCOMPARE(importFolder(source, view, location.mountId, id, dev, viewId + "1", nullptr), CopyResult::Changed);
        QCOMPARE(importFolder(source, files.path(), location.mountId, id, dev, location.mountId, nullptr),
                 CopyResult::Invalid);
        const auto cipher = nodeInfo(location.cipher());
        QCOMPARE(importFolder(location.cipher(), view, location.mountId, cipher.st_ino, cipher.st_dev, viewId, nullptr),
                 CopyResult::Invalid);
        const std::atomic_bool cancelled(true);
        QCOMPARE(copy(&cancelled), CopyResult::Io);
        QVERIFY(QDir(view).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));

        // Cancel only after staging actually starts. Several content files
        // keep the worker busy while the kernel wakes the watcher.
        QVERIFY(QDir().mkdir(source + "/Batch"));
        for (int i = 0; i < 64; ++i)
            QVERIFY(put(source + "/Batch/" + QString::number(i), "sample"));
        const int watcher = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
        QVERIFY(watcher >= 0);
        const auto closeWatcher = qScopeGuard([&] { close(watcher); });
        QVERIFY(inotify_add_watch(watcher, QFile::encodeName(view), IN_CREATE) >= 0);
        std::atomic_bool stop(false);
        auto pending = std::async(std::launch::async, [&] { return copy(&stop); });
        pollfd ready{watcher, POLLIN, 0};
        const auto notification = poll(&ready, 1, 5000);
        stop.store(true);
        QCOMPARE(notification, 1);
        QCOMPARE(pending.get(), CopyResult::Io);
        QVERIFY(QDir(view).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
        QCOMPARE(read(source + "/Batch/63"), QByteArray("sample"));

        QCOMPARE(copy(), CopyResult::Ok);
        QCOMPARE(copy(), CopyResult::Exists);
        QCOMPARE(read(source + "/Sub/data"), contents);
        QCOMPARE(read(destination + "/Sub/data"), contents);
        QVERIFY(!QFileInfo::exists(destination + "/.prokyon-vault"));
        QVERIFY(Storage::lock(tools));
        QVERIFY(!QFileInfo::exists(destination));
        QCOMPARE(read(source + "/Sub/data"), contents);
        QVERIFY(Storage::unlock(tools, location, password));
        const auto restored = Storage::view(tools).path + '/' + name;
        QCOMPARE(read(restored + "/Sub/data"), contents);
        QCOMPARE(read(restored + "/.hidden"), QByteArray("fixture"));
        QVERIFY(QFileInfo(restored + "/Sub/Empty").isDir());
        QVERIFY(QFileInfo(restored + "/zero").isFile());
        QVERIFY(!QFileInfo::exists(restored + "/.prokyon-vault"));
    }

    void rejectsUnsafeFolderImports() {
        QTemporaryDir files, runtime;
        QVERIFY(files.isValid() && runtime.isValid());
        const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
        const Storage::Location location{files.path(), Storage::identity(files.path())};
        const QByteArray password("test fixture only 1234");
        QVERIFY(Storage::initialize(tools, location, password));
        files.setAutoRemove(false);
        runtime.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                runtime.setAutoRemove(true);
                files.setAutoRemove(true);
            }
        });
        QVERIFY(Storage::unlock(tools, location, password));
        const auto view = Storage::view(tools).path;
        const auto viewId = Storage::identity(view);
        QVERIFY(!view.isEmpty() && !viewId.isEmpty());
        const auto copy = [&](const QString &path) {
            const auto node = nodeInfo(path);
            return importFolder(path, view, location.mountId, node.st_ino, node.st_dev, viewId, nullptr);
        };
        const auto path = files.filePath("Source");
        QVERIFY(QDir().mkpath(path + "/nested/.prokyon-vault"));
        QCOMPARE(copy(path), CopyResult::Invalid);
        QVERIFY(QDir().rmdir(path + "/nested/.prokyon-vault"));
        QVERIFY(put(path + "/nested/gocryptfs.conf", "config"));
        QCOMPARE(copy(path), CopyResult::Invalid);
        QVERIFY(QFile::remove(path + "/nested/gocryptfs.conf"));
        for (const auto *name : {"file.pqkey", "file.recovery.pqkey", "private.identity", "backup.prokyon-key"}) {
            const auto credential = path + "/nested/" + name;
            QVERIFY(put(credential, "synthetic credential"));
            QCOMPARE(copy(path), CopyResult::Invalid);
            QVERIFY(QFile::remove(credential));
        }
        QVERIFY(QFile::link(path, files.filePath("alias")));
        QCOMPARE(copy(files.filePath("alias")), CopyResult::Invalid);
        QVERIFY(QFile::link(files.filePath("alias"), path + "/link"));
        QCOMPARE(copy(path), CopyResult::Invalid);
        QVERIFY(QFile::remove(path + "/link"));
        QVERIFY(put(files.filePath("original"), "original"));
        QCOMPARE(::link(QFile::encodeName(files.filePath("original")), QFile::encodeName(path + "/hardlink")), 0);
        QCOMPARE(copy(path), CopyResult::Invalid);
        QVERIFY(QFile::remove(path + "/hardlink"));
        QCOMPARE(::mkfifo(QFile::encodeName(path + "/pipe"), 0600), 0);
        QCOMPARE(copy(path), CopyResult::Invalid);
        const auto old = nodeInfo(path);
        QVERIFY(QDir().rename(path, files.filePath("previous")));
        QVERIFY(QDir().mkdir(path));
        QCOMPARE(importFolder(path, view, location.mountId, old.st_ino, old.st_dev, viewId, nullptr),
                 CopyResult::Changed);
        QVERIFY(QDir(view).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
    }
};

QTEST_GUILESS_MAIN(SnapshotTests)
#include "snapshot_tests.moc"
