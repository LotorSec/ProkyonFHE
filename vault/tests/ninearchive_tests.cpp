// All inputs are synthetic. The writer child receives only a public key.
#include "ninearchive.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <sodium.h>

#include <array>
#include <bitset>
#include <future>
#include <iostream>
#include <poll.h>
#include <stdexcept>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using NineArchive::Error;
using Stores = std::array<QByteArray, 9>;

void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

QByteArray randomData(qsizetype length) {
    QByteArray bytes(length, Qt::Uninitialized);
    randombytes_buf(bytes.data(), length);
    return bytes;
}

struct Keys {
    QByteArray pk = QByteArray(crypto_box_PUBLICKEYBYTES, 0);
    QByteArray sk = QByteArray(crypto_box_SECRETKEYBYTES, 0);
    Keys() {
        check(!crypto_box_keypair(reinterpret_cast<unsigned char *>(pk.data()),
                                  reinterpret_cast<unsigned char *>(sk.data())), "keypair");
    }
    ~Keys() { sodium_memzero(sk.data(), sk.size()); }
};

void put(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    check(file.open(QIODevice::NewOnly | QIODevice::WriteOnly) &&
          file.write(bytes) == bytes.size() && file.flush(), "create synthetic input");
}

QByteArray get(const QString &path) {
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), "open fixture");
    return file.readAll();
}

QString path(const QString &dir, size_t i) {
    return dir + "/store-" + QString::number(i + 1);
}

void fixture(const QString &root) {
    check(QDir(root).mkpath("A/empty") && QDir(root).mkpath(".hidden/sub"), "empty directories");
    put(root + "/gocryptfs.conf", R"({"Creator":"test","EncryptedKey":"synthetic"})");
    put(root + "/gocryptfs.diriv", randomData(16));
    put(root + "/A/gocryptfs.diriv", randomData(16));
    put(root + "/A/z-empty", {});
    put(root + "/.hidden/sub/a 界", randomData(311));
    put(root + "/A/" + QString(255, 'x'), randomData(2 * 299008 + 18137));
    put(root + "/B", randomData(4096));
}

void compare(const QString &original, const QString &copy) {
    const auto flags = QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot;
    const auto list = QDir(original).entryList(flags);
    check(list == QDir(copy).entryList(flags), "missing or extra entry");
    for (const auto &name : list) {
        const QString a = original + '/' + name, b = copy + '/' + name;
        check(!QFileInfo(b).isSymLink() && QFileInfo(a).isDir() == QFileInfo(b).isDir(), "type mismatch");
        if (QFileInfo(a).isDir()) compare(a, b);
        else check(get(a) == get(b), "bytes differ");
    }
}

int childWrite(const QString &source, const QString &package) {
    QFile input, output;
    if (!input.open(stdin, QIODevice::ReadOnly) || !output.open(stdout, QIODevice::WriteOnly)) return 1;
    QByteArray receipt;
    return NineArchive::write(source, package, input.readAll(), receipt)
           && output.write(receipt) == 32 && output.flush() ? 0 : 1;
}

void sourceChange(const Keys &owner) {
    QTemporaryDir source, package;
    check(source.isValid() && package.isValid(), "mutation fixture roots");
    fixture(source.path());
    put(source.filePath("0-large"), QByteArray(8 * 1024 * 1024, 'x'));
    // Store creation happens after the initial digest. Change a later file
    // in place while the writer processes the preceding multi-chunk file.
    const int watcher = inotify_init1(IN_CLOEXEC);
    check(watcher >= 0 && inotify_add_watch(watcher, QFile::encodeName(package.path()), IN_CREATE) >= 0,
          "watch synthetic stage");
    auto changed = std::async(std::launch::async, [watcher, path = source.filePath("B")] {
        pollfd event{watcher, POLLIN, 0};
        QFile file(path);
        return poll(&event, 1, 5000) == 1 && file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)
               && file.write("changed") == 7 && file.flush();
    });
    QByteArray receipt;
    const auto saved = NineArchive::write(source.path(), package.path(), owner.pk, receipt);
    const bool modified = changed.get();
    close(watcher);
    check(modified && !saved && NineArchive::lastError() == Error::Changed && receipt.isEmpty(),
          "source changed during backup");
}

void subsets(const QString &source, const QString &package, const Keys &owner, const QByteArray &receipt) {
    Stores stores;
    for (size_t i = 0; i < stores.size(); ++i) stores[i] = get(path(package, i));
    for (unsigned mask = 0; mask < (1u << stores.size()); ++mask) {
        const std::bitset<9> present(mask);
        if (present.count() != 4 && present.count() != 5) continue;
        QTemporaryDir subset, output;
        check(subset.isValid() && output.isValid(), "subset fixture roots");
        for (size_t i = 0; i < stores.size(); ++i)
            if (present[i]) put(path(subset.path(), i), stores[i]);
        const auto restored = NineArchive::restore(subset.path(), output.path(), owner.sk, receipt);
        if (present.count() == 5) {
            check(restored, "any five stores");
            compare(source, output.path());
        } else {
            check(!restored && NineArchive::lastError() == Error::TooFewStores, "only four stores");
        }
    }
}

void boundaries(const Keys &owner) {
    for (const int size : {18688, 299008, 299009}) {
        QTemporaryDir source, package, output;
        check(source.isValid() && package.isValid() && output.isValid(), "boundary fixture roots");
        const QByteArray conf(R"({"Creator":"test"})");
        put(source.filePath("gocryptfs.conf"), conf);
        put(source.filePath("gocryptfs.diriv"), randomData(16));
        // Three file records, their raw names and the root terminator.
        const auto overhead = 3 * 10 + 14 + 15 + 1 + 1 + conf.size() + 16;
        put(source.filePath("a"), randomData(size - overhead));
        QByteArray receipt;
        check(NineArchive::write(source.path(), package.path(), owner.pk, receipt)
              && NineArchive::restore(package.path(), output.path(), owner.sk, receipt), "page and chunk boundary");
        compare(source.path(), output.path());
        if (size == 18688) subsets(source.path(), package.path(), owner, receipt);
    }
}

void run() {
    QTemporaryDir source, package, second;
    check(source.isValid() && package.isValid() && second.isValid(), "private fixture roots");
    fixture(source.path());
    const Keys owner, unrelated;
    boundaries(owner);
    sourceChange(owner);

    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(), {"--write", source.path(), package.path()});
    check(writer.waitForStarted() && writer.write(owner.pk) == owner.pk.size(), "start writer");
    writer.closeWriteChannel();
    check(writer.waitForFinished() && !writer.exitCode() && writer.exitStatus() == QProcess::NormalExit,
          "writer process");
    const auto receipt = writer.readAllStandardOutput();
    check(receipt.size() == 32, "receipt size");
    Stores all;
    for (size_t i = 0; i < all.size(); ++i) {
        const auto name = path(package.path(), i);
        struct stat st{};
        check(!lstat(QFile::encodeName(name), &st) && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600,
              "store type and permissions");
        all[i] = get(name);
        check(all[i].size() > 2 * 65536 && !all[i].contains("gocryptfs.conf")
              && !all[i].contains(get(source.filePath("B"))), "store content");
    }

    const auto attempt = [&](const QString &dir, const QByteArray &key, const QByteArray &pin,
                             Error expected, const char *label) {
        QTemporaryDir output;
        check(output.isValid(), "private recovery stage");
        const bool ok = NineArchive::restore(dir, output.path(), key, pin);
        check(ok == (expected == Error::None) && NineArchive::lastError() == expected, label);
        if (ok) compare(source.path(), output.path());
    };
    const auto restore = [&](const Stores &stores, Error expected, const char *label) {
        QTemporaryDir dir;
        check(dir.isValid(), "private package stage");
        for (size_t i = 0; i < stores.size(); ++i)
            if (!stores[i].isNull()) put(path(dir.path(), i), stores[i]);
        attempt(dir.path(), owner.sk, receipt, expected, label);
    };

    attempt(package.path(), owner.sk, receipt, Error::None, "restore after writer exit");
    attempt(package.path(), unrelated.sk, receipt, Error::WrongKey, "wrong key");
    attempt(package.path(), owner.sk, randomData(32), Error::Corrupt, "wrong receipt");
    attempt(package.path(), owner.sk, {}, Error::Invalid, "absent receipt");
    attempt(package.path(), {}, receipt, Error::Invalid, "absent key");

    QByteArray fresh;
    check(NineArchive::write(source.path(), second.path(), owner.pk, fresh)
          && fresh != receipt && all[0] != get(path(second.path(), 0)), "fresh archive");
    attempt(second.path(), owner.sk, receipt, Error::Corrupt, "substitution with same recipient");

    auto subset = all;
    for (size_t i : {0, 2, 6, 8}) subset[i] = {};
    restore(subset, Error::None, "four missing including first and last");
    auto damaged = subset;
    damaged[4] = {};
    restore(damaged, Error::TooFewStores, "five missing");
    damaged = subset;
    damaged[1][4096] ^= 1;
    restore(damaged, Error::Corrupt, "only four good fragments");
    damaged = all;
    damaged[1][4096] ^= 1;
    damaged[0][2] ^= 1;
    damaged[7].chop(1);
    damaged[8].append('x');
    restore(damaged, Error::None, "five good stores after four distinct failures");
    damaged = all;
    for (size_t i = 0; i < 5; ++i) damaged[i].back() ^= 1;
    restore(damaged, Error::None, "damage spread over different stripes");
    damaged = all;
    // The bridge rotates the same stripe across workers within each page.
    for (size_t i = 0; i < 5; ++i) {
        const auto offset = ((15 + 16 * i / 9) % 16) * 256 + 255;
        damaged[i][damaged[i].size() - 4096 + offset] ^= 1;
    }
    restore(damaged, Error::Corrupt, "five damaged final frames");
    damaged = all;
    for (auto &store : damaged) store.chop(1);
    restore(damaged, Error::Corrupt, "truncated stores");
    damaged = all;
    for (auto &store : damaged) store.append('x');
    restore(damaged, Error::Corrupt, "trailing data");

    // Each call starts from a dirty report, which restore must reset.
    const auto reported = [&](const Stores &stores, int denied, Error expected, const char *label) {
        QTemporaryDir dir, output;
        check(dir.isValid() && output.isValid(), "private report stage");
        for (size_t i = 0; i < stores.size(); ++i)
            if (!stores[i].isNull()) put(path(dir.path(), i), stores[i]);
        if (denied >= 0) check(!chmod(QFile::encodeName(path(dir.path(), denied)), 0), "deny store");
        NineArchive::Report report{{2}, {3}, {4}, 1};
        const bool ok = NineArchive::restore(dir.path(), output.path(), owner.sk, receipt, &report);
        check(ok == (expected == Error::None) && NineArchive::lastError() == expected, label);
        return report;
    };
    auto report = reported(all, -1, Error::None, "intact report");
    check(report.missing.isEmpty() && report.unreadable.isEmpty() && report.wrongLength.isEmpty()
          && report.minimum == 9 && !report.degraded(), "intact report contents");
    report = reported(subset, -1, Error::None, "missing report");
    check(report.missing == QList<int>{1, 3, 7, 9} && report.unreadable.isEmpty()
          && report.wrongLength.isEmpty() && report.minimum == 5 && report.degraded(),
          "missing report contents");
    // Permission denial cannot be provoked as root.
    if (geteuid() != 0) {
        report = reported(all, 3, Error::None, "unreadable report");
        check(report.missing.isEmpty() && report.unreadable == QList<int>{4}
              && report.wrongLength.isEmpty() && report.minimum == 8 && report.degraded(),
              "unreadable report contents");
    }
    damaged = all;
    damaged[7].chop(1);
    damaged[8].append('x');
    report = reported(damaged, -1, Error::None, "wrong length report");
    check(report.missing.isEmpty() && report.unreadable.isEmpty()
          && report.wrongLength == QList<int>{8, 9} && report.minimum == 7 && report.degraded(),
          "wrong length report contents");
    damaged[1][4096] ^= 1;
    report = reported(damaged, -1, Error::None, "authenticated minimum report");
    check(report.wrongLength == QList<int>{8, 9} && report.minimum == 6, "authenticated minimum count");
    damaged = all;
    damaged[0].truncate(10);
    report = reported(damaged, -1, Error::None, "short store report");
    check(report.wrongLength == QList<int>{1} && report.minimum == 8, "short store report contents");
    NineArchive::Report stale{{2}, {3}, {4}, 1};
    check(!NineArchive::restore(package.path(), source.path(), {}, receipt, &stale)
          && stale.missing.isEmpty() && stale.unreadable.isEmpty() && stale.wrongLength.isEmpty()
          && stale.minimum == 9, "report reset on rejected call");

    // v1 consists of repeated 184-byte boxes and up to sixteen 4096-byte pages.
    constexpr auto record = 184 + 16 * 4096;
    damaged = all;
    for (auto &store : damaged) store.replace(record, record, store.left(record));
    restore(damaged, Error::Corrupt, "repeated chunk");
    damaged = all;
    for (size_t i = 0; i < all.size(); ++i)
        damaged[i].replace(record, record, get(path(second.path(), i)).mid(record, record));
    restore(damaged, Error::Corrupt, "foreign chunk");
    damaged = all;
    for (auto &store : damaged) store.truncate(2 * record);
    restore(damaged, Error::Corrupt, "removed last chunk");

    check(!NineArchive::write(source.path(), package.path(), owner.pk, fresh) && fresh.isEmpty()
          && get(path(package.path(), 0)) == all[0], "no overwrite of existing archive");
    check(!NineArchive::restore(package.path(), source.path(), owner.sk, receipt)
          && NineArchive::lastError() == Error::Invalid, "no overwrite of existing output");
    QTemporaryDir stage;
    check(stage.isValid(), "new stage");
    const auto link = source.filePath("link");
    check(!::link(QFile::encodeName(source.filePath("B")), QFile::encodeName(link)), "hard link");
    check(!NineArchive::write(source.path(), stage.path(), owner.pk, fresh)
          && NineArchive::lastError() == Error::Invalid && QFile::remove(link), "reject hard link");
    check(QFile::link(source.filePath("B"), link), "symlink");
    check(!NineArchive::write(source.path(), stage.path(), owner.pk, fresh)
          && NineArchive::lastError() == Error::Invalid && QFile::remove(link), "reject symlink");
    check(!mkfifo(QFile::encodeName(link), 0600), "fifo");
    check(!NineArchive::write(source.path(), stage.path(), owner.pk, fresh)
          && NineArchive::lastError() == Error::Invalid && QFile::remove(link), "reject special files");
    check(!NineArchive::write(stage.path(), stage.path(), owner.pk, fresh), "reject same root");
    check(QFile::remove(path(second.path(), 0)) &&
          QFile::link(path(package.path(), 0), path(second.path(), 0)), "store link fixture");
    attempt(second.path(), owner.sk, receipt, Error::Invalid, "reject linked stores");

    for (size_t i = 0; i < all.size(); ++i)
        check(!chmod(QFile::encodeName(path(package.path(), i)), 0400), "guard store");
    check(!chmod(QFile::encodeName(package.path()), 0500), "guard package");
    attempt(package.path(), owner.sk, receipt, Error::None, "read-only recovery");
    check(!chmod(QFile::encodeName(package.path()), 0700), "restore fixture permissions");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (sodium_init() < 0) return 1;
    if (argc == 4 && app.arguments()[1] == "--write")
        return childWrite(app.arguments()[2], app.arguments()[3]);
    try {
        run();
        std::cout << "NineArchive passed all 126 five-store recoveries, 126 four-store rejections and integrity tests.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "NineArchive test failed at " << error.what()
                  << " (status " << int(NineArchive::lastError()) << ")\n";
        return 1;
    }
}
