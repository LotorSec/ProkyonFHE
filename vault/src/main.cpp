// Prokyon — local folder vaults and a separate synthetic FHE check.
#include "answerpreview.h"
#include "recoveryguide.h"
#include "desktop.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QTextStream>
#include <fcntl.h>
#include <sched.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>

#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "localchannel.h"
#include "passphrasegenerator.h"
#include "sharing.h"
#include "shield.h"
#include "vaulteditor.h"
#include <QDir>
#include <QLocalSocket>
#include "brand.h"
#include "theme.h"
#include "translator.h"
#include "unifiedcontroller.h"
#include "terminalclient.h"
#include "terminalcontroller.h"

int main(int argc, char *argv[]) {
    ::umask(0077);
    const rlimit noCore{0, 0};
    if (::setrlimit(RLIMIT_CORE, &noCore))
        return 1;
    // XDG portals need to inspect the GUI process to identify the client.
    // Exclude memory mappings from Linux core files without blocking that
    // access. This per-process filter also covers piped core handlers.
    const int filter = ::open("/proc/self/coredump_filter", O_WRONLY | O_CLOEXEC);
    if (filter < 0)
        return 1;
    const auto filtered = ::write(filter, "0\n", 2);
    ::close(filter);
    if (filtered != 2)
        return 1;
#ifdef PROKYON_EXCLUDED_CPUS
    // Narrow inherited affinity before Qt starts any threads or helpers.
    cpu_set_t cores;
    if (::sched_getaffinity(0, sizeof(cores), &cores))
        return 1;
    for (const int id : {PROKYON_EXCLUDED_CPUS}) {
        if (id >= CPU_SETSIZE) return 1;
        CPU_CLR(id, &cores);
    }
    if (::sched_setaffinity(0, sizeof(cores), &cores))
        return 1;
#endif
    const auto command = argc > 1 ? QByteArray(argv[1]) : QByteArray();
    const bool review = command == "protect" && argc == 3;
    const auto path = review ? QString::fromLocal8Bit(argv[2]) : QString();
    if (review && (!QDir::isAbsolutePath(path) || path != QDir::cleanPath(path)
                   || path.toLocal8Bit() != QByteArray(argv[2]))) return 2;
    if (!review && !command.isEmpty() && (command != "open" || argc != 2) && !command.startsWith("-platform")) {
        QStringList args;
        for (int i = 1; i < argc; ++i) args.append(QString::fromLocal8Bit(argv[i]));
        QCoreApplication app(argc, argv);
        const auto tools = Storage::Tools::local();
        QLockFile instance(tools.runtime + "/prokyon-personal.lock");
        instance.setStaleLockTime(0);
        // Standalone diagnostics still work with no graphical session.
        if ((command != "status" && command != "check") || args.size() > 2 ||
            (args.size() == 2 && args.last() != "--json") ||
            (QFileInfo::exists(tools.runtime + "/prokyon-personal.sock") && !instance.tryLock(0)))
            return runTerminalClient(args, tools.runtime);
        if (instance.isLocked()) instance.unlock();
        const auto mount = Storage::view(tools);
        const bool ready = Storage::available(tools);
        Volumes volumes;
        QJsonObject result{{"engineReady", ready}, {"mountKnown", mount.known},
            {"openViews", mount.known ? int(mount.open()) : -1}, {"externalDrives", volumes.drives().size()},
            {"lockState", !mount.known ? "unknown" : mount.open() ? "open" : "locked"}};
        if (command == "check")
            result.insert("fheSelfCheckPassed", Storage::sample(tools));
        const bool ok = ready && mount.known && result.value("fheSelfCheckPassed").toBool(true);
        result.insert("ok", ok);
        result.insert("paired", false);
        QTextStream(ok ? stdout : stderr) << QJsonDocument(result).toJson(argc == 3 ? QJsonDocument::Compact
                                                                                 : QJsonDocument::Indented) << Qt::endl;
        return ok ? 0 : 1;
    }
    QGuiApplication app(argc, argv);
    app.setApplicationName("prokyon-personal");
    app.setApplicationVersion(PROKYON_VERSION);

    // Matches the window to prokyon-personal.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and uses the bundled PNG.
    app.setDesktopFileName("prokyon-personal");
    app.setWindowIcon(QIcon::fromTheme("prokyon-personal", QIcon(":/prokyon-personal.png")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    // A screenshot request alone must never suppress hooks on a live desktop.
    const bool preview = app.platformName() == "offscreen";
    const auto tools = Storage::Tools::local();
    QLockFile instance(tools.runtime + "/prokyon-personal.lock");
    Desktop desktop;
    const bool interactive = !preview || qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT");
    if (interactive) {
        instance.setStaleLockTime(0);
        auto bus = QDBusConnection::sessionBus();
        const QString id = "org.lotorsec.ProkyonPersonal";
        if (!instance.tryLock(0)) {
            if (review) {
                std::unique_ptr<QLocalSocket> socket(LocalChannel::connectToApp(tools.runtime, 1500));
                if (socket && LocalChannel::send(socket.get(), {"review-protection", path}, {})
                    && LocalChannel::readResponse(socket.get())["ok"].toBool()) return 0;
                QTextStream(stderr) << "Could not queue a review. Check the open Prokyon window." << Qt::endl;
                return 1;
            }
            auto message = QDBusMessage::createMethodCall(id, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate");
            message << 0 << 0;
            return bus.call(message, QDBus::Block, 1200).type() == QDBusMessage::ReplyMessage ? 0 : 1;
        }
        bus.registerService(id);
        if (!preview) desktop.start();
    }
    Backend backend(tools);
    QObject::connect(&desktop, &Desktop::lockRequested, &backend, &Backend::autoLock);
    QObject::connect(&translator, &Translator::changed, &desktop, &Desktop::refreshTitle);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::changed);
    QObject::connect(&backend, &Backend::changed, &desktop, [&] {
        desktop.setVaultStatus(backend.statusKey());
    });
    desktop.setVaultStatus(backend.statusKey());

    AnswerPreview answerPreview;
    PassphraseGenerator passphraseGenerator;
    RecoveryGuide recoveryGuideExport;
    UnifiedController unified;
    QObject::connect(backend.compute(), &ComputeJob::cleared, &unified, &UnifiedController::close);
    ShieldController shield;
    backend.singleFile()->setShield(&shield);
    QObject::connect(&backend, &Backend::lockdownChanged, &shield, &ShieldController::setLockdown);
    QObject::connect(&backend, &Backend::lockdownChanged, &unified, &UnifiedController::setLockdown);
    Sharing sharing(&backend);
    VaultEditor editor(backend.desk());
    const auto endAccess = [&] {
        shield.stop();
        sharing.clear();
        editor.clear();
        unified.close();
    };
    QObject::connect(&backend, &Backend::accessEnding, &app, endAccess);
    QObject::connect(&backend, &Backend::clearFields, &app, endAccess);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, endAccess);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("shield", &shield);
    engine.rootContext()->setContextProperty("sharingController", &sharing);
    engine.rootContext()->setContextProperty("vaultEditor", &editor);
    engine.rootContext()->setContextProperty("unifiedController", &unified);
    engine.rootContext()->setContextProperty("answerPreview", &answerPreview);
    engine.rootContext()->setContextProperty("recoveryExport", &recoveryGuideExport);
    engine.addImageProvider("brand", new Brand);
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("passphraseGenerator", &passphraseGenerator);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("desktop", &desktop);
    engine.setInitialProperties({{"auxiliary", QStringLiteral("workspace")}, {"width", 1190}});
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window) return 1;
    const auto updateIcon = [&] { window->setIcon(desktop.windowIcon()); };
    QObject::connect(&desktop, &Desktop::iconChanged, window, updateIcon);
    updateIcon();
    TerminalController commands(backend, theme, *window);
    if (interactive && !commands.listen(tools.runtime))
        QTextStream(stderr) << "Prokyon terminal controls unavailable." << Qt::endl;
    const auto show = [window] {
        window->showNormal();
        window->requestActivate();
    };
    QObject::connect(&desktop, &Desktop::showRequested, window, show);
    QObject::connect(&backend, &Backend::attention, window, show);

    if (review && !commands.queueReview(path)) backend.desk()->offerRejected();

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); preview && !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
