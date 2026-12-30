#include "storage.h"
#include "vaultcatalog.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

namespace {
bool put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Only the metadata inspected by Storage::inspect is needed. No mount or helper.
bool fixture(const Storage::Location &loc, const QByteArray &iv) {
    const QJsonObject kdf{{"N", 65536}, {"R", 8}, {"P", 1}, {"KeyLen", 32},
                          {"Salt", QString::fromLatin1(QByteArray(32, 's').toBase64())}};
    const QJsonObject config{{"Version", 2}, {"ScryptObject", kdf},
                             {"EncryptedKey", QString::fromLatin1(QByteArray(64, 'k').toBase64())},
                             {"FeatureFlags", QJsonArray{"EMENames", "DirIV", "GCMIV128", "HKDF"}}};
    return QDir().mkdir(loc.cipher())
        && put(loc.cipher() + "/gocryptfs.conf", QJsonDocument(config).toJson())
        && put(loc.cipher() + "/gocryptfs.diriv", iv)
        && Storage::inspect(loc) == Storage::State::Ready;
}
} // namespace

class VaultCatalogTests : public QObject {
    Q_OBJECT
private slots:
    void localLabelsSurviveMovingTheVault() {
        QTemporaryDir home, first, moved;
        QVERIFY(home.isValid() && first.isValid() && moved.isValid());
        const Storage::Location a{first.path(), Storage::identity(first.path())};
        const Storage::Location b{moved.path(), Storage::identity(moved.path())};
        const QByteArray iv("synthetic-dir-iv");
        QVERIFY(fixture(a, iv) && fixture(b, iv));
        const auto key = VaultCatalog::keyFor(a);
        QVERIFY(!key.isEmpty());
        QCOMPARE(VaultCatalog::keyFor(b), key);

        VaultCatalog catalog(home.path());
        QVERIFY(catalog.entries().isEmpty());
        QVERIFY(catalog.save(key, QStringLiteral("  Cafe\u0301  "), "  Travel  ", true));
        const auto path = home.filePath(".config/prokyon-personal/vaults.json");
        struct stat info {};
        QCOMPARE(::stat(QFile::encodeName(path).constData(), &info), 0);
        QCOMPARE(int(info.st_mode & 0777), 0600);
        const auto bytes = contents(path);
        QVERIFY(!bytes.isEmpty() && !bytes.contains(iv) && !bytes.contains(first.path().toUtf8()));
        VaultCatalog reloaded(home.path());
        const auto entry = reloaded.entry(VaultCatalog::keyFor(b));
        QCOMPARE(entry.value("key").toString(), key);
        QCOMPARE(entry.value("name").toString(), QStringLiteral("Caf\u00e9"));
        QCOMPARE(entry.value("group").toString(), QString("Travel"));
        QVERIFY(entry.value("pinned").toBool());
        QCOMPARE(reloaded.entries().size(), 1);
        QCOMPARE(reloaded.entries().first().toMap(), entry);

        // A new vault at the same mount path must not inherit the old label.
        QVERIFY(put(a.cipher() + "/gocryptfs.diriv", QByteArray(16, 'b')));
        const auto replacement = VaultCatalog::keyFor(a);
        QVERIFY(!replacement.isEmpty() && replacement != key);
        QVERIFY(reloaded.entry(replacement).isEmpty());
        QVERIFY(reloaded.save(replacement, "Archive", "Work", false));
        QVERIFY(reloaded.save(key, "Photos", "Trips", false));
        QCOMPARE(reloaded.entries().size(), 2);
        QCOMPARE(reloaded.entry(key).value("name").toString(), QString("Photos"));
        QVERIFY(!reloaded.entry(key).value("pinned").toBool());
        QVERIFY(reloaded.save(key, {}, {}, false));
        VaultCatalog afterRemoval(home.path());
        QVERIFY(afterRemoval.entry(key).isEmpty());
        QCOMPARE(afterRemoval.entries().size(), 1);
        QCOMPARE(afterRemoval.entry(replacement).value("name").toString(), QString("Archive"));
    }

    void rejectsInvalidEditsWithoutChangingSavedLabels() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        VaultCatalog catalog(home.path());
        const QString key(64, 'a'), name(40, 'n'), group(24, 'g');
        QVERIFY(catalog.save(key, name, group, true));
        const auto saved = catalog.entry(key);
        QVERIFY(!catalog.save({}, "Invalid", {}, false));
        QVERIFY(!catalog.save(key, name + "x", group, false));
        QVERIFY(!catalog.save(key, name, group + "x", false));
        for (const auto c : {0x0000, 0x000a, 0x001b, 0x2028, 0x2029, 0x202e, 0x2067}) {
            const auto invalid = QString("One") + QChar(c) + "Two";
            QVERIFY(!catalog.save(key, invalid, group, false));
            QVERIFY(!catalog.save(key, name, invalid, false));
        }
        QCOMPARE(catalog.entry(key), saved);
        QCOMPARE(VaultCatalog(home.path()).entry(key), saved);
    }

    void preservesMalformedCatalog() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto path = home.filePath(".config/prokyon-personal/vaults.json");
        const QString key(64, 'a');
        QVERIFY(VaultCatalog(home.path()).save(key, "Trips", {}, false));
        const QByteArray partial("{\"interrupted\":");
        QVERIFY(put(path, partial));
        VaultCatalog catalog(home.path());
        QVERIFY(catalog.entries().isEmpty());
        QVERIFY(!catalog.save(key, "Replacement", {}, false));
        QCOMPARE(contents(path), partial);
    }

    void editsFromTwoWindowsPreserveOtherVaults() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        VaultCatalog first(home.path()), second(home.path());
        const QString a(64, 'a'), b(64, 'b');
        QVERIFY(first.save(a, "Photos", {}, true));
        QVERIFY(second.save(b, "Archive", "Family", false));
        VaultCatalog reopened(home.path());
        QCOMPARE(reopened.entries().size(), 2);
        QCOMPARE(reopened.entry(a).value("name").toString(), QString("Photos"));
        QCOMPARE(reopened.entry(b).value("name").toString(), QString("Archive"));
    }

    void multipleFolderVaultsAndIndependentLabels() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto a = home.filePath("First copy"), b = home.filePath(QStringLiteral("Caf\u00e9 "));
        const auto c = home.filePath(QStringLiteral("Cafe\u0301 "));
        const auto labels = home.filePath(".config/prokyon-personal/vaults.json");
        const auto paths = home.filePath(".config/prokyon-personal/folders.json");
        const QString sharedKey(64, 'a'), otherKey(64, 'b');
        VaultCatalog first(home.path()), second(home.path());
        QVERIFY(first.folders().isEmpty());
        QVERIFY(first.save(sharedKey, "Photos", "Travel", true));
        const auto original = contents(labels);
        QVERIFY(first.rememberFolder(a, sharedKey));
        QVERIFY(second.rememberFolder(b, sharedKey));
        QVERIFY(first.rememberFolder(c, otherKey));
        QCOMPARE(first.folders().size(), 3);
        QCOMPARE(first.folders().value(a), sharedKey);
        QCOMPARE(first.folders().value(b), sharedKey);
        QCOMPARE(first.folders().value(c), otherKey);
        struct stat info{};
        QCOMPARE(::stat(QFile::encodeName(paths).constData(), &info), 0);
        QCOMPARE(int(info.st_mode & 0777), 0600);
        QVERIFY(!contents(paths).contains("Photos"));
        QVERIFY(second.forgetFolder(a));
        QVERIFY(first.rememberFolder(b, otherKey));
        VaultCatalog reopened(home.path());
        QCOMPARE(reopened.folders(), first.folders());
        QCOMPARE(reopened.folders().size(), 2);
        QVERIFY(!reopened.folders().contains(a));
        QCOMPARE(reopened.folders().value(b), otherKey);
        QCOMPARE(reopened.folders().value(c), otherKey);
        QCOMPARE(contents(labels), original);
        QVERIFY(reopened.save(sharedKey, {}, {}, false));
        QCOMPARE(VaultCatalog(home.path()).folders(), reopened.folders());
    }

    void invalidFolderOrKeyLeavesPreferencesAlone() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto paths = home.filePath(".config/prokyon-personal/folders.json");
        const auto path = home.filePath("Archive");
        const QString key(64, 'a');
        VaultCatalog catalog(home.path());
        QVERIFY(catalog.rememberFolder(path, key));
        const auto saved = contents(paths);
        for (const auto &invalid : QStringList{"", "/", "relative", ":/resource", "/one/../two", "/one//two",
                                              "/one/./two", "/one/", "/one\ntwo", "/one" + QString(4096, 'x')}) {
            QVERIFY(!catalog.rememberFolder(invalid, key));
            QVERIFY(!catalog.forgetFolder(invalid));
        }
        for (const auto c : {0, 0x1b, 0x2028, 0x202e, 0x2067, 0xd800})
            QVERIFY(!catalog.rememberFolder(path + QChar(c), key));
        for (const auto &bad : QStringList{"", "0123", key + "f", QString(64, 'x')})
            QVERIFY(!catalog.rememberFolder(path, bad));
        QCOMPARE(contents(paths), saved);
        QCOMPARE(catalog.folders().value(path), key);
    }

    void refusesMalformedOrSharedFolderCatalogs() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto paths = home.filePath(".config/prokyon-personal/folders.json");
        const auto folder = home.filePath("Archive");
        const QString key(64, 'a');
        QVERIFY(VaultCatalog(home.path()).rememberFolder(folder, key));
        const auto valid = contents(paths);
        const auto row = QJsonObject{{"key", key}, {"path", folder}};
        const auto duplicate = QJsonDocument(QJsonObject{{"version", 1}, {"entries", QJsonArray{row, row}}}).toJson();
        for (const auto &bad : {QByteArray("{"), duplicate, QByteArray(128 * 1024 + 1, ' '),
                                QByteArray(R"({"version":2,"entries":[]})")}) {
            QVERIFY(put(paths, bad));
            VaultCatalog catalog(home.path());
            QVERIFY(catalog.folders().isEmpty());
            QVERIFY(!catalog.rememberFolder(folder, key));
            QVERIFY(!catalog.forgetFolder(folder));
            QVERIFY(catalog.save(key, "Trips", {}, false));
            QCOMPARE(contents(paths), bad);
        }
        QVERIFY(put(paths, valid));
        QVERIFY(QFile::setPermissions(paths, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadOther));
        QVERIFY(VaultCatalog(home.path()).folders().isEmpty());
        QVERIFY(!VaultCatalog(home.path()).forgetFolder(folder));
        QVERIFY(QFile::setPermissions(paths, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        const auto target = home.filePath("other");
        QVERIFY(QFile::rename(paths, target));
        QVERIFY(QFile::link(target, paths));
        QVERIFY(VaultCatalog(home.path()).folders().isEmpty());
        QVERIFY(!VaultCatalog(home.path()).rememberFolder(folder, key));
        QCOMPARE(contents(target), valid);
    }

    void folderLimitKeepsSavedLocations() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto paths = home.filePath(".config/prokyon-personal/folders.json");
        const QString key(64, 'a');
        VaultCatalog catalog(home.path());
        QVERIFY(catalog.rememberFolder(home.filePath("First"), key));
        QJsonArray rows;
        for (int i = 0; i < 256; ++i)
            rows.append(QJsonObject{{"key", key}, {"path", home.filePath(QString::number(i))}});
        const auto full = QJsonDocument(QJsonObject{{"version", 1}, {"entries", rows}}).toJson(QJsonDocument::Compact);
        QVERIFY(put(paths, full));
        VaultCatalog reloaded(home.path());
        QCOMPARE(reloaded.folders().size(), 256);
        QVERIFY(!reloaded.rememberFolder(home.filePath("Extra"), key));
        QCOMPARE(contents(paths), full);
        QVERIFY(reloaded.forgetFolder(home.filePath("0")));
        QVERIFY(reloaded.rememberFolder(home.filePath("Extra"), key));
        QCOMPARE(VaultCatalog(home.path()).folders().size(), 256);
    }

    void terminalAttemptsPersistAcrossVaultsAndRestarts() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString a(64, 'a'), b(64, 'b');
        const auto path = home.filePath(".config/prokyon-personal/terminal-guard.json");
        VaultCatalog first(home.path()), second(home.path());
        const auto fresh = first.terminalGuard();
        QVERIFY(fresh.available && !fresh.failures && fresh.key.isEmpty());
        QVERIFY(first.clearTerminal(a));
        QVERIFY(!first.reserveTerminal(QString(64, 'X')));
        QVERIFY(!QFileInfo::exists(home.filePath(".config")));
        QVERIFY(first.reserveTerminal(a));
        QVERIFY(second.clearTerminal(b)); // Any confirmed vault before the fifth failure.
        QCOMPARE(first.terminalGuard().failures, 0);
        for (int i = 1; i <= 5; ++i) {
            const auto &key = i % 2 ? a : b;
            QVERIFY((i % 2 ? first : second).reserveTerminal(key));
            const auto state = VaultCatalog(home.path()).terminalGuard();
            QVERIFY(state.available);
            QCOMPARE(state.failures, i);
            QCOMPARE(state.key, key);
        }
        struct stat st{};
        QCOMPARE(::stat(QFile::encodeName(path).constData(), &st), 0);
        QCOMPARE(int(st.st_mode & 0777), 0600);
        const auto locked = contents(path);
        QVERIFY(!second.reserveTerminal(a));
        QVERIFY(!first.reserveTerminal(b));
        QVERIFY(!first.clearTerminal({}));
        QVERIFY(!second.clearTerminal(b));
        QVERIFY(first.save(b, "Archive", {}, true));
        QVERIFY(first.rememberFolder(home.filePath("Archive"), b));
        QCOMPARE(contents(path), locked);
        QVERIFY(second.clearTerminal(a));
        const auto cleared = first.terminalGuard();
        QVERIFY(cleared.available && !cleared.failures && cleared.key.isEmpty());
        QVERIFY(!contents(path).contains(a.toLatin1()));
        QVERIFY(first.reserveTerminal(b));
        VaultCatalog reopened(home.path());
        QCOMPARE(reopened.terminalGuard().failures, 1);
        QCOMPARE(reopened.folders().value(home.filePath("Archive")), b);
        QCOMPARE(reopened.entry(b).value("name").toString(), QString("Archive"));
    }

    void unsafeTerminalGuardDisablesAccess() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString key(64, 'a');
        const auto path = home.filePath(".config/prokyon-personal/terminal-guard.json");
        VaultCatalog catalog(home.path());
        QVERIFY(catalog.reserveTerminal(key));
        const auto original = contents(path);
        const auto refused = [&] {
            return !catalog.terminalGuard().available && !catalog.reserveTerminal(key) && !catalog.clearTerminal(key);
        };
        const auto row = QJsonObject{{"failures", 5}, {"key", key}};
        for (const auto &rows : {QJsonArray{row, row}, QJsonArray{QJsonObject{{"failures", 6}, {"key", key}}},
                                QJsonArray{QJsonObject{{"failures", 1}, {"key", "bad"}}}}) {
            const auto bad = QJsonDocument(QJsonObject{{"version", 1}, {"entries", rows}}).toJson();
            QVERIFY(put(path, bad));
            QVERIFY(refused());
            QCOMPARE(contents(path), bad);
        }
        QVERIFY(put(path, "{"));
        QVERIFY(refused());
        QVERIFY(put(path, original));
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadOther));
        QVERIFY(refused());
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        const auto target = home.filePath("other");
        QVERIFY(QFile::rename(path, target));
        QVERIFY(QFile::link(target, path));
        QVERIFY(refused());
        QCOMPARE(contents(target), original);
    }

    void rejectsStaleOrInvalidIdentity() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const Storage::Location loc{root.path(), Storage::identity(root.path())};
        QVERIFY(fixture(loc, QByteArray(16, 'v')));
        QVERIFY(VaultCatalog::keyFor({root.path(), "stale"}).isEmpty());
        const auto path = loc.cipher() + "/gocryptfs.diriv";
        for (const auto size : {0, 15, 17}) {
            QVERIFY(put(path, QByteArray(size, 'v')));
            QVERIFY(VaultCatalog::keyFor(loc).isEmpty());
        }
        QVERIFY(QFile::remove(path));
        QVERIFY(VaultCatalog::keyFor(loc).isEmpty());
        const auto target = root.filePath("other");
        QVERIFY(put(target, QByteArray(16, 'v')));
        QVERIFY(QFile::link(target, path));
        QVERIFY(VaultCatalog::keyFor(loc).isEmpty());
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkdir(path));
        QVERIFY(VaultCatalog::keyFor(loc).isEmpty());
    }
};

QTEST_GUILESS_MAIN(VaultCatalogTests)
#include "vaultcatalog_tests.moc"
