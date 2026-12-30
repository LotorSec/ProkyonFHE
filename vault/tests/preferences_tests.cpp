// Theme preferences survive a restart, and each toggles on its own.
// A failed write is reported until a later one succeeds.
// Every Theme here gets a temporary directory, never the real configuration.
#include "theme.h"
#include "computejob.h"
#include "privatepreferences.h"
#include "vaultcatalog.h"

#include <QFile>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>
#include <unistd.h>

namespace {

const char *const preferences[] = {"darkMode", "sidebarCollapsed", "activityCollapsed", "reduceMotion"};
constexpr int count = 4;

// Bit i of mask is the expected value of preferences[i].
void compare(const Theme &theme, int mask) {
    for (int i = 0; i < count; ++i) {
        const bool expected = mask & (1 << i);
        QVERIFY2(theme.property(preferences[i]).toBool() == expected,
                 qPrintable(QString("%1 should be %2").arg(preferences[i]).arg(expected)));
    }
}

} // namespace

class PreferencesTests : public QObject {
    Q_OBJECT

private slots:
    void startsOff() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        Theme theme(config.path());
        compare(theme, 0);
        QVERIFY(!theme.saveFailed());
        QVERIFY(!QFile::exists(config.filePath("appearance.ini")));
    }

    void privateOnCreationAndReplacement() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        const auto original = ::umask(0022);
        const auto restore = qScopeGuard([original] { ::umask(original); });
        const auto path = QFile::encodeName(config.filePath("appearance.ini"));
        Theme theme(config.path());
        struct stat st{};
        for (bool value : {true, false}) {
            theme.setDarkMode(value);
            QVERIFY(!theme.saveFailed());
            QCOMPARE(::lstat(path.constData(), &st), 0);
            QCOMPARE(st.st_uid, ::getuid());
            QCOMPARE(st.st_mode, mode_t(S_IFREG | 0600));
        }
    }

    void tightenLegacyPreferencesWithoutLosingSettings() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        const auto path = config.filePath("appearance.ini");
        {
            QSettings legacy(path, QSettings::IniFormat);
            legacy.setValue("darkMode", true);
            legacy.setValue("sidebarCollapsed", true);
            legacy.setValue("otherSetting", "keep");
        }
        const auto name = QFile::encodeName(path);
        QCOMPARE(::chmod(name.constData(), 0644), 0);
        Theme theme(config.path());
        compare(theme, 3);
        struct stat st{};
        QCOMPARE(::lstat(name.constData(), &st), 0);
        QCOMPARE(st.st_mode, mode_t(S_IFREG | 0600));
        theme.setReduceMotion(true);
        QVERIFY(!theme.saveFailed());
        compare(Theme(config.path()), 3 | 8);
        QCOMPARE(QSettings(path, QSettings::IniFormat).value("otherSetting").toString(), "keep");
    }

    void linkedPreferenceDirectory() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto settings = home.filePath("preferences");
        const auto link = home.filePath(".config/prokyon-personal");
        QVERIFY(QDir().mkpath(settings));
        QVERIFY(QDir().mkpath(home.filePath(".config")));
        QVERIFY(QFile::link(settings, link));
        Theme theme(link);
        theme.setDarkMode(true);
        QVERIFY(!theme.saveFailed());
        compare(Theme(link), 1);

        const auto config = settings + "/compute.ini";
        QSettings(config, QSettings::IniFormat).setValue("ninefold", true);
        QVERIFY(!::chmod(QFile::encodeName(config).constData(), 0644));
        Activity activity;
        ComputeJob job(&activity, home.path());
        QVERIFY(job.ninefold());
        struct stat st{};
        QVERIFY(!::stat(QFile::encodeName(config).constData(), &st));
        QCOMPARE(st.st_mode, mode_t(S_IFREG | 0600));

        // Both readers and writers must agree about a shared directory.
        const auto dir = QFile::encodeName(settings);
        QVERIFY(!::chmod(dir.constData(), 0775));
        Theme restricted(link);
        compare(restricted, 0);
        ComputeJob restrictedJob(&activity, home.path());
        QVERIFY(!restrictedJob.ninefold());
        restricted.setReduceMotion(true);
        QVERIFY(restricted.saveFailed());
        compare(Theme(link), 0);
        QVERIFY(!::chmod(dir.constData(), 0700));
        compare(Theme(link), 1);
        restricted.setSidebarCollapsed(true);
        QVERIFY(!restricted.saveFailed());
        compare(Theme(link), 1 | 2 | 8);
    }

    void validatePersonalConfigRoot() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto previous = qgetenv("XDG_CONFIG_HOME");
        const auto restore = qScopeGuard([previous] {
            if (previous.isNull()) qunsetenv("XDG_CONFIG_HOME");
            else qputenv("XDG_CONFIG_HOME", previous);
        });
        for (const QByteArray &bad : {QByteArray("relative"), QByteArray("/"),
                                      QFile::encodeName(home.filePath("unused/../other"))}) {
            qputenv("XDG_CONFIG_HOME", bad);
            QVERIFY(personalConfigRoot().isEmpty());
            Theme theme;
            theme.setDarkMode(true);
            QVERIFY(theme.saveFailed());
            VaultCatalog catalogue;
            QVERIFY(!catalogue.drivePins().available);
            QVERIFY(!catalogue.terminalGuard().available);
        }
        QVERIFY(!QFileInfo::exists(home.filePath("other")));
        QVERIFY(privatePreferences("appearance.ini", false).isEmpty());
        QVERIFY(privatePreferences(home.filePath("other.ini"), true).isEmpty());
        QVERIFY(!QFileInfo::exists(home.filePath("other.ini")));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.path() + "/"));
        QCOMPARE(personalConfigRoot(), home.path());
        Theme theme;
        theme.setDarkMode(true);
        QVERIFY(!theme.saveFailed());
        compare(Theme(), 1);
        QVERIFY(QFileInfo::exists(home.filePath("prokyon-personal/appearance.ini")));
    }

    void sharedFileIsIgnoredUntilPrivate() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto path = home.filePath("appearance.ini");
        QSettings(path, QSettings::IniFormat).setValue("darkMode", true);
        const auto file = QFile::encodeName(path);
        QVERIFY(!::chmod(file, 0660));
        Theme theme(home.path());
        compare(theme, 0);
        theme.setActivityCollapsed(true);
        QVERIFY(theme.saveFailed());
        QVERIFY(!::chmod(file, 0600));
        compare(Theme(home.path()), 1);
        theme.setSidebarCollapsed(true);
        QVERIFY(!theme.saveFailed());
        compare(Theme(home.path()), 1 | 2 | 4);
    }

    void linkedSettingsRemainUntouched() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        QFile original(config.filePath("separate.ini"));
        const QByteArray bytes("[General]\ndarkMode=true\n");
        QVERIFY(original.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(original.write(bytes), bytes.size());
        original.close();
        const auto source = QFile::encodeName(original.fileName());
        QCOMPARE(::chmod(source.constData(), 0644), 0);
        const auto dest = config.filePath("appearance.ini");
        for (bool symbolic : {true, false}) {
            if (symbolic) QVERIFY(QFile::link(original.fileName(), dest));
            else QCOMPARE(::link(source.constData(), QFile::encodeName(dest).constData()), 0);
            Theme theme(config.path());
            compare(theme, 0);
            theme.setReduceMotion(true);
            QVERIFY(theme.saveFailed());
            struct stat st{};
            QCOMPARE(::lstat(source.constData(), &st), 0);
            QCOMPARE(st.st_mode, mode_t(S_IFREG | 0644));
            QVERIFY(original.open(QIODevice::ReadOnly));
            QCOMPARE(original.readAll(), bytes);
            original.close();
            QVERIFY(QFile::remove(dest));
        }
    }

    void successfulChangesAreNotFailures() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        Theme theme(config.path());
        QSignalSpy failures(&theme, &Theme::saveFailedChanged);
        QSignalSpy reductions(&theme, &Theme::reduceMotionChanged);
        QSignalSpy changes(&theme, &Theme::changed);
        theme.setReduceMotion(true);
        QCOMPARE(reductions.count(), 1);
        QCOMPARE(changes.count(), 1); // motion depends on it
        QVERIFY(!theme.motion());
        theme.setReduceMotion(true); // unchanged
        QCOMPARE(reductions.count(), 1);
        QCOMPARE(changes.count(), 1);
        theme.setReduceMotion(false);
        QCOMPARE(reductions.count(), 2);
        QCOMPARE(changes.count(), 2);
        QVERIFY(!theme.saveFailed());
        QCOMPARE(failures.count(), 0);
    }

    // A regular file where the directory belongs blocks writes, even for root.
    void reportsInaccessibleStoreUntilAWriteSucceeds() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString store = temporary.filePath("config");
        QFile blocker(store);
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();

        Theme theme(store);
        QSignalSpy failures(&theme, &Theme::saveFailedChanged);
        theme.setReduceMotion(true);
        QVERIFY(theme.reduceMotion()); // still applies for this run
        QVERIFY(theme.saveFailed());
        QCOMPARE(failures.count(), 1);
        theme.setDarkMode(true);
        QVERIFY(theme.saveFailed());
        QCOMPARE(failures.count(), 1); // no change, no signal

        QVERIFY(blocker.remove());
        theme.setSidebarCollapsed(true);
        QVERIFY(!theme.saveFailed());
        QCOMPARE(failures.count(), 2);
        QVERIFY(QFile::exists(store + "/appearance.ini"));
        compare(Theme(store), 1 | 2 | 8);
    }

    void computeReportsFailedSaveAndRetries() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        QFile blocker(home.filePath(".config"));
        QVERIFY(blocker.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        blocker.close();
        Activity activity;
        ComputeJob job(&activity,home.path());
        job.setAllowed(true);
        job.setSelection(true);
        job.setNinefold(true);
        QVERIFY(job.ninefold() && job.saveFailed());
        QVERIFY(blocker.remove());
        job.setNinefold(false);
        QVERIFY(!job.ninefold() && !job.saveFailed());
        job.setNinefold(true);
        QVERIFY(!job.saveFailed());
        QVERIFY(ComputeJob(&activity,home.path()).ninefold());
    }

    // From every combination, flip each preference alone, restarting between.
    void togglesIndependentlyAcrossRestarts_data() {
        QTest::addColumn<int>("initial");
        QTest::addColumn<int>("toggled");
        for (int initial = 0; initial < (1 << count); ++initial)
            for (int toggled = 0; toggled < count; ++toggled)
                QTest::addRow("from %d toggle %s", initial, preferences[toggled]) << initial << toggled;
    }

    void togglesIndependentlyAcrossRestarts() {
        QFETCH(int, initial);
        QFETCH(int, toggled);
        QTemporaryDir config;
        QVERIFY(config.isValid());
        {
            Theme theme(config.path());
            for (int i = 0; i < count; ++i)
                QVERIFY(theme.setProperty(preferences[i], bool(initial & (1 << i))));
        }
        const int flipped = initial ^ (1 << toggled);
        {
            Theme theme(config.path());
            compare(theme, initial);
            QVERIFY(theme.setProperty(preferences[toggled], bool(flipped & (1 << toggled))));
            compare(theme, flipped);
        }
        {
            Theme theme(config.path());
            compare(theme, flipped);
            // Back again: an earlier saved value must not stick.
            QVERIFY(theme.setProperty(preferences[toggled], bool(initial & (1 << toggled))));
        }
        Theme theme(config.path());
        compare(theme, initial);
    }
};

QTEST_MAIN(PreferencesTests)
#include "preferences_tests.moc"
