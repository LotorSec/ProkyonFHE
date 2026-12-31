#include "answerpreview.h"
#include "recoveryguide.h"
#include <algorithm>
#include <memory>
#include <QClipboard>
#include <QDir>
#include <QDesktopServices>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlIncubationController>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QtQuickTest/quicktest.h>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "brand.h"
#include "calibration.h"
#include "desktop.h"
#include "passphrasegenerator.h"
#include <QScopeGuard>
#include "sharing.h"
#include "theme.h"
#include "translator.h"
#include "vaultguard.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

#include "fixtureportal.h"

class FileManagerFixture : public QObject {
    Q_OBJECT
public:
    QUrl destination;
public slots:
    void open(const QUrl &url) { destination = url; }
};

class ProkyonPersonalTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void selectionCalibration() {
        const QString profile(64, 'a');
        const QJsonArray cpu{100, 120, 140}, gpu{90, 100, 110};
        const QJsonObject baseline{{"verified_ui", cpu}, {"end_to_end", cpu}};
        const auto trial = [&](QJsonArray verified, QJsonArray frame) {
            return QJsonObject{{"lanes", baseline},
                {"cuda", QJsonObject{{"verified_ui", verified}, {"end_to_end", frame}}}};
        };
        const auto win = trial(gpu, gpu);
        const QJsonObject receipt{{"profile", profile}, {"case", "ninefold-bgv-4096-v1"},
                                  {"samples", 101}, {"rounds", QJsonArray{win, win, win}}};
        QVERIFY(preferGpuForSelection(receipt, profile));
        // Receipt policy only. This test never starts a probe or a worker.
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto path = scratch.filePath("selection-profile.json");
        const auto bytes = QJsonDocument(receipt).toJson(QJsonDocument::Compact);
        QVERIFY(write(path, bytes));
        const auto owner = QFile::ReadOwner | QFile::WriteOwner;
        QVERIFY(QFile::setPermissions(path, owner));
        QVERIFY(preferGpuFromReceipt(path, profile));
        const auto alias = scratch.filePath("alias");
        QVERIFY(QFile::link(path, alias));
        QVERIFY(!preferGpuFromReceipt(alias, profile));
        QVERIFY(QFile::setPermissions(path, owner | QFile::ReadOther));
        QVERIFY(!preferGpuFromReceipt(path, profile));
        QVERIFY(QFile::setPermissions(path, owner));
        QVERIFY(write(path, bytes + QByteArray(16384, ' ')));
        QVERIFY(!preferGpuFromReceipt(path, profile));
        auto badDigest = receipt;
        badDigest["profile"] = QString(64, 'z');
        QVERIFY(!preferGpuForSelection(badDigest, badDigest["profile"].toString()));
        QVERIFY(!preferGpuForSelection({}, profile));
        QVERIFY(!preferGpuForSelection(receipt, {}));
        QVERIFY(!preferGpuForSelection(receipt, QString(64, 'b')));
        auto rejected = receipt;
        rejected["samples"] = 100;
        QVERIFY(!preferGpuForSelection(rejected, profile));
        rejected = receipt;
        rejected["case"] = "other";
        QVERIFY(!preferGpuForSelection(rejected, profile));
        rejected = receipt;
        rejected["rounds"] = QJsonArray{win, win};
        QVERIFY(!preferGpuForSelection(rejected, profile));
        for (auto bad : {trial({95, 102, 110}, gpu), trial(gpu, {90, 114, 125}),
                         trial(gpu, {90, 125, 130}), trial({100, 50, 70}, gpu),
                         trial({}, gpu), trial(gpu, {0, 80, 90})}) {
            rejected["rounds"] = QJsonArray{win, bad, win};
            QVERIFY(!preferGpuForSelection(rejected, profile));
        }
    }

    void activityHistory() {
        Activity events;
        for (int i = 0; i < 80; ++i)
            events.append(Activity::Verified);
        QCOMPARE(events.lines().size(), 32);
        events.clear();
        QVERIFY(events.lines().isEmpty());
    }

    void passwordErrors() {
        QTemporaryDir home, run;
        auto tools = Storage::Tools::local();
        tools.runtime = run.path();
        Backend backend(tools, home.path());
        QVERIFY(backend.ready());
        backend.submit(true, "short", "short");
        QVERIFY(backend.failed());
        backend.submit(true, "a synthetic password", "a different synthetic password");
        QVERIFY(backend.failed() && !backend.busy());
        QVERIFY(!backend.exists());
        QVERIFY(!QFileInfo::exists(backend.location()));
    }

    void generatedPassphrases() {
        const PassphraseGenerator generator;
        const QRegularExpression grouped("^[a-km-np-z2-9]{4}(-[a-km-np-z2-9]{4}){6}$");
        QString previous;
        for (int i = 0; i < 32; ++i) {
            const auto value = generator.generate();
            QVERIFY(grouped.match(value).hasMatch());
            QVERIFY(value != previous);
            QVERIFY(Storage::validPassphrase(value.toUtf8(), true));
            previous = value;
        }
        QVERIFY(generator.common("  Correct Horse Battery Staple  "));
        QVERIFY(generator.common("1234567890123456"));
        QVERIFY(generator.common("passwordPASSWORD"));
        QVERIFY(!generator.common("unrelated synthetic fixture"));
        QVERIFY(!generator.common(""));
    }

    void generatedVaultReopensInFreshSession() {
        QTemporaryDir home, runtime;
        QVERIFY(home.isValid() && runtime.isValid());
        auto tools = Storage::Tools::local();
        tools.runtime = runtime.path();
        home.setAutoRemove(false);
        runtime.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                home.setAutoRemove(true);
                runtime.setAutoRemove(true);
            }
        });
        // Simulate a separately saved entry surviving the creator session.
        QString recorded;
        {
            Backend create(tools, home.path());
            recorded = PassphraseGenerator().generate();
            QVERIFY(!recorded.isEmpty());
            create.submit(true, recorded, recorded);
            QTRY_VERIFY_WITH_TIMEOUT(!create.busy() && create.exists(), 15000);
            QVERIFY(!create.mounted());
            QVERIFY(!QJsonDocument::fromVariant(create.activity()->lines()).toJson().contains(recorded.toUtf8()));
            QFile config(create.location() + "/gocryptfs.conf");
            QVERIFY(config.open(QIODevice::ReadOnly));
            QVERIFY(!config.readAll().contains(recorded.toUtf8()));
        }
        Backend reopen(tools, home.path());
        QVERIFY(reopen.exists() && !reopen.mounted());
        reopen.submit(false, recorded, {});
        QTRY_VERIFY_WITH_TIMEOUT(reopen.canBrowse(), 15000);
        reopen.lock();
        QTRY_VERIFY_WITH_TIMEOUT(!reopen.busy() && reopen.known() && !reopen.mounted(), 15000);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void filesViewSortsAndTargetsOriginalRows_data() {
        QTest::addColumn<bool>("pqAvailable");
        QTest::newRow("without-post-quantum") << false;
        QTest::newRow("with-post-quantum") << true;
    }

    void filesViewSortsAndTargetsOriginalRows() {
        QFETCH(bool, pqAvailable);
        QTemporaryDir run, files;
        QVERIFY(run.isValid() && files.isValid());
        const QString outer = files.filePath("West"), inner = outer + "/West";
        // Repeat both the folder name and alpha's source index in the child.
        for (const auto &path : {outer, inner}) {
            QVERIFY(QDir().mkpath(path + "/East"));
            QVERIFY(QDir().mkpath(path + "/West"));
            QVERIFY(write(path + "/alpha", QByteArray(1024, 'a')));
        }
        QVERIFY(write(outer + "/charlie", QByteArray(11, 'b')));
        QVERIFY(write(outer + "/bravo.age", QByteArray(900, 'g')));
        QVERIFY(QFile::link(outer + "/alpha", outer + "/delta"));

        // Record single-file requests even in builds without the optional helper.
        FileBrowser browser({{}, {}, run.path()});
        Translator translator(run.filePath("language"));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        QQmlApplicationEngine engine;
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        engine.rootContext()->setContextProperty("testBrowser", &browser);
        engine.rootContext()->setContextProperty("pqInstalled", pqAvailable);
#ifndef Q_MOC_RUN
        // Keep the inline QML color literals out of moc's C++ preprocessor.
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            import QtQuick.Controls.Material
            ApplicationWindow {
                id: fixture
                visible: true
                width: 1024
                height: 960
                font.family: Qt.fontFamilies().includes("Adwaita Sans") ? "Adwaita Sans" : "sans-serif"
                font.pixelSize: 14
                Material.theme: Material.Light
                Material.accent: "#006d40"
                Material.background: "#ffffff"
                Material.foreground: "#18231d"
                property int requested: -1
                property int requestedLevel: -1
                property bool helperAvailable: true
                property bool vault: false
                QtObject {
                    id: vaultFiles
                    signal changed()
                    readonly property bool inVault: true
                    readonly property bool hasFolder: true
                    readonly property bool busy: false
                    readonly property bool failed: false
                    readonly property bool truncated: false
                    readonly property bool canGoUp: false
                    readonly property string folder: "Vault"
                    readonly property var rows: [
                        {name: "alpha", folder: false, size: 10, status: "inside", stamp: "vault-alpha"},
                        {name: "bravo.age", folder: false, size: 20, status: "inside"},
                        {name: "copy.pqk", folder: false, size: 30, status: "inside"},
                        {name: "key.pqkey", folder: false, size: 40, status: "inside"}
                    ]
                }
                readonly property var backend: ({
                    files: vault ? vaultFiles : testBrowser, busy: false, canBrowse: vault, mounted: vault,
                    ready: true, exists: false, messageIsError: false,
                    singleFile: {available: helperAvailable, pqAvailable: pqInstalled, busy: false, failed: false, note: "",
                        choose: function(seal) { fixture.requestedLevel = seal ? 4 : 0 },
                        choosePostQuantum: function() { fixture.requestedLevel = 4 },
                        applyLevel: function(index, level) {
                            fixture.requested = index
                            fixture.requestedLevel = level
                        }}
                })
                FilesView {
                    anchors.fill: parent
                    anchors.margins: 18
                    shell: ({canNavigate: true, choosing: true, dark: false, rtl: false,
                             ink: "#18231d", quiet: "#5c6a63", buttonInk: "white", accent: "#006d40",
                             success: "#006d40", danger: "#ab231d", gold: "#865606", surface: "#f7f9f8",
                             outline: "#dfe6e2", canvas: "white", accentFill: "#def2e7"})
                }
            }
        )", QUrl("qrc:/FilesFixture.qml"));
#endif
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto *list = item(window->contentItem(), "fileList");
        QVERIFY(list);
        const auto rowAt = [list](int position) {
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, position));
            return row;
        };
        const auto controlAt = [&](int position, const QString &name) {
            auto *row = rowAt(position);
            return row ? item(row, name) : nullptr;
        };
        const auto names = [&] {
            QStringList result;
            for (int i = 0; i < list->property("count").toInt(); ++i)
                if (auto *label = controlAt(i, "fileName"))
                    result << label->property("text").toString();
            return result.join(' ');
        };
        const auto click = [window](QQuickItem *control) {
            QVERIFY(control && control->isVisible() && control->isEnabled());
            QVERIFY(QQuickTest::qWaitForPolish(window));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              control->mapToScene(control->boundingRect().center()).toPoint());
        };
        const auto sort = [&](const QString &heading) {
            auto *button = item(window->contentItem(), heading);
            click(button);
            QVERIFY(button && button->property("selected").toBool());
        };
        const auto chooseLevel = [&](int position, int level) {
            QTRY_VERIFY(controlAt(position, "fileLevel"));
            auto *combo = controlAt(position, "fileLevel");
            QVERIFY(combo->isVisible() && combo->isEnabled());
            const bool inside = window->property("vault").toBool();
            QCOMPARE(combo->property("count").toInt(), inside ? 2 : 4);
            const int choice = inside ? (level == 2 ? 0 : 1) : level - 1;
            QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, choice)));
        };
        const auto showsLevel = [&](int position, int level, const QString &caption) {
            auto *combo = controlAt(position, "fileLevel");
            return combo && combo->property("currentValue").toInt() == level
                   && combo->property("displayText").toString() == caption;
        };
        const auto applyLevel = [&](int position, int sourceIndex, int level) {
            auto *action = controlAt(position, "previewFileAction");
            QVERIFY(action);
            QCOMPARE(action->property("text").toString(), level ? QString("Lock") : QString("Unlock"));
            click(action);
            QCOMPARE(window->property("requested").toInt(), sourceIndex);
            QCOMPARE(window->property("requestedLevel").toInt(), level);
            window->setProperty("requested", -1);
            window->setProperty("requestedLevel", -1);
        };

        auto *direct = item(window->contentItem(), "filesPostQuantum");
        QVERIFY(direct && direct->isVisible() == pqAvailable);
        auto *lockFile = item(window->contentItem(), "filesLockFile");
        QVERIFY(lockFile && lockFile->isEnabled() == pqAvailable);
        if (pqAvailable) {
            click(direct);
            QCOMPARE(window->property("requestedLevel").toInt(), 4);
            window->setProperty("requestedLevel", -1);
            click(lockFile);
            QCOMPARE(window->property("requestedLevel").toInt(), 4);
        }
        click(item(window->contentItem(), "filesUnlockFile"));
        QCOMPARE(window->property("requestedLevel").toInt(), 0);
        window->setProperty("requestedLevel", -1);
        browser.chooseLocalFolder(outer);
        QTRY_COMPARE(names(), QString("East West alpha bravo.age charlie delta"));
        QVERIFY(!direct->isVisible());
        const auto original = browser.rows();
        sort("fileSortName");
        QTRY_COMPARE(names(), QString("delta charlie bravo.age alpha West East"));
        sort("fileSortSize"); // 1 KiB sorts after 900 B.
        QTRY_COMPARE(names(), QString("East West delta charlie bravo.age alpha"));
        sort("fileSortSize");
        QTRY_COMPARE(names(), QString("alpha bravo.age charlie delta West East"));
        QTRY_VERIFY(showsLevel(0, 4, "Post-quantum"));
        QVERIFY(controlAt(0, "previewFileAction") && controlAt(0, "previewFileAction")->isEnabled() == pqAvailable);
        if (pqAvailable) {
            applyLevel(0, 2, 4);
        } else {
            auto *plan = item(window->contentItem(), "filesPlan");
            QVERIFY(plan && plan->property("text").toString().contains("unavailable"));
        }
        QVERIFY(!controlAt(1, "fileLevel")); // The suffix offers Unlock only.
        for (int i : {3, 4, 5}) { // Link and folders.
            QVERIFY(!controlAt(i, "fileLevel"));
            QVERIFY(!controlAt(i, "previewFileAction"));
        }
        window->setProperty("helperAvailable", false);
        QTRY_VERIFY(controlAt(0, "fileLevel") && !controlAt(0, "fileLevel")->isEnabled());
        QVERIFY(controlAt(1, "previewFileAction") && !controlAt(1, "previewFileAction")->isEnabled());
        window->setProperty("helperAvailable", true);
        chooseLevel(0, 2);
        chooseLevel(2, 3);
        QCOMPARE(window->property("requested").toInt(), -1);
        auto *find = item(window->contentItem(),"toggleFileSearch");
        auto *filter = item(window->contentItem(),"fileSearch");
        QVERIFY(find && filter);
        click(find);
        QVERIFY(filter->setProperty("text","CHARL"));
        QTRY_COMPARE(names(),QString("charlie"));
        applyLevel(0,4,3);
        filter->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_I);
        QVERIFY(filter->property("canUndo").toBool());
        click(find);
        QVERIFY(filter->property("text").toString().isEmpty());
        QVERIFY(!filter->property("canUndo").toBool() && !filter->property("canRedo").toBool());
        browser.refresh();
        QTRY_COMPARE(names(),QString("alpha bravo.age charlie delta West East"));
        QTRY_VERIFY(showsLevel(0,2,"Double lock"));
        QTRY_VERIFY(showsLevel(2,3,"With recovery"));
        sort("fileSortProtection"); // Only the link is unverified, regardless of level or suffix.
        QTRY_COMPARE(names(), QString("delta East West alpha bravo.age charlie"));
        for (int i = 0; i < original.size(); ++i) {
            auto *badge = controlAt(i, "fileBadge");
            QVERIFY(badge && badge->isVisible());
            QCOMPARE(badge->property("location").toString(), i == 0 ? QString("unknown") : QString("outside"));
        }
        sort("fileSortProtection");
        QTRY_COMPARE(names(), QString("charlie bravo.age alpha West East delta"));
        sort("fileSortLevel");
        QTRY_COMPARE(names(), QString("East West delta bravo.age alpha charlie"));
        if (qEnvironmentVariableIsSet("PROKYON_TEST_CAPTURE")) {
            const QSize wide = window->size();
            const auto capture = [&](const QString &suffix) {
                QVERIFY(QQuickTest::qWaitForPolish(window));
                QTRY_VERIFY(list->property("contentHeight").toReal() <= list->height());
                QTest::qWait(210);
                QVERIFY(window->grabWindow().save("test-files-sorting-" + suffix + (pqAvailable ? "-pq.png" : ".png")));
            };
            capture("wide");
            window->resize(480, wide.height());
            capture("small");
            window->resize(wide);
            QVERIFY(QQuickTest::qWaitForPolish(window));
        }
        applyLevel(5, 4, 3);
        chooseLevel(5, 1); // A change also reorders an already sorted list.
        QTRY_COMPARE(names(), QString("East West delta bravo.age charlie alpha"));
        QTRY_VERIFY(showsLevel(4, 1, "Classic (.age)"));
        sort("fileSortLevel");
        QTRY_COMPARE(names(), QString("alpha charlie bravo.age delta West East"));
        QCOMPARE(browser.rows(), original);
        QTRY_VERIFY(showsLevel(0, 2, "Double lock"));
        QVERIFY(write(run.filePath("language"), "da\n"));
        QTRY_COMPARE(translator.language(), QString("da"));
        QTRY_VERIFY(showsLevel(0, 2, "Dobbeltlås"));
        QVERIFY(write(run.filePath("language"), "en\n"));
        QTRY_VERIFY(showsLevel(0, 2, "Double lock"));

        if (qEnvironmentVariable("PROKYON_PRIVATE_BUS") == "1") {
            // Cancelling the chooser leaves the original snapshot in place.
            FixturePortal picker;
            picker.cancel = true;
            auto peer = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "files-sort-portal");
            const auto cleanup = qScopeGuard([&] {
                peer.unregisterService("org.freedesktop.portal.Desktop");
                QDBusConnection::disconnectFromBus("files-sort-portal");
            });
            QVERIFY(peer.registerService("org.freedesktop.portal.Desktop"));
            QVERIFY(peer.registerObject("/org/freedesktop/portal/desktop", &picker, QDBusConnection::ExportAllSlots));
            click(item(window->contentItem(), "browseOutside"));
            QTRY_COMPARE(picker.folderCalls, 1);
            QTRY_VERIFY(!browser.busy());
            QCOMPARE(browser.rows(), original);
            QTRY_COMPARE(names(), QString("alpha charlie bravo.age delta West East"));
            QTRY_VERIFY(showsLevel(0, 2, "Double lock"));
        }
        applyLevel(0, 2, 2);
        applyLevel(1, 4, 1);
        applyLevel(2, 3, 0);
        click(controlAt(4, "fileEntry"));
        QTRY_COMPARE(browser.preview().root, inner);
        QTRY_COMPARE(names(), QString("alpha West East"));
        QTRY_VERIFY(showsLevel(0, 4, "Post-quantum"));

        // An arrow key can move the edited file well outside the current viewport.
        // Subsequent keys must still apply to the same file without refocusing.
        constexpr int count = 80, middle = count / 2;
        for (int i = 0; i < count; ++i)
            QVERIFY(write(inner + QString("/East/file-%1").arg(i, 3, 10, QChar('0')), "example"));
        click(controlAt(2, "fileEntry"));
        QTRY_COMPARE(list->property("count").toInt(), count);
        sort("fileSortLevel"); // Ascending, with all files initially at Post-quantum.
        QVERIFY(QQuickTest::qWaitForPolish(window));
        QTRY_VERIFY(list->property("contentHeight").toReal() > 3 * list->height());
        list->setProperty("contentY", (list->property("contentHeight").toReal() - list->height()) / 2);
        const auto focused = [&](int position, int level, const QString &caption) {
            auto *row = rowAt(position);
            if (!row || !showsLevel(position, level, caption)) return false;
            const auto top = row->mapToItem(list, QPointF()).y();
            auto *label = item(row, "fileName");
            return label && label->property("text").toString() == "file-040"
                   && item(row, "fileLevel")->hasActiveFocus()
                   && top >= -1 && top + row->height() <= list->height() + 1;
        };
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(controlAt(middle, "fileLevel"));
        controlAt(middle, "fileLevel")->forceActiveFocus(Qt::TabFocusReason);
        QTRY_VERIFY(focused(middle, 4, "Post-quantum"));
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_VERIFY(focused(0, 3, "With recovery"));
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_VERIFY(focused(0, 2, "Double lock"));
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_VERIFY(focused(0, 1, "Classic (.age)"));
        QCOMPARE(window->property("requested").toInt(), -1);
        applyLevel(0, middle, 1);
        controlAt(0, "fileLevel")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(focused(0, 2, "Double lock"));
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(focused(0, 3, "With recovery"));
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(focused(middle, 4, "Post-quantum"));
        QCOMPARE(window->property("requested").toInt(), -1);
        if (pqAvailable) applyLevel(middle, middle, 4);

        // A .pqk can be unlocked in either location with the helper present.
        // A key file is never the subject of a lock or unlock action.
        sort("fileSortName");
        const auto card = inner + "/West/";
        QVERIFY(write(card + "copy.pqk", "archive"));
        QVERIFY(write(card + "key.pqkey", "credential"));
        browser.chooseLocalFolder(inner + "/West");
        QTRY_COMPARE(names(), QString("copy.pqk key.pqkey"));
        for (int i : {0, 1}) QVERIFY(!controlAt(i, "fileLevel"));
        QVERIFY(!controlAt(1, "previewFileAction"));
        if (pqAvailable) applyLevel(0, 0, 0);
        else QVERIFY(!controlAt(0, "previewFileAction"));

        browser.clear();
        window->setProperty("vault", true);
        QTRY_COMPARE(names(), QString("alpha bravo.age copy.pqk key.pqkey"));
        for (int i : {1, 2, 3}) QVERIFY(!controlAt(i, "fileLevel"));
        QVERIFY(!controlAt(3, "previewFileAction"));
        QTRY_VERIFY(showsLevel(0, 4, "Post-quantum"));
        QVERIFY(controlAt(0, "previewFileAction") && controlAt(0, "previewFileAction")->isEnabled() == pqAvailable);
        if (pqAvailable) {
            applyLevel(0, 0, 4);
            applyLevel(2, 2, 0);
        } else QVERIFY(!controlAt(2, "previewFileAction"));
        applyLevel(1, 1, 0);
        chooseLevel(0, 2);
        QTRY_VERIFY(showsLevel(0, 2, "Double lock"));
        applyLevel(0, 0, 2);
        chooseLevel(0, 4);
        QTRY_VERIFY(showsLevel(0, 4, "Post-quantum"));
        // Tear down the list while its window can still polish delegates.
        // The preceding reorder may have scheduled another incubation pass.
        window->setProperty("vault", false);
        QTRY_COMPARE(list->property("count").toInt(), 0);
        QVERIFY(QQuickTest::qWaitForPolish(window));
        // Controls may defer creating a popup or an indicator to the next
        // frame. Drain that work while the QML context is still available.
        QSignalSpy frame(window, &QQuickWindow::afterAnimating);
        window->update();
        QTRY_VERIFY(!frame.isEmpty());
        if (auto *controller = engine.incubationController())
            QTRY_COMPARE(controller->incubatingObjectCount(), 0);
        window->deleteLater();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir, home, run, offline;
        QVERIFY(dir.isValid() && home.isValid() && run.isValid() && offline.isValid());
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        auto tools = Storage::Tools::local();
        tools.runtime = run.path();
        home.setAutoRemove(false);
        run.setAutoRemove(false);
        // Let any protection job finish before making the fixture writable,
        // including when an assertion fails with a read-only snapshot on disk.
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                (void)VaultGuard::allowWrites(home.filePath(".prokyon-vault"));
                (void)VaultGuard::allowWrites(RecoveryStore(home.path()).root());
                run.setAutoRemove(true);
                home.setAutoRemove(true);
            }
        });
        Backend backend(tools, home.path());
        Desktop desktop;

        AnswerPreview answerPreview;
        RecoveryGuide recoveryGuideExport;
        PassphraseGenerator passphraseGenerator;
        Sharing sharing(&backend);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("passphraseGenerator", &passphraseGenerator);
        engine.rootContext()->setContextProperty("sharingController", &sharing);
        engine.rootContext()->setContextProperty("answerPreview", &answerPreview);
        engine.rootContext()->setContextProperty("recoveryExport", &recoveryGuideExport);
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        engine.addImageProvider("brand", new Brand);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("desktop", &desktop);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *button = item(window->contentItem(), "primary");
        QVERIFY(button);
        auto *logo = item(window->contentItem(), "brand");
        QVERIFY(logo);
        QTRY_COMPARE(logo->property("status").toInt(), 1); // Image.Ready
        const auto capture = [window](const QString &name) {
            if (!qEnvironmentVariableIsSet("PROKYON_TEST_CAPTURE")) return true;
            QTest::qWait(210);
            return window->grabWindow().save("test-" + name + ".png");
        };
        QCOMPARE(window->property("step").toInt(), 0);
        QCOMPARE(button->property("text").toString(), QString("Create vault"));
        auto *status = item(window->contentItem(), "status");
        QVERIFY(status);
        QCOMPARE(status->property("text").toString(), QString("No vault"));
        QVERIFY(capture("create"));
        auto *appearance = item(window->contentItem(), "darkMode");
        QVERIFY(appearance && appearance->isVisible());
        auto toggle = [window, appearance] {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              appearance->mapToScene(appearance->boundingRect().center()).toPoint());
        };
        auto click = [window](QQuickItem *control) {
            // Visibility can change a frame before the item's final position.
            QVERIFY(QQuickTest::qWaitForPolish(window));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              control->mapToScene(control->boundingRect().center()).toPoint());
        };
        for (const auto *name : {"labTab", "recoveryLab", "settingsRecoveryLab", "trySample"})
            QVERIFY2(!item(window->contentItem(), name), name);
        QVERIFY(!QFile::exists(":/RecoveryLab.qml"));
        QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
        QVERIFY(window->property("onDrive").toBool() && !backend.busy() && !backend.compute()->allowed());
        auto *protection = backend.protection();
        auto *protectionTab = item(window->contentItem(), "protectionTab");
        auto *panel = item(window->contentItem(), "protectionPanel");
        QVERIFY(protectionTab && panel);
        click(protectionTab);
        QTRY_VERIFY(panel->isVisible() && !protection->listing());
        auto *summary = item(panel, "protectionSummary");
        QVERIFY(summary && !summary->isVisible() && !backend.exists());
        QVERIFY(capture("protection-empty"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("onDrive").toBool());

        auto *sidebar = item(window->contentItem(), "sidebar");
        auto *workspace = item(window->contentItem(), "workspace");
        auto *arrow = item(window->contentItem(), "sidebarToggle");
        auto *settings = item(window->contentItem(), "settingsPanel");
        auto *compact = item(window->contentItem(), "settingsSidebar");
        auto *showLog = item(window->contentItem(), "settingsActivity");
        auto *activityPane = item(window->contentItem(), "activityPanel");
        auto *activityTab = item(window->contentItem(), "activityTab");
        QVERIFY(sidebar && workspace && arrow && settings && compact && showLog && activityPane && activityTab);
        const auto initialSize = window->size();
        const auto fullWidth = sidebar->width();
        QVERIFY(fullWidth > 72 && !theme.sidebarCollapsed());
        // Observe actual layout passes. Avoid depending on a particular frame rate.
        QList<qreal> widths;
        QObject observations;
        connect(sidebar, &QQuickItem::widthChanged, &observations, [&] { widths.append(sidebar->width()); });
        arrow->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(sidebar->width(), 72.0);
        QTRY_COMPARE(workspace->width(), window->width() - 72.0);
        QVERIFY(!window->property("modalOpen").toBool());
        QVERIFY(Theme(dir.path()).sidebarCollapsed());
        QCOMPARE(window->size(), initialSize);
        QVERIFY(capture("sidebar-collapsed"));
        QTest::keyClick(window, Qt::Key_B, Qt::ControlModifier);
        QTRY_COMPARE(sidebar->width(), fullWidth);
        QTRY_COMPARE(workspace->width(), window->width() - fullWidth);
        if (theme.motion()) {
            QVERIFY(std::any_of(widths.cbegin(), widths.cend(), [fullWidth](qreal width) {
                return width > 72 && width < fullWidth;
            }));
        }
        QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(settings->isVisible());
        QVERIFY(capture("settings"));
        auto *helpCommands = item(window->contentItem(), "commandsButton");
        auto *commands = window->findChild<QObject *>("commandsDialog");
        QVERIFY(helpCommands && commands && backend.terminalHelp().contains("ninefold on|off"));
        click(helpCommands);
        QTRY_VERIFY(commands->property("opened").toBool());
        QVERIFY(capture("commands"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!commands->property("visible").toBool() && settings->isVisible());
        QTest::keyClick(window, Qt::Key_I, Qt::ControlModifier);
        QVERIFY(settings->isVisible() && !backend.compute()->allowed());
        click(compact);
        QTRY_COMPARE(sidebar->width(), 72.0);
        QVERIFY(compact->property("checked").toBool() && Theme(dir.path()).sidebarCollapsed());
        click(compact);
        QTRY_COMPARE(sidebar->width(), fullWidth);
        QVERIFY(!compact->property("checked").toBool() && !Theme(dir.path()).sidebarCollapsed());
        auto *darkSwitch = item(settings, "settingsDark");
        QVERIFY(darkSwitch && !darkSwitch->property("checked").toBool());
        click(darkSwitch);
        QTRY_COMPARE(window->color(), QColor("#111111"));
        QVERIFY(darkSwitch->property("checked").toBool() && Theme(dir.path()).darkMode());
        click(darkSwitch);
        QTRY_COMPARE(window->color(), QColor("#ffffff"));
        QVERIFY(!darkSwitch->property("checked").toBool() && !Theme(dir.path()).darkMode());
        auto *motion = item(settings,"settingsMotion");
        QVERIFY(motion && !motion->property("checked").toBool());
        click(motion);
        QTRY_VERIFY(Theme(dir.path()).reduceMotion() && !theme.motion());
        click(motion);
        QTRY_VERIFY(!Theme(dir.path()).reduceMotion());
        QVERIFY(showLog->property("checked").toBool());
        click(showLog);
        QTRY_VERIFY(Theme(dir.path()).activityCollapsed());
        QVERIFY(!showLog->property("checked").toBool());
        click(showLog);
        QTRY_VERIFY(!Theme(dir.path()).activityCollapsed());
        QVERIFY(showLog->property("checked").toBool());
        click(showLog);
        QTRY_VERIFY(Theme(dir.path()).activityCollapsed());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!settings->isVisible());
        QTRY_COMPARE(activityPane->height(), 48.0);
        click(activityTab);
        QTRY_VERIFY(activityPane->property("fullscreen").toBool());
        QVERIFY(capture("activity"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(activityPane->height(), 48.0);
        auto *foldLog = item(window->contentItem(), "toggleActivity");
        QVERIFY(foldLog);
        click(foldLog);
        QTRY_VERIFY(activityPane->height() > 100);
        QVERIFY(!Theme(dir.path()).activityCollapsed());
        window->resize(680, 540);
        QTRY_COMPARE(activityPane->height(), 48.0);
        QVERIFY(!window->property("activityExpanded").toBool());
        QTRY_COMPARE(sidebar->width(), 210.0);
        QTRY_COMPARE(workspace->width(), 470.0);
        QVERIFY(capture("narrow"));
        QVERIFY(!Theme(dir.path()).activityCollapsed());
        window->resize(initialSize);
        QTRY_COMPARE(sidebar->width(), fullWidth);
        QTRY_COMPARE(activityPane->height(), 194.0);
        QVERIFY(window->property("activityExpanded").toBool());
        click(arrow);
        QTRY_VERIFY(theme.sidebarCollapsed());
        QTest::keyClick(window, Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(!theme.sidebarCollapsed());
        QTRY_COMPARE(sidebar->width(), fullWidth);
        QVERIFY(!backend.compute()->allowed());
        window->contentItem()->forceActiveFocus();
        QCOMPARE(window->color(), QColor("#ffffff"));
        QCOMPARE(button->property("background").value<QQuickItem *>()->property("color").value<QColor>(), QColor("#006d40"));
        toggle();
        QTRY_VERIFY(theme.darkMode());
        QTRY_COMPARE(window->color(), QColor("#111111"));
        QCOMPARE(sidebar->property("color").value<QColor>(), QColor("#191919"));
        QCOMPARE(activityPane->property("color").value<QColor>(), QColor("#171717"));
        for (const auto *role : {"ink", "quiet", "surface", "outline", "accent", "accentFill", "buttonInk"}) {
            const auto color = window->property(role).value<QColor>();
            QVERIFY2(color.isValid() && color.red() == color.green() && color.green() == color.blue(), role);
        }
        QCOMPARE(button->property("background").value<QQuickItem *>()->property("color").value<QColor>(), QColor("#f2f2f2"));
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(), QColor("#151515"));
        QVERIFY(Theme(dir.path()).darkMode());
        QVERIFY(capture("dark"));
        toggle();
        QTRY_COMPARE(window->color(), QColor("#ffffff"));
        QVERIFY(!Theme(dir.path()).darkMode());
        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        auto *helpTab = item(window->contentItem(), "helpTab");
        QVERIFY(helpTab);
        click(helpTab);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(!help->property("visible").toBool());

        const auto type = [window] {
            for (const char c : QByteArray("synthetic fixture 100"))
                QTest::keyClick(window, c);
        };
        auto *dialog = window->findChild<QObject *>("password");
        QVERIFY(dialog);
        auto *filesTab = item(window->contentItem(), "filesTab");
        auto *folderAction = item(window->contentItem(), "filesFolderAction");
        auto *folderReview = window->findChild<QObject *>("folderDialog");
        QVERIFY(folderAction && folderReview);
        auto *fileAction = item(window->contentItem(), "filesVaultAction");
        auto *filesLock = item(window->contentItem(), "filesLock");
        auto *filesNote = item(window->contentItem(), "filesExplanation");
        auto *filesStep = item(window->contentItem(), "filesNextStep");
        QVERIFY(filesTab && fileAction && filesLock && filesNote && filesStep);
        click(filesTab);
        QTRY_VERIFY(fileAction->isVisible() && !filesLock->isVisible());
        QCOMPARE(fileAction->property("text").toString(), QString("Create vault"));
        auto *answer = window->findChild<QObject *>("answerDialog");
        auto *share = item(window->contentItem(),"filesShareAnswer");
        QVERIFY(share && answer);
        click(share);
        QTRY_VERIFY(answer->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!answer->property("visible").toBool());
        const auto bytes = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        if (sharing.available()) {
            auto *panel = window->findChild<QObject *>("sharingPanel");
            auto *create = window->findChild<QQuickItem *>("sharing-generate");
            auto *receive = window->findChild<QQuickItem *>("sharing-receive");
            auto *generate = window->findChild<QQuickItem *>("sharingPassphraseGenerate");
            auto *field = window->findChild<QQuickItem *>("sharingPasswordField");
            auto *repeat = window->findChild<QQuickItem *>("sharingRepeatField");
            QVERIFY(panel && create && receive && generate && field && repeat);
            QVERIFY(QMetaObject::invokeMethod(panel, "open"));
            QTRY_VERIFY(panel->property("opened").toBool());
            click(create);
            QTRY_VERIFY(generate->isVisible());
            click(generate);
            QVERIFY(field->property("length").toInt() && !repeat->property("length").toInt());
            click(receive);
            QTRY_VERIFY(!generate->isVisible() && !field->property("length").toInt());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!panel->property("visible").toBool());
        }
        if (backend.singleFile()->available()) {
            auto *one = backend.singleFile();
            QTemporaryDir singles;
            QVERIFY(singles.isValid());
            auto *sheet = window->findChild<QObject *>("singleFileDialog");
            auto *remove = window->findChild<QQuickItem *>("removeOriginal");
            auto *keep = window->findChild<QQuickItem *>("keepOriginal");
            auto *secret = window->findChild<QQuickItem *>("filePassword");
            auto *repeat = window->findChild<QQuickItem *>("fileRepeat");
            auto *generate = window->findChild<QQuickItem *>("filePassphraseGenerate");
            auto *saved = window->findChild<QQuickItem *>("filePassphraseSaved");
            QVERIFY(sheet && remove && keep && secret && repeat && generate && saved);
            for (bool removePlain : {false, true}) {
                const auto file = singles.filePath(removePlain ? "Travel notes.txt" : "Family recipe.txt");
                const auto encrypted = file + ".age";
                QVERIFY(write(file, "test document bytes"));
                QVERIFY(one->review(file, true, false));
                QTRY_VERIFY(sheet->property("opened").toBool() && secret->hasActiveFocus());
                QString recorded;
                if (removePlain) {
                    click(generate);
                    recorded = secret->property("text").toString();
                    QVERIFY(!recorded.isEmpty());
                    click(saved);
                    secret->forceActiveFocus();
                } else type();
                QTest::keyClick(window, Qt::Key_Return);
                QTRY_VERIFY(repeat->hasActiveFocus());
                if (removePlain) {
                    QVERIFY(repeat->setProperty("text", recorded));
                } else type();
                if (!removePlain) QVERIFY(capture("single-lock"));
                QTest::keyClick(window, Qt::Key_Return);
                QTRY_COMPARE_WITH_TIMEOUT(one->phase(), QString("confirm"), 30000);
                QVERIFY(secret->property("text").toString().isEmpty() && repeat->property("text").toString().isEmpty());
                QCOMPARE(bytes(file), QByteArray("test document bytes"));
                QVERIFY(bytes(encrypted).startsWith("age-encryption.org/v1"));
                QVERIFY(!bytes(encrypted).contains("test document bytes"));
                if (removePlain) QVERIFY(capture("single-verified"));
                QTRY_VERIFY(keep->isVisible() && remove->isVisible());
                QTest::qWait(100);
                click(removePlain ? remove : keep);
                QTRY_VERIFY_WITH_TIMEOUT(!one->busy() && !sheet->property("visible").toBool(), 10000);
                QVERIFY2(!one->failed(), qPrintable(one->note()));
                QCOMPARE(QFileInfo::exists(file), !removePlain);
                if (!removePlain) {
                    QVERIFY(!one->review(encrypted, false, false)); // Never overwrite the readable copy.
                    QCOMPARE(bytes(file), QByteArray("test document bytes"));
                    continue;
                }
                backend.files()->chooseLocalFolder(singles.path());
                QTRY_VERIFY(!backend.files()->busy() && backend.files()->hasFolder());
                const auto rows = backend.files()->rows();
                for (int i = 0; i < rows.size(); ++i)
                    if (rows[i].toMap()["name"].toString() == "Travel notes.txt.age") one->applyLevel(i, 0);
                QTRY_VERIFY(sheet->property("opened").toBool() && secret->hasActiveFocus());
                QVERIFY(!repeat->isVisible() && !one->sealing());
                QVERIFY(!generate->isVisible() && !saved->isVisible());
                QVERIFY(secret->setProperty("text", recorded));
                QTest::keyClick(window, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(!one->busy() && !sheet->property("visible").toBool(), 30000);
                QVERIFY2(!one->failed(), qPrintable(one->note()));
                QCOMPARE(bytes(file), QByteArray("test document bytes"));
                QVERIFY(QFileInfo::exists(encrypted));
                QTRY_VERIFY(!backend.files()->busy());
                backend.files()->clear();
            }
        }
        QTemporaryDir previews;
        QVERIFY(previews.isValid());
        QVERIFY(write(previews.filePath("report.txt"), "sample"));
        backend.files()->chooseLocalFolder(previews.path());
        QTRY_VERIFY(backend.files()->hasFolder() && !backend.files()->busy());
        QVERIFY(filesNote->property("text").toString().contains("does not encrypt"));
        QVERIFY(capture("files-create"));
        click(fileAction);
        QTRY_VERIFY(dialog->property("opened").toBool() && dialog->property("creating").toBool());
        auto *generateVault = window->findChild<QQuickItem *>("vaultPassphraseGenerate");
        auto *vaultChoice = window->findChild<QQuickItem *>("vaultPassphrase");
        auto *savedVault = window->findChild<QQuickItem *>("vaultPassphraseSaved");
        auto *submitVault = window->findChild<QQuickItem *>("submitVault");
        auto *first = window->findChild<QQuickItem *>("first");
        auto *second = window->findChild<QQuickItem *>("second");
        QVERIFY(generateVault && vaultChoice && savedVault && submitVault && first && second);
        {
            std::unique_ptr<QSignalSpy> clipboardChanges;
            if (QGuiApplication::platformName() == "offscreen")
                clipboardChanges = std::make_unique<QSignalSpy>(QGuiApplication::clipboard(), &QClipboard::changed);
            QVERIFY(first->setProperty("text", "correct horse battery staple"));
            QVERIFY(second->setProperty("text", "old confirmation"));
            QVERIFY(vaultChoice->property("common").toBool());
            QVERIFY(first->setProperty("revealed", true));
            click(generateVault);
            const auto generated = first->property("text").toString();
            QVERIFY(generated.size() == 34 && !first->property("revealed").toBool());
            QVERIFY(!second->property("length").toInt() && !submitVault->isEnabled());
            QVERIFY(savedVault->isVisible() && !savedVault->property("checked").toBool());
            QVERIFY(second->setProperty("text", generated));
            second->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Return);
            QVERIFY(!submitVault->isEnabled() && dialog->property("opened").toBool());
            click(savedVault);
            QTRY_VERIFY(submitVault->isEnabled());
            QVERIFY(second->setProperty("text", "mismatch"));
            QVERIFY(!submitVault->isEnabled());
            QVERIFY(first->setProperty("text", "edited after saving"));
            QVERIFY(!savedVault->property("checked").toBool());
            if (clipboardChanges) QCOMPARE(clipboardChanges->count(), 0);
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!first->property("length").toInt() && !second->property("length").toInt());
        QVERIFY(!backend.exists() && backend.files()->hasFolder());
        QCOMPARE(folderAction->property("text").toString(), QString("Use as vault folder"));
        click(folderAction);
        QTRY_VERIFY(window->property("onDrive").toBool() && backend.folderVault());
        QCOMPARE(backend.folderRoot(), previews.path());
        QVERIFY(!backend.exists() && backend.ready());
        QVERIFY(capture("folder-ready"));
        backend.select({});
        QTRY_VERIFY(!backend.folderVault() && backend.ready());
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          button->mapToScene(button->boundingRect().center()).toPoint());
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_B, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
        QVERIFY(!theme.sidebarCollapsed() && !settings->isVisible());
        auto *eye = window->findChild<QQuickItem *>("firstEye");
        auto *repeatEye = window->findChild<QQuickItem *>("secondEye");
        auto *preview = window->findChild<QQuickItem *>("firstPreview");
        auto *repeatPreview = window->findChild<QQuickItem *>("secondPreview");
        QVERIFY(first && second && eye && repeatEye && preview && repeatPreview);
        type();
        const auto bullets = [](const QQuickItem *field) {
            return field->property("displayText").toString()
                == QString(field->property("length").toInt(), QChar(0x2022));
        };
        const auto masked = [&](const QQuickItem *field) {
            return !field->property("revealed").toBool() && bullets(field);
        };
        QVERIFY(masked(first));
        const auto editorHeight = first->height();
        click(eye);
        QTRY_VERIFY(first->property("revealed").toBool() && preview->isVisible());
        QTRY_VERIFY(first->height() > editorHeight);
        QVERIFY(bullets(first) && masked(second) && first->hasActiveFocus());
        QVERIFY(!first->property("selectByMouse").toBool());
        QCOMPARE(preview->property("text"), first->property("text"));
        QCOMPARE(preview->property("textFormat").toInt(), int(Qt::PlainText));
        // Only the offscreen platform's private clipboard may be touched.
        if (QGuiApplication::platformName() == "offscreen") {
            auto *clipboard = QGuiApplication::clipboard();
            const auto original = first->property("text").toString();
            const auto paste = QStringLiteral("synthetic <b>literal</b> & ą");
            clipboard->setText(paste);
            QSignalSpy changes(clipboard, &QClipboard::changed);
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            QCOMPARE(first->property("selectionStart").toInt(), 0);
            QCOMPARE(first->property("selectionEnd").toInt(), original.size());
            QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_Insert, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_X, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
            QVERIFY(QMetaObject::invokeMethod(first, "copy"));
            QCOMPARE(changes.count(), 0);
            QCOMPARE(clipboard->text(), paste);
            QCOMPARE(first->property("text").toString(), original);
            QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
            QTRY_COMPARE(first->property("text").toString(), paste);
            QCOMPARE(preview->property("text").toString(), paste);
            QVERIFY(bullets(first));
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            type();
            QCOMPARE(first->property("text").toString(), original);
            QCOMPARE(preview->property("text").toString(), original);
            clipboard->clear();
        }
        click(eye);
        QVERIFY(masked(first) && first->property("selectByMouse").toBool());
        QVERIFY(!preview->isVisible() && preview->property("text").toString().isEmpty());
        QTRY_COMPARE(first->height(), editorHeight);
        click(eye);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(masked(first) && second->hasActiveFocus());
        QVERIFY(preview->property("text").toString().isEmpty());
        type();
        QVERIFY(masked(second));
        click(repeatEye);
        QVERIFY(second->property("revealed").toBool() && bullets(second) && masked(first));
        QCOMPARE(repeatPreview->property("text"), second->property("text"));
        click(repeatEye);
        QVERIFY(masked(second));
        QVERIFY(repeatPreview->property("text").toString().isEmpty());
        QVERIFY(capture("passphrase"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QTRY_VERIFY(!backend.busy());
        QVERIFY2(backend.exists(), qPrintable(backend.message()));
        QVERIFY(!backend.mounted());
        QCOMPARE(window->property("step").toInt(), 1);
        QCOMPARE(button->property("text").toString(), QString("Unlock vault"));
        QCOMPARE(status->property("text").toString(), QString("Locked"));
        QCOMPARE(status->property("color").value<QColor>(), QColor("#006d40"));
        toggle();
        QTRY_COMPARE(status->property("color").value<QColor>(), QColor("#70d89b"));
        QVERIFY(capture("dark-locked"));
        toggle();
        QTRY_VERIFY(!theme.darkMode());
        auto *edit = item(window->contentItem(), "labelVault");
        auto *labelDialog = window->findChild<QObject *>("labelDialog");
        auto *vaultsTab = item(window->contentItem(), "vaultsTab");
        auto *browseVault = item(window->contentItem(), "browseVault");
        auto *browseOutside = item(window->contentItem(), "browseOutside");
        auto *library = item(window->contentItem(), "vaultLibrary");
        auto *vaultList = item(window->contentItem(), "vaultList");
        auto *search = item(window->contentItem(), "vaultSearch");
        QVERIFY(edit && edit->isVisible() && labelDialog && vaultsTab && library && vaultList && search);
        QVERIFY(filesTab && browseVault && browseOutside && !browseVault->isEnabled());
        click(edit);
        QTRY_VERIFY(labelDialog->property("opened").toBool());
        auto *name = window->findChild<QQuickItem *>("vaultName");
        auto *group = window->findChild<QQuickItem *>("vaultGroup");
        auto *pin = window->findChild<QQuickItem *>("vaultPin");
        auto *save = window->findChild<QQuickItem *>("saveLabel");
        QVERIFY(name && group && pin && save);
        QVERIFY(!save->isEnabled());
        name->setProperty("text", "Personal archive");
        group->setProperty("text", "Home");
        click(pin);
        QVERIFY(capture("label"));
        click(save);
        QTRY_VERIFY(!labelDialog->property("visible").toBool());
        const auto record = backend.currentVault();
        QCOMPARE(record["name"].toString(), QString("Personal archive"));
        QVERIFY(record["pinned"].toBool());
        QCOMPARE(VaultCatalog(home.path()).entry(record["key"].toString())["group"].toString(), QString("Home"));
        click(vaultsTab);
        QTRY_VERIFY(library->isVisible());
        QVERIFY(capture("vaults"));
        click(vaultsTab);
        QVERIFY(library->isVisible());
        search->setProperty("text", "no matches");
        QTRY_COMPARE(vaultList->property("count").toInt(), 0);
        search->setProperty("text", "arcHivE");
        QTRY_COMPARE(vaultList->property("count").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("onDrive").toBool());
        QVERIFY(capture("unlock"));
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(masked(first) && !first->property("length").toInt() && !repeatEye->isVisible());
        QVERIFY(!generateVault->isVisible() && !savedVault->isVisible());
        type();
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QTRY_VERIFY(backend.canBrowse());
        QCOMPARE(status->property("text").toString(), QString("Unlocked"));
        QCOMPARE(status->property("color").value<QColor>(), QColor("#ab231d"));
        QCOMPARE(button->property("text").toString(), QString("Encrypt a copy"));
        QCOMPARE(window->property("step").toInt(), 2);
        QVERIFY(capture("choose"));
        toggle();
        QTRY_COMPARE(status->property("color").value<QColor>(), QColor("#ff9488"));
        QVERIFY(capture("dark-open"));
        toggle();
        QTRY_VERIFY(!theme.darkMode());
        // Material controls are template buttons even when the active style
        // doesn't inherit the Basic style's QML AbstractButton.
        auto *orbit = item(window->contentItem(), "statusOrbit");
        auto *lockAnimation = window->findChild<QObject *>("lockTurn");
        QVERIFY(orbit && lockAnimation);
        QSignalSpy turns(lockAnimation, SIGNAL(started()));
        auto *secondary = item(window->contentItem(), "secondaryVaultAction");
        QVERIFY(secondary && secondary->isVisible());
        secondary->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!backend.busy() && !backend.mounted());
        if (theme.motion()) {
            QTRY_COMPARE(turns.size(), 1);
            QTRY_VERIFY(orbit->rotation() > 0 && orbit->rotation() < 360);
            QTRY_COMPARE(orbit->rotation(), 0.0);
        }
        backend.submit(false, "synthetic fixture 100", {});
        QTRY_VERIFY(backend.canBrowse());
        click(edit);
        QTRY_VERIFY(labelDialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(!labelDialog->property("visible").toBool() && !backend.mounted() && !backend.busy());
        backend.submit(false, "synthetic fixture 100", {});
        QTRY_VERIFY(backend.canBrowse());
        QVERIFY(qEnvironmentVariable("PROKYON_PRIVATE_BUS") == "1");
        auto peer = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "fixture-portal");
        FixturePortal picker;
        const QString basename = "sample-private ą.txt";
        picker.source = home.filePath(basename);
        const QByteArray payload = QByteArray("example-only-data").repeated(190000);
        QVERIFY(write(picker.source, payload));
        QVERIFY(peer.registerService("org.freedesktop.portal.Desktop"));
        QVERIFY(peer.registerObject("/org/freedesktop/portal/desktop", &picker, QDBusConnection::ExportAllSlots));
        QSignalSpy progress(&backend, &Backend::progressChanged);
        auto *classicCopy = item(window->contentItem(), "vaultOnlyCopy");
        QVERIFY(classicCopy && classicCopy->isVisible());
        click(classicCopy);
        QTRY_COMPARE(picker.calls, 1);
        QTRY_VERIFY(!backend.busy());
        QVERIFY2(backend.copied(), qPrintable(backend.message()));
        QCOMPARE(backend.progress(), 100);
        QVERIFY(progress.size() >= 3);
        QCOMPARE(button->property("text").toString(), QString("Lock vault"));
        QCOMPARE(bytes(picker.source), payload);
        QCOMPARE(bytes(Storage::view(tools).path + '/' + basename), payload);
        QTRY_VERIFY(backend.activity()->writing());
        const auto history = QJsonDocument::fromVariant(backend.activity()->lines()).toJson();
        QVERIFY(history.contains("I/O"));
        QVERIFY(!history.contains("sample-private") && !history.contains("synthetic fixture"));
        QVERIFY(!history.contains("Personal archive"));
        QVERIFY(!history.contains("example-only") && !history.contains(run.path().toUtf8()));
        QCOMPARE(window->property("step").toInt(), 3);
        QVERIFY(capture("write"));
        click(filesTab);
        QTRY_COMPARE(window->property("auxiliary").toString(), QString("files"));
        QVERIFY(browseVault->isEnabled() && !backend.files()->hasFolder());
        QVERIFY(capture("files"));
        const auto viewRoot = Storage::view(tools).path;
        QVERIFY(QDir().mkdir(viewRoot + "/Documents"));
        QVERIFY(write(viewRoot + "/Project notes.txt", "example"));
        click(browseVault);
        QTRY_VERIFY(backend.files()->inVault() && !backend.files()->busy());
        QCOMPARE(backend.files()->rows().size(), 3);
        QVERIFY(filesLock->isVisible() && filesLock->isEnabled() && !fileAction->isVisible());
        QVERIFY(filesStep->property("text").toString().contains("Ctrl+L"));
        for (const auto &row : backend.files()->rows())
            QCOMPARE(row.toMap()["status"].toString(), QString("inside"));
        QVERIFY(capture("in-vault"));
        const auto sourceFile = picker.source;
        picker.source = home.filePath("Downloads");
        QVERIFY(QDir().mkdir(picker.source));
        QVERIFY(write(picker.source + "/Project notes.txt", "example"));
        QVERIFY(QFile::link(picker.source + "/Project notes.txt", picker.source + "/Shortcut"));
        click(browseOutside);
        QTRY_COMPARE(picker.folderCalls, 1);
        QTRY_VERIFY(backend.files()->hasFolder() && !backend.files()->busy() && !backend.files()->inVault());
        QCOMPARE(backend.files()->rows().size(), 2);
        for (const auto &row : backend.files()->rows()) {
            const auto file = row.toMap();
            QCOMPARE(file["status"].toString(), file["name"] == "Shortcut" ? QString("unknown") : QString("outside"));
        }
        QVERIFY(capture("outside"));
        QCOMPARE(folderAction->property("text").toString(), QString("Encrypt folder copy"));
        click(folderAction);
        QTRY_VERIFY(folderReview->property("opened").toBool());
        QCOMPARE(backend.folderSource(), picker.source);
        QVERIFY(capture("folder-review"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!folderReview->property("visible").toBool() && backend.folderSource().isEmpty());
        QVERIFY(backend.files()->hasFolder() && !backend.busy());
        QVERIFY(filesLock->isVisible() && fileAction->isVisible());
        QCOMPARE(fileAction->property("text").toString(), QString("Open vault folder"));
        // Intercept the actual file manager destination without launching it.
        {
            FileManagerFixture manager;
            QDesktopServices::setUrlHandler("file", &manager, "open");
            const auto reset = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
            click(fileAction);
            QTRY_COMPARE(manager.destination.toLocalFile(), viewRoot);
            QVERIFY(!QFileInfo::exists(viewRoot + "/Downloads"));
        }
        window->resize(680, 540);
        QTRY_VERIFY(fileAction->isVisible() && filesLock->isVisible());
        QVERIFY(capture("files-narrow"));
        window->resize(initialSize);
        QTRY_COMPARE(sidebar->width(), fullWidth);
        if (backend.singleFile()->pqAvailable()) {
            // Both key prompts share one sheet, with no first-passphrase
            // contents or reveal state carried into recovery.
            QTemporaryDir keys;
            QVERIFY(keys.isValid());
            const auto document = picker.source + "/Project notes.txt";
            picker.source = keys.path();
            auto *level = item(window->contentItem(), "fileLevel");
            QVERIFY(level && level->property("count").toInt() == 4);
            QTRY_COMPARE(level->property("displayText").toString(), QString("Post-quantum"));
            auto *lock = item(window->contentItem(), "previewFileAction");
            QVERIFY(lock && lock->isEnabled());
            click(lock);
            auto *sheet = window->findChild<QObject *>("singleFileDialog");
            auto *first = window->findChild<QQuickItem *>("filePassword");
            auto *repeat = window->findChild<QQuickItem *>("fileRepeat");
            QVERIFY(sheet && first && repeat);
            QTRY_VERIFY(sheet->property("opened").toBool() && first->hasActiveFocus());
            QCOMPARE(backend.singleFile()->level(), 4);
            QCOMPARE(first->property("caption").toString(), QString("File passphrase"));
            QVERIFY(capture("pq-file-key"));
            auto *generate = window->findChild<QQuickItem *>("filePassphraseGenerate");
            auto *saved = window->findChild<QQuickItem *>("filePassphraseSaved");
            QVERIFY(generate && saved);
            click(generate);
            const auto owner = first->property("text").toString();
            QVERIFY(!owner.isEmpty());
            click(saved);
            first->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(repeat->hasActiveFocus());
            QVERIFY(repeat->setProperty("text", owner));
            QVERIFY(repeat->setProperty("revealed", true));
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(backend.singleFile()->recoveryPrompt() && first->hasActiveFocus());
            QCOMPARE(first->property("caption").toString(), QString("Recovery passphrase"));
            for (auto *field : {first, repeat}) {
                QVERIFY(field->property("text").toString().isEmpty());
                QVERIFY(!field->property("revealed").toBool());
            }
            QVERIFY(capture("pq-recovery-key"));
            QVERIFY(generate->isVisible() && !saved->property("checked").toBool());
            click(generate);
            QVERIFY(first->property("length").toInt() && first->property("text").toString() != owner);
            QVERIFY(!repeat->property("length").toInt() && !saved->property("checked").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!sheet->property("visible").toBool() && !backend.busy());
            QVERIFY(!first->property("length").toInt());
            QVERIFY(!QFileInfo::exists(document + ".pqk") && QDir(keys.path()).isEmpty());
            QCOMPARE(bytes(document), QByteArray("example"));

            // Reuse the multi-megabyte import fixture. Request a pause as soon
            // as the sheet switches to work, before the fast path can finish.
            auto *one = backend.singleFile();
            auto *bar = window->findChild<QQuickItem *>("singleFileProgress");
            auto *percent = window->findChild<QQuickItem *>("filePercent");
            auto *stage = window->findChild<QQuickItem *>("fileActivity");
            auto *warning = window->findChild<QQuickItem *>("fileLockWarning");
            auto *pause = window->findChild<QQuickItem *>("pauseFile");
            auto *cancel = window->findChild<QQuickItem *>("cancelFile");
            QVERIFY(bar && percent && stage && warning && pause && cancel);
            QVERIFY(one->review(sourceFile, true, true));
            for (bool recovery : {false, true}) {
                QTRY_VERIFY(sheet->property("opened").toBool() && first->hasActiveFocus());
                QCOMPARE(one->recoveryPrompt(), recovery);
                type();
                if (recovery) QTest::keyClick(window, Qt::Key_R);
                QTest::keyClick(window, Qt::Key_Return);
                QTRY_VERIFY(repeat->hasActiveFocus());
                type();
                if (recovery) QTest::keyClick(window, Qt::Key_R);
                QTest::keyClick(window, Qt::Key_Return);
            }
            QTRY_VERIFY(sheet->property("streaming").toBool() && pause->isEnabled() && pause->isVisible());
            QVERIFY(warning->isVisible() && warning->property("text").toString().contains("Ctrl+L"));
            QTest::keyClick(window, Qt::Key_P, Qt::ControlModifier);
            if (one->pausePending()) QVERIFY(!pause->isEnabled() && cancel->isEnabled());
            QTRY_VERIFY_WITH_TIMEOUT(one->paused() || !one->busy(), 30000);
            QVERIFY2(one->paused(), qPrintable(one->note()));
            QVERIFY(warning->isVisible() && pause->isEnabled());
            QVERIFY(bar->isVisible() && !bar->property("indeterminate").toBool());
            QVERIFY(one->progress() >= 0 && one->progress() < 1);
            QCOMPARE(bar->property("value").toDouble(), one->progress());
            QCOMPARE(percent->property("text").toString(), QString::number(int(one->progress() * 100)) + "%");
            QCOMPARE(stage->property("text").toString(), QString("Paused"));
            QCOMPARE(pause->property("text").toString(), QString("Resume"));
            for (auto *field : {first, repeat})
                QVERIFY(!field->isVisible() && field->property("text").toString().isEmpty());
            QVERIFY(capture("pq-paused"));
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY(one->paused() && one->canPause() && sheet->property("opened").toBool());
            QVERIFY(cancel->isVisible() && cancel->isEnabled());
            click(cancel);
            QTRY_VERIFY_WITH_TIMEOUT(!sheet->property("visible").toBool() && !backend.busy()
                                     && !backend.files()->busy(), 10000);
            QVERIFY(!one->failed() && !one->paused() && !one->pausePending() && !one->canPause());
            QVERIFY(one->progress() < 0 && !bar->isVisible() && !pause->isVisible());
            QVERIFY(!QFileInfo::exists(sourceFile + ".pqk") && QDir(keys.path()).isEmpty());
            QCOMPARE(bytes(sourceFile), payload);
        }
        picker.source = sourceFile;
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("onDrive").toBool() && backend.files()->rows().isEmpty());
        auto *job = backend.compute();
        auto *runButton = item(window->contentItem(), "runJob");
        auto *allow = item(window->contentItem(), "computation");
        auto *gpu = item(window->contentItem(), "gpu");
        auto *remote = item(window->contentItem(), "remote");
        auto *host = item(window->contentItem(), "host");
        auto *review = window->findChild<QObject *>("sendDialog");
        QVERIFY(runButton && allow && remote && gpu && host && review);
        QVERIFY(!job->allowed() && !job->busy() && job->result().isEmpty());
        job->run(false, false, {});
        QVERIFY(!job->busy());
        click(allow);
        QTRY_VERIFY(job->allowed() && window->property("computing").toBool());
        auto *selection = item(window->contentItem(), "selectionMode");
        auto *protect = item(window->contentItem(), "ninefold");
        auto *chooseJob = item(window->contentItem(), "chooseJob");
        QVERIFY(selection && protect && chooseJob && selection->isVisible() && chooseJob->isVisible());
        QVERIFY(!job->loadLocalJob("example") && job->file().isEmpty());
        QVERIFY(!item(window->contentItem(), "trySample") && !runButton->isEnabled());
        const auto selectionPath = viewRoot + "/selection.prokyon";
        const auto dataPath = viewRoot + "/linear.prokyon";
        QVERIFY(write(selectionPath, R"({"selections":[[7,42,1],[10,99,0],[65535,0,1],[15,0,0]]})"));
        QVERIFY(write(dataPath, R"({"weights":[3,5],"bias":7,"inputs":[[2,4],[0,2],[7,1],[20,10]]})"));
        auto pickJob = [&](const QString &path) {
            picker.source = path;
            click(chooseJob);
            QTRY_VERIFY(!job->busy());
            QCOMPARE(job->file(), path);
            picker.source = sourceFile;
        };
        click(selection);
        QTRY_VERIFY(job->selection() && protect->isVisible());
        QVERIFY(!job->ninefold() && !remote->isVisible() && !gpu->isVisible());
        QVERIFY(capture("selection-standard"));
        click(protect);
        QTRY_VERIFY(job->ninefold());
        QVERIFY(ComputeJob(backend.activity(), home.path()).ninefold());
        pickJob(selectionPath);
        QTRY_VERIFY_WITH_TIMEOUT(!job->probing(), 15000);
        auto *mode = item(window->contentItem(), "selectionModePicker");
        QVERIFY(mode && mode->isVisible());
        QCOMPARE(mode->property("count").toInt(), 3);
        job->setMode(ComputeJob::Local);
        job->setMode(3);
        QCOMPARE(job->mode(), int(ComputeJob::Local));
        mode->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_End);
        QTRY_COMPARE(mode->property("currentIndex").toInt(), job->mode());
        QVERIFY(job->mode() < 3);
        job->setMode(ComputeJob::Auto);
        QTRY_COMPARE(mode->property("currentIndex").toInt(), int(ComputeJob::Auto));
        if (job->device().isEmpty()) {
            job->setMode(ComputeJob::Accelerated);
            QCOMPARE(job->mode(), int(ComputeJob::Auto));
        }
        QVERIFY(capture("selection"));
        if (qEnvironmentVariableIsSet("PROKYON_TEST_CAPTURE")) {
            QVERIFY(write(dir.path() + "/language", "da\n"));
            QTRY_COMPARE(translator.language(), QString("da"));
            QVERIFY(capture("selection-da"));
            QVERIFY(write(dir.path() + "/language", "ar\n"));
            QTRY_COMPARE(translator.language(), QString("ar"));
            QTRY_VERIFY(window->property("rtl").toBool());
            QVERIFY(capture("selection-ar"));
            job->run(false, false, {});
            QTRY_VERIFY_WITH_TIMEOUT(!job->busy(), 15000);
            QVERIFY(job->result().value("verified").toBool());
            QVERIFY(capture("selection-result-ar"));
            job->clearResult();
            QVERIFY(write(dir.path() + "/language", "en\n"));
            QTRY_COMPARE(translator.language(), QString("en"));
            toggle();
            QTRY_VERIFY(theme.darkMode());
            QVERIFY(capture("selection-dark"));
            toggle();
            QTRY_VERIFY(!theme.darkMode());
        }
        if (qEnvironmentVariableIsSet("PROKYON_TEST_CUDA_SELECTION")) {
            QVERIFY(!job->device().isEmpty());
            job->setMode(ComputeJob::Accelerated);
            QCOMPARE(job->mode(), int(ComputeJob::Accelerated));
            job->run(false, false, {});
            QTRY_VERIFY_WITH_TIMEOUT(!job->busy(), 15000);
            QCOMPARE(job->result().value("backend").toString(), QString("bgv-cuda"));
            QCOMPARE(job->result().value("stores").toInt(), 9);
            job->setMode(ComputeJob::Auto);
            QVERIFY(job->result().isEmpty());
        }
        job->run(true, false, {});
        QVERIFY(!job->busy() && !job->message().isEmpty());
        job->run(false, true, "test@desktop");
        QVERIFY(!job->busy() && job->result().isEmpty());
        job->setMode(ComputeJob::Local);
        job->run(false, false, {});
        QVERIFY(job->busy());
        job->setNinefold(false);
        job->run(false, false, {});
        QVERIFY(job->ninefold());
        auto *cancelJob = item(window->contentItem(), "cancelJob");
        QVERIFY(cancelJob && cancelJob->isVisible());
        // Stop before processing any queued completion signal.
        QVERIFY(QMetaObject::invokeMethod(cancelJob, "clicked"));
        QVERIFY(job->allowed() && !job->busy() && job->file() == selectionPath && job->result().isEmpty());
        QVERIFY(job->selection() && job->ninefold() && job->mode() == ComputeJob::Local);
        job->run(false, false, {});
        QTRY_VERIFY_WITH_TIMEOUT(!job->busy(), 15000);
        QVERIFY(job->result().value("verified").toBool());
        job->run(false, false, {});
        QVERIFY(job->busy());
        job->reset();
        QVERIFY(!job->allowed() && !job->busy() && job->result().isEmpty());
        click(allow);
        QTRY_VERIFY(job->allowed() && !job->selection());
        click(selection);
        QTRY_VERIFY(job->selection() && job->ninefold());
        QVERIFY(job->loadLocalJob(selectionPath));
        QSignalSpy steps(job, &ComputeJob::progressChanged);
        for (const bool active : {true, true, false}) {
            job->setNinefold(active);
            job->run(false, false, {});
            QTRY_VERIFY_WITH_TIMEOUT(!job->busy(), 10000);
            const auto r = job->result();
            QVERIFY2(r.value("verified").toBool(), qPrintable(job->message()));
            QCOMPARE(r.value("backend").toString(), QString("bgv-cpu"));
            QVERIFY(steps.count() >= 4 && job->progress().isEmpty());
            steps.clear();
            QCOMPARE(r.value("ninefold").toBool(), active);
            QCOMPARE(r.value("stores").toInt(), active ? 9 : 0);
            const auto values = r.value("values").toList();
            QCOMPARE(values.size(), 4);
            QCOMPARE(values[0].toInt(), 7);
            QCOMPARE(values[1].toInt(), 99);
            QCOMPARE(values[2].toInt(), 65535);
            QCOMPARE(values[3].toInt(), 0);
            if (active) QVERIFY(capture("selection-result"));
            job->clearResult();
        }
        const auto activity = QJsonDocument::fromVariant(backend.activity()->lines()).toJson();
        QVERIFY(!activity.contains("selection.prokyon") && !activity.contains("65535"));
        job->setSelection(false);
        QVERIFY(job->file().isEmpty());
        QTRY_VERIFY(gpu->isVisible() && remote->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!job->linearProbing(), 12000);
        QCOMPARE(gpu->isEnabled(), job->linearGpu());
        pickJob(dataPath);
        QVERIFY(capture("job"));
        click(runButton);
        QTRY_VERIFY_WITH_TIMEOUT(!job->busy(), 10000);
        QVERIFY2(job->result().value("verified").toBool(), qPrintable(job->message()));
        const auto predictions = job->result().value("values").toList();
        QCOMPARE(predictions.size(), 4);
        QVERIFY(qAbs(predictions.at(0).toDouble() - 33.0) < 1e-6);
        QVERIFY(capture("results"));
        auto *driveTab = item(window->contentItem(), "driveTab");
        auto *computeTab = item(window->contentItem(), "computePanel");
        QVERIFY(driveTab && computeTab);
        click(driveTab);
        QTRY_VERIFY(window->property("onDrive").toBool());
        QVERIFY(job->allowed() && backend.mounted());
        QCOMPARE(job->file(), dataPath);
        click(computeTab);
        QTRY_VERIFY(window->property("computing").toBool());
        QCOMPARE(job->result().value("values").toList(), predictions);

        const auto lines = QJsonDocument::fromVariant(backend.activity()->lines()).toJson();
        QVERIFY(!lines.contains("linear.prokyon") && !lines.contains(run.path().toUtf8()));
        click(allow);
        QTRY_VERIFY(!job->allowed() && !window->property("computing").toBool());
        QVERIFY(job->file().isEmpty() && job->result().isEmpty());
        click(allow);
        QTRY_VERIFY(window->property("computing").toBool());
        QVERIFY(job->loadLocalJob(dataPath));
        click(remote);
        QTRY_VERIFY(host->isVisible());
        QVERIFY(gpu->isEnabled());
        host->setProperty("text", "test@desktop");
        QTRY_VERIFY(runButton->isEnabled());
        // Use keyboard activation even if the remote fields required scrolling.
        runButton->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(review->property("opened").toBool());
        QVERIFY(!job->busy());
        QVERIFY(capture("review"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!review->property("visible").toBool());
        QVERIFY(!job->busy());
        job->run(false, false, {});
        QVERIFY(job->busy());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(!backend.busy() && !backend.mounted());
        QVERIFY(!job->allowed() && !job->busy() && job->file().isEmpty());
        QTest::qWait(100);
        QVERIFY(job->result().isEmpty());
        QVERIFY(backend.completed());
        QCOMPARE(window->property("step").toInt(), 4);
        QTRY_VERIFY(!lockAnimation->property("running").toBool());
        QCOMPARE(orbit->rotation(), 0.0);
        QVERIFY(capture("lock"));
        const QDir cipher(backend.location());
        const auto files = cipher.entryList(QDir::Files | QDir::Hidden);
        QVERIFY(files.size() >= 3);
        for (const auto &name : files) {
            QVERIFY(!name.contains("sample-private"));
            QVERIFY(!bytes(cipher.filePath(name)).contains("example-only-data"));
        }

        // A screen-lock request in the middle of unlocking must win the race.
        backend.submit(false, "synthetic fixture 100", {});
        QVERIFY(backend.busy());
        backend.autoLock();
        QTRY_VERIFY(!backend.busy() && !backend.mounted());
        QVERIFY(backend.ready());
        QVERIFY(!backend.failed());
        click(filesTab);
        backend.files()->chooseLocalFolder(previews.path());
        QTRY_VERIFY(backend.files()->hasFolder() && !backend.files()->busy());
        QVERIFY(!filesLock->isVisible());
        QCOMPARE(fileAction->property("text").toString(), QString("Unlock vault"));
        QVERIFY(capture("files-unlock"));
        click(fileAction);
        QTRY_VERIFY(dialog->property("opened").toBool() && !dialog->property("creating").toBool());
        type();
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool() && backend.canBrowse() && !backend.files()->busy());
        QVERIFY(backend.files()->hasFolder() && !backend.files()->inVault());
        QCOMPARE(backend.files()->folder(), QDir(previews.path()).dirName());
        QCOMPARE(fileAction->property("text").toString(), QString("Open vault folder"));
        if (backend.singleFile()->available()) {
            // Exercise the real row, passphrase dialog and vault in one operation.
            const auto file = previews.filePath("report.txt");
            const auto wrapped = Storage::view(tools).path + "/report.txt.age";
            QTRY_VERIFY(item(window->contentItem(), "fileLevel"));
            auto *level = item(window->contentItem(), "fileLevel");
            level->forceActiveFocus(Qt::TabFocusReason);
            QTRY_COMPARE(level->property("currentValue").toInt(), 4);
            QTest::keyClick(window, Qt::Key_Up);
            QTest::keyClick(window, Qt::Key_Up);
            QTRY_COMPARE(level->property("currentIndex").toInt(), 1);
            auto *lockRow = item(window->contentItem(), "previewFileAction");
            QVERIFY(lockRow && lockRow->isEnabled() && lockRow->isVisible());
            click(lockRow);
            auto *one = backend.singleFile();
            QTRY_COMPARE(one->phase(), QString("prompt"));
            QCOMPARE(one->level(), 2);
            QCOMPARE(one->path(), file);
            QVERIFY(!QFileInfo::exists(wrapped));
            QTRY_VERIFY(window->findChild<QObject *>("singleFileDialog")->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!one->busy() && !window->property("modalOpen").toBool());
            QVERIFY(!backend.files()->busy());
            level = item(window->contentItem(), "fileLevel");
            QVERIFY(level && level->property("currentIndex").toInt() == 1);
            // No recovery recipient exists yet. The failed prerequisite
            // must leave With recovery selected, never reset it to File lock.
            level->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Down);
            QTRY_COMPARE(level->property("currentIndex").toInt(), 2);
            click(item(window->contentItem(), "previewFileAction"));
            QTRY_VERIFY(!one->busy() && one->failed());
            QVERIFY(!backend.files()->busy() && !QFileInfo::exists(wrapped));
            level = item(window->contentItem(), "fileLevel");
            QVERIFY(level && level->property("currentIndex").toInt() == 2);
            level->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Up);
            QTRY_COMPARE(level->property("currentIndex").toInt(), 1);
            click(item(window->contentItem(), "previewFileAction"));
            QTRY_COMPARE(one->phase(), QString("prompt"));
            QCOMPARE(one->level(), 2);
            auto *secret = window->findChild<QQuickItem *>("filePassword");
            auto *repeat = window->findChild<QQuickItem *>("fileRepeat");
            auto *accept = window->findChild<QQuickItem *>("submitFile");
            auto *keep = window->findChild<QQuickItem *>("keepOriginal");
            QVERIFY(secret && repeat && accept && keep);
            QTRY_VERIFY(secret->hasActiveFocus());
            QVERIFY(capture("double-lock"));
            for (auto *field : {secret, repeat}) {
                field->forceActiveFocus();
                for (const char c : QByteArray("separate file password"))
                    QTest::keyClick(window, c);
            }
            QTRY_VERIFY(accept->isEnabled());
            click(accept);
            QTRY_COMPARE_WITH_TIMEOUT(one->phase(), QString("confirm"), 30000);
            QVERIFY(secret->property("text").toString().isEmpty() && repeat->property("text").toString().isEmpty());
            QVERIFY(bytes(wrapped).startsWith("age-encryption.org/v1"));
            QVERIFY(!QFileInfo::exists(file + ".age"));
            QTRY_VERIFY(keep->isVisible());
            click(keep);
            QTRY_VERIFY(!one->busy() && !backend.files()->busy() && !window->property("modalOpen").toBool());
            QCOMPARE(bytes(file), QByteArray("sample"));
        }
        // Confirm a reviewed folder copy with the actual sheet button.
        QTRY_VERIFY(folderAction->isEnabled() && folderAction->isVisible());
        folderAction->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(folderReview->property("opened").toBool());
        auto *confirmFolder = window->findChild<QQuickItem *>("confirmFolder");
        QVERIFY(confirmFolder && confirmFolder->isEnabled());
        click(confirmFolder);
        QTRY_VERIFY(!folderReview->property("visible").toBool() && !backend.busy() && backend.copied());
        QVERIFY(window->property("onDrive").toBool());
        const auto copiedFolder = Storage::view(tools).path + '/' + QDir(previews.path()).dirName();
        QCOMPARE(bytes(copiedFolder + "/report.txt"), QByteArray("sample"));
        click(filesTab);
        QTRY_VERIFY(browseVault->isVisible() && browseVault->isEnabled());
        browseVault->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(backend.files()->inVault() && !backend.files()->busy());
        click(filesLock);
        QTRY_VERIFY(!backend.busy() && !backend.mounted() && backend.known());
        QVERIFY(window->property("onDrive").toBool() && !backend.files()->hasFolder());
        QCOMPARE(status->property("text").toString(), QString("Locked"));
        QCOMPARE(bytes(previews.filePath("report.txt")), QByteArray("sample"));
        backend.submit(false, "synthetic fixture 100", {});
        QTRY_VERIFY(backend.canBrowse());
        QCOMPARE(bytes(Storage::view(tools).path + '/' + basename), payload);
        backend.chooseFile();
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.failed());
        QVERIFY(backend.message().contains("Nothing was replaced"));
        QVERIFY(!backend.copied());
        QCOMPARE(button->property("text").toString(), QString("Encrypt a copy"));
        QCOMPARE(bytes(Storage::view(tools).path + '/' + basename), payload);
        picker.delay = true;
        const auto previousCalls = picker.calls;
        backend.chooseFile();
        QTRY_COMPARE(picker.calls, previousCalls + 1);
        backend.autoLock();
        QTRY_VERIFY(!backend.busy() && !backend.mounted());
        QTRY_VERIFY(picker.request.closed);
        QTest::qWait(450);
        QVERIFY(!backend.busy() && !backend.mounted());
        backend.submit(false, "synthetic fixture 100", {});
        QTRY_VERIFY(backend.canBrowse());
        // A desktop lock request can fail if a document is open. Keep the
        // actual status visible and make the next action a retry.
        QFile held(Storage::view(tools).path + '/' + basename);
        QVERIFY(held.open(QIODevice::ReadOnly));
        click(allow);
        QTRY_VERIFY(job->allowed());
        QVERIFY(job->loadLocalJob(Storage::view(tools).path + "/linear.prokyon"));
        QSignalSpy attention(&backend, &Backend::attention);
        turns.clear();
        click(filesTab);
        QTRY_VERIFY(filesLock->isVisible());
        click(filesLock);
        QTRY_VERIFY(window->property("onDrive").toBool());
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.known() && backend.mounted() && backend.failed());
        QVERIFY(backend.message().contains("Still open"));
        QVERIFY(!job->allowed() && job->file().isEmpty() && !window->property("computing").toBool());
        QCOMPARE(attention.count(), 1);
        QCOMPARE(turns.count(), 0);
        QCOMPARE(button->property("text").toString(), QString("Lock vault"));
        QVERIFY(!backend.canBrowse());
        QCOMPARE(backend.lockState(), QString("busy"));
        QCOMPARE(status->property("text").toString(), QString("Still open · Busy"));
        QCOMPARE(status->property("color").value<QColor>(), QColor("#ab231d"));
        held.close();
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!backend.busy() && backend.known() && !backend.mounted());
        // A suspended terminal requires the real GUI passphrase flow.
        VaultCatalog attemptRecords(home.path());
        const auto vaultKey = backend.currentVault().value("key").toString();
        for (int i = 0; i < 4; ++i) QVERIFY(attemptRecords.reserveTerminal(vaultKey));
        backend.submitFromTerminal(false, "rejected test fixture");
        QTRY_VERIFY(!backend.busy() && backend.terminalBlocked());
        auto *alert = item(window->contentItem(), "terminalNotice");
        QVERIFY(alert && alert->isVisible() && alert->property("text").toString().contains("suspended"));
        QTRY_VERIFY(!lockAnimation->property("running").toBool());
        QVERIFY(capture("terminal-suspended"));
        click(button);
        QTRY_VERIFY(dialog->property("opened").toBool() && !dialog->property("creating").toBool());
        type();
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool() && backend.canBrowse());
        QVERIFY(!backend.terminalBlocked() && !alert->isVisible());
        QCOMPARE(attemptRecords.terminalGuard().failures, 0);
        QSignalSpy closing(&backend, &Backend::closeReady);
        QVERIFY(!backend.requestClose());
        QTRY_COMPARE(closing.count(), 1);
        QVERIFY(!backend.mounted());

        // Reopen the window with the same locked vault and its test documents.
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto *guard = item(panel, "protectionGuard");
        auto *automatic = item(panel, "protectionAutomatic");
        auto *snapshot = item(panel, "protectionSnapshot");
        auto *versions = item(panel, "protectionHistory");
        QVERIFY(guard && automatic && snapshot && versions);
        click(protectionTab);
        QTRY_VERIFY(panel->isVisible() && panel->width() > 540 && !protection->listing());
        QCOMPARE(item(panel, "protectionVault")->property("text").toString(),QString("Personal archive"));
        QVERIFY(summary->isVisible());
        auto *format = item(summary, "protectionFormat");
        auto *encryption = item(summary, "protectionEncryption");
        QVERIFY(format && encryption);
        QCOMPARE(format->property("text").toString(), QString("Standard"));
        QCOMPARE(encryption->property("text").toString(), QString("AES-256-GCM"));
        QVERIFY(guard->isEnabled() && automatic->isEnabled() && snapshot->isEnabled());
        QVERIFY(!protection->enabled() && !protection->automatic() && protection->history().isEmpty());
        click(guard);
        QTRY_VERIFY(!backend.busy() && !protection->listing());
        QVERIFY2(protection->guarded(), qPrintable(protection->note()));
        QVERIFY(VaultGuard::isProtected(backend.location()));
        QVERIFY(guard->property("checked").toBool() && !guard->isEnabled());
        click(automatic);
        QTRY_VERIFY(!backend.busy() && !protection->listing());
        QVERIFY2(protection->automatic() && !protection->failed(), qPrintable(protection->note()));
        QVERIFY(automatic->property("checked").toBool());
        QCOMPARE(protection->history().size(), 1);
        const auto version = protection->history().first().toMap();
        QVERIFY(!version["id"].toString().isEmpty() && !version["external"].toBool() && !version["ninefold"].toBool());
        QTRY_COMPARE(versions->property("count").toInt(), 1);
        auto *recover = item(panel, "protectionRecover");
        QVERIFY(recover && recover->isVisible() && recover->isEnabled());
        auto *testRestore = item(panel,"protectionDrill");
        auto *guideButton = item(panel,"protectionGuide");
        auto *guide = window->findChild<QObject *>("recoveryGuide");
        QVERIFY(testRestore && testRestore->isEnabled() && guideButton && guide);
        QVERIFY(QMetaObject::invokeMethod(guideButton,"click"));
        QTRY_VERIFY(guide->property("opened").toBool() && window->property("modalOpen").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!guide->property("visible").toBool());
        QVERIFY(capture("protection"));
        window->resize(680, 540);
        QTRY_VERIFY(panel->width() > 0 && panel->width() < 540);
        QVERIFY(QQuickTest::qWaitForPolish(window));
        for (auto *control : {guard, automatic, snapshot, recover}) {
            const auto rect = control->mapRectToItem(panel, control->boundingRect());
            QVERIFY(rect.width() > 0 && rect.left() >= 0 && rect.right() <= panel->width());
        }
        QVERIFY(capture("protection-narrow"));
        window->resize(initialSize);
        QTRY_VERIFY(panel->width() > 540);

        // Only the authenticated, open view can turn the guard off.
        click(driveTab);
        QTRY_VERIFY(button->isVisible() && button->isEnabled());
        click(button);
        QTRY_VERIFY(dialog->property("opened").toBool() && !dialog->property("creating").toBool());
        type();
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool() && backend.canBrowse());
        click(protectionTab);
        QTRY_VERIFY(panel->isVisible() && guard->isEnabled());
        QVERIFY(protection->enabled() && !protection->guarded());
        QVERIFY(!automatic->isEnabled() && !snapshot->isEnabled());
        click(guard);
        QTRY_VERIFY(!protection->enabled() && !guard->property("checked").toBool());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(!backend.busy() && !backend.mounted() && !protection->listing());
        QVERIFY2(!protection->failed(), qPrintable(protection->note()));
        QCOMPARE(protection->history().size(), 1);
        QCOMPARE(protection->history().first().toMap()["id"], version["id"]);

        // Configure real Ninefold snapshots through the private folder picker.
        picker.delay = false;
        picker.source = offline.path();
        const auto folderCalls = picker.folderCalls;
        click(protectionTab);
        auto *setup = item(panel, "protectionNinefold");
        auto *standard = item(panel, "protectionStandard");
        QVERIFY(setup && standard);
        QTRY_VERIFY(setup->isVisible() && setup->isEnabled() && !standard->isVisible());
        setup->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(picker.folderCalls, folderCalls + 1);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.busy() && !protection->listing(), 15000);
        QVERIFY2(protection->ninefold() && !protection->failed(), qPrintable(protection->note()));
        QCOMPARE(format->property("text").toString(), QString("Ninefold"));
        QCOMPARE(encryption->property("text").toString(), QString("AES-256-GCM"));
        const auto keys = QDir(offline.path()).entryList({"Recovery-*.prokyon-key"}, QDir::Files);
        QCOMPARE(keys.size(), 1);
        const auto retained = protection->history();
        QCOMPARE(retained.size(), 2);
        QVERIFY(retained.contains(version) && retained.first().toMap()["ninefold"].toBool());

        QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(settings->isVisible());
        QVERIFY(capture("settings-ninefold"));
        auto *openProtection = item(settings, "settingsProtection");
        QVERIFY(openProtection && openProtection->isVisible());
        click(openProtection);
        QTRY_VERIFY(summary->isVisible() && standard->isVisible() && !setup->isVisible());
        QVERIFY(capture("protection-ninefold"));
        window->resize(680, 540);
        QTRY_VERIFY(panel->width() > 0 && panel->width() < 540);
        QVERIFY(capture("protection-ninefold-narrow"));
        QVERIFY(write(dir.filePath("language"), "ar\n"));
        QTRY_VERIFY(window->property("rtl").toBool());
        QVERIFY(capture("protection-ninefold-ar-narrow"));
        window->resize(initialSize);
        QTRY_VERIFY(panel->width() > 540);
        QVERIFY(capture("protection-ninefold-ar"));
        QVERIFY(write(dir.filePath("language"), "en\n"));
        QTRY_COMPARE(translator.language(), QString("en"));

        // Earlier Standard snapshots must remain portable after changing format.
        auto *exportKey = item(panel, "protectionExport");
        QVERIFY(exportKey && exportKey->isVisible() && exportKey->isEnabled());
        exportKey->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(picker.folderCalls, folderCalls + 2);
        QTRY_VERIFY(!backend.busy() && !protection->listing());
        QVERIFY2(!protection->failed(), qPrintable(protection->note()));
        const auto publicKeys = QDir(offline.path()).entryList({"Verify-*.prokyon-key"}, QDir::Files);
        QCOMPARE(publicKeys.size(), 1);
        const auto publicKey = bytes(offline.filePath(publicKeys.first()));
        QCOMPARE(publicKey.size(), 40);
        QVERIFY(publicKey.startsWith("PRKYPUB1"));
        QCOMPARE(publicKey.mid(8), bytes(offline.filePath(keys.first())).mid(8, 32));
        QVERIFY(protection->ninefold());
        QCOMPARE(protection->history(), retained);

        standard->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!protection->ninefold() && setup->isVisible() && !standard->isVisible());
        QCOMPARE(format->property("text").toString(), QString("Standard"));
        QCOMPARE(protection->history(), retained);
        QVERIFY(QFile::exists(offline.filePath(keys.first())));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(ProkyonPersonalTests)
#include "prokyon-personal_tests.moc"
