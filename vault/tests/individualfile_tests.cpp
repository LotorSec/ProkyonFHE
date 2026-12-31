#include "individualfile.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>
#include <unistd.h>

using namespace IndividualFile;

namespace {
const QByteArray Password("  synthetic document passphrase  ");

bool put(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size();
}

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QStringList entries(const QTemporaryDir &dir) {
    return QDir(dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
}

bool privateFile(const QString &path) {
    struct stat st{};
    return !::lstat(QFile::encodeName(path).constData(), &st) && S_ISREG(st.st_mode)
        && (st.st_mode & 07777) == 0600 && st.st_nlink == 1 && st.st_uid == ::getuid();
}
} // namespace

class IndividualFileTests : public QObject {
    Q_OBJECT
    const QString helper = qEnvironmentVariable("FILE_HELPER");
private slots:
    void initTestCase() { QVERIFY(QFileInfo(helper).isExecutable()); }

    void verifiedPairPromptOrder() {
        TouchSequence sequence{true, true, true};
        int expected = 4;
        for (const auto line : {"T main-register\n", "T main-protect\n", "T swap\n", "T spare-register\n",
                                "T spare-protect\n", "T spare-verify\n", "T swap-back\n", "T main-verify\n"}) {
            QVERIFY(!sequence.complete());
            QVERIFY(!sequence.accept("T verify\n"));
            QVERIFY(sequence.accept(line));
            QCOMPARE(sequence.step, expected++);
            QVERIFY(!sequence.accept(line));
        }
        QVERIFY(sequence.complete());
        QVERIFY(!sequence.accept("T main-register\n"));
        TouchSequence existing{false, false, false};
        QVERIFY(existing.accept("T verified\n"));
        QCOMPARE(existing.step, 12);
        QVERIFY(!existing.accept("T verified\n"));
    }

    void lockConfirmAndRestore() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(QStringLiteral("Folder notes \u00e9.txt"));
        const auto output = path + ".age";
        const auto data = QByteArray(1050000, '\0') + "synthetic tail";
        QVERIFY(put(path, data));
        QVERIFY(::chmod(QFile::encodeName(path).constData(), 0644) == 0);
        QString token;
        QVERIFY(identify(path, token));
        QCOMPARE(token.size(), 64);
        Receipt receipt, open;
        QCOMPARE(process(helper, path, true, Password, nullptr, receipt, token), Result::Ok);
        QCOMPARE(receipt.path, path);
        QCOMPARE(receipt.output, output);
        QCOMPARE(contents(path), data);
        QVERIFY(privateFile(output));
        const auto ciphertext = contents(output);
        QVERIFY(ciphertext.startsWith("age-encryption.org/v1\n"));
        QCOMPARE(process(helper, output, false, Password, nullptr, open), Result::Exists);
        QCOMPARE(process(helper, path, true, Password, nullptr, open), Result::Exists);
        QCOMPARE(contents(path), data);
        QCOMPARE(contents(output), ciphertext);
        const Receipt copy = receipt;
        QString recovery;
        QCOMPARE(removeVerified(receipt, &recovery), Result::Ok);
        QVERIFY(recovery.isEmpty());
        QCOMPARE(entries(dir), QStringList{QFileInfo(output).fileName()});
        QCOMPARE(removeVerified(copy), Result::Invalid);
        QCOMPARE(process(helper, output, false, "wrong passphrase", nullptr, open), Result::Invalid);
        QCOMPARE(entries(dir), QStringList{QFileInfo(output).fileName()});
        QCOMPARE(process(helper, output, false, Password, nullptr, open), Result::Ok);
        QCOMPARE(open.output, path);
        QVERIFY(privateFile(path));
        QCOMPARE(contents(path), data);
        QCOMPARE(contents(output), ciphertext);
        QCOMPARE(removeVerified(open), Result::Invalid);
        QCOMPARE(contents(output), ciphertext);
    }

    void authenticatesEmptyFileAndRejectsDamage() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("empty");
        const auto output = path + ".age";
        Receipt receipt;
        QVERIFY(put(path, {}));
        QCOMPARE(process(helper, path, true, Password, nullptr, receipt), Result::Ok);
        QCOMPARE(removeVerified(receipt), Result::Ok);
        QCOMPARE(process(helper, output, false, Password, nullptr, receipt), Result::Ok);
        QVERIFY(privateFile(path));
        QCOMPARE(QFileInfo(path).size(), 0);
        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::resize(output, QFileInfo(output).size() - 1));
        QCOMPARE(process(helper, output, false, Password, nullptr, receipt), Result::Invalid);
        QCOMPARE(entries(dir), QStringList{"empty.age"});
        QCOMPARE(removeVerified(receipt), Result::Invalid);
    }

    void changedFileCancelsRemoval_data() {
        QTest::addColumn<bool>("changeSource");
        QTest::newRow("original") << true;
        QTest::newRow("encrypted copy") << false;
    }

    void changedFileCancelsRemoval() {
        QFETCH(bool, changeSource);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("data");
        Receipt receipt;
        QVERIFY(put(path, "original"));
        QCOMPARE(process(helper, path, true, Password, nullptr, receipt), Result::Ok);
        const auto changed = changeSource ? path : receipt.output;
        const auto previous = dir.filePath("before");
        QVERIFY(QFile::rename(changed, previous));
        const auto permissions = QFile::permissions(previous);
        QVERIFY(put(changed, contents(previous))); // Same bytes and mode, different inode.
        QVERIFY(QFile::setPermissions(changed, permissions));
        QString recovery;
        QCOMPARE(removeVerified(receipt, &recovery), Result::Changed);
        QVERIFY(recovery.isEmpty());
        QCOMPARE(contents(path), QByteArray("original"));
        QVERIFY(privateFile(receipt.output));
        QCOMPARE(entries(dir).size(), 3);
        QCOMPARE(removeVerified(receipt), Result::Invalid);
    }

    void staleReviewAndUnsafeInputs() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("input"), alias = dir.filePath("alias");
        QString token;
        Receipt receipt;
        QVERIFY(put(path, "sample"));
        QVERIFY(identify(path, token));
        QVERIFY(QFile::resize(path, 4));
        QCOMPARE(process(helper, path, true, Password, nullptr, receipt, token), Result::Changed);
        QCOMPARE(process(helper, path, false, Password, nullptr, receipt), Result::Invalid);
        QCOMPARE(process(helper, path, true, "too short", nullptr, receipt), Result::Invalid);
        QCOMPARE(process(helper, path, true, "two lines\nin one passphrase", nullptr, receipt), Result::Invalid);
        std::atomic_bool stop{true};
        QCOMPARE(process(helper, path, true, Password, &stop, receipt), Result::Cancelled);
        QCOMPARE(process(dir.filePath("absent"), path, true, Password, nullptr, receipt), Result::Failed);
        QCOMPARE(entries(dir), QStringList{"input"});
        QVERIFY(QFile::link(path, alias));
        QVERIFY(!identify(alias, token));
        QVERIFY(!identify(dir.path(), token));
        QVERIFY(!identify(dir.filePath("./input"), token));
        QVERIFY(!identify(dir.filePath("new\nline"), token));
        QVERIFY(QFile::link(path, path + ".age"));
        QCOMPARE(process(helper, path, true, Password, nullptr, receipt), Result::Exists);
        QCOMPARE(contents(path), QByteArray("samp"));
        QCOMPARE(::link(QFile::encodeName(path).constData(), QFile::encodeName(dir.filePath("hard")).constData()), 0);
        QVERIFY(!identify(path, token));
        QCOMPARE(::mkfifo(QFile::encodeName(dir.filePath("pipe")).constData(), 0600), 0);
        QVERIFY(!identify(dir.filePath("pipe"), token));
        QVERIFY(QDir(dir.path()).mkdir(".prokyon-vault"));
        QVERIFY(put(dir.filePath(".prokyon-vault/item"), "fixture"));
        QVERIFY(!identify(dir.filePath(".prokyon-vault/item"), token));
        QVERIFY(QDir(dir.path()).mkdir("backup"));
        QVERIFY(put(dir.filePath("backup/gocryptfs.conf"), "fixture"));
        QVERIFY(put(dir.filePath("backup/item"), "fixture"));
        QVERIFY(!identify(dir.filePath("backup/item"), token));
        QCOMPARE(removeVerified(receipt), Result::Invalid);
    }
};

QTEST_GUILESS_MAIN(IndividualFileTests)
#include "individualfile_tests.moc"
