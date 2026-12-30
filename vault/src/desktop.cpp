#include "../compute/childprocess.h"
#include "desktop.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QProcess>
#include <QSocketNotifier>
#include <QTimer>
#include <sys/inotify.h>
#include <unistd.h>

namespace {
constexpr auto watcherName = "org.kde.StatusNotifierWatcher";
constexpr auto itemPath = "/StatusNotifierItem";
constexpr auto login = "org.freedesktop.login1";
constexpr auto managerPath = "/org/freedesktop/login1";
constexpr auto manager = "org.freedesktop.login1.Manager";
}

// Keep the exported D-Bus surface separate from the application and vault.
class TrayItem final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierItem")
    Q_PROPERTY(QString Category READ category CONSTANT)
    Q_PROPERTY(QString Id READ id CONSTANT)
    Q_PROPERTY(QString Title READ title NOTIFY NewTitle)
    Q_PROPERTY(QString Status READ status CONSTANT)
    Q_PROPERTY(QString IconName READ iconName NOTIFY NewIcon)
    Q_PROPERTY(bool ItemIsMenu READ itemIsMenu CONSTANT)
    Q_PROPERTY(uint WindowId READ windowId CONSTANT)

public:
    enum State { Neutral, Locked, Open, Locking, Busy, Unknown };

    explicit TrayItem(Desktop *desktop) : QObject(desktop), m_desktop(desktop) {}
    QString category() const { return "ApplicationStatus"; }
    QString id() const { return "prokyon-personal"; }
    QString iconName() const {
        // A view that is closing or refused to close is still open.
        if (state == Open || state == Locking || state == Busy) return "prokyon-personal-open";
        if (state == Locked) return "prokyon-personal-locked";
        return "prokyon-personal-unknown";
    }
    QString title() const {
        if (state == Open) return tr("Prokyon Personal · Unlocked");
        if (state == Locked) return tr("Prokyon Personal · Locked");
        if (state == Locking) return tr("Prokyon Personal · Locking…");
        if (state == Busy) return tr("Prokyon Personal · Still open — file in use");
        if (state == Unknown) return tr("Prokyon Personal · Status unknown");
        return "Prokyon Personal";
    }
    QString status() const { return "Active"; }
    bool itemIsMenu() const { return false; }
    uint windowId() const { return 0; }
    State state = Neutral;

public slots:
    void Activate(int, int) { emit m_desktop->showRequested(); }
    void SecondaryActivate(int, int) { emit m_desktop->lockRequested(); }
    void ContextMenu(int x, int y) { Activate(x, y); }
    void Scroll(int, const QString &) {}

signals:
    void NewTitle();
    void NewIcon();

private:
    Desktop *m_desktop;
};

Desktop::Desktop(QObject *parent) : QObject(parent), m_item(new TrayItem(this)) {}

QIcon Desktop::windowIcon() const {
    return QIcon(":/" + m_item->iconName() + ".svg");
}

void Desktop::start() {
    if (m_started)
        return;
    m_started = true;
    watchOmarchy();

    auto system = QDBusConnection::systemBus();
    system.connect(login, managerPath, manager, "PrepareForSleep", this, SLOT(onLockEvent(bool)));

    // Bind only to the graphical login that started the app.
    auto session = QDBusMessage::createMethodCall(login, managerPath, manager, "GetSession");
    session << qEnvironmentVariable("XDG_SESSION_ID", "auto");
    auto *lookup = new QDBusPendingCallWatcher(system.asyncCall(session, 2500), this);
    connect(lookup, &QDBusPendingCallWatcher::finished, this, [this, lookup] {
        QDBusPendingReply<QDBusObjectPath> reply = *lookup;
        lookup->deleteLater();
        if (reply.isValid())
            QDBusConnection::systemBus().connect(login, reply.value().path(), "org.freedesktop.login1.Session",
                                                  "Lock", this, SLOT(onSessionLock()));
    });

    auto bus = QDBusConnection::sessionBus();
    bus.connect("org.freedesktop.ScreenSaver", {}, "org.freedesktop.ScreenSaver", "ActiveChanged",
                this, SLOT(onLockEvent(bool)));
    if (!bus.registerObject(itemPath, m_item, QDBusConnection::ExportAllProperties |
                                             QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals))
        return;

    auto *watcher = new QDBusServiceWatcher(watcherName, bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &owner) {
                ++m_registration;
                setTrayAvailable(false);
                if (!owner.isEmpty())
                    registerTray();
            });
    registerTray();
}

void Desktop::registerTray() {
    auto request = QDBusMessage::createMethodCall(watcherName, "/StatusNotifierWatcher", watcherName,
                                                  "RegisterStatusNotifierItem");
    request.setAutoStartService(false);
    request << QString(itemPath);
    const unsigned generation = ++m_registration;
    auto *reply = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(request, 3000), this);
    connect(reply, &QDBusPendingCallWatcher::finished, this, [this, reply, generation] {
        // An answer from the previous shell cannot restore a vanished tray.
        if (generation == m_registration)
            setTrayAvailable(reply->isValid());
        reply->deleteLater();
    });
}

void Desktop::setTrayAvailable(bool available) {
    if (m_trayAvailable != available) {
        m_trayAvailable = available;
        emit changed();
    }
}

void Desktop::setVaultStatus(const QString &status) {
    // Only an explicitly confirmed lock gets a closed padlock. During startup,
    // missing media and unknown states use the neutral mark.
    const auto state = status == "locked" ? TrayItem::Locked : status == "open" ? TrayItem::Open
        : status == "locking" ? TrayItem::Locking : status == "busy" ? TrayItem::Busy
        : status == "unknown" ? TrayItem::Unknown : TrayItem::Neutral;
    if (m_item->state == state)
        return;
    const auto icon = m_item->iconName();
    m_item->state = state;
    refreshTitle();
    if (m_item->iconName() != icon) {
        emit m_item->NewIcon();
        emit iconChanged();
    }
}

void Desktop::setUnlocked(bool unlocked) {
    setVaultStatus(unlocked ? "open" : "locked");
}

void Desktop::refreshTitle() {
    emit m_item->NewTitle();
}

void Desktop::onLockEvent(bool active) {
    if (active)
        emit lockRequested();
}

void Desktop::watchOmarchy() {
    // Omarchy 4.6 uses its own Wayland locker. The idle service and keyboard
    // shortcut both run omarchy-system-lock without sending logind's Lock.
    // A read of the launcher is only a hint. Confirm with the shell before
    // requesting a lock so a backup or package scan cannot trigger one.
    if (qEnvironmentVariableIsEmpty("OMARCHY_PATH"))
        return;
    const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
        return;
    const auto arm = [fd] {
        return inotify_add_watch(fd, "/usr/share/omarchy/bin/omarchy-system-lock", IN_CLOSE_NOWRITE);
    };
    if (arm() < 0) {
        close(fd);
        return;
    }
    auto *reader = new QSocketNotifier(fd, QSocketNotifier::Read, this);
    connect(reader, &QObject::destroyed, [fd] { close(fd); });
    auto *settled = new QTimer(this);
    settled->setInterval(150);
    settled->setSingleShot(true);
    connect(reader, &QSocketNotifier::activated, this, [fd, arm, settled] {
        struct inotify_event event;
        while (read(fd, &event, sizeof(event)) == sizeof(event)) {
            if (event.mask & IN_IGNORED)
                arm();
            if (event.mask & IN_CLOSE_NOWRITE)
                settled->start();
        }
    });
    connect(settled, &QTimer::timeout, this, [this] {
        auto *query = new QProcess(this);
        connect(query, &QProcess::finished, this, [this, query](int code, QProcess::ExitStatus status) {
            if (status == QProcess::NormalExit && code == 0 && query->readAllStandardOutput().trimmed() == "true")
                emit lockRequested();
            query->deleteLater();
        });
        connect(query, &QProcess::errorOccurred, query, [query](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                query->deleteLater();
        });
        QTimer::singleShot(3500, query, &QProcess::kill);
        Prokyon::prepareChild(*query, Prokyon::Child::DesktopQuery);
        query->start("/usr/share/omarchy/bin/omarchy-shell", {"lock", "isLocked"});
    });
}

#include "desktop.moc"
