#include "desktop.h"
#include "terminalaccess.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QtTest>

class Watcher final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")

public:
    QString path;
    int iconChanges = 0;

public slots:
    void RegisterStatusNotifierItem(const QString &item) { path = item; }
    void iconUpdated() { ++iconChanges; }
};

class Login final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.login1.Manager")

public:
    QString requested;

public slots:
    QDBusObjectPath GetSession(const QString &id) {
        requested = id;
        return QDBusObjectPath("/org/freedesktop/login1/session/test");
    }
};

class DesktopTests final : public QObject {
    Q_OBJECT

private slots:
    void terminalApprovalExpires() {
        const auto start = QDeadlineTimer::current(Qt::PreciseTimer);
        constexpr int minute = 60 * 1000;
        TerminalExpiry idle(start);
        QVERIFY(!idle.touch(start + 5 * minute));
        QVERIFY(!idle.touch(start + 6 * minute));
        TerminalExpiry renewed(start);
        QVERIFY(renewed.touch(start + 5 * minute - 1));
        QVERIFY(!renewed.touch(start + 10 * minute - 1));
        TerminalExpiry active(start);
        for (int i = 1; i < 30; ++i)
            QVERIFY(active.touch(start + i * minute));
        QVERIFY(active.touch(start + 30 * minute - 1));
        QVERIFY(!active.touch(start + 30 * minute));
    }

    void trayLifecycle() {
        auto bus = QDBusConnection::sessionBus();
        auto peer = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "fake-tray");
        Watcher watcher;
        const QString service = "org.kde.StatusNotifierWatcher";
        QVERIFY(peer.registerObject("/StatusNotifierWatcher", &watcher, QDBusConnection::ExportAllSlots));

        Desktop desktop;
        QSignalSpy opened(&desktop, &Desktop::showRequested);
        QSignalSpy locked(&desktop, &Desktop::lockRequested);
        desktop.start();
        desktop.start();
        QVERIFY(!desktop.trayAvailable());
        QVERIFY(peer.registerService(service));
        QTRY_VERIFY(desktop.trayAvailable());
        QCOMPARE(watcher.path, "/StatusNotifierItem");
        auto *item = bus.objectRegisteredAt(watcher.path);
        QVERIFY(item);
        QCOMPARE(item->property("Id").toString(), "prokyon-personal");
        QCOMPARE(item->property("IconName").toString(), "prokyon-personal-unknown");
        QCOMPARE(item->property("Title").toString(), "Prokyon Personal");
        QVERIFY(peer.connect(bus.baseService(), watcher.path, "org.kde.StatusNotifierItem",
                             "NewIcon", &watcher, SLOT(iconUpdated())));
        QSignalSpy title(item, SIGNAL(NewTitle()));
        QSignalSpy icon(&desktop, &Desktop::iconChanged);
        desktop.setVaultStatus("locked");
        desktop.setUnlocked(false);
        QTRY_COMPARE(watcher.iconChanges, 1);
        QCOMPARE(item->property("IconName").toString(), "prokyon-personal-locked");
        QCOMPARE(item->property("Title").toString(), "Prokyon Personal · Locked");
        desktop.setVaultStatus("open");
        desktop.setUnlocked(true);
        QTRY_COMPARE(watcher.iconChanges, 2);
        QCOMPARE(title.size(), 2);
        QCOMPARE(icon.size(), 2);
        QCOMPARE(item->property("Title").toString(), "Prokyon Personal · Unlocked");
        auto get = QDBusMessage::createMethodCall(bus.baseService(), watcher.path,
                                                  "org.freedesktop.DBus.Properties", "Get");
        get << QString("org.kde.StatusNotifierItem") << QString("IconName");
        QDBusPendingReply<QDBusVariant> current = peer.asyncCall(get);
        QTRY_VERIFY(current.isFinished());
        QVERIFY2(current.isValid(), qPrintable(current.error().message()));
        QCOMPARE(current.value().variant().toString(), "prokyon-personal-open");
        for (const auto &state : {"empty", "working", "offline", "unavailable", "readonly", "other"}) {
            desktop.setVaultStatus(state);
            QCOMPARE(item->property("IconName").toString(), "prokyon-personal-unknown");
            QCOMPARE(item->property("Title").toString(), "Prokyon Personal");
        }
        QTRY_COMPARE(watcher.iconChanges, 3);
        QCOMPARE(icon.size(), 3);
        QCOMPARE(title.size(), 3);
        desktop.refreshTitle();
        QCOMPARE(title.size(), 4);
        QCOMPARE(icon.size(), 3);
        // Only the title distinguishes states that share an icon.
        const auto shows = [&](const char *state, const char *iconName, const QString &heading) {
            desktop.setVaultStatus(state);
            return item->property("IconName").toString() == iconName
                && item->property("Title").toString() == heading;
        };
        QVERIFY(shows("unknown", "prokyon-personal-unknown", "Prokyon Personal · Status unknown"));
        QCOMPARE(icon.size(), 3);
        QVERIFY(shows("locking", "prokyon-personal-open", "Prokyon Personal · Locking…"));
        QVERIFY(shows("busy", "prokyon-personal-open", "Prokyon Personal · Still open — file in use"));
        QCOMPARE(icon.size(), 4);
        QCOMPARE(title.size(), 7);

        for (const QString &action : QStringList{"Activate", "SecondaryActivate"}) {
            auto call = QDBusMessage::createMethodCall(bus.baseService(), watcher.path,
                                                       "org.kde.StatusNotifierItem", action);
            call << 0 << 0;
            auto reply = peer.asyncCall(call);
            QTRY_VERIFY(reply.isFinished());
            QVERIFY2(reply.isValid(), qPrintable(reply.error().message()));
        }
        QCOMPARE(opened.size(), 1);
        QCOMPARE(locked.size(), 1);
        QVERIFY(peer.unregisterService(service));
        QTRY_VERIFY(!desktop.trayAvailable());
        watcher.path.clear();
        QVERIFY(peer.registerService(service));
        QTRY_VERIFY(desktop.trayAvailable());
        QCOMPARE(watcher.path, "/StatusNotifierItem");
        QVERIFY(peer.unregisterService(service));
        QDBusConnection::disconnectFromBus("fake-tray");
    }

    void bundledWindowIcons() {
        Desktop desktop;
        const auto render = [&] { return desktop.windowIcon().pixmap(16, 16).toImage(); };
        const auto neutral = render();
        desktop.setVaultStatus("locked");
        const auto closed = render();
        desktop.setVaultStatus("open");
        const auto open = render();
        QVERIFY(!neutral.isNull() && !closed.isNull() && !open.isNull());
        QVERIFY(neutral != closed && neutral != open && closed != open);
        desktop.setVaultStatus("offline");
        QCOMPARE(render(), neutral);
    }

    void lockAndSleep() {
        auto peer = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "fake-login");
        Login login;
        const QString path = "/org/freedesktop/login1";
        QVERIFY(peer.registerObject(path, &login, QDBusConnection::ExportAllSlots));
        QVERIFY(peer.registerService("org.freedesktop.login1"));
        QVERIFY(peer.registerService("org.freedesktop.ScreenSaver"));

        Desktop desktop;
        QSignalSpy locked(&desktop, &Desktop::lockRequested);
        desktop.start();
        QTRY_COMPARE(login.requested, "test");
        auto sleep = [](bool sleeping) {
            auto msg = QDBusMessage::createSignal("/org/freedesktop/login1",
                                                   "org.freedesktop.login1.Manager", "PrepareForSleep");
            msg << sleeping;
            return msg;
        };
        QVERIFY(peer.send(sleep(false)));
        QVERIFY(peer.send(sleep(true)));
        QTRY_COMPARE(locked.count(), 1);

        for (const QString &id : QStringList{"another", "test"}) {
            auto msg = QDBusMessage::createSignal(path + "/session/" + id,
                                                   "org.freedesktop.login1.Session", "Lock");
            QVERIFY(peer.send(msg));
        }
        QTRY_COMPARE(locked.count(), 2);

        for (bool active : {false, true}) {
            auto msg = QDBusMessage::createSignal("/org/freedesktop/ScreenSaver",
                                                   "org.freedesktop.ScreenSaver", "ActiveChanged");
            msg << active;
            QVERIFY(peer.send(msg));
        }
        QTRY_COMPARE(locked.count(), 3);
        QDBusConnection::disconnectFromBus("fake-login");
    }
};

int main(int argc, char **argv) {
    // CTest uses dbus-run-session. Never impersonate a service on the user's bus.
    if (qgetenv("PROKYON_PRIVATE_BUS") != "1" || qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS"))
        return 1;
    qputenv("DBUS_SYSTEM_BUS_ADDRESS", qgetenv("DBUS_SESSION_BUS_ADDRESS"));
    qputenv("XDG_SESSION_ID", "test");
    qunsetenv("OMARCHY_PATH");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QPA_PLATFORMTHEME", "generic");
    QGuiApplication app(argc, argv);
    DesktopTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "desktop_tests.moc"
