#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QHash>
#include <QLocalSocket>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantMap>

// Prokyon's light and dark modes are local preferences. The optional desktop
// palette reader runs only when a directory is supplied explicitly.
class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(QColor background READ background NOTIFY changed)
    Q_PROPERTY(QColor foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QVariantMap colors READ colors NOTIFY changed)
    Q_PROPERTY(bool motion READ motion NOTIFY changed)
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY darkModeChanged)
    Q_PROPERTY(bool sidebarCollapsed READ sidebarCollapsed WRITE setSidebarCollapsed NOTIFY sidebarCollapsedChanged)
    Q_PROPERTY(bool activityCollapsed READ activityCollapsed WRITE setActivityCollapsed NOTIFY activityCollapsedChanged)
    Q_PROPERTY(bool reduceMotion READ reduceMotion WRITE setReduceMotion NOTIFY reduceMotionChanged)
    Q_PROPERTY(bool saveFailed READ saveFailed NOTIFY saveFailedChanged)
    Q_PROPERTY(bool light READ light NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)

public:
    // Tests pass a temp directory, a fake hyprctl, and their own event socket.
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr, const QString &hyprctl = {},
                   const QString &hyprlandEvents = {});
    ~Theme() override;

    QColor accent() const { return color("accent"); }
    QColor accentForeground() const;
    QColor background() const { return color("background"); }
    QColor foreground() const { return color("foreground"); }
    QVariantMap colors() const;
    bool motion() const;
    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);
    bool sidebarCollapsed() const { return m_sidebarCollapsed; }
    void setSidebarCollapsed(bool collapsed);
    bool activityCollapsed() const { return m_activityCollapsed; }
    void setActivityCollapsed(bool collapsed);
    bool reduceMotion() const { return m_reduceMotion; }
    void setReduceMotion(bool reduce);
    // True if the latest preference write did not reach disk. The new value
    // still applies for this run.
    bool saveFailed() const { return m_saveFailed; }
    bool light() const { return m_light; }
    int radius() const { return m_radius; }

    struct Palette {
        QHash<QString, QColor> colors;
        bool light = false;
    };
    static Palette readThemeColors(const QString &path);

signals:
    void changed();
    void darkModeChanged();
    void sidebarCollapsedChanged();
    void activityCollapsedChanged();
    void reduceMotionChanged();
    void saveFailedChanged();

private:
    QColor color(const QString &key) const;
    void save(const QString &key, bool value);
    void reload();
    void refreshRounding();

    QString m_directory;
    QString m_settingsPath;
    QHash<QString, bool> m_pendingPreferences;
    bool m_darkMode = false;
    bool m_sidebarCollapsed = false;
    bool m_activityCollapsed = false;
    bool m_reduceMotion = false;
    bool m_saveFailed = false;
    QHash<QString, QColor> m_colors;
    bool m_light = false;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QString m_hyprctl;
    int m_radius = 0;
    bool m_roundingAgain = false;
    QProcess m_roundingProcess;
    QTimer m_roundingTimeout;
    QLocalSocket m_events;
    QTimer m_reconnect;
};
