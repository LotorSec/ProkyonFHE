#include "backupdevice.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

namespace {
struct stat info(const QString &path) {
    struct stat st{};
    if (::lstat(QFile::encodeName(path), &st)) return {};
    return st;
}

Storage::Location mounted(const QString &root) {
    const auto st = info(root);
    return {root, Storage::identity(root), st.st_ino, st.st_dev};
}

QString marker(const Storage::Location &drive) {
    return BackupDevice::folder(drive) + "/.prokyon-device";
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::NewOnly | QIODevice::WriteOnly)
        && !::fchmod(file.handle(), 0600) && file.write(bytes) == bytes.size();
}

using namespace BackupDevice;
} // namespace

class BackupDeviceTests : public QObject {
    Q_OBJECT
private slots:
    void explicitEnrollmentAndReuse() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const Storage::Location drive{tmp.path(), Storage::identity(tmp.path())};
        const auto path = tmp.filePath("Prokyon Recovery");
        QCOMPARE(folder(drive), path);
        QVERIFY(!matches(drive, QByteArray(32, 'x')));
        QVERIFY(QDir(tmp.path()).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));

        const auto token = enroll(drive);
        QCOMPARE(token.size(), 32);
        QVERIFY(matches(drive, token));
        QVERIFY(!matches(drive, {}));
        QVERIFY(!matches(drive, token.first(31)));
        QVERIFY(!matches(drive, token + 'a'));
        auto changed = token;
        changed[0] ^= 1;
        QVERIFY(!matches(drive, changed));

        const auto dir = info(path), file = info(marker(drive));
        QCOMPARE(dir.st_mode, mode_t(S_IFDIR | 0700));
        QCOMPARE(dir.st_uid, ::getuid());
        QCOMPARE(file.st_mode, mode_t(S_IFREG | 0600));
        QCOMPARE(file.st_uid, ::getuid());
        QCOMPARE(file.st_nlink, 1u);
        const auto bytes = readFile(marker(drive));
        QVERIFY(!bytes.isEmpty());
        QVERIFY(put(path + "/prior copy", "preserve"));
        QCOMPARE(enroll(mounted(tmp.path())), token);
        QCOMPARE(info(marker(drive)).st_ino, file.st_ino);
        QCOMPARE(readFile(marker(drive)), bytes);
        QCOMPARE(readFile(path + "/prior copy"), "preserve");
    }

    void followsSameVolumeAndRejectsReplacement() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto first = tmp.filePath("USB"), second = tmp.filePath("Another name");
        QVERIFY(QDir().mkdir(first));
        const auto drive = mounted(first);
        const auto token = enroll(drive);
        QCOMPARE(token.size(), 32);
        QVERIFY(QDir().rename(first, second));
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(!QFileInfo::exists(first));
        const auto renamed = mounted(second);
        QVERIFY(matches(renamed, token));

        QVERIFY(QDir().mkdir(first));
        const auto other = mounted(first);
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(!matches(other, token));
        QVERIFY(!QFileInfo::exists(folder(other)));
        const auto otherToken = enroll(other);
        QCOMPARE(otherToken.size(), 32);
        QVERIFY(otherToken != token);
        QVERIFY(!matches(other, token));
        QVERIFY(!matches(renamed, otherToken));
        QVERIFY(readFile(marker(renamed)) != readFile(marker(other)));

        // Even a byte-for-byte copy of the other marker cannot transfer enrollment.
        QVERIFY(QFile::rename(marker(other), first + "/original"));
        QVERIFY(put(marker(other), readFile(marker(renamed))));
        QVERIFY(!matches(other, token));
        QVERIFY(!matches(other, otherToken));
    }

    void validatesPathsAndCurrentLocation() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto drive = mounted(tmp.path());
        for (const QString &path : QStringList{"", "relative", "/", drive.root + "/.", drive.root + "/",
                                               drive.root + QChar::Null + "ignored", drive.root + "\n"}) {
            const Storage::Location bad{path, drive.mountId};
            QVERIFY(folder(bad).isEmpty());
            QVERIFY(enroll(bad).isEmpty());
        }
        auto bad = drive;
        bad.mountId += '0';
        QVERIFY(enroll(bad).isEmpty());
        bad = drive;
        ++bad.device;
        QVERIFY(enroll(bad).isEmpty());
        bad = drive;
        ++bad.inode;
        QVERIFY(enroll(bad).isEmpty());
        QVERIFY(!QFileInfo::exists(folder(drive)));
        const auto token = enroll(drive);
        QCOMPARE(token.size(), 32);
        QVERIFY(!matches(bad, token));
        QVERIFY(!matches({drive.root, {}}, token));
        QVERIFY(!matches({drive.root, drive.mountId + '0'}, token));
    }

    void bindsDirectoryAndMarkerIdentity() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto drive = mounted(tmp.path());
        const auto token = enroll(drive);
        QCOMPARE(token.size(), 32);
        const auto path = folder(drive), file = marker(drive);
        const auto original = tmp.filePath("original marker");
        const auto previous = tmp.filePath("original directory");
        const auto bytes = readFile(file);
        QVERIFY(QFile::rename(file, original));
        QVERIFY(QDir().rename(path, previous));
        QCOMPARE(::mkdir(QFile::encodeName(path), 0700), 0);
        QVERIFY(QFile::rename(original, file));
        QVERIFY(!matches(drive, token));

        QVERIFY(QFile::rename(file, original));
        QVERIFY(QDir().rmdir(path));
        QVERIFY(QDir().rename(previous, path));
        QVERIFY(put(file, bytes));
        QVERIFY(!matches(drive, token));
        QVERIFY(QFile::remove(file));
        QVERIFY(QFile::rename(original, file));
        QVERIFY(matches(drive, token));

        QFile modified(file);
        QVERIFY(modified.open(QIODevice::ReadWrite));
        QVERIFY(modified.seek(bytes.size() - 1));
        QVERIFY(modified.putChar(bytes.back() ^ 1));
        modified.close();
        QVERIFY(!matches(drive, token));
    }

    void requiresWritableVolumeAndPrivateNodes() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto drive = mounted(tmp.path());
        const auto root = QFile::encodeName(drive.root);
        const auto cleanup = qScopeGuard([&] { ::chmod(root, 0700); });
        QCOMPARE(::chmod(root, 0500), 0);
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(!QFileInfo::exists(folder(drive)));
        QCOMPARE(::chmod(root, 0700), 0);
        const auto token = enroll(drive);
        QCOMPARE(token.size(), 32);
        const auto bytes = readFile(marker(drive));

        const auto check = [&](const QString &path, mode_t wrong, mode_t original) {
            QCOMPARE(::chmod(QFile::encodeName(path), wrong), 0);
            QVERIFY(!matches(drive, token));
            QVERIFY(enroll(drive).isEmpty());
            QCOMPARE(info(path).st_mode & 07777, wrong);
            QCOMPARE(::chmod(QFile::encodeName(path), original), 0);
            QVERIFY(matches(drive, token));
        };
        check(drive.root, 0500, 0700);
        check(folder(drive), 0755, 0700);
        check(folder(drive), 0500, 0700);
        check(marker(drive), 0644, 0600);
        check(marker(drive), 0400, 0600);
        QCOMPARE(readFile(marker(drive)), bytes);
    }

    void preservesUnrelatedFoldersAndMalformedMarkers() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto drive = mounted(tmp.path());
        const auto path = folder(drive);
        QVERIFY(!::mkdir(QFile::encodeName(path), 0700));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(!QFileInfo::exists(marker(drive)));
        QVERIFY(put(path + "/unrelated", "precious"));
        QVERIFY(put(marker(drive), "unrelated data"));
        QVERIFY(enroll(drive).isEmpty());
        QCOMPARE(readFile(marker(drive)), "unrelated data");
        QCOMPARE(readFile(path + "/unrelated"), "precious");
        QVERIFY(QDir().rename(path, tmp.filePath("original folder")));
        QVERIFY(put(path, "ordinary file"));
        QVERIFY(enroll(drive).isEmpty());
        QCOMPARE(readFile(path), "ordinary file");
    }

    void rejectsLinksAndSpecialFiles() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto path = tmp.filePath("drive");
        QVERIFY(QDir().mkdir(path));
        const auto drive = mounted(path);
        const auto token = enroll(drive);
        QCOMPARE(token.size(), 32);
        const auto alias = tmp.filePath("alias");
        QVERIFY(QFile::link(path, alias));
        const Storage::Location link{alias, drive.mountId};
        QVERIFY(!matches(link, token));
        QVERIFY(enroll(link).isEmpty());

        const auto prior = tmp.filePath("prior");
        QVERIFY(QDir().rename(folder(drive), prior));
        QVERIFY(QFile::link(prior, folder(drive)));
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(QFile::remove(folder(drive)));
        QVERIFY(QDir().rename(prior, folder(drive)));
        const auto file = marker(drive);
        QCOMPARE(::link(QFile::encodeName(file), QFile::encodeName(prior)), 0);
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(QFile::remove(file));
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(QFile::link(prior, file));
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
        QVERIFY(QFile::remove(file));
        QCOMPARE(::mkfifo(QFile::encodeName(file), 0600), 0);
        QVERIFY(!matches(drive, token));
        QVERIFY(enroll(drive).isEmpty());
    }
};

QTEST_GUILESS_MAIN(BackupDeviceTests)
#include "backupdevice_tests.moc"
