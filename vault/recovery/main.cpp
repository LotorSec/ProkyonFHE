// prokyon-recover: restore one signed backup version without the desktop app.
// It never asks for a passphrase. The result is a new vault that is still encrypted.
#include "recoverystore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <linux/magic.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace {
using Result = RecoveryStore::Result;
enum Exit { Restored = 0, Failed = 1, Usage = 2, BadKey = 3, NotVerified = 4, Full = 5 };

const char usage[] =
    "Usage: prokyon-recover --package VERSION_FOLDER --key KEY_FILE --to FOLDER\n"
    "\n"
    "Restore one Prokyon backup version as a new, still encrypted vault.\n"
    "\n"
    "  --package  The complete v1-... version folder\n"
    "  --key      Verify-....prokyon-key for a Standard version, or the matching\n"
    "             Recovery-....prokyon-key for a Ninefold version\n"
    "  --to       An existing local folder that you own, outside the backup\n"
    "  --help     Show this help\n"
    "  --version  Show the version\n"
    "\n"
    "A new \"Prokyon restored ...\" folder is created. Nothing is replaced.\n"
    "Passphrases are never requested or accepted here. Unlock the restored vault\n"
    "in Prokyon with its original passphrase.\n"
    "\n"
    "On success, only the new folder path is written to standard output.\n"
    "Exit status: 0 restored, 1 failed, 2 invalid arguments or location, 3 key file,\n"
    "4 backup not verified, 5 not enough space.\n";

int stop(int code, const char *message) {
    std::fprintf(stderr, "prokyon-recover: %s\n", message);
    return code;
}

// The recovery code refuses links in paths. Do the same here so that every
// check below and the restore itself are about the same location.
bool resolve(const char *argument, QString &path) {
    const QByteArray bytes(argument);
    const auto name = QFile::decodeName(bytes);
    if (name.isEmpty() || QFile::encodeName(name) != bytes) return false;
    for (const QChar c : name)
        if (c.category() == QChar::Other_Control) return false;
    const QFileInfo item(QDir::current().absoluteFilePath(name));
    path = QDir::cleanPath(item.absoluteFilePath());
    return item.canonicalFilePath() == path;
}

bool inside(const QString &path, const QString &folder) {
    return path == folder || path.startsWith(folder + '/');
}

// Advice only. RecoveryStore repeats these checks on open descriptors.
bool isPrivate(const QString &path, mode_t type) {
    struct stat st{};
    return !::lstat(QFile::encodeName(path).constData(), &st) && (st.st_mode & S_IFMT) == type
        && st.st_uid == ::getuid() && !(st.st_mode & 0077) && (type == S_IFDIR || st.st_nlink == 1);
}

bool remoteOrVirtual(decltype(statfs::f_type) type) {
    switch (quint32(type)) {
    case FUSE_SUPER_MAGIC: // Includes sshfs and unlocked vault views.
    case NFS_SUPER_MAGIC:
    case SMB_SUPER_MAGIC:
    case CIFS_SUPER_MAGIC:
    case SMB2_SUPER_MAGIC:
    case V9FS_MAGIC:
    case CEPH_SUPER_MAGIC:
    case AFS_SUPER_MAGIC:
    case AFS_FS_MAGIC:
    case CODA_SUPER_MAGIC:
    case NCP_SUPER_MAGIC:
    case OCFS2_SUPER_MAGIC:
    case PROC_SUPER_MAGIC:
    case SYSFS_MAGIC:
        return true;
    default:
        return false;
    }
}

void showPieces(const char *label, const QList<int> &pieces) {
    if (pieces.isEmpty()) return;
    std::fprintf(stderr, "  %s:", label);
    for (const int piece : pieces) std::fprintf(stderr, " %d", piece);
    std::fputc('\n', stderr);
}

void showReport(const NineArchive::Report &report) {
    showPieces("Missing pieces", report.missing);
    showPieces("Unreadable pieces", report.unreadable);
    showPieces("Unexpected size", report.wrongLength);
}

bool harden() {
    ::umask(0077);
    std::signal(SIGPIPE, SIG_IGN);
    const rlimit noCore{0, 0};
    if (::setrlimit(RLIMIT_CORE, &noCore) || ::prctl(PR_SET_DUMPABLE, 0)) return false;
#ifdef PROKYON_EXCLUDED_CPUS
    cpu_set_t cores;
    if (::sched_getaffinity(0, sizeof(cores), &cores)) return false;
    for (const int id : {PROKYON_EXCLUDED_CPUS}) {
        if (id >= CPU_SETSIZE) return false;
        CPU_CLR(id, &cores);
    }
    if (::sched_setaffinity(0, sizeof(cores), &cores)) return false;
#endif
    return true;
}
} // namespace

int main(int argc, char *argv[]) {
    if (!harden()) return stop(Failed, "could not set up a private process.");
    if (argc == 2) {
        const QByteArray option(argv[1]);
        if (option == "--help" || option == "-h") return std::fputs(usage, stdout) < 0 ? Failed : Restored;
        if (option == "--version") return std::puts("prokyon-recover " PROKYON_VERSION) < 0 ? Failed : Restored;
    }
    const char *packageArg = nullptr, *keyArg = nullptr, *targetArg = nullptr;
    for (int i = 1; i < argc; i += 2) {
        const QByteArray option(argv[i]);
        const char **value = option == "--package" ? &packageArg : option == "--key" ? &keyArg
                           : option == "--to" ? &targetArg : nullptr;
        // Do not echo the argument. Someone may have typed a passphrase.
        if (!value) return stop(Usage, "unknown argument. Run prokyon-recover --help. Never type a passphrase here.");
        if (*value || i + 1 >= argc || QByteArray(argv[i + 1]).startsWith("--"))
            return stop(Usage, "give --package, --key and --to exactly once, each with a path.");
        *value = argv[i + 1];
    }
    if (!packageArg || !keyArg || !targetArg)
        return stop(Usage, "--package, --key and --to are all required. Run prokyon-recover --help.");

    QString package, key, target;
    if (!resolve(packageArg, package))
        return stop(Usage, "the version folder was not found, or its path contains a link. Use its real path.");
    if (!resolve(keyArg, key))
        return stop(Usage, "the key file was not found, or its path contains a link. Use its real path.");
    if (!resolve(targetArg, target))
        return stop(Usage, "the destination was not found, or its path contains a link. Use its real path.");
    // A key delivered inside the backup says nothing about who made that backup.
    if (inside(key, package))
        return stop(Usage, "the key file is inside the backup. Use your separately kept copy.");
    if (inside(target, package))
        return stop(Usage, "the destination is inside the backup. Choose a folder outside it.");
    if (!isPrivate(package, S_IFDIR))
        return stop(Usage, "the version folder must be a directory that you own, closed to other users. "
                           "Copy it to a Linux drive, keep its name, and use chmod 700 on the copied folder.");
    if (!isPrivate(key, S_IFREG))
        return stop(BadKey, "the key must be a regular file that you own, closed to other users, with no extra "
                            "hard links. Copy it to a private folder on a Linux drive and use chmod 600.");
    const auto encodedTarget = QFile::encodeName(target);
    struct stat place{};
    struct statfs drive{};
    if (::stat(encodedTarget.constData(), &place) || !S_ISDIR(place.st_mode) || place.st_uid != ::getuid()
        || (place.st_mode & 0022) || ::access(encodedTarget.constData(), W_OK | X_OK))
        return stop(Usage, "the destination must be a writable folder that you own and other users cannot change.");
    if (::statfs(encodedTarget.constData(), &drive) || remoteOrVirtual(drive.f_type))
        return stop(Usage, "the destination must be on a local Linux drive, not a network share or an open vault.");
    if (QFileInfo(key).path() == QFileInfo(package).path())
        std::fputs("Warning: the key is stored beside the backup. Keep a trusted copy somewhere else.\n", stderr);
    if (drive.f_type == TMPFS_MAGIC)
        std::fputs("Warning: the destination is in memory and will be lost on restart.\n", stderr);

    const Storage::Location destination{target, Storage::identity(target), quint64(place.st_ino),
                                        quint64(place.st_dev)};
    std::fputs("Checking and restoring. The backup is only read.\n", stderr);
    // A key file is always given, so the local signing profile is never consulted.
    const RecoveryStore store(QStringLiteral("/nonexistent"));
    NineArchive::Report report;
    QString restored;
    const auto result = store.recover(package, key, destination, restored, {}, &report);
    if (result != Result::Saved) showReport(report);
    switch (result) {
    case Result::Saved:
        break;
    case Result::Key:
        return stop(BadKey, "this key file cannot open that version. A Ninefold version needs its matching "
                            "private Recovery-....prokyon-key file, with its original extension.");
    case Result::Damaged:
        return stop(NotVerified, "the version could not be verified. The key may belong to another backup, the "
                                 "folder may have been renamed, or data may be damaged. No vault was restored. "
                                 "Keep the backup unchanged and try the matching key or another copy.");
    case Result::NoSpace:
        return stop(Full, "not enough free space at the destination. No vault was restored.");
    case Result::Invalid:
        return stop(Usage, "the destination cannot be used. Choose a folder that is not part of a vault or backup.");
    case Result::Changed:
        return stop(Failed, "a location changed during the restore. Check the drives and try again.");
    default:
        return stop(Failed, "the restore did not finish. Check both drives. Look in the destination before "
                            "trying again, because an incomplete hidden .pending- folder may remain.");
    }

    std::fputs("Backup verified. The restored vault is still encrypted.\n"
               "Unlock it in Prokyon with the original passphrase and check your documents.\n", stderr);
    if (report.degraded()) {
        std::fputs("Warning: this backup has reduced redundancy. Make a new independent backup.\n", stderr);
        showReport(report);
        std::fprintf(stderr, "  Fewest valid pieces in any part: %u of 9\n", report.minimum);
    }
    const auto line = QFile::encodeName(restored) + '\n';
    if (std::fputs(line.constData(), stdout) < 0 || std::fflush(stdout))
        std::fprintf(stderr, "Restored to: %s", line.constData());
    return Restored;
}
