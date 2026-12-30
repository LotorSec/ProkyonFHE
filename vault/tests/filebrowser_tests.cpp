#include "filebrowser.h"

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

namespace {
bool fixture(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::NewOnly | QIODevice::WriteOnly) && file.write("sample") == 6;
}
} // namespace

class FileBrowserTests : public QObject {
    Q_OBJECT
    QTemporaryDir runtime;
    Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};

private slots:
    void initTestCase() {
        QVERIFY(runtime.isValid());
        QVERIFY(Storage::view(tools).known && !Storage::view(tools).open());
    }

    void localFolder() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir().mkdir(root.filePath("Documents")));
        QVERIFY(fixture(root.filePath("Documents/example.txt")));
        QVERIFY(QDir().mkdir(root.filePath(".prokyon-vault")));
        QVERIFY(fixture(root.filePath(".hidden")));
        QVERIFY(fixture(root.filePath("plain.txt")));
        QVERIFY(QFile::link(root.filePath("Documents"), root.filePath("shortcut")));
        QVERIFY(::mkfifo(QFile::encodeName(root.filePath("pipe")), 0600) == 0);
        FileBrowser browser(tools);
        QVERIFY(!browser.busy() && !browser.hasFolder() && browser.rows().isEmpty());
        browser.start(root.path()); // The same private entry point as the folder picker.
        QTRY_VERIFY(!browser.busy());
        QVERIFY(!browser.failed() && !browser.inVault() && !browser.canGoUp());
        QCOMPARE(browser.folder(), QDir(root.path()).dirName());
        QCOMPARE(browser.rows().size(), 4);
        QCOMPARE(browser.hiddenCount(), 1); // .hidden, not the reserved vault storage.
        QVERIFY(!browser.hiddenPartial());
        QCOMPARE(browser.rows().first().toMap()["name"].toString(), QString("Documents"));
        for (const auto &item : browser.rows()) {
            const auto row = item.toMap();
            const auto name = row["name"].toString();
            const bool ordinary = name == "plain.txt" || name == "Documents";
            QCOMPARE(row["status"].toString(), ordinary ? QString("outside") : QString("unknown"));
            QCOMPARE(row["folder"].toBool(), name == "Documents");
            QCOMPARE(row["size"].toLongLong(), name == "plain.txt" ? 6 : -1);
        }
        browser.enter(-1);
        browser.enter(4);
        browser.enter(2);
        browser.up();
        QVERIFY(!browser.busy());
        browser.enter(0);
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.canGoUp());
        QCOMPARE(browser.preview().root, root.filePath("Documents"));
        QVERIFY(browser.preview().device && browser.preview().current());
        QCOMPARE(browser.folder(), QString("Documents"));
        QCOMPARE(browser.rows().size(), 1);
        browser.up();
        QTRY_VERIFY(!browser.busy());
        QVERIFY(!browser.canGoUp());
        QCOMPARE(browser.preview().root, root.path());
        browser.refresh();
        QVERIFY(browser.preview().root.isEmpty());
        browser.clear();
        QTest::qWait(40);
        QVERIFY(!browser.busy() && !browser.hasFolder() && browser.rows().isEmpty());
        browser.start(root.filePath("shortcut"));
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.failed() && browser.rows().isEmpty());
        browser.start(root.filePath(".prokyon-vault"));
        QVERIFY(browser.failed() && browser.rows().isEmpty());
    }

    void replacementAndLimit() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto child = root.filePath("Folder");
        QVERIFY(QDir().mkdir(child));
        FileBrowser browser(tools);
        browser.start(root.path());
        QTRY_VERIFY(!browser.busy());
        QVERIFY(QDir().rename(child, root.filePath("Previous")));
        QVERIFY(QDir().mkdir(child));
        browser.enter(0);
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.failed() && !browser.hasFolder());
        for (int i = 0; i < 501; ++i)
            QVERIFY(fixture(root.filePath(QString::number(i))));
        browser.start(root.path());
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.truncated());
        QCOMPARE(browser.rows().size(), 500);
        browser.setView(root.path()); // A directory alone is not a Prokyon mount.
        browser.showVault();
        QVERIFY(browser.failed() && browser.rows().isEmpty() && !browser.inVault());
    }

    void refreshKeepsOnlyUnchangedFiles() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir().mkdir(root.filePath("Folder")));
        for (const auto *name : {"keep", "replace", "rewrite"})
            QVERIFY(fixture(root.filePath(name)));
        FileBrowser browser(tools);
        QSignalSpy discarded(&browser, &FileBrowser::discarded);
        browser.start(root.path());
        QTRY_VERIFY(!browser.busy());
        const auto row = [&](const QString &name) {
            for (int i = 0; i < browser.rows().size(); ++i)
                if (browser.rows()[i].toMap()["name"].toString() == name) return i;
            return -1;
        };
        const auto stampOf = [&](const QString &name) {
            return browser.rows().value(row(name)).toMap()["stamp"].toString();
        };
        const auto keep = stampOf("keep"), replace = stampOf("replace"), rewrite = stampOf("rewrite");
        QVERIFY(!keep.isEmpty() && keep != replace);
        QVERIFY(stampOf("Folder").isEmpty());
        QVERIFY(browser.unchanged(row("keep")) && browser.unchanged(row("replace")));
        QVERIFY(!browser.unchanged(row("Folder")) && !browser.unchanged(-1) && !browser.unchanged(99));

        QVERIFY(fixture(root.filePath("replacement")));
        QVERIFY(QFile::remove(root.filePath("replace")));
        QVERIFY(QFile::rename(root.filePath("replacement"), root.filePath("replace")));
        QFile file(root.filePath("rewrite"));
        QVERIFY(file.open(QIODevice::Append) && file.write("more") == 4);
        file.close();
        QVERIFY(browser.unchanged(row("keep")));
        QVERIFY(!browser.unchanged(row("replace")) && !browser.unchanged(row("rewrite")));

        discarded.clear();
        browser.refresh();
        QTRY_VERIFY(!browser.busy());
        QCOMPARE(discarded.size(), 0);
        QCOMPARE(stampOf("keep"), keep);
        QVERIFY(stampOf("replace") != replace && stampOf("rewrite") != rewrite);
        browser.enter(row("Folder"));
        QCOMPARE(discarded.size(), 1);
        QTRY_VERIFY(!browser.busy());
        browser.up();
        QCOMPARE(discarded.size(), 2);
        QTRY_VERIFY(!browser.busy());
        browser.clear();
        QCOMPARE(discarded.size(), 3);
    }

    void verifiedViewAndLock() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const Storage::Location location{home.path(), Storage::identity(home.path())};
        const QByteArray passphrase("synthetic vault fixture");
        QVERIFY(Storage::initialize(tools, location, passphrase));
        runtime.setAutoRemove(false);
        home.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                runtime.setAutoRemove(true);
                home.setAutoRemove(true);
            }
        });
        QVERIFY(Storage::unlock(tools, location, passphrase));
        const auto view = Storage::view(tools);
        QVERIFY(view.open());
        QVERIFY(fixture(view.path + "/example.txt"));
        FileBrowser browser(tools);
        browser.showVault();
        QVERIFY(browser.failed());
        browser.setView(view.path);
        browser.showVault();
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.inVault() && !browser.failed());
        QVERIFY(browser.preview().root.isEmpty());
        QCOMPARE(browser.rows().size(), 1);
        QCOMPARE(browser.rows().first().toMap()["status"].toString(), QString("inside"));
        browser.clear();
        QVERIFY(!browser.hasFolder());
        browser.showVault();
        browser.setView({});
        QTest::qWait(50);
        QVERIFY(!browser.busy() && !browser.hasFolder() && browser.rows().isEmpty());
        browser.setView(view.path);
        browser.showVault();
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.inVault());
        QVERIFY(Storage::lock(tools)); // The browser leaves no persistent directory handle.
        browser.refresh();
        QTRY_VERIFY(!browser.busy());
        QVERIFY(browser.failed() && !browser.inVault() && browser.rows().isEmpty());
    }
};

QTEST_GUILESS_MAIN(FileBrowserTests)
#include "filebrowser_tests.moc"
