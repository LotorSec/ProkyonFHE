// Copyright (c) 2026 LotorSec. Licensed under the MIT license.
#include "sharing.h"
#include "importfile.h"
#include "unlocklimit.h"

#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

namespace {
QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
bool writeNew(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
}
bool isPrivate(const QString &path) {
    struct stat st{};
    return !::lstat(QFile::encodeName(path).constData(), &st) && S_ISREG(st.st_mode)
        && (st.st_mode & 07777) == 0600 && st.st_nlink == 1;
}
} // namespace

class SharingTests final : public QObject {
    Q_OBJECT
    const QString helper = qEnvironmentVariable("FILE_HELPER");
    const QString password = QStringLiteral("synthetic sharing passphrase");
    QTemporaryDir runtime;

    void pick(Sharing &controller, Sharing::Choice choice, const QString &path) {
        controller.m_picking = choice;
        controller.chosen(path);
    }

private slots:
    void initTestCase() {
        QVERIFY(runtime.isValid());
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path()));
        QCOMPARE(Storage::fileHelper(), helper);
        QVERIFY(QFileInfo(helper).isExecutable());
    }

    void endToEnd() {
        QTemporaryDir files;
        QVERIFY(files.isValid());
        Sharing controller;
        QVERIFY(controller.available());
        controller.begin("generate");
        pick(controller, Sharing::Destination, files.path());
        QVERIFY(controller.ready());
        QVERIFY(!controller.submit({}, password, "different"));
        QVERIFY(!controller.submit({}, "short", "short"));
        QVERIFY(controller.submit({}, password, password));
        QVERIFY(controller.busy());
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 30000);
        QVERIFY2(controller.done(), qPrintable(controller.note()));
        const auto identity = controller.output(), publicPath = controller.m_request.publicPath();
        QVERIFY(isPrivate(identity));
        QVERIFY(isPrivate(publicPath));
        QVERIFY(contents(publicPath).startsWith("age1pq1"));
        QVERIFY(contents(identity).startsWith("age-encryption.org/v1\n-> scrypt "));
        const auto fingerprint = controller.fingerprint();
        QCOMPARE(fingerprint.size(), 64);
        const auto originalKey = contents(identity);
        QCOMPARE(IndividualFile::processShare(helper, controller.m_request, password.toUtf8(), nullptr),
                 IndividualFile::Result::Exists);
        QCOMPARE(contents(identity), originalKey);

        const auto original = files.filePath("private-fixture.txt");
        const auto data = QByteArray(170000, 'x') + "synthetic sharing data";
        QVERIFY(writeNew(original, data));
        controller.begin("send");
        pick(controller, Sharing::Source, original);
        pick(controller, Sharing::Key, publicPath);
        QCOMPARE(controller.fingerprint(), fingerprint);
        QVERIFY(controller.hybrid());
        pick(controller, Sharing::Destination, files.path());
        QVERIFY(controller.ready());
        const auto package = controller.output();
        QVERIFY(!package.contains("private-fixture"));
        QVERIFY(!controller.submit({}, {}, {}));
        QVERIFY(!controller.submit("not the fingerprint", {}, {}));
        QVERIFY(!QFileInfo::exists(package));
        QVERIFY(controller.submit(fingerprint, {}, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY2(controller.done(), qPrintable(controller.note()));
        QVERIFY(isPrivate(package));
        QCOMPARE(contents(original), data);
        QVERIFY(contents(package).startsWith("age-encryption.org/v1\n"));
        QVERIFY(!contents(package).contains("synthetic sharing data"));
        QCOMPARE(IndividualFile::processShare(helper, controller.m_request, {}, nullptr),
                 IndividualFile::Result::Exists);

        controller.begin("receive");
        pick(controller, Sharing::Source, package);
        pick(controller, Sharing::Key, identity);
        pick(controller, Sharing::Destination, files.path());
        QVERIFY(controller.ready());
        const auto received = controller.output();
        QVERIFY(received.endsWith(".received"));
        QVERIFY(controller.submit({}, "incorrect synthetic passphrase", {}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 30000);
        QVERIFY(controller.failed());
        QCOMPARE(UnlockLimit::check(runtime.path(), controller.m_request.identityToken).failures, 1);
        QVERIFY(!QFileInfo::exists(received));
        QVERIFY(controller.submit({}, password, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 30000);
        QVERIFY2(controller.done(), qPrintable(controller.note()));
        QCOMPARE(UnlockLimit::check(runtime.path(), controller.m_request.identityToken).failures, 0);
        QVERIFY(isPrivate(received));
        QCOMPARE(contents(received), data);
        QCOMPARE(contents(identity), originalKey);
        QCOMPARE(contents(original), data);
        controller.clear();
        QVERIFY(controller.note().isEmpty() && controller.fingerprint().isEmpty());
        QVERIFY(controller.source().isEmpty() && controller.output().isEmpty() && controller.keyPath().isEmpty());
        QVERIFY(!controller.ready());

        // Publish, then lock while Qt still has the finished event queued.
        // The readable copy and the successful attempt must both be reported.
        controller.begin("receive");
        pick(controller, Sharing::Source, package);
        pick(controller, Sharing::Key, identity);
        pick(controller, Sharing::Destination, files.path());
        const auto saved = controller.output(), token = controller.m_request.identityToken;
        QVERIFY(controller.submit({}, password, {}));
        controller.m_job.waitForFinished();
        QCOMPARE(controller.m_job.result(), IndividualFile::Result::Ok);
        QVERIFY(controller.busy());
        controller.clear();
        QTRY_VERIFY(!controller.busy());
        QCOMPARE(contents(saved), data);
        QCOMPARE(UnlockLimit::check(runtime.path(), token).failures, 0);
        QVERIFY(controller.source().isEmpty() && controller.output().isEmpty() && controller.keyPath().isEmpty());
        QVERIFY(controller.report().contains(QFileInfo(saved).fileName()));
        QVERIFY(controller.report().contains("readable"));
        QVERIFY(!controller.report().contains(files.path()));
        controller.clear();
        QVERIFY(!controller.report().isEmpty());
        controller.dismissReport();
        QVERIFY(controller.report().isEmpty());
    }

    void encryptedCopyFromLiveFixture() {
        using namespace IndividualFile;
        QTemporaryDir root, output;
        QVERIFY(root.isValid() && output.isValid());
        const Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
        if (!Storage::available(tools)) QSKIP("gocryptfs or FUSE unavailable");
        root.setAutoRemove(false);
        runtime.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                root.setAutoRemove(true);
                runtime.setAutoRemove(true);
            }
        });
        const Storage::Location folder{root.path(), Storage::identity(root.path())};
        QVERIFY(Storage::initialize(tools, folder, password.toUtf8()));
        QVERIFY(Storage::unlock(tools, folder, password.toUtf8()));
        const auto view = Storage::view(tools).path;
        QVERIFY(!view.isEmpty());
        const QByteArray data("fixture from mounted vault");
        ShareRequest make;
        make.action = ShareAction::Generate;
        make.destination = shareDestination(output.path());
        make.output = output.filePath("Prokyon-private.identity");
        QCOMPARE(processShare(helper, make, password.toUtf8(), nullptr), Result::Ok);
        ShareRequest send;
        send.action = ShareAction::Send;
        send.inVault = true;
        send.destination = make.destination;
        send.source = view + "/file.txt";
        send.output = output.filePath("package.share.age");
        QVERIFY(writeNew(send.source, data));
        QVERIFY(readRecipient(make.publicPath(), send.recipient));
        struct stat parent{}, input{};
        QVERIFY(!::stat(QFile::encodeName(view).constData(), &parent));
        QVERIFY(!::stat(QFile::encodeName(send.source).constData(), &input));
        send.listedFolder = {view, Storage::identity(view), parent.st_ino, parent.st_dev};
        QVERIFY(identifyVault(send.source, send.listedFolder.mountId, send.token));
        send.listedStamp = "stale";
        QCOMPARE(processShare(helper, send, {}, nullptr), Result::Changed);
        send.listedStamp = listedFileStamp(input);
        QCOMPARE(processShare(helper, send, {}, nullptr), Result::Ok);
        QCOMPARE(contents(send.source), data);
        QCOMPARE(QDir(output.path()).entryList(QDir::Files | QDir::Hidden).size(), 3);

        ShareRequest receive;
        receive.action = ShareAction::Receive;
        receive.identity = make.output;
        receive.destination = make.destination;
        QVERIFY(identify(receive.identity, receive.identityToken));
        auto mounted = receive;
        mounted.inVault = true;
        mounted.listedFolder = send.listedFolder;
        mounted.source = view + "/inbox.share.age";
        mounted.output = output.filePath("from-vault.received");
        QVERIFY(writeNew(mounted.source, contents(send.output)));
        QVERIFY(identifyVault(mounted.source, mounted.listedFolder.mountId, mounted.token));
        QVERIFY(!::stat(QFile::encodeName(mounted.source).constData(), &input));
        mounted.listedStamp = "stale";
        QCOMPARE(processShare(helper, mounted, password.toUtf8(), nullptr), Result::Changed);
        QVERIFY(!QFileInfo::exists(mounted.output));
        mounted.listedStamp = listedFileStamp(input);
        QCOMPARE(processShare(helper, mounted, password.toUtf8(), nullptr), Result::Ok);
        QCOMPARE(contents(mounted.source), contents(send.output));
        QVERIFY(Storage::lock(tools));
        QCOMPARE(contents(mounted.output), data);
        QVERIFY(isPrivate(mounted.output));

        receive.source = send.output;
        receive.output = output.filePath("test.received");
        QVERIFY(identify(receive.source, receive.token));
        QCOMPARE(processShare(helper, receive, password.toUtf8(), nullptr), Result::Ok);
        QCOMPARE(contents(receive.output), data);
    }

    void invalidSelectionsAndCancellation() {
        using namespace IndividualFile;
        QTemporaryDir files;
        QVERIFY(files.isValid());
        const auto keyPath = files.filePath("recipient.txt");
        const auto fake = "age1" + QByteArray(58, 'x');
        QVERIFY(writeNew(keyPath, fake + '\n' + fake + '\n'));
        QByteArray key;
        QVERIFY(!readRecipient(keyPath, key));
        QVERIFY(key.isEmpty());
        const auto source = files.filePath("sample.bin");
        QVERIFY(writeNew(source, "initial"));
        const auto link = files.filePath("alias");
        QVERIFY(QFile::link(source, link));
        Sharing controller;
        controller.begin("send");
        pick(controller, Sharing::Source, link);
        QVERIFY(controller.source().isEmpty());
        pick(controller, Sharing::Source, source);
        pick(controller, Sharing::Key, keyPath);
        QVERIFY(controller.keyPath().isEmpty());
        pick(controller, Sharing::Destination, files.path());
        QVERIFY(!controller.ready());
        auto request = controller.m_request;
        request.recipient = fake;
        std::atomic_bool cancel{true};
        QCOMPARE(processShare(helper, request, {}, &cancel), Result::Cancelled);
        QCOMPARE(processShare(helper, request, {}, nullptr), Result::Invalid);
        QVERIFY(!QFileInfo::exists(request.output));
        QVERIFY(QFile::resize(source, 3));
        QCOMPARE(processShare(helper, request, {}, nullptr), Result::Changed);
        QVERIFY(!QFileInfo::exists(request.output));
        controller.begin("generate");
        pick(controller, Sharing::Destination, files.path());
        QVERIFY(controller.submit({}, password, password));
        controller.clear();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(controller.output().isEmpty());
        QVERIFY(controller.report().isEmpty());
        QVERIFY(!QFileInfo::exists(files.filePath("Prokyon-private.identity")));
        QVERIFY(!QFileInfo::exists(files.filePath("Prokyon-public.txt")));
    }
};

QTEST_GUILESS_MAIN(SharingTests)
#include "sharing_tests.moc"
