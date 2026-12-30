// CPU benchmark using the desktop storage and recovery paths on disposable data.
#include "importfile.h"
#include "recoverystore.h"
#include "vaultcatalog.h"
#include "vaultguard.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <cstdio>
#include <random>
#include <stdexcept>

using namespace Storage;

namespace {
void check(bool ok, const char *step) {
    if (!ok) throw std::runtime_error(step);
}

Location location(const QTemporaryDir &dir) {
    check(dir.isValid(), "temporary directory");
    return {dir.path(), identity(dir.path())};
}
}

int main(int argc, char **argv) try {
    QCoreApplication app(argc, argv);
    QTemporaryDir runtime, home, inputs, offline, clean, dest;
    check(runtime.isValid() && inputs.isValid() && clean.isValid(), "setup");
    auto tools = Tools::local();
    tools.runtime = runtime.path();
    runtime.setAutoRemove(false);
    const auto unmount = qScopeGuard([&] {
        if (Storage::lock(tools)) runtime.setAutoRemove(true);
    });
    const auto vault = location(home);
    const QByteArray phrase = "disposable benchmark fixture";
    QByteArray data(16 << 20, Qt::Uninitialized);
    std::mt19937 rng(498);
    for (auto &byte : data) byte = char(rng() & 255);
    const auto path = inputs.filePath("sample.bin");
    QFile input(path);
    check(input.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
          input.write(data) == data.size() && input.flush(), "write fixture");
    input.close();

    QJsonObject times;
    auto measure = [&](const char *step, auto action) {
        QElapsedTimer clock;
        clock.start();
        check(action(), step);
        times[step] = clock.nsecsElapsed();
    };
    measure("create", [&] { return initialize(tools, vault, phrase); });
    measure("unlock", [&] { return unlock(tools, vault, phrase); });
    const auto mount = view(tools).path;
    measure("verified_import", [&] {
        return importFile(path, mount, identity(mount)) == ImportResult::Ok;
    });
    measure("lock", [&] { return Storage::lock(tools); });

    RecoveryStore repo(home.path()), reader(clean.path());
    const auto key = VaultCatalog::keyFor(vault);
    const auto unguard = qScopeGuard([&] {
        for (const auto &v : repo.history(key)) (void)VaultGuard::allowWrites(v.path);
        (void)VaultGuard::allowWrites(vault.cipher());
    });
    check(VaultGuard::protect(vault.cipher()), "protect");
    RecoveryStore::Policy policy;
    policy.automatic = policy.guard = true;
    for (const bool nine : {false, true}) {
        const auto credential = nine ? repo.makeKit(location(offline), policy.recipient)
                                     : repo.exportVerification(location(offline));
        check(!credential.isEmpty() && repo.configure(vault, key, policy), "configure");
        measure(nine ? "ninefold_save" : "standard_save", [&] {
            return repo.save(vault, key, policy, {}, true) == RecoveryStore::Result::Saved;
        });
        const auto versions = repo.history(key);
        check(versions.size() == (nine ? 2 : 1), "snapshot count");
        const auto &v = versions.first();
        check(v.recipient == policy.recipient && VaultGuard::isProtected(v.path), "snapshot format");
        QString restored;
        measure(nine ? "ninefold_restore" : "standard_restore", [&] {
            return reader.recover(v.path, credential, location(dest), restored, v.id, nullptr, v.verifiedBy)
                   == RecoveryStore::Result::Saved;
        });
        check(unlock(tools, {restored, identity(restored)}, phrase), "restore unlock");
        QFile file(view(tools).path + "/sample.bin");
        check(file.open(QIODevice::ReadOnly) && file.readAll() == data, "byte comparison");
        file.close();
        check(Storage::lock(tools), "restore lock");
    }
    std::puts(QJsonDocument(times).toJson(QJsonDocument::Compact).constData());
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "Vault benchmark failed at %s\n", error.what());
    return 1;
}
