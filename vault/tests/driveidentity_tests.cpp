#include "driveidentity.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <future>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using DriveIdentity::State;

struct stat info(const QString &path) {
    struct stat st{};
    if (::lstat(QFile::encodeName(path), &st)) return {};
    return st;
}

Storage::Location mounted(const QString &root) {
    const auto st = info(root);
    return {root, Storage::identity(root), st.st_ino, st.st_dev};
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
} // namespace

class DriveIdentityTests : public QObject {
    Q_OBJECT
private slots:
    void explicitCreationAndReadOnlyChecks() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const Storage::Location drive{tmp.path(), Storage::identity(tmp.path())};
        const auto path = tmp.filePath(".prokyon-drive");
        const auto empty = DriveIdentity::inspect(drive);
        QCOMPARE(empty.state, State::Missing);
        QVERIFY(empty.fingerprint.isEmpty());
        QVERIFY(QDir(tmp.path()).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));

        const auto enrolled = DriveIdentity::create(drive);
        QCOMPARE(enrolled.state, State::Present);
        QCOMPARE(enrolled.fingerprint.size(), 32);
        const auto file = info(path);
        QCOMPARE(file.st_mode, mode_t(S_IFREG | 0600));
        QCOMPARE(file.st_uid, ::getuid());
        QCOMPARE(file.st_nlink, 1u);
        const auto bytes = readFile(path);
        const QByteArray header = "Prokyon Drive v1\n";
        QCOMPARE(bytes.size(), header.size() + 32);
        QVERIFY(bytes.startsWith(header));
        QVERIFY(bytes.last(32) != QByteArray(32, '\0'));
        QVERIFY(enrolled.fingerprint != bytes.last(32));

        QCOMPARE(DriveIdentity::inspect(mounted(tmp.path())).fingerprint, enrolled.fingerprint);
        const auto refused = DriveIdentity::create(drive);
        QCOMPARE(refused.state, State::Invalid);
        QVERIFY(refused.fingerprint.isEmpty());
        QCOMPARE(info(path).st_ino, file.st_ino);
        QCOMPARE(readFile(path), bytes);
        QCOMPARE(QDir(tmp.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList{".prokyon-drive"});
    }

    void reconnectAndCopiedMarker() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto first = tmp.filePath("Original drive"), second = tmp.filePath("Renamed drive");
        QVERIFY(QDir().mkdir(first));
        const auto original = mounted(first);
        const auto enrolled = DriveIdentity::create(original);
        QCOMPARE(enrolled.state, State::Present);
        QVERIFY(QDir().rename(first, second));
        QCOMPARE(DriveIdentity::inspect(original).state, State::Invalid);
        QCOMPARE(DriveIdentity::create(original).state, State::Invalid);
        QVERIFY(!QFileInfo::exists(first));
        QCOMPARE(DriveIdentity::inspect(mounted(second)).fingerprint, enrolled.fingerprint);

        QVERIFY(QDir().mkdir(first));
        QCOMPARE(DriveIdentity::inspect(original).state, State::Invalid);
        QCOMPARE(DriveIdentity::create(original).state, State::Invalid);
        const auto replacement = mounted(first);
        QCOMPARE(DriveIdentity::inspect(replacement).state, State::Missing);
        const auto path = first + "/.prokyon-drive";
        QVERIFY(put(path, readFile(second + "/.prokyon-drive")));
        const auto copied = DriveIdentity::inspect(replacement);
        QCOMPARE(copied.state, State::Present);
        QVERIFY(copied.fingerprint != enrolled.fingerprint);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.seek(file.size() - 1));
        const auto last = file.read(1);
        QCOMPARE(last.size(), 1);
        QVERIFY(file.seek(file.size() - 1) && file.putChar(last.front() ^ 1));
        file.close();
        const auto changed = DriveIdentity::inspect(replacement);
        QCOMPARE(changed.state, State::Present);
        QVERIFY(changed.fingerprint != copied.fingerprint);
    }

    void readOnlyRootAndUnsafeMode() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto drive = mounted(tmp.path());
        const auto root = QFile::encodeName(drive.root);
        const auto path = tmp.filePath(".prokyon-drive");
        const auto cleanup = qScopeGuard([&] { ::chmod(root, 0700); });
        QVERIFY(!::chmod(root, 0500));
        QCOMPARE(DriveIdentity::inspect(drive).state, State::Missing);
        QCOMPARE(DriveIdentity::create(drive).state, State::Invalid);
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(!::chmod(root, 0700));
        const auto enrolled = DriveIdentity::create(drive);
        QCOMPARE(enrolled.state, State::Present);
        QVERIFY(!::chmod(root, 0500));
        QCOMPARE(DriveIdentity::inspect(drive).fingerprint, enrolled.fingerprint);
        QVERIFY(!::chmod(QFile::encodeName(path), 0666));
        QCOMPARE(DriveIdentity::inspect(drive).state, State::Invalid);
        QCOMPARE(DriveIdentity::create(drive).state, State::Invalid);
        QCOMPARE(info(path).st_mode & 07777, 0666);
    }

    void invalidLocationAndLinks() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto dir = tmp.filePath("drive");
        QVERIFY(QDir().mkdir(dir));
        const auto drive = mounted(dir);
        const auto bad = [](const Storage::Location &loc) {
            return DriveIdentity::inspect(loc).state == State::Invalid
                && DriveIdentity::create(loc).state == State::Invalid;
        };
        QVERIFY(bad({dir, {}}));
        QVERIFY(bad({dir, drive.mountId + '0'}));
        QVERIFY(bad({dir, drive.mountId, drive.inode + 1, drive.device}));
        QVERIFY(bad({dir, drive.mountId, drive.inode, drive.device + 1}));
        QVERIFY(bad({dir + "/.", drive.mountId}));
        const auto alias = tmp.filePath("alias");
        QVERIFY(QFile::link(dir, alias));
        QVERIFY(bad({alias, drive.mountId}));

        const auto path = dir + "/.prokyon-drive";
        const auto original = tmp.filePath("original");
        QCOMPARE(DriveIdentity::create(drive).state, State::Present);
        QVERIFY(!::link(QFile::encodeName(path), QFile::encodeName(original)));
        QVERIFY(bad(drive));
        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::link(original, path));
        QVERIFY(bad(drive));
        QVERIFY(QFileInfo(path).isSymLink());
        QVERIFY(QFile::remove(path));
        QVERIFY(!::mkfifo(QFile::encodeName(path), 0600));
        QVERIFY(bad(drive));
        QVERIFY(S_ISFIFO(info(path).st_mode));
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkdir(path));
        QVERIFY(bad(drive));
        QVERIFY(QFileInfo(path).isDir());
    }

    void malformedRecordsStayUntouched() {
        const QByteArray header("Prokyon Drive v1\n");
        for (const auto &bytes : QList<QByteArray>{"unrelated", header + QByteArray(32, '\0'),
                 "Prokyon Drive v2\n" + QByteArray(32, 'x'), header + QByteArray(31, 'x'),
                 header + QByteArray(33, 'x')}) {
            QTemporaryDir tmp;
            QVERIFY(tmp.isValid());
            const auto drive = mounted(tmp.path());
            const auto path = tmp.filePath(".prokyon-drive");
            QVERIFY(put(path, bytes));
            QCOMPARE(DriveIdentity::inspect(drive).state, State::Invalid);
            QCOMPARE(DriveIdentity::create(drive).state, State::Invalid);
            QCOMPARE(readFile(path), bytes);
        }
    }

    void onlyOneCreator() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto drive = mounted(tmp.path());
        auto first = std::async(std::launch::async, DriveIdentity::create, drive);
        const auto a = DriveIdentity::create(drive), b = first.get();
        QCOMPARE(int(a.state == State::Present) + int(b.state == State::Present), 1);
        QCOMPARE(DriveIdentity::inspect(drive).fingerprint, a.fingerprint + b.fingerprint);
        QCOMPARE(a.fingerprint.size() + b.fingerprint.size(), 32);
    }
};

QTEST_GUILESS_MAIN(DriveIdentityTests)
#include "driveidentity_tests.moc"
