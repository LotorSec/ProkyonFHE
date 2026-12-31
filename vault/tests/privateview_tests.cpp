#include "backend.h"
#include "privateview.h"
#include "../compute/childprocess.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

class PrivateViewTests final : public QObject {
    Q_OBJECT
    QTemporaryDir home, runtime;
    const QString password = "disposable \"fixture\" passphrase Δ";
    const QString content = "<img src=\"file:///invalid\">\n# Plain text only\n";
    const QString large = QString(65536, '<') + "end";
    std::unique_ptr<Backend> app;
    PrivateView *view = nullptr;
    QString key;

    // Only fixture setup uses mutating commands. No mount or plaintext
    // source file is required to create an actual encrypted test vault.
    bool fixture(const QList<QJsonObject> &commands) {
        QProcess process;
        Prokyon::prepareChild(process);
        process.setStandardErrorFile(QProcess::nullDevice());
        process.start(QStringLiteral(PRIVATE_ENGINE_PATH));
        if (!process.waitForStarted(5000)) return false;
        for (const auto &command : commands) {
            const auto line = QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n';
            if (process.write(line) != line.size()) return false;
        }
        process.closeWriteChannel();
        if (!process.waitForFinished(20000) || process.exitStatus() != QProcess::NormalExit
            || process.exitCode() != 0) return false;
        for (qsizetype i = 0; i < commands.size(); ++i)
            if (!QJsonDocument::fromJson(process.readLine()).object().value("ok").toBool()) return false;
        return process.atEnd();
    }

    int index(const QString &name) const {
        const auto rows = view->entries();
        for (int i = 0; i < rows.size(); ++i)
            if (rows.at(i).toMap().value("name") == name) return i;
        return -1;
    }

    QMap<QString, QByteArray> snapshot() const {
        QMap<QString, QByteArray> files;
        QDirIterator it(app->location(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile file(it.next());
            if (!file.open(QIODevice::ReadOnly)) return {};
            files.insert(file.fileName(), QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256));
        }
        return files;
    }

private slots:
    void initTestCase() {
        QVERIFY(home.isValid() && runtime.isValid());
        QVERIFY(qputenv("HOME", QFile::encodeName(home.path())));
        QVERIFY(qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path())));
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        QQuickStyle::setStyle("Material");
        const Storage::Tools tools{{}, {}, runtime.path()};
        app = std::make_unique<Backend>(tools, home.path());
        view = app->privateView();
        QVERIFY(view && view->available());
        // Isolate the desktop's normal readiness gate from /dev/fuse.
        // The viewer itself must work without a mount binary or worker.
        app->m_available = true;
        QVERIFY(!app->exists() && !view->begin());
        QVERIFY(fixture({{{"Op", "init"}, {"Parent", home.path()}, {"Password", password}}}));
        QVERIFY(fixture({
            {{"Op", "open"}, {"Parent", home.path()}, {"Password", password}},
            {{"Op", "mkdir"}, {"Name", "Notes"}},
            {{"Op", "write"}, {"Dir", QJsonArray{"Notes"}}, {"Name", "One.md"}, {"Text", content}},
            {{"Op", "write"}, {"Name", "Empty.txt"}, {"Text", ""}},
            {{"Op", "write"}, {"Name", "Large.TXT"}, {"Text", large}}
        }));
        app->update();
        QVERIFY(app->exists() && app->ready());
        key = app->m_selectedKey;
        QVERIFY(!key.isEmpty());
    }
    void init() {
        app->m_available = true;
        UnlockLimit::clear(runtime.path(), key);
        app->update();
        QVERIFY(!view->active() && app->ready());
    }
    void cleanup() {
        view->stop();
        QTRY_VERIFY(view->findChildren<QProcess *>().isEmpty());
        QVERIFY(!view->active() && !view->busy() && !app->mounted());
        QVERIFY(view->entries().isEmpty() && view->folder().isEmpty());
        QVERIFY(view->fileName().isEmpty() && view->blocks().isEmpty() && view->error().isEmpty());
        if (app->lockdown()) QVERIFY(app->resumeAccess());
    }
    void prerequisites() {
        app->m_available = false;
        QVERIFY(!view->begin());
        app->m_available = true;
        app->m_view = {false, {}};
        QVERIFY(!view->begin());
        app->m_view = {true, runtime.filePath("synthetic-open")};
        QVERIFY(!view->begin());
        app->m_view = {true, {}};
        app->m_action = Backend::Open;
        QVERIFY(!view->begin());
        app->m_action = Backend::None;
        QVERIFY(view->begin() && view->prompting() && view->active() && app->busy());
        QVERIFY(!view->begin() && !app->ready());
        app->submitFromTerminal(false, password);
        QVERIFY(!view->busy() && app->m_action == Backend::None && !app->canBrowse());
        app->lock();
        QVERIFY(!view->active());
        QVERIFY(view->begin());
        app->autoLock();
        QVERIFY(!view->active());
        app->emergencyLock();
        QVERIFY(!view->begin());
    }
    void pacingAndSuccess() {
        QVERIFY(view->begin());
        view->unlock("bad\nline");
        QVERIFY(!view->busy() && !view->error().isEmpty());
        QCOMPARE(app->attemptsRemaining(), 5);
        view->unlock("wrong fixture password");
        QTRY_VERIFY_WITH_TIMEOUT(!view->busy(), 20000);
        QVERIFY(view->prompting() && !view->error().isEmpty() && view->entries().isEmpty());
        QCOMPARE(app->attemptsRemaining(), 4);
        view->unlock(password);
        QTRY_VERIFY_WITH_TIMEOUT(!view->busy(), 20000);
        QVERIFY(!view->prompting() && view->active());
        QCOMPARE(app->attemptsRemaining(), 5);
        view->stop();
        for (int i = 0; i < 3; ++i) QVERIFY(UnlockLimit::reserve(runtime.path(), key));
        app->refreshLimit();
        QVERIFY(app->unlockPaused() && !view->begin());
    }
    void readOnly() {
        const auto before = snapshot();
        QVERIFY(before.size() >= 6);
        QVERIFY(view->begin());
        view->unlock(password);
        QTRY_VERIFY_WITH_TIMEOUT(!view->busy(), 20000);
        QCOMPARE(view->entries().size(), 3);
        QVERIFY(!app->canBrowse() && app->known() && !app->mounted());
        QVERIFY(!Storage::view(app->m_tools).open());
        view->choose(-1);
        view->choose(3);
        QVERIFY(!view->busy());
        view->choose(index("Notes"));
        QTRY_VERIFY(!view->busy());
        QCOMPARE(view->folder(), "Notes");
        QCOMPARE(view->entries().size(), 1);
        view->choose(index("One.md"));
        QTRY_VERIFY(!view->busy());
        QCOMPARE(view->fileName(), "One.md");
        QCOMPARE(view->blocks(), QStringList{content});
        view->back();
        QVERIFY(view->blocks().isEmpty() && view->fileName().isEmpty());
        view->back();
        QTRY_VERIFY(!view->busy());
        QVERIFY(view->folder().isEmpty());
        view->choose(index("Empty.txt"));
        QTRY_VERIFY(!view->busy());
        QCOMPARE(view->fileName(), "Empty.txt");
        QVERIFY(view->blocks().isEmpty());
        view->back();
        view->choose(index("Large.TXT"));
        QTRY_VERIFY(!view->busy());
        QVERIFY(view->blocks().size() > 1);
        QCOMPARE(view->blocks().join(""), large);
        const auto events = QJsonDocument::fromVariant(app->activity()->lines()).toJson();
        QVERIFY(!events.contains("One.md") && !events.contains("Large.TXT") && !events.contains("Plain text only"));
        app->emergencyLock();
        QVERIFY(!view->active() && view->blocks().isEmpty() && view->entries().isEmpty());
        QCOMPARE(snapshot(), before);
        QVERIFY(!QFileInfo::exists(home.filePath("One.md")));
    }
    void cancelWhileOpening() {
        QVERIFY(view->begin());
        view->unlock(password);
        QVERIFY(view->busy());
        app->emergencyLock();
        QVERIFY(app->lockdown() && !view->active() && !view->busy());
        QTRY_VERIFY(view->findChildren<QProcess *>().isEmpty());
        QVERIFY(view->entries().isEmpty() && !app->mounted());
        QCOMPARE(UnlockLimit::check(runtime.path(), key).failures, 1);
    }
    void changedBeforeReply() {
        QVERIFY(view->begin());
        view->unlock(password);
        QVERIFY(view->busy());
        const auto parked = home.filePath("parked");
        QVERIFY(QDir().rename(app->location(), parked));
        const auto restore = qScopeGuard([&] { QDir().rename(parked, app->location()); });
        QTRY_VERIFY_WITH_TIMEOUT(!view->active(), 20000);
        QVERIFY(view->entries().isEmpty() && view->blocks().isEmpty());
        QCOMPARE(UnlockLimit::check(runtime.path(), key).failures, 1);
    }
    void deadlineAndSessionExpiry() {
        QVERIFY(view->begin());
        view->unlock(password);
        view->m_deadline = 0;
        view->check();
        QVERIFY(view->prompting() && !view->busy() && !view->error().isEmpty());
        view->m_expires = 0;
        view->check();
        QVERIFY(!view->active() && !view->busy());
    }
    void oversizedResponse() {
        QVERIFY(view->begin());
        view->unlock(password);
        QVERIFY(view->busy());
        view->m_output = QByteArray((8 << 20) + 1, 'x');
        view->receive();
        QVERIFY(view->prompting() && !view->busy() && !view->error().isEmpty());
        QVERIFY(view->m_output.isEmpty() && view->entries().isEmpty());
    }
    void responseValidation() {
        PrivateView parser(app.get());
        const auto row = [](const QString &name, int size) {
            return QJsonObject{{"name", name}, {"size", size}, {"folder", false}};
        };
        QVERIFY(!parser.loadEntries({{"entries", QJsonArray{row("../outside.txt", 2)}}}));
        QVERIFY(!parser.loadEntries({{"entries", QJsonArray{row("a\u202eb.txt", 1)}}}));
        const QJsonArray rows{row("a.txt", 1048577), row("b.html", 0), row(".c.md", 1), row("d.pqk", 2)};
        QVERIFY(parser.loadEntries({{"entries", rows}}));
        const auto items = parser.entries();
        QCOMPARE(items.size(), rows.size());
        for (const auto &item : items) QVERIFY(!item.toMap().value("supported").toBool());
        QVERIFY(!parser.loadText({{"text", 2}}));
        QVERIFY(!parser.loadText({{"text", QString(1, QChar::Null)}}));
        QVERIFY(!parser.loadText({{"text", QString(1048577, 'x')}}));
        QVERIFY(parser.blocks().isEmpty());
    }
    void popup() {
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings.append(error.toString());
        });
        engine.rootContext()->setContextProperty("backend", app.get());
        const auto path = QFINDTESTDATA("../src/PrivateView.qml");
        QVERIFY(!path.isEmpty());
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                id: win
                width: 680; height: 540; visible: true
                property bool rtl: false
                property string mono: "monospace"
                property color accent: "blue"
                property color accentFill: "lightblue"
                property color canvas: "white"
                property color surface: "lightgrey"
                property color outline: "grey"
                property color ink: "black"
                property color quiet: "grey"
                property color danger: "red"
                PrivateView { shell: win }
            }
        )", QUrl::fromLocalFile(QFileInfo(path).dir().filePath("PrivateFixture.qml")));
        QVERIFY2(!engine.rootObjects().isEmpty(), qPrintable(warnings.join('\n')));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        auto *panel = window->findChild<QObject *>("privateView");
        auto *field = window->findChild<QQuickItem *>("privateViewPassword");
        auto *body = window->findChild<QQuickItem *>("privateViewNote");
        QVERIFY(panel && field && body);
        QVERIFY(QMetaObject::invokeMethod(panel, "begin"));
        QTRY_VERIFY(field->hasActiveFocus());
        QVERIFY(field->setProperty("text", password));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(index("Notes") >= 0, 20000);
        QVERIFY(field->property("text").toString().isEmpty());
        view->choose(index("Notes"));
        QTRY_VERIFY(index("One.md") >= 0);
        view->choose(index("One.md"));
        QTRY_VERIFY(body->isVisible() && body->property("count").toInt() == 1);
        QTRY_VERIFY(body->property("currentItem").value<QQuickItem *>());
        auto *label = body->property("currentItem").value<QQuickItem *>();
        QVERIFY(label);
        QCOMPARE(label->property("textFormat").toInt(), int(Qt::PlainText));
        QCOMPARE(label->property("text").toString(), content);
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(!panel->property("visible").toBool() && !view->active());
        QVERIFY(!body->property("count").toInt());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
};

QTEST_MAIN(PrivateViewTests)
#include "privateview_tests.moc"
