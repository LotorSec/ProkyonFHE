#include "importfile.h"
#include "storage.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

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
                                 ".prokyon-vault/config", "Recovery-test.prokyon-key"}) {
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
};

QTEST_GUILESS_MAIN(ImportFileTests)
#include "importfile_tests.moc"
