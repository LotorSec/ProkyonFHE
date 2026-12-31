#include "backend.h"
#include "backupdevice.h"
#include "recoverystore.h"
#include "vaultcatalog.h"
#include "vaultguard.h"
#include "snapshot.h"
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <sys/stat.h>
#include <unistd.h>

using namespace Storage;
using Result = RecoveryStore::Result;
namespace {
Location location(const QTemporaryDir &dir) { return {dir.path(), identity(dir.path())}; }
Location pinnedFolder(const QString &path) {
    struct stat info{};
    if (::lstat(QFile::encodeName(path),&info) || !S_ISDIR(info.st_mode)) return {};
    return {path,identity(path),info.st_ino,info.st_dev};
}
bool put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly|QIODevice::Truncate) && file.write(bytes) == bytes.size();
}
QByteArray read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
}
class RecoveryTests : public QObject {
    Q_OBJECT
    QTemporaryDir runtime, home, offline, destination;
    const Tools tools{qEnvironmentVariable("ENGINE"), qEnvironmentVariable("WORKER"), runtime.path()};
    const Location vault = location(home);
    const QByteArray pass = "just temporary input for recovery";
    RecoveryStore repo{home.path()};
    QString key;

private slots:
    void initTestCase() {
        QVERIFY(runtime.isValid() && home.isValid() && offline.isValid() && destination.isValid());
        QVERIFY(initialize(tools, vault, pass));
        QVERIFY(unlock(tools, vault, pass));
        QVERIFY(put(view(tools).path + "/Draft", "revision one"));
        QVERIFY(lock(tools));
        key = VaultCatalog::keyFor(vault);
        QCOMPARE(key.size(), 64);
    }
    void signingIdentityPerStore() {
        QTemporaryDir first, second, exports;
        QVERIFY(first.isValid() && second.isValid() && exports.isValid());
        const auto folder = location(exports);
        QList<QByteArray> identities;
        for (const auto &profile : {first.path(), second.path()}) {
            const RecoveryStore store(profile);
            const auto file = store.exportVerification(folder);
            QVERIFY(!file.isEmpty());
            const auto identity = read(file);
            QCOMPARE(identity.size(), 40);
            QVERIFY(identity.startsWith("PRKYPUB1"));
            identities.append(identity);

            struct stat st{};
            QVERIFY(!::lstat(QFile::encodeName(store.root() + "/signing-key"), &st));
            QVERIFY(S_ISREG(st.st_mode));
            QCOMPARE(st.st_uid, ::getuid());
            QCOMPARE(st.st_mode & 0777, 0400u);
            QCOMPARE(st.st_size, 64);

            const RecoveryStore reopened(profile);
            const auto again = reopened.exportVerification(folder);
            QVERIFY(!again.isEmpty());
            QCOMPARE(read(again), identity);
        }
        QVERIFY(identities.first() != identities.last());

        // A damaged key must remain in place even on a create-if-missing request.
        const RecoveryStore store(first.path());
        const auto path = store.root() + "/signing-key";
        const QByteArray invalid("incomplete");
        QVERIFY(!::chmod(QFile::encodeName(path), 0600));
        QVERIFY(put(path, invalid));
        QVERIFY(!::chmod(QFile::encodeName(path), 0400));
        QVERIFY(store.exportVerification(folder).isEmpty());
        QCOMPARE(QFileInfo(path).size(), invalid.size());
        QCOMPARE(read(path), invalid);
    }
    void guardLifecycle() {
        QVERIFY(VaultGuard::protect(vault.cipher()));
        QVERIFY(!unlock(tools, vault, "incorrect synthetic input", true));
        QVERIFY(!view(tools).open() && VaultGuard::isProtected(vault.cipher()));
        QVERIFY(unlock(tools, vault, pass, true));
        QCOMPARE(read(view(tools).path + "/Draft"), QByteArray("revision one"));
        QVERIFY(put(view(tools).path + "/Another", "saved after protected unlock"));
        QVERIFY(lock(tools));
    }
    void encryptedHistoryAndPortableRestore() {
        RecoveryStore::Policy policy;
        policy.guard = policy.automatic = true;
        QVERIFY(repo.configure(vault, key, policy));
        QVERIFY(repo.policy(vault,key).guard);
        QVERIFY(VaultGuard::protect(vault.cipher()));
        QCOMPARE(repo.save(vault,key,policy,{},false), Result::Saved);
        QCOMPARE(repo.save(vault,key,policy,{},false), Result::Current);
        const auto versions = repo.history(key);
        QCOMPARE(versions.size(), 1);
        const auto v = versions.first();
        QVERIFY(VaultGuard::isProtected(v.path));
        QVERIFY(!v.display()["when"].toString().isEmpty());
        QVERIFY(unlock(tools,vault,pass,true));
        QVERIFY(put(view(tools).path+"/Draft","revision two"));
        QVERIFY(lock(tools));
        QVERIFY(VaultGuard::protect(vault.cipher()));
        QCOMPARE(repo.save(vault,key,policy,{},false), Result::Saved);
        QCOMPARE(repo.history(key).size(), 2);
        QString out;
        QCOMPARE(repo.recover(v.path,{},location(destination),out,v.id), Result::Saved);
        QVERIFY(unlock(tools, {out, identity(out)}, pass));
        QCOMPARE(read(view(tools).path+"/Draft"), QByteArray("revision one"));
        QVERIFY(lock(tools));
        const Location fork{out,identity(out)};
        QCOMPARE(repo.save(fork,key,policy,{},false),Result::Saved);
        QCOMPARE(repo.save(vault,key,policy,{},false),Result::Current);
        QCOMPARE(repo.save(fork,key,policy,{},false),Result::Current);
        QTemporaryDir replacement;
        RecoveryStore other(replacement.path());
        const auto publicFile = repo.exportVerification(location(offline));
        QVERIFY(!publicFile.isEmpty());
        QCOMPARE(other.recover(v.path,publicFile,location(destination),out),Result::Saved);
        QCOMPARE(vaultFingerprint(out+"/.prokyon-vault",identity(out)),v.hash);
        QCOMPARE(repo.recover(v.path,{},location(destination),out,v.id+"other"), Result::Damaged);
        QVERIFY(out.isEmpty());
        QVERIFY(VaultGuard::allowWrites(v.path));
        QVERIFY(put(v.path+"/data/gocryptfs.diriv",QByteArray(16,'x')));
        QCOMPARE(repo.recover(v.path,{},location(destination),out,v.id), Result::Damaged);
        QVERIFY(out.isEmpty());
        const auto keyFile = repo.makeKit(location(offline),policy.recipient);
        QVERIFY(!keyFile.isEmpty());
        QCOMPARE(policy.recipient.size(),32);
        QVERIFY(repo.configure(vault,key,policy));
        QCOMPARE(repo.save(vault,key,policy,{},false), Result::Saved);
        const auto nine = repo.history(key).first();
        QVERIFY(!nine.receipt.isEmpty());
        QVERIFY(VaultGuard::isProtected(nine.path));
        QCOMPARE(repo.save(vault,key,policy,{},false),Result::Current);
        QCOMPARE(other.recover(nine.path,publicFile,location(destination),out),Result::Key);
        QVERIFY(repo.recover(nine.path,{},location(destination),out,nine.id) == Result::Key);
        QByteArray unused;
        const auto otherKey = other.makeKit(location(replacement),unused);
        QVERIFY(!otherKey.isEmpty());
        QVERIFY(other.recover(nine.path,otherKey,location(destination),out) != Result::Saved);
        if (::geteuid() != 0) {
            for (int i=1; i<=5; ++i) {
                const auto path = nine.path + "/data/store-" + QString::number(i);
                QVERIFY(!::chmod(QFile::encodeName(path), 0000));
                const auto result = other.recover(nine.path,keyFile,location(destination),out);
                if (i <= 4) {
                    QCOMPARE(result,Result::Saved);
                    QCOMPARE(vaultFingerprint(out+"/.prokyon-vault",identity(out)),nine.hash);
                } else {
                    QCOMPARE(result,Result::Damaged);
                    QVERIFY(out.isEmpty());
                }
            }
            for (int i=1; i<=5; ++i)
                QVERIFY(!::chmod(QFile::encodeName(nine.path+"/data/store-"+QString::number(i)),0400));
        }
        QVERIFY(VaultGuard::allowWrites(nine.path));
        // Same length, same permissions. The signed digest must notice the change.
        auto first = read(nine.path+"/data/store-1");
        QVERIFY(!first.isEmpty());
        first[0] ^= 1;
        QVERIFY(put(nine.path+"/data/store-1", first));
        QVERIFY(VaultGuard::protect(nine.path));
        QCOMPARE(repo.save(vault,key,policy,{},false),Result::Saved);
        QCOMPARE(repo.save(vault,key,policy,{},false),Result::Current);
        QCOMPARE(other.recover(nine.path,keyFile,location(destination),out),Result::Saved);
        QVERIFY(VaultGuard::allowWrites(nine.path));
        for (int n=1; n<=4; ++n) {
            QVERIFY(QFile::remove(nine.path+"/data/store-"+QString::number(n)));
            QVERIFY(QFile::remove(nine.path+"/record-"+QString::number(n)));
        }
        QCOMPARE(other.recover(nine.path,keyFile,location(destination),out), Result::Saved);
        QVERIFY(unlock(tools, {out,identity(out)}, pass));
        QCOMPARE(read(view(tools).path + "/Draft"),QByteArray("revision two"));
        QCOMPARE(read(view(tools).path + "/Another"),QByteArray("saved after protected unlock"));
        QVERIFY(lock(tools));
        QVERIFY(QFile::remove(nine.path+"/data/store-5"));
        QCOMPARE(other.recover(nine.path,keyFile,location(destination),out), Result::Damaged);
        QVERIFY(out.isEmpty());
        QVERIFY(VaultGuard::isProtected(vault.cipher()));
        QVERIFY(unlock(tools,vault,pass,true));
        QCOMPARE(read(view(tools).path + "/Draft"),QByteArray("revision two"));
        QVERIFY(lock(tools));
    }

    void renamedFolder() {
        QTemporaryDir profile, base, kit;
        QVERIFY(profile.isValid() && base.isValid() && kit.isValid());
        const QString before = base.filePath("Before"), after = base.filePath("After");
        QVERIFY(QDir().mkdir(before));
        const Location original{before, identity(before)};
        QVERIFY(initialize(tools,original,pass));
        const auto id = VaultCatalog::keyFor(original);
        RecoveryStore store(profile.path());
        RecoveryStore::Policy policy;
        policy.automatic = policy.guard = true;
        QVERIFY(!store.makeKit(location(kit),policy.recipient).isEmpty());
        QVERIFY(store.configure(original,id,policy));
        QVERIFY(VaultCatalog(profile.path()).rememberFolder(before,id));
        QVERIFY(QDir().rename(before,after));
        const auto cleanup = qScopeGuard([&] {
            (void)Storage::lock(tools);
            (void)VaultGuard::allowWrites(after+"/.prokyon-vault");
            for (const auto &v : store.history(id)) (void)VaultGuard::allowWrites(v.path);
        });
        Backend app(tools,profile.path());
        QVERIFY(app.selectFolder(after));
        auto *p = app.protection();
        QVERIFY(!p->automatic() && !p->enabled() && !p->ninefold());
        QCOMPARE(p->property("previousLocations").toStringList(),QStringList{before});
        QVERIFY(QMetaObject::invokeMethod(p,"reconnect",Q_ARG(QString,before)));
        QTRY_VERIFY(!app.busy() && p->automatic() && p->enabled() && p->ninefold() && p->guarded());
        QCOMPARE(store.policy({after,identity(after)},id).recipient,policy.recipient);
        QVERIFY(!store.policy(original,id).automatic);
        QCOMPARE(store.history(id).size(),1);
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse() && !p->failed());
        QVERIFY(put(view(tools).path+"/After move","works"));
        app.lock();
        QTRY_VERIFY(!app.busy() && p->guarded() && store.history(id).size()==2);
    }

    void separateCopyKeepsOldPlan() {
        QTemporaryDir profile, base;
        QVERIFY(profile.isValid() && base.isValid());
        const auto before = base.filePath("Source"), after = base.filePath("Copy");
        QVERIFY(QDir().mkdir(before));
        const Location original{before, identity(before)};
        QVERIFY(initialize(tools,original,pass));
        const auto id = VaultCatalog::keyFor(original);
        RecoveryStore store(profile.path());
        RecoveryStore::Policy plan;
        plan.automatic = true;
        QVERIFY(store.configure(original,id,plan));
        QVERIFY(VaultCatalog(profile.path()).rememberFolder(before,id));
        QVERIFY(QDir().rename(before,after));
        {
            Backend app(tools,profile.path());
            QVERIFY(app.selectFolder(after));
            auto *p = app.protection();
            QCOMPARE(p->previousLocations(),QStringList{before});
            p->keepSeparate();
            QVERIFY(!p->failed() && p->previousLocations().isEmpty() && !p->automatic());
        }
        Backend restart(tools,profile.path());
        QVERIFY(restart.selectFolder(after));
        QVERIFY(restart.protection()->previousLocations().isEmpty());
        QVERIFY(!restart.protection()->automatic());
        QVERIFY(store.policy(original,id).automatic);
        QVERIFY(store.policy({after,identity(after)},id).configured);
    }

    void portableRecoveryCheck() {
        QTemporaryDir profile, keys, out;
        QVERIFY(profile.isValid() && keys.isValid() && out.isValid());
        const auto source = location(profile);
        QVERIFY(initialize(tools,source,pass));
        const auto id = VaultCatalog::keyFor(source);
        RecoveryStore store(profile.path());
        const auto cleanup = qScopeGuard([&] {
            (void)Storage::lock(tools);
            for (const auto &v : store.history(id)) (void)VaultGuard::allowWrites(v.path);
        });
        QVERIFY(unlock(tools,source,pass));
        QVERIFY(put(view(tools).path+"/Document","portable contents"));
        QVERIFY(lock(tools));
        QCOMPARE(store.save(source,id,{},{},false),Result::Saved);
        const auto keyFile = store.exportVerification(location(keys));
        QVERIFY(!keyFile.isEmpty());
        const auto version = store.history(id).first();
        Backend app(tools,profile.path());
        auto *p = app.protection();
        QVERIFY(!p->checkRecovery("absent"));
        // Feed the picker selections directly. All attempts use the real worker
        // and a new profile with no locally saved verification key.
        const auto check = [&](const QByteArray &signer, const QString &credential) {
            p->m_drill = version;
            p->m_drill.verifiedBy = signer;
            p->m_expected = version.id;
            p->m_package = version.path;
            p->m_kit = credential;
            p->m_pick = Protection::Destination;
            p->picked(out.path());
            QTRY_VERIFY(!app.busy());
        };
        check(version.verifiedBy,{});
        QVERIFY(p->failed() && p->checkedVersion().isEmpty() && p->restored().isEmpty());
        check(QByteArray(32,'x'),keyFile);
        QVERIFY(p->failed() && p->checkedVersion().isEmpty() && p->restored().isEmpty());
        QVERIFY(QDir(out.path()).isEmpty());
        check(version.verifiedBy,keyFile);
        QVERIFY(!p->failed());
        QCOMPARE(p->checkedVersion(),version.id);
        const auto when = p->checkedAt();
        QVERIFY(!when.isEmpty() && !p->checkedUnlock() && !p->checkedDocument());
        // The original even has the same catalog key and encrypted bytes.
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        p->documentVerified(pinnedFolder(view(tools).path));
        QVERIFY(!p->checkedUnlock() && !p->checkedDocument() && !p->checkingRestore());
        app.lock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
        QVERIFY(p->openRestored());
        QCOMPARE(p->checkedVersion(),version.id);
        QCOMPARE(p->checkedAt(),when);
        QVERIFY(!p->checkedUnlock() && !p->checkedDocument());
        // Seeing a view mounted by another session is not an app unlock.
        QVERIFY(unlock(tools,app.m_selected,pass));
        app.refresh();
        QVERIFY(app.mounted() && !app.canBrowse() && !p->checkingRestore() && !p->checkedUnlock());
        QVERIFY(lock(tools));
        app.refresh();
        app.submit(false,"incorrect test passphrase",{});
        QTRY_VERIFY(!app.busy() && app.failed());
        QVERIFY(!p->checkedUnlock() && !p->checkingRestore());
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse() && p->checkedUnlock());
        QCOMPARE(read(view(tools).path+"/Document"),QByteArray("portable contents"));
        p->documentVerified(pinnedFolder(keys.path()));
        QVERIFY(!p->checkingRestore() && !p->checkedDocument());
        const auto previous = pinnedFolder(view(tools).path);
        app.lock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
        p->documentVerified(previous);
        QVERIFY(p->checkedUnlock() && !p->checkingRestore() && !p->checkedDocument());
        app.select({});
        QVERIFY(p->checkedVersion().isEmpty() && p->checkedAt().isEmpty() && !p->checkedUnlock());

        // Replace the restored root with another copy of the same signed
        // backup. Reopening by path or trusting just the key would accept it.
        check(version.verifiedBy,keyFile);
        const auto path = p->restored();
        QVERIFY(QDir().rename(path,path + "-moved"));
        QString replacement;
        QCOMPARE(store.recover(version.path,keyFile,location(out),replacement),Result::Saved);
        QVERIFY(QDir().rename(replacement,path));
        QVERIFY(!p->openRestored() && p->checkedVersion().isEmpty());
        QVERIFY(app.m_selected.root == source.root);
        check(version.verifiedBy,keyFile);
        QVERIFY(!p->checkRecovery("absent"));
        QVERIFY(p->checkedVersion().isEmpty() && p->restored().isEmpty());
        p->m_drill = version;
        p->m_pick = Protection::Secret;
        p->cancelPicker();
        QVERIFY(!p->busy() && p->note().contains("cancelled"));
    }

    void fivePieceDocumentCheck() {
        if (!IndividualFile::portableAvailable()) QSKIP("Post-quantum file runtime unavailable");
        using FileResult = IndividualFile::Result;
        QTemporaryDir profile, keys, kit, out;
        QVERIFY(profile.isValid() && keys.isValid() && kit.isValid() && out.isValid());
        const auto source = location(profile);
        QVERIFY(initialize(tools,source,pass));
        const auto id = VaultCatalog::keyFor(source);
        RecoveryStore store(profile.path());
        const auto cleanup = qScopeGuard([&] {
            (void)Storage::lock(tools);
            for (const auto &v : store.history(id)) (void)VaultGuard::allowWrites(v.path);
        });
        const QByteArray owner = "synthetic owner credential", recovery = "separate recovery credential";
        const QString note = "Disposable test document";
        QVERIFY(unlock(tools,source,pass));
        QVERIFY(QDir(view(tools).path).mkdir("Nested"));
        IndividualFile::PortableFile draft;
        draft.vaultFolder = pinnedFolder(view(tools).path + "/Nested");
        draft.keyFolder = Backend::folderAt(keys.path(),runtime.path());
        draft.keyPath = keys.filePath("Note.txt.pqkey");
        QVERIFY(draft.setDocument("Note.txt","txt",note));
        QCOMPARE(IndividualFile::processPortable(draft,owner,recovery,nullptr), FileResult::Ok);
        QVERIFY(lock(tools));

        RecoveryStore::Policy policy;
        const auto privateKey = store.makeKit(location(kit),policy.recipient);
        QVERIFY(!privateKey.isEmpty());
        QCOMPARE(store.save(source,id,policy,{},false),Result::Saved);
        const auto version = store.history(id).first();
        QVERIFY(VaultGuard::allowWrites(version.path));
        for (int n = 1; n <= 4; ++n) {
            QVERIFY(QFile::remove(version.path + "/data/store-" + QString::number(n)));
            QVERIFY(QFile::remove(version.path + "/record-" + QString::number(n)));
        }
        Backend app(tools,profile.path());
        auto *p = app.protection();
        p->m_drill = version;
        p->m_expected = version.id;
        p->m_package = version.path;
        p->m_kit = privateKey;
        p->m_pick = Protection::Destination;
        p->picked(out.path());
        QTRY_VERIFY(!app.busy() && !p->restored().isEmpty());
        QVERIFY(p->openRestored());
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse() && p->checkedUnlock());
        QCOMPARE(p->checkedVersion(),version.id);
        QVERIFY(!p->checkedDocument());

        IndividualFile::PortableFile file;
        file.sourceInVault = true;
        file.vaultFolder = pinnedFolder(view(tools).path + "/Nested");
        file.source = file.vaultFolder.root + "/Note.txt.pqk";
        QVERIFY(IndividualFile::identifyVault(file.source,file.vaultFolder.mountId,file.token));
        file.keyFolder = draft.keyFolder;
        const auto check = [&](const QString &keyPath, const QByteArray &password, bool success) {
            p->documentCheckStarted();
            file.keyPath = keyPath;
            file.keyToken.clear();
            (void)IndividualFile::identify(keyPath,file.keyToken);
            IndividualFile::Snapshot snapshot;
            const auto result = IndividualFile::readPrivate({},file,password,true,nullptr,nullptr,snapshot);
            QCOMPARE(snapshot.fd,-1);
            QCOMPARE(result == FileResult::Ok, success);
            if (result == FileResult::Ok) p->documentVerified(file.vaultFolder);
        };
        // A renamed owner key must never earn the independent recovery result.
        const auto renamed = keys.filePath("Owner.recovery.pqkey");
        QVERIFY(QFile::rename(draft.keyPath,renamed));
        check(renamed,owner,false);
        check(draft.recoveryPath(),owner,false);
        QVERIFY(!p->checkedDocument() && !p->checkingRestore());
        check(draft.recoveryPath(),recovery,true);
        QTRY_VERIFY(p->checkedDocument());
        QVERIFY(p->checkedUnlock() && p->checkedVersion() == version.id);
        QCOMPARE(QDir(file.vaultFolder.root).entryList(QDir::Files | QDir::Hidden),QStringList{"Note.txt.pqk"});
        // Independently compare the recovered bytes without publishing a file.
        IndividualFile::Snapshot memory;
        QCOMPARE(IndividualFile::readPrivate({},file,recovery,false,nullptr,nullptr,memory),FileResult::Ok);
        QFile plaintext;
        QVERIFY(plaintext.open(memory.fd,QIODevice::ReadOnly));
        QCOMPARE(plaintext.readAll(),note.toUtf8());
        plaintext.close();

        QVERIFY(QFile::rename(draft.recoveryPath(),keys.filePath("Offline")));
        check(draft.recoveryPath(),recovery,false);
        QVERIFY(p->checkedUnlock() && !p->checkedDocument() && !p->checkingRestore());
        QVERIFY(QFile::rename(keys.filePath("Offline"),draft.recoveryPath()));
        check(draft.recoveryPath(),recovery,true);
        // A second selection invalidates a still-pending success.
        p->documentCheckStarted();
        QVERIFY(!p->checkedDocument() && !p->checkingRestore());
        const auto copy = file.vaultFolder.root + "/Added.pqk";
        QVERIFY(put(copy,read(file.source)));
        file.source = copy;
        QVERIFY(IndividualFile::identifyVault(copy,file.vaultFolder.mountId,file.token));
        check(draft.recoveryPath(),recovery,true);
        QTRY_VERIFY(p->failed() && !p->checkingRestore());
        QVERIFY(p->checkedVersion().isEmpty() && !p->checkedDocument() && !p->checkedUnlock());
        app.lock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
    }

    void scheduledGuardAndRestore() {
        // Source and backup must use different real mounts. On many Linux
        // installations the checkout and the default temp path share one.
        const auto build = QDir::currentPath();
        const auto temp = QDir::tempPath();
        const auto sourceDir = identity(build) == identity(temp) ? QString("/dev/shm") : temp;
        QVERIFY2(!identity(sourceDir).isEmpty() && identity(build) != identity(sourceDir),
                 "This fixture needs a separate writable mount for the vault (e.g. /dev/shm).");
        // Keep the private recovery kit off the enrolled backup volume.
        QTemporaryDir place{sourceDir + "/Prokyon-source-XXXXXX"},
            kit{sourceDir + "/Prokyon-kit-XXXXXX"}, out{sourceDir + "/Prokyon-restore-XXXXXX"},
            target{build + "/Automatic-drive-XXXXXX"}, meta;
        QVERIFY(place.isValid() && kit.isValid() && out.isValid() && target.isValid() && meta.isValid());
        const Location source = location(place), drive = location(target);
        QVERIFY(initialize(tools,source,pass));
        const auto id = VaultCatalog::keyFor(source);
        RecoveryStore store(place.path());
        const auto clean = qScopeGuard([&] {
            (void)Storage::lock(tools);
            for (const auto &version : store.history(id)) (void)VaultGuard::allowWrites(version.path);
            for (const auto &version : store.history(id,drive)) (void)VaultGuard::allowWrites(version.path);
            (void)VaultGuard::allowWrites(source.cipher());
        });
        Backend app(tools, place.path());
        auto *p = app.protection();
        QVERIFY(app.exists() && !p->enabled() && !p->automatic());
        // A failed setup must not persist an unusable policy.
        const auto marker = source.cipher() + "/Unsupported";
        QVERIFY(QFile::link(source.cipher() + "/gocryptfs.conf",marker));
        p->setGuard(true);
        QTRY_VERIFY(!app.busy() && p->failed());
        QVERIFY(!p->enabled() && !store.policy(source,id).guard);
        QVERIFY(QFile::remove(marker));
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        app.autoLock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
        p->setGuard(true);
        QTRY_VERIFY(!app.busy() && p->guarded());
        p->setGuard(false);
        QVERIFY(p->enabled());
        p->setAutomatic(true);
        QTRY_VERIFY(!app.busy() && p->history().size()==1);
        QVERIFY(p->automatic() && !p->failed());
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        QVERIFY(!p->guarded());
        const auto doc = view(tools).path + "/Private.txt";
        QVERIFY(put(doc,"version one"));
        QVERIFY(!p->snapshot());
        QFile open(doc);
        QVERIFY(open.open(QIODevice::ReadOnly));
        app.autoLock();
        QTRY_VERIFY(!app.busy() && app.failed() && app.mounted());
        QVERIFY(!p->guarded());
        QCOMPARE(store.history(id).size(),1);
        open.close();
        app.autoLock();
        QTRY_VERIFY(!app.busy() && p->guarded() && p->history().size()==2);
        p->schedule();
        QTRY_VERIFY(!p->m_due && !app.busy());
        QCOMPARE(store.history(id).size(),2);
        QVERIFY(VaultGuard::isProtected(source.cipher()));

        // Simulate an explicitly approved removable filesystem with the test
        // mount table. The actual filesystem is different from the source.
        const auto table = meta.filePath("mountinfo");
        const auto sys = meta.filePath("sys");
        const auto usb = sys + "/devices/test/usb4/storage";
        QVERIFY(QDir().mkpath(usb) && QDir().mkpath(sys+"/dev/block"));
        QVERIFY(QFile::link(usb,sys+"/dev/block/8:1"));
        auto &vol = app.m_volumes;
        vol.m_mountInfo = table;
        vol.m_sysRoot = sys;
        vol.m_inspect = [drive](const QString &path, quint64, bool *) {
            return path == drive.root ? drive.mountId : QString{};
        };
        const auto row = "82 81 8:1 / " + drive.root.toUtf8() + " rw - ext4 /dev/sdz1 rw\n";
        QVERIFY(put(table,row));
        app.refresh();
        QCOMPARE(app.drives().size(),1);
        QTRY_VERIFY(!p->m_due && !app.busy());
        QVERIFY(!QFileInfo::exists(BackupDevice::folder(drive)));
        p->enroll(drive.mountId);
        QTRY_VERIFY(!app.busy() && p->enrolled());
        QVERIFY(!p->failed());
        QCOMPARE(store.history(id,drive).size(),1);
        QVERIFY(put(table,{}));
        app.refresh();
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        QVERIFY(put(view(tools).path+"/Private.txt","version two"));
        // Simulate gocryptfs itself unmounting after inactivity.
        QVERIFY(Storage::lock(tools));
        app.refresh();
        QTRY_VERIFY(!app.busy() && p->guarded());
        QCOMPARE(store.history(id).size(),3);
        QCOMPARE(store.history(id,drive).size(),1);
        QVERIFY(p->externalStatus().contains("Waiting for the approved drive"));
        QVERIFY(put(table,row));
        app.refresh();
        QTRY_VERIFY(!p->m_due && !app.busy() && store.history(id,drive).size()==2);
        QVERIFY(!p->failed());
        QVERIFY(p->externalStatus().contains("Last verified this session"));
        QVERIFY(!p->externalStatus().contains("Waiting for the approved drive"));
        p->schedule();
        QTRY_VERIFY(!p->m_due && !app.busy());
        QCOMPARE(store.history(id,drive).size(),2);

        // Simulate desktop folder picker choices. Existing versions remain
        // recoverable when the user changes the format for future snapshots.
        p->m_pick = Protection::Kit;
        p->picked(kit.path());
        QTRY_VERIFY(!app.busy() && p->ninefold() && !p->listing());
        QVERIFY(!p->failed());
        QCOMPARE(store.history(id).size(),4);
        QCOMPARE(store.history(id,drive).size(),3);
        const auto keyNames = QDir(kit.path()).entryList({"*.prokyon-key"},QDir::Files);
        QCOMPARE(keyNames.size(),1);
        const auto version = store.history(id,drive).first();
        p->m_drill = version;
        p->m_expected = version.id;
        p->m_package = version.path;
        p->m_kit = kit.filePath(keyNames.first());
        p->m_pick = Protection::Destination;
        p->picked(out.path());
        QTRY_VERIFY(!app.busy() && !p->restored().isEmpty());
        QCOMPARE(p->checkedVersion(),version.id);
        const auto restored = p->restored();
        const auto restoredNote = p->note();
        p->schedule();
        QTRY_VERIFY(!p->m_due && !app.busy());
        QCOMPARE(p->restored(),restored);
        QCOMPARE(p->note(), restoredNote);
        QVERIFY(p->openRestored());
        QVERIFY(app.folderVault() && app.folderRoot()==restored);
        QCOMPARE(p->checkedVersion(),version.id);
        QVERIFY(!p->checkedUnlock() && !p->checkedDocument());
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse() && p->checkedUnlock());
        QVERIFY(!p->checkedDocument());
        QCOMPARE(read(view(tools).path+"/Private.txt"),QByteArray("version two"));
        app.autoLock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
        app.select({});
        QVERIFY(p->checkedVersion().isEmpty() && !p->checkedUnlock() && !p->checkedDocument());
        QVERIFY(p->enabled() && p->ninefold());
        p->forgetDrive();
        p->standard();
        QVERIFY(!p->enrolled() && !p->ninefold());
        QCOMPARE(store.history(id,drive).size(),3);
        // Idle unmount while the desktop is occupied. An immediate quit
        // must drain the queued protection job before releasing the window.
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        app.m_action = Backend::Sample;
        QVERIFY(Storage::lock(tools));
        app.refresh();
        QVERIFY(p->m_pendingLock);
        app.m_action = Backend::None;
        QSignalSpy closed(&app, &Backend::closeReady);
        QVERIFY(!app.requestClose());
        QTRY_COMPARE(closed.size(),1);
        QVERIFY(!p->m_pendingLock && p->guarded() && VaultGuard::isProtected(source.cipher()));
        p->setAutomatic(false);
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        p->setGuard(false);
        QVERIFY(!p->enabled());
        app.autoLock();
        QTRY_VERIFY(!app.busy() && !app.mounted());
    }
    void unreadableSettingsStillAllowRecovery() {
        QTemporaryDir where;
        const auto loc = location(where);
        QVERIFY(initialize(tools,loc,pass));
        RecoveryStore store(where.path());
        const auto clean = qScopeGuard([&] {
            (void)Storage::lock(tools);
            (void)VaultGuard::allowWrites(loc.cipher());
        });
        RecoveryStore::Policy policy;
        policy.guard = true;
        const auto id = VaultCatalog::keyFor(loc);
        QVERIFY(VaultGuard::protect(loc.cipher()) && store.configure(loc,id,policy));
        QDir data(store.root());
        const auto names = data.entryList({"policy-*"},QDir::Files);
        QCOMPARE(names.size(), 1);
        const auto file = data.filePath(names.first());
        QVERIFY(::chmod(QFile::encodeName(file),0600)==0);
        QVERIFY(put(file,R"({"guard":true,"auto":true})"));
        QVERIFY(!store.policy(loc,id).valid && !store.policy(loc,id).enabled());
        Backend app(tools,where.path());
        QVERIFY(app.ready() && app.protection()->failed());
        QVERIFY(!app.protection()->snapshot());
        app.submit(false,QString::fromUtf8(pass),{});
        QTRY_VERIFY(app.canBrowse());
        QVERIFY(app.protection()->failed());
        QVERIFY(VaultGuard::isProtected(loc.cipher()));
        app.autoLock();
        QTRY_VERIFY(!app.mounted() && !app.busy());
        QVERIFY(store.history(id).isEmpty());
    }

    void cleanupTestCase() {
        (void)Storage::lock(tools);
        for (const auto &v : repo.history(key)) (void)VaultGuard::allowWrites(v.path);
        (void)VaultGuard::allowWrites(vault.cipher());
    }
};
QTEST_GUILESS_MAIN(RecoveryTests)
#include "recovery_tests.moc"
