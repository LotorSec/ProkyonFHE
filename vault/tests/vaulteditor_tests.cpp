#include "backend.h"
#include "vaulteditor.h"
#include "vaultguard.h"
#include "vaultwrite.h"

#include <QClipboard>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QtTest>
#include <sys/stat.h>

namespace {
bool put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
}

QByteArray readAll(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
}

class VaultEditorTests final : public QObject {
    Q_OBJECT
    QTemporaryDir home, runtime;
    Storage::Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
    const QString pass = "disposable fixture password only";
    std::unique_ptr<Backend> app;
    std::unique_ptr<VaultEditor> editor;
    std::unique_ptr<QQmlApplicationEngine> engine;
    QString view;
    QStringList warnings;
    QQuickWindow *window = nullptr;
    QObject *panel = nullptr;
    QQuickItem *area = nullptr;
    QTextDocument *document = nullptr;

    int index(const QString &name) const {
        const auto rows = app->desk()->vault()->rows();
        for (int i = 0; i < rows.size(); ++i)
            if (rows[i].toMap().value("name") == name) return i;
        return -1;
    }
    bool open(const QString &name) {
        const int row = index(name);
        return row >= 0 && QMetaObject::invokeMethod(panel, "openRow", Q_ARG(int, row))
            && QTest::qWaitFor([this] { return !editor->busy(); });
    }
    bool idle() const {
        return !app->busy() && !app->desk()->vault()->busy() && !editor->busy();
    }
    void append(const QString &text) {
        QTextCursor cursor(document);
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(text);
    }

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        QVERIFY(home.isValid() && runtime.isValid());
        ::umask(0077);
        QVERIFY(qputenv("HOME", QFile::encodeName(home.path())));
        QVERIFY(qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path())));
        QVERIFY(put(runtime.filePath("empty-mountinfo"), {}));
        QVERIFY(Storage::available(tools));
        runtime.setAutoRemove(false);
        home.setAutoRemove(false);
        app = std::make_unique<Backend>(tools, home.path());
        app->m_volumes.m_mountInfo = runtime.filePath("empty-mountinfo");
        app->refresh();
        QVERIFY(app->drives().isEmpty() && app->ready() && !app->exists());
        app->desk()->activate(true);
        editor = std::make_unique<VaultEditor>(app->desk());
        app->submit(true, pass, pass);
        QTRY_VERIFY_WITH_TIMEOUT(idle() && app->exists(), 30000);
        app->submit(false, pass, {});
        QTRY_VERIFY_WITH_TIMEOUT(idle() && app->canBrowse() && app->desk()->vault()->inVault(), 30000);
        view = Storage::view(tools).path;
        QVERIFY(!view.isEmpty());
        QVERIFY(put(view + "/Journal.md", "\xef\xbb\xbf# Notes\r\nOne\xc2\xa0two\r\n"));
        QVERIFY(put(view + "/Journal (2).md", "older revision"));
        QVERIFY(put(view + "/Guide.markdown", "# Guide\n"));
        QVERIFY(put(view + "/Empty.txt", {}));
        QVERIFY(put(view + "/Large.txt", QByteArray(VaultWrite::MaxTextBytes + 1, 'A')));
        QVERIFY(put(view + "/Binary.txt", QByteArray("a\0b", 3)));
        QVERIFY(put(view + "/Bad.txt", QByteArray("a\xff", 2)));
        QVERIFY(put(view + "/Mixed.txt", "a\nb\r\n"));
        QVERIFY(put(view + "/Other.pdf", "plaintext"));
        QVERIFY(put(view + "/Markup.TXT", "<b>plain</b>"));
        QVERIFY(put(view + "/Changed.txt", "earlier"));
        app->desk()->vault()->refresh();
        QTRY_VERIFY(idle() && index("Journal.md") >= 0);

        engine = std::make_unique<QQmlApplicationEngine>();
        connect(engine.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &errors) {
            for (const auto &err : errors) warnings << err.toString();
        });
        engine->rootContext()->setContextProperty("vaultEditor", editor.get());
        engine->rootContext()->setContextProperty("backend", app.get());
        engine->loadData(R"(
            import QtQuick
            import QtQuick.Controls
            ApplicationWindow {
                width: 830; height: 600; visible: true
                VaultEditor {
                    shell: ({ dark:false, rtl:false, mono:"monospace", canvas:"white", ink:"black",
                              danger:"red", quiet:"grey" })
                }
            }
        )", QUrl("qrc:/EditorFixture.qml"));
        QVERIFY2(!engine->rootObjects().isEmpty(), qPrintable(warnings.join('\n')));
        window = qobject_cast<QQuickWindow *>(engine->rootObjects().first());
        QVERIFY(window);
        panel = window->findChild<QObject *>("privateVaultEditor");
        QVERIFY(panel);
        area = window->findChild<QQuickItem *>("privateEditorBody");
        QVERIFY(area);
        document = area->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        QVERIFY(document);
    }

    void saveRevision() {
        const auto original = readAll(view + "/Journal.md");
        QVERIFY(open("Journal.md"));
        QVERIFY2(editor->ready(), qPrintable(editor->error()));
        QCOMPARE(document->toRawText(), QString("# Notes\u2029One\u00a0two\u2029"));
        QVERIFY(!editor->dirty());
        append("More 🗝");
        QVERIFY(editor->dirty());
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(idle() && !editor->ready() && !panel->property("visible").toBool());
        QCOMPARE(readAll(view + "/Journal.md"), original);
        QCOMPARE(readAll(view + "/Journal (2).md"), QByteArray("older revision"));
        QCOMPARE(readAll(view + "/Journal (3).md"), original + QString("More 🗝").toUtf8());
        QVERIFY(document->isEmpty() && !document->isUndoAvailable());
        QVERIFY(area->property("text").toString().isEmpty());
        QVERIFY(editor->source().isEmpty());
        QVERIFY(!QFileInfo::exists(home.filePath("Journal (3).md")));
    }

    void emptyNoteAndSaveButton() {
        QVERIFY(open("Empty.txt"));
        QVERIFY(editor->ready() && document->isEmpty());
        QTRY_VERIFY(area->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_N);
        auto *save = window->findChild<QQuickItem *>("saveVaultRevision");
        QVERIFY(save);
        QTRY_VERIFY(save->isEnabled() && save->width() > 0 && save->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, save->mapToScene(save->boundingRect().center()).toPoint());
        QTRY_VERIFY(idle() && !editor->ready());
        QCOMPARE(readAll(view + "/Empty (2).txt"), QByteArray("n"));
        QCOMPARE(QFileInfo(view + "/Empty.txt").size(), 0);
    }

    void markdownRevision() {
        QVERIFY(open("Guide.markdown"));
        QVERIFY2(editor->ready(), qPrintable(editor->error()));
        auto *name = window->findChild<QObject *>("privateRevisionName");
        QVERIFY(name);
        QCOMPARE(name->property("text").toString(), QString("Guide (2).markdown"));
        append("One more line");
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(idle() && !editor->ready());
        QCOMPARE(readAll(view + "/Guide.markdown"), QByteArray("# Guide\n"));
        QCOMPARE(readAll(view + "/Guide (2).markdown"), QByteArray("# Guide\nOne more line"));
    }

    void rejectUnsupported() {
        for (auto name : {"Large.txt", "Binary.txt", "Bad.txt", "Mixed.txt", "Other.pdf"}) {
            QVERIFY(open(name));
            QVERIFY(!editor->ready());
            QVERIFY(!editor->error().isEmpty());
            QVERIFY(document->isEmpty());
            editor->clear();
        }
    }

    void collisionAndConflict() {
        QVERIFY(open("Changed.txt"));
        QVERIFY(editor->ready());
        append(" + draft");
        for (auto invalid : {"Changed.txt", "../outside.txt", "Other.md"}) {
            editor->save(invalid);
            QVERIFY(editor->ready() && editor->dirty() && !editor->error().isEmpty());
        }
        editor->save("Empty.txt");
        QTRY_VERIFY(idle() && !editor->error().isEmpty());
        QVERIFY(editor->ready() && editor->dirty());
        QCOMPARE(QFileInfo(view + "/Empty.txt").size(), 0);
        QVERIFY(QFile::rename(view + "/Changed.txt", view + "/Moved.txt"));
        QVERIFY(put(view + "/Changed.txt", "new contents"));
        editor->save("Revision.txt");
        QVERIFY(editor->conflict() && editor->dirty());
        QVERIFY(!QFileInfo::exists(view + "/Revision.txt"));
        editor->save("Revision.txt");
        QTRY_VERIFY(idle() && !editor->ready());
        QCOMPARE(readAll(view + "/Revision.txt"), QByteArray("earlier + draft"));
        QCOMPARE(readAll(view + "/Changed.txt"), QByteArray("new contents"));
        QCOMPARE(readAll(view + "/Moved.txt"), QByteArray("earlier"));
    }

    void clearWhileOpening() {
        QSignalSpy loaded(editor.get(), &VaultEditor::loaded);
        QVERIFY(QMetaObject::invokeMethod(panel, "openRow", Q_ARG(int, index("Empty.txt"))));
        QVERIFY(editor->busy());
        const auto readers = editor->findChildren<QFutureWatcherBase *>();
        QVERIFY(!readers.isEmpty());
        const auto pending = static_cast<QFutureWatcher<bool> *>(readers.last())->future();
        editor->clear();
        QVERIFY(pending.isFinished());
        QVERIFY(!editor->busy() && document->isEmpty());
        QVERIFY(open("Markup.TXT"));
        QCOMPARE(loaded.count(), 1);
        QVERIFY(editor->ready());
        QCOMPARE(document->toPlainText(), QString("<b>plain</b>"));
        editor->clear();
        QVERIFY(document->isEmpty());
    }

    void staleRow() {
        QVERIFY(QFile::rename(view + "/Empty.txt", view + "/Replaced.txt"));
        QVERIFY(put(view + "/Empty.txt", "replacement"));
        QVERIFY(open("Empty.txt"));
        QVERIFY(!editor->ready() && !editor->error().isEmpty());
        QVERIFY(document->isEmpty());
        editor->clear();
    }

    void lockClearsAndBlocksClipboard() {
        QVERIFY(open("Journal.md"));
        QVERIFY(editor->ready());
        QTRY_VERIFY(area->hasActiveFocus());
        // Only use the offscreen clipboard. Keep real desktop clipboards untouched.
        if (QGuiApplication::platformName() == "offscreen") {
            auto *clip = QGuiApplication::clipboard();
            clip->setText("fixture");
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_End, Qt::ShiftModifier);
            QVERIFY(area->property("selectedText").toString().isEmpty());
            // Even a programmatic selection should not enable copy or cut.
            QVERIFY(QMetaObject::invokeMethod(area, "selectAll"));
            QVERIFY(!area->property("selectedText").toString().isEmpty());
            QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_X, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
            QCOMPARE(clip->text(), QString("fixture"));
            QVERIFY(!editor->dirty());
            QVERIFY(QMetaObject::invokeMethod(area, "deselect"));
        }
        QTest::keyClick(window, Qt::Key_B);
        QVERIFY(editor->dirty());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(!editor->ready() && !panel->property("visible").toBool());
        QVERIFY(document->isEmpty() && !document->isUndoAvailable() && !document->isRedoAvailable());
        QVERIFY(area->property("text").toString().isEmpty());
        auto *name = window->findChild<QQuickItem *>("privateRevisionName");
        QVERIFY(name && name->property("text").toString().isEmpty() && !name->property("canUndo").toBool());
        QVERIFY(editor->source().isEmpty() && editor->error().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!app->mounted() && idle(), 30000);
        editor->save("After.txt");
        QVERIFY(!QFileInfo::exists(home.filePath("After.txt")));
    }

    void cleanupTestCase() {
        engine.reset();
        editor.reset();
        app.reset();
        QVERIFY(Storage::lock(tools));
        const auto cipher = home.filePath(".prokyon-vault");
        if (VaultGuard::isProtected(cipher)) QVERIFY(VaultGuard::allowWrites(cipher));
        runtime.setAutoRemove(true);
        home.setAutoRemove(true);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
};

QTEST_MAIN(VaultEditorTests)
#include "vaulteditor_tests.moc"
