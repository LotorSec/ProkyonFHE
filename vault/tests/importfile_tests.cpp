#include "importfile.h"
#include "storage.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>
#include <unistd.h>

namespace {
bool put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
}
QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
QStringList entries(const QString &path) {
    return QDir(path).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
}
Storage::Location listed(const QString &path) {
    struct stat st{};
    if (lstat(QFile::encodeName(path), &st)) return {};
    return {path, Storage::identity(path), st.st_ino, st.st_dev};
}
QString stamp(const QString &path) {
    struct stat st{};
    return lstat(QFile::encodeName(path), &st) ? QString() : listedFileStamp(st);
}
} // namespace

class ImportFileTests : public QObject {
    Q_OBJECT
private slots:
    void verifiesAndLeavesOriginal() {
        QTemporaryDir src, dst;
        const QString name = "notes ą.txt";
        const QByteArray data = QByteArray(2100000, '\0') + "tail";
        QVERIFY(put(src.filePath(name), data));
        QList<qint64> values;
        const auto tick = [&](qint64 done, qint64 total) {
            QCOMPARE(total, data.size() * 2);
            QVERIFY(values.isEmpty() || values.last() < done);
            values.append(done);
        };
        QCOMPARE(importFile(src.filePath(name), dst.path(), Storage::identity(dst.path()), tick), ImportResult::Ok);
        QVERIFY(values.size() >= 3 && values.size() <= 103);
        QCOMPARE(values.first(), 0);
        QVERIFY(values.contains(data.size()));
        QCOMPARE(values.last(), data.size() * 2);
        QCOMPARE(contents(src.filePath(name)), data);
        QCOMPARE(contents(dst.filePath(name)), data);
        QCOMPARE(entries(dst.path()), QStringList{name});
    }

    void emptyFile() {
        QTemporaryDir src, dst;
        const auto file = src.filePath("empty");
        QVERIFY(put(file, {}));
        int calls = 0;
        const auto tick = [&](qint64 done, qint64 total) { ++calls; QCOMPARE(done, 0); QCOMPARE(total, 0); };
        QCOMPARE(importFile(file, dst.path(), Storage::identity(dst.path()), tick), ImportResult::Ok);
        QCOMPARE(calls, 1);
        QCOMPARE(entries(dst.path()), QStringList{"empty"});
    }

    void invalidAndMissingMount() {
        QTemporaryDir src, dst;
        const auto file = src.filePath("sample"), alias = src.filePath("alias");
        const auto id = Storage::identity(dst.path());
        QVERIFY(put(file, "data"));
        QVERIFY(QFile::link(file, alias));
        QVERIFY(QFile::link(dst.path(), src.filePath("view")));
        QCOMPARE(mkfifo(QFile::encodeName(src.filePath("pipe")), 0600), 0);
        QCOMPARE(importFile(file, dst.path(), {}), ImportResult::Invalid);
        QCOMPARE(importFile(file, dst.path(), id + "9"), ImportResult::Changed);
        QCOMPARE(importFile(file, src.filePath("view"), id), ImportResult::Changed);
        QCOMPARE(importFile(src.path(), dst.path(), id), ImportResult::Invalid);
        QCOMPARE(importFile(alias, dst.path(), id), ImportResult::Invalid);
        QCOMPARE(importFile(src.filePath("pipe"), dst.path(), id), ImportResult::Invalid);
        QCOMPARE(importFile(src.filePath("./sample"), dst.path(), id), ImportResult::Invalid);
        for (const auto *name : {".prokyon-recovery/signing-key", "Prokyon Recovery/record-1",
                                 ".prokyon-vault/config", "Recovery-test.prokyon-key",
                                 "offline.pqkey", "private.identity", "gocryptfs.conf", "gocryptfs.diriv"}) {
            const auto reserved = src.filePath(name);
            QVERIFY(QDir().mkpath(QFileInfo(reserved).path()) && put(reserved,"example"));
            QCOMPARE(importFile(reserved,dst.path(),id), ImportResult::Invalid);
        }
        QVERIFY(entries(dst.path()).isEmpty());
    }

    void competingDestination() {
        QTemporaryDir src, dst;
        const auto file = src.filePath("item"), target = dst.filePath("item");
        const auto id = Storage::identity(dst.path());
        QVERIFY(put(file, "new"));
        const auto tick = [&](qint64 done, qint64 total) {
            if (done == total / 2)
                QVERIFY(put(target, "existing"));
        };
        QCOMPARE(importFile(file, dst.path(), id, tick), ImportResult::Exists);
        QCOMPARE(importFile(file, dst.path(), id), ImportResult::Exists);
        QCOMPARE(contents(target), QByteArray("existing"));
        QCOMPARE(entries(dst.path()), QStringList{"item"});
    }

    void sourceChanged() {
        QTemporaryDir src, dst;
        const auto file = src.filePath("item");
        QVERIFY(put(file, "original"));
        const auto tick = [&](qint64 done, qint64 total) {
            if (done == total / 2) {
                QFile writer(file);
                QVERIFY(writer.open(QIODevice::Append));
                QCOMPARE(writer.write("more"), 4);
            }
        };
        QCOMPARE(importFile(file, dst.path(), Storage::identity(dst.path()), tick), ImportResult::Changed);
        QVERIFY(entries(dst.path()).isEmpty());
        QCOMPARE(contents(file), QByteArray("originalmore"));
    }

    void rejectsDamagedStaging() {
        QTemporaryDir src, dst;
        const auto file = src.filePath("item");
        QVERIFY(put(file, "original"));
        const auto tick = [&](qint64 done, qint64 total) {
            if (done == total / 2) {
                const auto staged = entries(dst.path());
                QCOMPARE(staged.size(), 1);
                QFile writer(dst.filePath(staged.first()));
                QVERIFY(writer.open(QIODevice::ReadWrite));
                QCOMPARE(writer.write("X"), 1);
            }
        };
        QCOMPARE(importFile(file, dst.path(), Storage::identity(dst.path()), tick), ImportResult::Io);
        QVERIFY(entries(dst.path()).isEmpty());
        QCOMPARE(contents(file), QByteArray("original"));
    }

    void cancellationDuringVerification() {
        QTemporaryDir src, dst;
        const auto file = src.filePath("item");
        const QByteArray payload(900000, 'x');
        QVERIFY(put(file, payload));
        std::atomic_bool stop = false;
        const auto tick = [&](qint64 done, qint64 total) { if (done > total / 2) stop.store(true); };
        QCOMPARE(importFile(file, dst.path(), Storage::identity(dst.path()), tick, &stop), ImportResult::Io);
        QVERIFY(stop.load());
        QVERIFY(entries(dst.path()).isEmpty());
        QCOMPARE(contents(file), payload);
    }

    void listedTransferAndComparison() {
        QTemporaryDir src, dst;
        const QString name = "Résumé.txt";
        const auto folder = dst.filePath("Documents");
        QVERIFY(QDir().mkdir(folder));
        const auto a = listed(src.path()), b = listed(folder);
        const auto file = src.filePath(name), target = folder + '/' + name;
        const QByteArray data = QByteArray(600000, 'x') + "last";
        QVERIFY(put(file, data));
        const auto first = stamp(file);
        QCOMPARE(importListedFile(a, name, first, b), ImportResult::Ok);
        QCOMPARE(importListedFile(a, name, first, b), ImportResult::Exists);
        QCOMPARE(contents(file), data);
        QCOMPARE(contents(target), data);
        const auto second = stamp(target);
        QCOMPARE(compareListedFiles(a, name, first, b, second), FileMatch::Same);
        std::atomic_bool stop{true};
        QCOMPARE(compareListedFiles(a, name, first, b, second, &stop), FileMatch::Unavailable);
        QVERIFY(QFile::rename(target, target + ".old"));
        QVERIFY(put(target, data.left(data.size() - 1) + 'Z'));
        QCOMPARE(compareListedFiles(a, name, first, b, second), FileMatch::Unavailable);
        QCOMPARE(compareListedFiles(a, name, first, b, stamp(target)), FileMatch::Different);
        QVERIFY(QFile::resize(target, 5));
        QCOMPARE(compareListedFiles(a, name, first, b, stamp(target)), FileMatch::Different);
        QVERIFY(put(src.filePath("empty"), {}));
        QCOMPARE(importListedFile(a, "empty", stamp(src.filePath("empty")), b), ImportResult::Ok);
        QCOMPARE(compareListedFiles(a, "empty", stamp(src.filePath("empty")), b, stamp(folder + "/empty")),
                 FileMatch::Same);
    }

    void staleSelectionAndAlias() {
        QTemporaryDir src, dst;
        const auto a = listed(src.path()), b = listed(dst.path());
        const auto path = src.filePath("item");
        QVERIFY(put(path, "before"));
        const auto old = stamp(path);
        QVERIFY(QFile::rename(path, path + ".old"));
        QVERIFY(put(path, "before"));
        QCOMPARE(importListedFile(a, "item", old, b), ImportResult::Changed);
        QCOMPARE(importListedFile(a, "item", {}, b), ImportResult::Invalid);
        QCOMPARE(exportListedFile(a, "item", old, b), ImportResult::Changed);
        auto wrong = a;
        wrong.inode = 0;
        QCOMPARE(importListedFile(wrong, "item", stamp(path), b), ImportResult::Invalid);
        wrong = b;
        wrong.mountId += "1";
        QCOMPARE(importListedFile(a, "item", stamp(path), wrong), ImportResult::Changed);
        wrong = a;
        wrong.device++;
        QCOMPARE(importListedFile(wrong, "item", stamp(path), b), ImportResult::Changed);
        QCOMPARE(importListedFile(a, "item", stamp(path), a), ImportResult::Invalid);
        QVERIFY(!::link(QFile::encodeName(path), QFile::encodeName(src.filePath("duplicate"))));
        QCOMPARE(importListedFile(a, "item", stamp(path), b), ImportResult::Invalid);
        QVERIFY(QFile::link(path, src.filePath("alias")));
        QCOMPARE(importListedFile(a, "alias", stamp(path), b), ImportResult::Invalid);
        QVERIFY(!mkfifo(QFile::encodeName(src.filePath("pipe")), 0600));
        QCOMPARE(importListedFile(a, "pipe", stamp(src.filePath("pipe")), b), ImportResult::Invalid);
        QVERIFY(entries(dst.path()).isEmpty());
    }

    void blockedNamesAndStorageTrees() {
        QTemporaryDir src, dst;
        const auto a = listed(src.path()), b = listed(dst.path());
        for (const auto *item : {"../file", "a/file", ".file", "line\nbreak", ".prokyon-vault",
                                 "gocryptfs.conf", "gocryptfs.diriv", "secret.pqkey", "offline.prokyon-key"}) {
            QCOMPARE(importListedFile(a, item, "stamp", b), ImportResult::Invalid);
            QCOMPARE(exportListedFile(a, item, "stamp", b), ImportResult::Invalid);
            QCOMPARE(compareListedFiles(a, item, "stamp", b, "stamp"), FileMatch::Unavailable);
        }
        for (const auto *item : {"file.age", "file.pqk"}) {
            QVERIFY(put(src.filePath(item), "ciphertext"));
            QCOMPARE(exportListedFile(a, item, stamp(src.filePath(item)), b), ImportResult::Invalid);
        }
        QVERIFY(put(src.filePath("item"), "data"));
        QVERIFY(QDir().mkdir(dst.filePath("inside")));
        const auto nested = listed(dst.filePath("inside"));
        QVERIFY(put(dst.filePath("gocryptfs.conf"), "marker"));
        QVERIFY(importListedFile(a, "item", stamp(src.filePath("item")), nested) != ImportResult::Ok);
        QVERIFY(exportListedFile(a, "item", stamp(src.filePath("item")), nested) != ImportResult::Ok);
        QVERIFY(entries(nested.root).isEmpty());
    }

    void directoryReplacedBeforePublication() {
        for (bool replaceSource : {true, false}) {
            QTemporaryDir src, dst;
            QVERIFY(QDir().mkdir(src.filePath("S")) && QDir().mkdir(dst.filePath("D")));
            const auto a = listed(src.filePath("S")), b = listed(dst.filePath("D"));
            const auto item = a.root + "/record";
            QVERIFY(put(item, "sample"));
            const auto move = [&](qint64 done, qint64 total) {
                if (done != total / 2) return;
                const auto path = replaceSource ? a.root : b.root;
                QVERIFY(QDir().rename(path, path + ".old"));
                QVERIFY(QDir().mkdir(path));
            };
            QCOMPARE(importListedFile(a, "record", stamp(item), b, move), ImportResult::Changed);
            QVERIFY(entries(b.root).isEmpty());
            if (!replaceSource) QVERIFY(entries(b.root + ".old").isEmpty());
        }
    }

    void verifiedExportIsUnnamedUntilPublished() {
        QTemporaryDir src, dst;
        const auto a = listed(src.path()), b = listed(dst.path());
        const auto original = src.filePath("photo.png"), copy = dst.filePath("photo.png");
        const QByteArray data(879654, 'y');
        QVERIFY(put(original, data));
        const auto version = stamp(original);
        std::atomic_bool stop{false};
        const auto cancel = [&](qint64 done, qint64 total) {
            QVERIFY(entries(dst.path()).isEmpty());
            if (done >= total / 2) stop.store(true);
        };
        QCOMPARE(exportListedFile(a, "photo.png", version, b, cancel, &stop), ImportResult::Io);
        QVERIFY(stop.load());
        QVERIFY(entries(dst.path()).isEmpty());
        const auto check = [&](qint64 done, qint64 total) {
            if (done < total) QVERIFY(entries(dst.path()).isEmpty());
        };
        QCOMPARE(exportListedFile(a, "photo.png", version, b, check), ImportResult::Ok);
        QCOMPARE(exportListedFile(a, "photo.png", version, b), ImportResult::Exists);
        QCOMPARE(contents(copy), data);
        QCOMPARE(contents(original), data);
        struct stat st{};
        QVERIFY(!lstat(QFile::encodeName(copy), &st));
        QCOMPARE(st.st_mode & 07777, 0600u);
    }

    void exportRequiresPrivateDirectoryAndFreeName() {
        QTemporaryDir src, dst;
        const auto a = listed(src.path()), b = listed(dst.path());
        const auto original = src.filePath("notes"), copy = dst.filePath("notes");
        QVERIFY(put(original, "new"));
        const auto version = stamp(original);
        const auto changePermissions = [&](qint64 done, qint64 total) {
            if (done == total / 2) QVERIFY(!chmod(QFile::encodeName(dst.path()), 0770));
        };
        QCOMPARE(exportListedFile(a, "notes", version, b, changePermissions), ImportResult::Changed);
        QVERIFY(entries(dst.path()).isEmpty());
        QVERIFY(!chmod(QFile::encodeName(dst.path()), 0700));
        const auto competing = [&](qint64 done, qint64 total) {
            if (done == total / 2) QVERIFY(put(copy, "other"));
        };
        QCOMPARE(exportListedFile(a, "notes", version, b, competing), ImportResult::Exists);
        QCOMPARE(contents(copy), QByteArray("other"));
        QCOMPARE(entries(dst.path()), QStringList{"notes"});
    }
};

QTEST_GUILESS_MAIN(ImportFileTests)
#include "importfile_tests.moc"
