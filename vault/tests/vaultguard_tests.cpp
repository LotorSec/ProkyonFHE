#include "vaultguard.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
bool setMode(const QString &path, mode_t mode) {
    return ::chmod(QFile::encodeName(path), mode) == 0;
}

mode_t modeOf(const QString &path) {
    struct stat st{};
    return ::lstat(QFile::encodeName(path), &st) ? 0 : st.st_mode & 07777;
}

bool put(const QString &path, mode_t mode = 0600) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
        && file.write("synthetic") == 9 && file.flush() && setMode(path, mode);
}

bool deniedOpen(const QString &path, int flags) {
    const int fd = ::open(QFile::encodeName(path), flags | O_CLOEXEC, 0600);
    if (fd < 0) return errno == EACCES;
    ::close(fd);
    return false;
}

bool rejected(const QString &path) {
    return !VaultGuard::isProtected(path) && !VaultGuard::protect(path) && !VaultGuard::allowWrites(path);
}
} // namespace

class VaultGuardTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        if (::geteuid() == 0) QSKIP("Requires an ordinary, unprivileged Linux account");
    }

    void denyChangesUntilAuthorized() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath(".prokyon-vault");
        const auto sub = root + "/.hidden";
        const auto file = sub + "/.cipher";
        const auto config = root + "/gocryptfs.conf";
        const auto iv = root + "/gocryptfs.diriv";
        const auto other = temp.filePath("outside");
        QVERIFY(QDir().mkpath(sub + "/empty"));
        QVERIFY(setMode(root, 0755) && setMode(sub, 0755) && setMode(sub + "/empty", 0700));
        QVERIFY(put(file, 0644) && put(config, 0400) && put(iv, 0444));
        QVERIFY(put(sub + "/executable", 0755) && put(other));
        const auto cleanup = qScopeGuard([&] {
            setMode(root, 0700);
            setMode(sub, 0700);
        });

        QVERIFY(!VaultGuard::isProtected(root));
        QVERIFY(VaultGuard::protect(root));
        QVERIFY(VaultGuard::isProtected(root));
        QVERIFY(VaultGuard::protect(root));
        QCOMPARE(modeOf(root), 0500u);
        QCOMPARE(modeOf(sub), 0500u);
        QCOMPARE(modeOf(sub + "/empty"), 0500u);
        QCOMPARE(modeOf(sub + "/executable"), 0500u);
        QCOMPARE(modeOf(other), 0600u);
        for (const auto &path : {file, config, iv}) {
            QCOMPARE(modeOf(path), 0400u);
            QVERIFY(deniedOpen(path, O_WRONLY | O_TRUNC));
            QVERIFY(deniedOpen(path, O_RDWR));
            QCOMPARE(::unlink(QFile::encodeName(path)), -1);
            QCOMPARE(errno, EACCES);
            QFile readable(path);
            QVERIFY(readable.open(QIODevice::ReadOnly));
            QCOMPARE(readable.readAll(), QByteArray("synthetic"));
        }
        for (const auto &dir : {root, sub}) {
            QVERIFY(deniedOpen(dir + "/extra", O_WRONLY | O_CREAT | O_EXCL));
            QCOMPARE(::mkdir(QFile::encodeName(dir + "/new"), 0700), -1);
            QCOMPARE(errno, EACCES);
        }
        QCOMPARE(::rmdir(QFile::encodeName(sub + "/empty")), -1);
        QCOMPARE(errno, EACCES);
        QCOMPARE(::rename(QFile::encodeName(file), QFile::encodeName(sub + "/moved")), -1);
        QCOMPARE(errno, EACCES);

        QVERIFY(VaultGuard::allowWrites(root));
        QVERIFY(!VaultGuard::isProtected(root));
        QVERIFY(VaultGuard::allowWrites(root));
        QCOMPARE(modeOf(root), 0700u);
        QCOMPARE(modeOf(sub), 0700u);
        QCOMPARE(modeOf(sub + "/empty"), 0700u);
        QCOMPARE(modeOf(sub + "/executable"), 0700u);
        for (const auto &path : {file, config, iv}) QCOMPARE(modeOf(path), 0600u);
        QFile edit(file);
        QVERIFY(edit.open(QIODevice::Append));
        QCOMPARE(edit.write(" updated"), 8);
        edit.close();
        QVERIFY(put(root + "/extra") && put(sub + "/extra"));
        QCOMPARE(::unlink(QFile::encodeName(file)), 0);
        QCOMPARE(::rmdir(QFile::encodeName(sub + "/empty")), 0);
    }

    void verifyChecksDescendantsInPackages() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath("Snapshot ą");
        const auto store = root + "/store-1";
        const auto file = store + "/part";
        QVERIFY(QDir().mkpath(store) && setMode(root, 0700) && setMode(store, 0700));
        QVERIFY(put(file) && put(root + "/receipt"));
        const auto cleanup = qScopeGuard([&] {
            setMode(root, 0700);
            setMode(store, 0700);
        });
        QVERIFY(VaultGuard::protect(root));
        QVERIFY(VaultGuard::isProtected(root));
        QVERIFY(setMode(file, 0600));
        QVERIFY(!VaultGuard::isProtected(root));
        QVERIFY(VaultGuard::protect(root));
        QCOMPARE(modeOf(file), 0400u);
        QVERIFY(setMode(store, 0700));
        QVERIFY(!VaultGuard::isProtected(root));
        QVERIFY(VaultGuard::protect(root));
        QVERIFY(VaultGuard::isProtected(root));
        QVERIFY(VaultGuard::allowWrites(root));
    }

    void preflightRejectsUnsafeEntries() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath("snapshot");
        const auto sub = root + "/nested";
        const auto file = root + "/first";
        const auto outside = temp.filePath("outside");
        const auto extra = sub + "/extra";
        QVERIFY(QDir().mkpath(sub) && setMode(root, 0700) && setMode(sub, 0700));
        QVERIFY(put(file) && put(outside, 0400) && put(sub + "/untouched", 0400));
        auto refusedWithoutChanges = [&] {
            return rejected(root) && modeOf(root) == 0700 && modeOf(file) == 0600
                && modeOf(sub + "/untouched") == 0400 && modeOf(outside) == 0400;
        };
        QVERIFY(QFile::link(outside, extra));
        QVERIFY(refusedWithoutChanges());
        QVERIFY(QFile::remove(extra));
        QCOMPARE(::link(QFile::encodeName(outside), QFile::encodeName(extra)), 0);
        QVERIFY(refusedWithoutChanges());
        QVERIFY(QFile::remove(extra));
        QCOMPARE(::mkfifo(QFile::encodeName(extra), 0600), 0);
        QVERIFY(refusedWithoutChanges());
        QVERIFY(QFile::remove(extra));

        QVERIFY(put(extra));
        for (const mode_t mode : {0000, 0200, 0620, 0602, 04600, 02600, 01600}) {
            QVERIFY(setMode(extra, mode));
            QVERIFY(refusedWithoutChanges());
        }
        QVERIFY(setMode(extra, 0600));
        for (const mode_t mode : {0600, 0770, 0702, 01700, 02700}) {
            QVERIFY(setMode(sub, mode));
            const bool refused = rejected(root);
            QCOMPARE(modeOf(sub), mode);
            QVERIFY(setMode(sub, 0700));
            QVERIFY(refused);
            QCOMPARE(modeOf(file), 0600u);
            QCOMPARE(modeOf(sub + "/untouched"), 0400u);
        }
        QVERIFY(setMode(root, 0777));
        QVERIFY(rejected(root));
        QCOMPARE(modeOf(root), 0777u);
        QVERIFY(setMode(root, 0700));
        QVERIFY(VaultGuard::allowWrites(root));
    }

    void refusesUntrustedPathsAndConcurrentTransitions() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto parent = temp.filePath("location");
        const auto root = parent + "/vault";
        const auto alias = temp.filePath("alias");
        QVERIFY(QDir().mkpath(root) && setMode(root, 0700) && setMode(parent, 0700));
        QVERIFY(rejected(root));
        QVERIFY(put(root + "/item"));
        QVERIFY(rejected("relative"));
        QVERIFY(rejected(root + "/item"));
        QVERIFY(rejected(root + "/../vault"));
        QVERIFY(rejected(root + QChar::Null + "tail"));
        QVERIFY(QFile::link(parent, alias));
        QVERIFY(rejected(alias + "/vault"));
        QVERIFY(QFile::remove(alias));
        QVERIFY(QFile::link(root, alias));
        QVERIFY(rejected(alias));
        QVERIFY(setMode(parent, 0777));
        QVERIFY(rejected(root));
        QVERIFY(setMode(parent, 0700));
        const int fd = ::open(QFile::encodeName(root), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        QVERIFY(fd >= 0);
        const auto close = qScopeGuard([&] { ::close(fd); });
        QCOMPARE(::flock(fd, LOCK_EX | LOCK_NB), 0);
        QVERIFY(rejected(root));
        QCOMPARE(modeOf(root), 0700u);
        QCOMPARE(modeOf(root + "/item"), 0600u);
    }

    void boundedDepth() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath("root");
        QVERIFY(QDir().mkdir(root) && setMode(root, 0700));
        auto dir = root;
        for (int i = 0; i < 129; ++i) {
            dir += "/d";
            QVERIFY(QDir().mkdir(dir) && setMode(dir, 0700));
        }
        QVERIFY(rejected(root));
        QCOMPARE(modeOf(root), 0700u);
    }
};

QTEST_GUILESS_MAIN(VaultGuardTests)
#include "vaultguard_tests.moc"
