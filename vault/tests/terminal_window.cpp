// Test-only desktop entry. The installed executable never links this file.
// Simulate explicit operator clicks on pairing and Settings in the private fixture.
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>
#include <QFile>
#include <QDir>
#include <QtTest>

static void operateTestWindow() {
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) return;
    auto *tick = new QTimer(QCoreApplication::instance());
    QObject::connect(tick, &QTimer::timeout, tick, [] {
        if (QGuiApplication::platformName() != "offscreen") return;
        for (auto *base : QGuiApplication::allWindows()) {
            auto *window = qobject_cast<QQuickWindow *>(base);
            if (!window) continue;
            QFile input(QDir::homePath() + "/.test-click");
            if (!input.open(QIODevice::ReadOnly)) continue;
            const auto button = input.read(64);
            if (button == "emergencyLock" || button == "emergencyDuringPairing") {
                if (button == "emergencyDuringPairing") {
                    auto *dialog = window->findChild<QObject *>("terminalPairing");
                    if (!dialog || !dialog->property("opened").toBool()) continue;
                }
                QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
                input.remove();
                continue;
            } else if (button == "approveTerminal" || button == "denyTerminal") {
                auto *dialog = window->findChild<QObject *>("terminalPairing");
                if (!dialog || !dialog->property("opened").toBool()) continue;
            } else if (button == "closeReview") {
                auto *popup = window->findChild<QObject *>("protectionRequest");
                if (!popup || !popup->property("opened").toBool()) continue;
                QTest::keyClick(window, Qt::Key_Escape);
                input.remove();
                continue;
            } else if (button == "closeHelp") {
                auto *help = window->findChild<QObject *>("help");
                if (!help || !help->property("opened").toBool()) continue;
                QTest::keyClick(window, Qt::Key_Escape);
                input.remove();
                continue;
            } else if (button != "resumeAccess" && ((button != "settingsDisconnect" && button != "settingsHelp")
                       || window->property("auxiliary").toString() != "settings"
                       || window->property("modalOpen").toBool())) continue;
            auto *item = window->findChild<QQuickItem *>(QString::fromUtf8(button));
            if (!item || !item->isVisible() || !item->isEnabled()) continue;
            if (item->width() <= 0 || item->height() <= 0) continue;
            if (button == "approveTerminal" && qEnvironmentVariableIsSet("PROKYON_TEST_CAPTURE")) {
                auto *turn = window->findChild<QObject *>("lockTurn");
                if (turn && turn->property("running").toBool()) continue;
                window->grabWindow().save(QCoreApplication::applicationDirPath() + "/test-pairing.png");
            }
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              item->mapToScene(item->boundingRect().center()).toPoint());
            input.remove();
        }
    });
    tick->start(30);
}
Q_COREAPP_STARTUP_FUNCTION(operateTestWindow)
