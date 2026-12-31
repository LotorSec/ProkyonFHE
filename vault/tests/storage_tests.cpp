#include "storage.h"
#include "unlocklimit.h"
#include "secretbuffer.h"
#include "snapshot.h"
#include <QJsonArray>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/resource.h>
#include <sys/statvfs.h>

using namespace Storage;

class StorageTests : public QObject {
    Q_OBJECT
    QTemporaryDir runtime;
    Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};

    static void profiles() {
        QTest::addColumn<Cipher>("profile");
        QTest::newRow("AES-256-GCM") << Cipher::Aes256Gcm;
        QTest::newRow("XChaCha20-Poly1305") << Cipher::XChaCha20Poly1305;
    }

private slots:
    void initTestCase() {
        const rlimit noCore{0, 0};
        QVERIFY(::setrlimit(RLIMIT_CORE, &noCore) == 0);
        QVERIFY(runtime.isValid());
        QVERIFY(available(tools));
        QVERIFY(view(tools).known && !view(tools).open());
    }
    void syntheticProkyon() {
        QVERIFY(sample(tools));
        auto bad = tools;
        bad.worker = "/usr/bin/false";
        QVERIFY(!sample(bad));
    }
    void requiresVerifiedHelperAndPrivateRuntime() {
        auto bad = tools;
        bad.engine = "/usr/bin/false";
        QVERIFY(!available(bad));
        QTemporaryDir destination;
        const Location temp{destination.path(), identity(destination.path())};
        QVERIFY(!initialize(bad, temp, "synthetic test only"));
        QCOMPARE(inspect(temp), State::Missing);
        bad = tools;
        bad.runtime = runtime.filePath("absent");
        QVERIFY(!available(bad));
        QVERIFY(!view(bad).known);
        QVERIFY(!Storage::lock(bad));
    }
    void newVaultProfile_data() { profiles(); }
    void newVaultProfile() {
        QFETCH(Cipher, profile);
        const bool aes = profile == Cipher::Aes256Gcm;
        QCOMPARE(cipherName(profile), QString::fromLatin1(QTest::currentDataTag()));
        // Never print generated keys or salts, even on a failed assertion.
        const QByteArray password("synthetic repeated input");
        QByteArray previousKey, previousSalt, previousIv;
        for (int i = 0; i < 2; ++i) {
            QTemporaryDir destination;
            const Location temp{destination.path(), identity(destination.path())};
            QVERIFY(aes ? initialize(tools, temp, password) : initialize(tools, temp, password, profile));
            QCOMPARE(cipherProfile(temp.cipher()), profile);
            QFile config(temp.cipher() + "/gocryptfs.conf");
            QFile iv(temp.cipher() + "/gocryptfs.diriv");
            QVERIFY(config.open(QIODevice::ReadOnly) && iv.open(QIODevice::ReadOnly));
            const auto raw = config.readAll();
            QVERIFY(!raw.contains(password));
            const auto settings = QJsonDocument::fromJson(raw).object();
            const auto flags = settings["FeatureFlags"].toArray();
            QCOMPARE(flags.size(), 6);
            for (const auto *flag : {"HKDF", "DirIV", "EMENames", "Raw64", "LongNames"})
                QVERIFY(flags.contains(flag));
            QCOMPARE(flags.contains("GCMIV128"), aes);
            QCOMPARE(flags.contains("XChaCha20Poly1305"), !aes);
            const auto kdf = settings["ScryptObject"].toObject();
            QCOMPARE(kdf["N"].toInt(), 131072);
            QCOMPARE(kdf["R"].toInt(), 8);
            QCOMPARE(kdf["P"].toInt(), 1);
            QCOMPARE(kdf["KeyLen"].toInt(), 32);
            const auto key = QByteArray::fromBase64(settings["EncryptedKey"].toString().toLatin1());
            const auto salt = QByteArray::fromBase64(kdf["Salt"].toString().toLatin1());
            const auto dirIv = iv.readAll();
            QVERIFY(!key.isEmpty() && key != previousKey);
            QVERIFY(salt.size() == 32 && salt != previousSalt);
            QVERIFY(dirIv.size() == 16 && dirIv != previousIv);
            previousKey = key;
            previousSalt = salt;
            previousIv = dirIv;
        }
    }
    void invalidProfiles() {
        QTemporaryDir destination;
        const Location temp{destination.path(), identity(destination.path())};
        QVERIFY(!initialize(tools, temp, "synthetic test only", Cipher::Invalid));
        QCOMPARE(inspect(temp), State::Missing);
        QVERIFY(cipherName(Cipher::Invalid).isEmpty());
        QVERIFY(QDir().mkdir(temp.cipher()));
        QJsonObject kdf{{"N", 131072}, {"R", 8}, {"P", 1}, {"KeyLen", 32},
                        {"Salt", QString::fromLatin1(QByteArray(32, 's').toBase64())}};
        const QJsonArray common{"HKDF", "DirIV", "EMENames", "Raw64", "LongNames"};
        auto check = [&](QJsonArray flags, Cipher expected = Cipher::Invalid) {
            const QJsonObject fields{{"Version", 2}, {"ScryptObject", kdf},
                                     {"EncryptedKey", QString::fromLatin1(QByteArray(64, 'k').toBase64())},
                                     {"FeatureFlags", flags}};
            const auto bytes = QJsonDocument(fields).toJson();
            QFile config(temp.cipher() + "/gocryptfs.conf");
            QVERIFY(config.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(config.write(bytes), bytes.size());
            config.close();
            QCOMPARE(cipherProfile(temp.cipher()), expected);
            QCOMPARE(validConfig(temp.cipher()), expected != Cipher::Invalid);
        };
        check(common);
        for (const auto profile : {Cipher::Aes256Gcm, Cipher::XChaCha20Poly1305}) {
            const bool aes = profile == Cipher::Aes256Gcm;
            auto flags = common;
            flags.append(aes ? "GCMIV128" : "XChaCha20Poly1305");
            check(flags, profile);
            for (const auto *extra : {"GCMIV128", "XChaCha20Poly1305", "AESSIV", "PlaintextNames", "Unknown"}) {
                auto invalid = flags;
                invalid.append(extra);
                check(invalid);
            }
            for (int i = 0; i < common.size(); ++i) {
                auto missing = flags;
                missing.removeAt(i);
                const bool legacyName = common.at(i) == "LongNames" || common.at(i) == "Raw64";
                check(missing, aes && legacyName ? profile : Cipher::Invalid);
            }
            kdf["N"] = 262144;
            check(flags);
            kdf["N"] = 131072;
        }
    }
    void legacyCompatibility() {
        // Generate a disposable vault with the previous application's
        // default cost and 12-character minimum. Do not upgrade on read.
        QTemporaryDir original;
        QVERIFY(original.isValid());
        Location legacy{original.path(), identity(original.path())};
        QVERIFY(QDir().mkdir(legacy.cipher()));
        QProcess init;
        init.setStandardOutputFile(QProcess::nullDevice());
        init.setStandardErrorFile(QProcess::nullDevice());
        init.start(tools.engine, {"-quiet", "-nosyslog", "-scryptn=16", "-init", "--", legacy.cipher()});
        QVERIFY(init.waitForStarted());
        const QByteArray pass("old fixture!");
        QCOMPARE(pass.size(), 12);
        QCOMPARE(init.write(pass + '\n'), 13);
        init.closeWriteChannel();
        QVERIFY(init.waitForFinished() && init.exitCode() == 0);
        auto config = [&] {
            QFile file(legacy.cipher() + "/gocryptfs.conf");
            if (!file.open(QIODevice::ReadOnly)) return QByteArray();
            return file.readAll();
        };
        const auto before = config();
        QCOMPARE(inspect(legacy), State::Ready);
        QCOMPARE(cipherProfile(legacy.cipher()), Cipher::Aes256Gcm);
        QVERIFY(!before.isEmpty() && !validPassphrase(pass, true));
        QVERIFY(!initialize(tools, legacy, "synthetic test upgrade", Cipher::XChaCha20Poly1305));
        original.setAutoRemove(false);
        runtime.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                original.setAutoRemove(true);
                runtime.setAutoRemove(true);
            }
        });
        QVERIFY(unlock(tools, legacy, pass));
        QVERIFY(lock(tools));
        QVERIFY(config() == before);
    }

    void retryPolicy() {
        QTemporaryDir session;
        QVERIFY(session.isValid());
        const auto dir = session.path();
        const QString key(64, 'a'), other(64, 'b');
        using namespace UnlockLimit;
        QVERIFY(check(dir, key, 100).available);
        QVERIFY(reserve(dir, key, 100));
        QVERIFY(reserve(dir, key, 100));
        QCOMPARE(check(dir, key, 100).failures, 2);
        QVERIFY(reserve(dir, key, 100));
        QCOMPARE(check(dir, key, 100).seconds, 5);
        QVERIFY(!reserve(dir, key, 104));
        QCOMPARE(check(dir, key, 104).seconds, 1);
        QVERIFY(reserve(dir, key, 105));
        QCOMPARE(check(dir, key, 105).seconds, 30);
        QVERIFY(!reserve(dir, key, 134));
        QVERIFY(reserve(dir, key, 135));
        QCOMPARE(check(dir, key, 135).seconds, 900);
        QCOMPARE(check(dir, key, 135).failures, 5);
        QVERIFY(!reserve(dir, key, 1034));
        QVERIFY(reserve(dir, other, 136));
        QCOMPARE(check(dir, key, 1035).failures, 0);
        QVERIFY(reserve(dir, key, 1035));
        clear(dir, key);
        QCOMPARE(check(dir, key, 1035).failures, 0);
        QVERIFY(!reserve(dir, {}, 1035));
        QFile state(session.filePath("prokyon-unlock/" + other));
        QVERIFY(state.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(state.write("incomplete"), 10);
        state.close();
        QVERIFY(!check(dir, other, 140).available);
        QVERIFY(!reserve(dir, other, 140));
    }

    void passphrasePolicy() {
        SecretBuffer bytes;
        QVERIFY(bytes.data());
        QVERIFY(!validPassphrase("fourteen chars", true));
        QVERIFY(validPassphrase("fifteen letters", true));
        QVERIFY(validPassphrase("legacy input", false));
        QVERIFY(!validPassphrase(QByteArray(256, 'a'), false));
        QVERIFY(validPassphrase(QByteArray(255, 'a'), true));
        const auto emoji = QString::fromUcs4(U"🌟").toUtf8();
        QVERIFY(!validPassphrase(emoji.repeated(14), true));
        QVERIFY(validPassphrase(emoji.repeated(15), true));
    }

    void rejectsInvalidLocationAndSecrets() {
        QTemporaryDir root;
        const Location loc{root.path(), identity(root.path())};
        QVERIFY(root.isValid() && loc.current());
        QCOMPARE(inspect(loc), State::Missing);
        const Location stale{root.path(), "0"};
        QVERIFY(!initialize(tools, stale, "a synthetic example"));
        QVERIFY(!initialize(tools, loc, "short"));
        QVERIFY(!initialize(tools, loc, "synthetic data\nmore"));
        QVERIFY(!initialize(tools, loc, QByteArray(50, '\0')));
        QCOMPARE(inspect(loc), State::Missing);
        QTemporaryDir fresh;
        QVERIFY(QFile::link(fresh.path(), loc.cipher()));
        QCOMPARE(inspect(loc), State::Invalid);
        QVERIFY(!initialize(tools, loc, "no overwrite here"));
        QVERIFY(QFile::remove(loc.cipher()));
    }
    void recoverFromTruncatedConfig_data() { profiles(); }
    void recoverFromTruncatedConfig() {
        QFETCH(Cipher, profile);
        QTemporaryDir working, spare, restored;
        QVERIFY(working.isValid() && spare.isValid() && restored.isValid());
        const Location a{working.path(), identity(working.path())};
        const Location b{restored.path(), identity(restored.path())};
        const auto backup = spare.filePath("complete backup");
        const QByteArray pw("temporary recovery test 421");
        const QByteArray data = QByteArray("synthetic recovery data").repeated(465);
        QVERIFY(initialize(tools, a, pw, profile));
        runtime.setAutoRemove(false);
        working.setAutoRemove(false);
        restored.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                working.setAutoRemove(true);
                restored.setAutoRemove(true);
                runtime.setAutoRemove(true);
            }
        });
        QVERIFY(unlock(tools, a, pw));
        const auto mount = view(tools).path;
        QVERIFY(!mount.isEmpty());
        struct statvfs st{};
        QVERIFY(::statvfs(QFile::encodeName(mount), &st) == 0);
        constexpr auto required = ST_NOEXEC | ST_NOSUID | ST_NODEV;
        QVERIFY((st.f_flag & required) == required);
        QFile original(mount + "/fixture.bin");
        QVERIFY(original.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        // Exercise the FUSE file interface at and across common boundaries.
        qint64 offset = 0;
        for (qint64 boundary : {511, 512, 513, 4095, 4096, 4097, 8193, int(data.size())}) {
            QCOMPARE(original.write(data.constData() + offset, boundary - offset), boundary - offset);
            QVERIFY(original.flush());
            offset = boundary;
        }
        original.close();
        QVERIFY(Storage::lock(tools));
        QCOMPARE(copyVault(a.cipher(), backup, a.mountId, identity(spare.path())), CopyResult::Ok);
        // Damage only a disposable third copy, leaving both the original
        // (whose config is normally read-only) and its backup intact.
        QTemporaryDir damaged;
        QVERIFY(damaged.isValid());
        const Location broken{damaged.path(), identity(damaged.path())};
        QCOMPARE(copyVault(backup, broken.cipher()), CopyResult::Ok);
        QFile config(broken.cipher() + "/gocryptfs.conf");
        QVERIFY(config.open(QIODevice::ReadWrite));
        QVERIFY(config.resize(12));
        config.close();
        QCOMPARE(inspect(broken), State::Invalid);
        QVERIFY(!unlock(tools, broken, pw));
        QVERIFY(!initialize(tools, broken, pw));
        QCOMPARE(copyVault(backup, broken.cipher()), CopyResult::Exists);
        QCOMPARE(copyVault(backup, b.cipher(), identity(spare.path()), b.mountId), CopyResult::Ok);
        QCOMPARE(cipherProfile(b.cipher()), profile);
        QVERIFY(unlock(tools, b, pw));
        QFile recovered(view(tools).path + "/fixture.bin");
        QVERIFY(recovered.open(QIODevice::ReadOnly));
        QCOMPARE(recovered.readAll(), data);
        recovered.close();
        QVERIFY(Storage::lock(tools));
    }
    void roundTrip_data() { profiles(); }
    void roundTrip() {
        QFETCH(Cipher, profile);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const Location loc{root.path(), identity(root.path())};
        const QByteArray pw("a local synthetic passphrase");
        QVERIFY(initialize(tools, loc, pw, profile));
        QCOMPARE(inspect(loc), State::Ready);
        QVERIFY(!initialize(tools, loc, pw));
        QCOMPARE(cipherProfile(loc.cipher()), profile);
        QVERIFY(!unlock(tools, loc, "deliberately wrong"));
        QVERIFY(!view(tools).open());
        // A failing test must never recursively clean up a mounted directory.
        runtime.setAutoRemove(false);
        root.setAutoRemove(false);
        const auto cleanup = qScopeGuard([&] {
            if (Storage::lock(tools)) {
                runtime.setAutoRemove(true);
                root.setAutoRemove(true);
            }
        });
        QVERIFY(unlock(tools, loc, pw));
        const auto path = view(tools).path;
        QVERIFY(!path.isEmpty());
        QVERIFY(!unlock(tools, loc, pw));
        const QByteArray data("example file data, for round-trip tests only");
        QFile file(path + "/synthetic.txt");
        QVERIFY(file.open(QIODevice::ReadWrite | QIODevice::NewOnly));
        QCOMPARE(file.write(data), data.size());
        QVERIFY(file.flush());
        QVERIFY(!Storage::lock(tools));
        QVERIFY(view(tools).open());
        file.close();
        QVERIFY(Storage::lock(tools));
        QVERIFY(!view(tools).open());
        QVERIFY(!QFileInfo(path).isWritable());
        const QDir raw(loc.cipher());
        for (const auto &name : raw.entryList(QDir::Files | QDir::Hidden)) {
            QVERIFY(name != "synthetic.txt");
            QFile disk(raw.filePath(name));
            QVERIFY(disk.open(QIODevice::ReadOnly));
            const auto contents = disk.readAll();
            QVERIFY(!contents.contains(data) && !contents.contains(pw));
        }
        QVERIFY(unlock(tools, loc, pw));
        QVERIFY(view(tools).path != path);
        file.setFileName(view(tools).path + "/synthetic.txt");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), data);
        file.close();
        QVERIFY(Storage::lock(tools));
        QCOMPARE(cipherProfile(loc.cipher()), profile);
    }
};

QTEST_GUILESS_MAIN(StorageTests)
#include "storage_tests.moc"
