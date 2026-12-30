// Timing harness for the actual ComputeJob and QML result panel. Synthetic
// input only. The controller stages each executable in a private prefix.
#include "answerpreview.h"
#include "recoveryguide.h"
#include "backend.h"
#include "brand.h"
#include "desktop.h"
#include "theme.h"
#include "translator.h"
#include <QGuiApplication>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    if (argc != 2 || app.platformName() != "offscreen" || qgetenv("QSG_RENDER_LOOP") != "basic") return 2;
    const bool gpu = std::string_view(argv[1]) == "cuda";
    const bool linear = std::string_view(argv[1]) == "linear";
    const bool protectedJob = gpu || std::string_view(argv[1]) == "protected";
    QQuickStyle::setStyle("Material");
    QTemporaryDir temp;
    if (!temp.isValid()) return 3;
    Theme theme(temp.path());
    Translator translator(temp.path() + "/language");
    Desktop desktop;
    auto tools = Storage::Tools::local();
    tools.runtime = temp.path();
    Backend backend(tools, temp.path());
    AnswerPreview answerPreview;
    RecoveryGuide recoveryGuideExport;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("answerPreview", &answerPreview);
    engine.rootContext()->setContextProperty("recoveryExport", &recoveryGuideExport);
    engine.addImageProvider("brand", new Brand);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("desktop", &desktop);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 4;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    auto *panel = window->findChild<QQuickItem *>("verifiedResult");
    if (!panel) return 5;
    auto *job = backend.compute();
    job->setAllowed(true);
    window->setProperty("computing", true);
    job->setSelection(!linear);
    job->setNinefold(protectedJob);
    if (job->probing()) {
        QEventLoop done;
        QObject::connect(job, &ComputeJob::capabilitiesChanged, &done, &QEventLoop::quit);
        QTimer::singleShot(15000, &done, [&] { done.exit(1); });
        if (done.exec()) return 13;
    }
    if (protectedJob) {
        job->setMode(gpu ? ComputeJob::Accelerated : ComputeJob::Local);
        if (gpu && job->mode() != ComputeJob::Accelerated) return 14;
    }
    const auto name = linear ? "/linear.prokyon" : "/selection.prokyon";
    const auto bin = QCoreApplication::applicationDirPath();
    const auto data = QFileInfo::exists(bin + name) ? bin : QDir::cleanPath(bin + "/../share/prokyon-personal");
    if (!job->loadLocalJob(data + name)) return 6;
    auto render = [&] {
        QEventLoop loop;
        QObject::connect(window, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
        QTimer::singleShot(10000, &loop, [&loop] { loop.exit(1); });
        window->update();
        return loop.exec();
    };
    if (render()) return 7;
    std::cout << "ready" << std::endl;
    for (std::string command; std::getline(std::cin,command) && command == "run";) {
        job->clearResult();
        if (render() || panel->isVisible()) return 8;
        QElapsedTimer clock;
        QEventLoop response;
        qint64 verified = 0;
        QObject::connect(job, &ComputeJob::changed, &response, [&] {
            if (!job->busy()) {
                verified = clock.nsecsElapsed();
                response.quit();
            }
        });
        QTimer::singleShot(15000, &response, [&] { response.exit(1); });
        clock.start();
        job->run(false, false, {});
        if (!job->busy() || response.exec() || !verified || !panel->isVisible()) return 9;
        if (render()) return 10;
        const auto rendered = clock.nsecsElapsed();
        auto result = job->result();
        const auto values = result.take("values").toList();
        if (!result["verified"].toBool()) return 11;
        if (linear) {
            const QList<int> expected{33,17,33,117};
            if (values.size() != expected.size() || result["gpu"].toBool() || result["remote"].toBool()) return 15;
            for (int i = 0; i < 4; ++i)
                if (!(qAbs(values[i].toDouble()-expected[i]) < 1e-6)) return 16;
            result.remove("maxError");
        } else {
            if (result["ninefold"].toBool() != protectedJob ||
                result["backend"].toString() != (gpu ? "bgv-cuda" : "bgv-cpu") ||
                result["stores"].toInt() != (protectedJob ? 9 : 0) || values.size() != 4096) return 11;
            for (int i=0; i<4096; ++i)
                if (values[i].toInt() != (i % 2 ? (17*i)%65536 : (43*i)%65536)) return 12;
        }
        result.insert("verifiedNs", verified);
        result.insert("renderedNs", rendered);
        std::cout << QJsonDocument::fromVariant(result).toJson(QJsonDocument::Compact).constData() << std::endl;
    }
}
