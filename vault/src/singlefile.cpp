#include "singlefile.h"
#include "backend.h"
#include "importfile.h"
#include "secretbuffer.h"
#include "shield.h"
#include <QScopeGuard>
#include <unistd.h>
#include "snapshot.h"
#include "unlocklimit.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QSet>
#include <QStringEncoder>
#include <QtConcurrentRun>

#include <sys/stat.h>

using IndividualFile::Result;

SingleFile::SingleFile(Backend *backend, const QString &runtime)
    : m_backend(backend), m_helper(Storage::fileHelper()), m_runtime(runtime) {
    connect(&m_picker, &Picker::chosen, this, [this](const QString &path) {
        if (m_step == Credential) return chooseCredential(path);
        if (m_step == Destination) return chooseDestination(path);
        if (m_step != Picking) return;
        m_step = Idle;
        if (m_level == PostQuantum) reviewPortable(path, true);
        else review(path, m_seal, false);
    });
    connect(&m_picker, &Picker::cancelled, this, &SingleFile::cancel);
    connect(&m_picker, &Picker::failed, this, [this] { finish(tr("Could not open the file chooser."), true); });
    connect(&m_job, &QFutureWatcher<Result>::finished, this, &SingleFile::completed);
    m_tick.setInterval(1000);
    connect(&m_tick, &QTimer::timeout, this, &SingleFile::checkDelay);
    m_progressTimer.setInterval(150);
    connect(&m_progressTimer, &QTimer::timeout, this, &SingleFile::pollProgress);
}

SingleFile::~SingleFile() {
    if (m_work) {
        m_work->cancel = true;
        m_work->control.pause = false;
    }
    m_job.waitForFinished();
}

QString SingleFile::phase() const {
    switch (m_step) {
    case Prompt: return "prompt";
    case Working: return "working";
    case Saving: return "saving";
    case Confirm: return "confirm";
    case Removing: return "removing";
    default: return {};
    }
}

void SingleFile::choose(bool seal) {
    if (seal) {
        if (!m_backend->acceptsActions() || m_backend->compute()->busy()) return;
        if (!pqAvailable())
            return finish(tr("Post-quantum tools are unavailable. No file was locked."), true);
        return choosePostQuantum();
    }
    if (!available() || !m_backend->acceptsActions() || m_backend->compute()->busy()) return;
    m_note.clear();
    m_failed = false;
    m_step = Picking;
    m_seal = seal;
    emit changed();
    m_picker.open(false, false, tr("Unlock file"));
}

void SingleFile::choosePostQuantum() {
    if (!pqAvailable() || !available() || !m_backend->acceptsActions() || m_backend->compute()->busy()) return;
    m_note.clear();
    m_failed = false;
    m_step = Picking;
    m_seal = true;
    m_level = PostQuantum;
    emit changed();
    m_picker.open(false, false, tr("Choose a local file for post-quantum protection"));
}

bool SingleFile::reviewPortable(const QString &path, bool seal) {
    const QFileInfo file(path);
    if (!pqAvailable() || (path.endsWith(".pqkey") || path.endsWith(".identity")) || path.endsWith(".age")
        || (seal ? path.endsWith(".pqk") : !path.endsWith(".pqk") || file.fileName().size() <= 4)
        || path.startsWith(m_runtime + '/') || !IndividualFile::identify(path, m_token)) {
        finish(tr("Choose a supported file outside the vault in a private local folder. Check that the post-quantum tools are installed."), true);
        return false;
    }
    if (QFile::encodeName(file.fileName()).size() + (seal ? 15 : 5) > 255) {
        finish(tr("Shorten the filename to leave room for the encrypted copy, keys and restored name."), true);
        return false;
    }
    m_seal = seal;
    m_level = PostQuantum;
    m_path = path;
    m_portable.source = path;
    m_portable.token = m_token;
    m_portable.seal = seal;
    m_output = m_portable.output();
    if (QFileInfo::exists(m_output) || QFileInfo(m_output).isSymLink()) {
        finish(tr("The destination already exists. Rename one file first. Nothing was replaced."), true);
        return false;
    }
    m_destination = Backend::folderAt(file.path(), m_runtime);
    if (!IndividualFile::exportReady(m_output, m_destination)) {
        finish(tr("This folder cannot save a verified copy. Choose a private, writable local folder that supports temporary files."), true);
        return false;
    }
    askForKey();
    return true;
}

bool SingleFile::bindVault(const Storage::Location &folder) {
    if (!m_backend->canBrowse()) return false;
    m_view = m_backend->m_view.path;
    m_mount = Storage::identity(m_view);
    m_key = m_backend->m_selectedKey;
    return sameVault(true) && folder.inode && folder.current() && folder.mountId == m_mount
        && (folder.root == m_view || folder.root.startsWith(m_view + '/'));
}

bool SingleFile::beginWatch(const Storage::Location &source, const Storage::Location &target) {
    if (!m_backend->acceptsActions() || m_backend->compute()->busy()) return false;
    if (!pqAvailable() || !source.current() || !bindVault(target)) {
        finish(tr("Check the open vault and post-quantum tools."), true);
        return false;
    }
    m_watchFrom = source;
    m_destination = target;
    m_path = source.root;
    m_seal = true;
    m_level = PostQuantum;
    askForKey();
    return true;
}

// Each archive gets fresh keys. Passphrases only span this selection.
bool SingleFile::reviewCopies(QList<IndividualFile::PortableFile> files, bool lockAfter) {
    if (!m_backend->acceptsActions() || m_backend->compute()->busy()) return false;
    auto reject = [this](const QString &message) { finish(message, true); return false; };
    if (!pqAvailable() || files.isEmpty() || files.size() > 500)
        return reject(tr("Select up to 500 files and check the post-quantum tools."));
    const auto target = files.first().vaultFolder;
    if ((target.inode && !bindVault(target)) || (!target.inode && lockAfter))
        return reject(tr("The vault or drive changed. Check the connection and retry."));
    m_inside = files.first().sourceInVault;
    m_path = files.first().source;
    m_destination = target.inode ? target : Backend::folderAt(QFileInfo(m_path).path(), m_runtime);
    QSet<QString> names;
    for (const auto &file : std::as_const(files)) {
        const QFileInfo info(file.source);
        const auto name = info.fileName();
        const auto key = name + ".pqkey", recovery = name + ".recovery.pqkey";
        if (!file.seal || file.token.isEmpty() || file.sourceInVault != m_inside
            || info.path() != QFileInfo(m_path).path() || file.vaultFolder.root != target.root
            || (!m_inside && !file.document() && file.source.startsWith(m_runtime + '/'))
            || name.endsWith(".identity") || name.endsWith(".age") || name.endsWith(".pqk")
            || name.endsWith(".pqkey") || name.endsWith(".prokyon-key")
            || QFile::encodeName(name).size() > 240 || names.contains(key) || names.contains(recovery))
            return reject(tr("Choose ordinary files with distinct key names. Leave out keys and existing archives."));
        names.insert(key);
        names.insert(recovery);
        if (QFileInfo::exists(file.output()) || QFileInfo(file.output()).isSymLink()
            || (!target.inode && !IndividualFile::exportReady(file.output(), m_destination)))
            return reject(tr("Check every destination before retrying. Existing files are never replaced."));
    }
    m_portable = files.takeFirst();
    m_more = std::move(files);
    m_closeAfter = lockAfter;
    m_token = m_portable.token;
    m_output = m_portable.output();
    m_seal = true;
    m_level = PostQuantum;
    askForKey();
    return true;
}

void SingleFile::askForKey() {
    m_step = Credential;
    m_note.clear();
    m_failed = false;
    emit changed();
    m_picker.open(false, m_seal, m_readMode == Check ? tr("Choose the independent recovery key (.recovery.pqkey)") : m_seal ? tr("Choose a different folder for the file key and recovery key")
                                        : tr("Choose the matching file key or recovery key (.pqkey)"));
}

void SingleFile::chooseCredential(const QString &path) {
    const auto directory = m_seal ? path : QFileInfo(path).path();
    m_portable.keyFolder = Backend::folderAt(directory, m_runtime);
    if (m_watchFrom.inode) {
        if (!sameVault(true) || !m_destination.current() || !m_watchFrom.current()
            || !m_portable.keyFolder.inode || directory.startsWith(m_watchFrom.root + '/')
            || (m_watchFrom.device == m_portable.keyFolder.device && m_watchFrom.inode == m_portable.keyFolder.inode)
            || !IndividualFile::exportReady(directory + "/prokyon.pqkey", m_portable.keyFolder))
            return finish(tr("Choose a different private, writable local folder for your keys."), true);
        m_step = Prompt;
        checkDelay();
        return;
    }
    for (auto &file : m_more) {
        file.keyFolder = m_portable.keyFolder;
        file.keyPath = directory + '/' + QFileInfo(file.source).fileName() + ".pqkey";
        for (const auto &key : {file.keyPath, file.recoveryPath()})
            if (QFileInfo::exists(key) || QFileInfo(key).isSymLink())
                return finish(tr("A key file with that name already exists. Choose another key folder. Nothing was replaced."), true);
        if (!file.ready()) return finish(tr("Check the selected files and choose a separate private key folder."), true);
    }
    m_portable.keyPath = m_seal ? directory + '/' + QFileInfo(m_path).fileName() + ".pqkey" : path;
    if (m_seal) {
        for (const auto &key : {m_portable.keyPath, m_portable.recoveryPath()}) {
            if (QFileInfo::exists(key) || QFileInfo(key).isSymLink())
                return finish(tr("A key file with that name already exists. Choose another key folder. Nothing was replaced."), true);
        }
    } else if (!IndividualFile::identify(path, m_portable.keyToken)) {
        return finish(tr("Choose a matching .pqkey file you own."), true);
    }
    if (privateRead() ? !IndividualFile::canReadPrivate(m_portable) : !m_portable.ready())
        return finish(m_seal ? tr("Choose a different private, writable local folder for your keys.")
                             : tr("Choose a matching .pqkey file you own."), true);
    if (m_seal) {
        // Advisory only. Compression may make the actual archive much smaller.
        // Use a wide floating-point estimate to avoid overflowing large file sizes.
        const auto estimate = [](const auto &file) { return file.sourceSize() * 1.85L + 256 * 1024; };
        const auto first = estimate(m_portable);
        const QStorageInfo storage(m_destination.root);
        const auto available = storage.bytesAvailable();
        m_lowSpace = storage.isValid() && storage.isReady() && available >= 0 && available < first;
        if (m_portable.vaultFolder.inode || !m_more.isEmpty()) {
            long double total = first, largest = first;
            for (const auto &file : std::as_const(m_more)) {
                const auto bytes = estimate(file);
                total += bytes;
                largest = qMax(largest, bytes);
            }
            const QStorageInfo keys(directory);
            m_lowSpace = m_lowSpace || (available >= 0 && available < total)
                || (m_portable.vaultFolder.inode && keys.bytesAvailable() >= 0 && keys.bytesAvailable() < largest);
        }
        if (m_resilient) {
            // The vault receives a second archive. The Ninefold snapshot needs
            // more again and Protection checks that budget separately.
            const QStorageInfo drive(m_backend->m_selected.root);
            const auto free = drive.bytesAvailable();
            const int copies = drive.device() == storage.device() ? 2 : 1;
            m_lowSpace = m_lowSpace || (drive.isValid() && drive.isReady() && free >= 0
                && free < copies * first);
        }
    }
    preparePrompt();
}

void SingleFile::setRequireTouch(bool value) {
    if (m_step != Prompt || m_level != PostQuantum || !m_seal || m_primary
        || watchSetup() || requireTouch() == value) return;
    m_portable.requireTouch = value;
    if (!value) m_portable.verifiedPair = false;
    for (auto &file : m_more) file.requireTouch = value;
    emit changed();
}

void SingleFile::setVerifiedPair(bool value) {
    if (m_step != Prompt || m_level != PostQuantum || !m_seal || m_primary
        || !requireTouch() || !canPairKeys() || verifiedPair() == value) return;
    m_portable.verifiedPair = value;
    emit changed();
}

QString SingleFile::description() const {
    if (m_readMode == Text) return tr("Open verified UTF-8 text up to 1 MiB in Prokyon. No readable copy will be saved.");
    if (m_readMode == Isolate) return tr("Verify up to 64 MiB for Shield. Review the tool before giving it temporary access to the readable contents.");
    if (m_readMode == Check) return tr("Use the recovery passphrase. Prokyon will verify the entire document up to 64 MiB without saving a readable copy.");
    if (m_level == PostQuantum) {
        if (!m_seal)
            return tr("Enter the passphrase for %1. A readable copy will be saved at %2. The encrypted file stays in place.").arg(m_portable.keyPath, m_output);
        if (m_watchFrom.inode)
            return recoveryPrompt()
                ? tr("Use a different recovery passphrase. Both passphrases stay in locked memory while watching. Stopping or locking ends this session. Keep both key files for each copy.")
                : tr("Auto-protect new files into %1 as .pqk archives. Each gets two keys in %2. The originals stay readable. Use a unique passphrase of at least 15 characters.").arg(vaultName(m_destination.root), m_portable.keyFolder.root);
        if (requireTouch() && recoveryPrompt() && !m_resilient)
            return tr("Use a different recovery passphrase of at least 15 characters. Keep the recovery key offline. It can restore this file without the USB key.");
        if (!m_more.isEmpty() || m_portable.vaultFolder.inode) {
            if (recoveryPrompt())
                return tr("Choose a different recovery passphrase of at least 15 characters. Keep the recovery keys offline. Either matching key and passphrase opens its archive.");
            if (m_portable.document())
                return tr("Save only the .pqk in %1. Both keys go in %2. Choose a unique passphrase of at least 15 characters.")
                    .arg(vaultName(m_destination.root), m_portable.keyFolder.root);
            const auto destination = m_portable.vaultFolder.inode ? vaultName(m_destination.root) : m_destination.root;
            return tr("Create %1 verified .pqk copies in %2. Each gets fresh keys in %3. The selection shares two passphrases. Originals stay readable. Use at least 15 characters.")
                .arg(1 + m_more.size()).arg(destination, m_portable.keyFolder.root)
                + (m_closeAfter ? ' ' + tr("The vault locks after all copies verify.") : QString{});
        }
        if (m_resilient && recoveryPrompt())
            return tr("Choose a different recovery passphrase of at least 15 characters. Next we encrypt, copy the .pqk into %1, lock that vault and back up the entire vault. Move %2 offline afterwards. The vault copy also needs the vault passphrase. Restoring a backup also needs your Ninefold recovery file. There is no reset.").arg(vaultName(m_vaultFolder.root), m_portable.recoveryPath())
                + (requireTouch() ? ' ' + tr("Recovery works without the USB key.") : QString{});
        if (m_resilient)
            return tr("Experimental. The readable original stays. We’ll save a .pqk copy beside it, two encrypted keys in %1 and an extra copy of the .pqk inside %2. Then we lock that vault and back up the entire vault with Ninefold on the vault’s drive. Close open documents first. The keys are not included in the vault or its backup, so back them up separately. Choose a unique file passphrase of at least 15 characters.").arg(m_portable.keyFolder.root, vaultName(m_vaultFolder.root));
        if (recoveryPrompt())
            return tr("Choose a different recovery passphrase of at least 15 characters. Move %1 offline after verification. Either key with its matching passphrase opens the file. There is no reset.").arg(m_portable.recoveryPath());
        return tr("Experimental. Keep a backup. The readable original stays. We’ll save a .pqk copy beside it and two encrypted keys in %1. Choose a unique file passphrase of at least 15 characters.").arg(m_portable.keyFolder.root);
    }
    if (m_level == WithRecovery || m_level == DoubleLock) {
        const auto target = vaultName(m_destination.root);
        if (m_level == WithRecovery)
            return tr("Use a separate file passphrase of at least 15 characters. Save the .age copy inside %1, lock that vault and back up the entire vault with Ninefold. Close open documents first. The readable original stays outside. Keep both passphrases and the recovery key.").arg(target);
        return tr("Save a verified .age copy inside %1. Use a different passphrase of at least 15 characters. You will need both passphrases. You decide whether to keep the readable original.").arg(target);
    }
    if (m_inside)
        return tr("Save a readable copy at %1. It stays readable after locking the vault. The encrypted file stays inside.").arg(m_output);
    return m_seal
        ? tr("Use a unique passphrase of at least 15 characters. Save it separately. There is no reset. We will verify the .age file here before asking about the original.")
        : tr("A readable copy will appear in this folder. The encrypted file stays in place. Locking a vault will not hide the readable copy.");
}

QString SingleFile::vaultName(const QString &folder) const {
    auto target = m_backend->currentVault().value("name").toString();
    if (target.isEmpty()) target = m_backend->selectedId().isEmpty() ? tr("Personal") : m_backend->label();
    if (folder.startsWith(m_view + '/'))
        target += folder.mid(m_view.size());
    return target;
}

QString SingleFile::vaultCopy() const {
    return m_vaultFolder.root + '/' + QFileInfo(m_output).fileName();
}

QString SingleFile::keyReminder() const {
    return tr("The readable original, verified local .pqk and both keys remain outside the vault. Move the recovery key from %1 to a separate offline backup.").arg(m_portable.keyFolder.root);
}

bool SingleFile::sameVault(bool open) const {
    const auto &app = *m_backend;
    const auto view = Storage::view(app.m_tools);
    if (m_key.isEmpty() || m_key != app.m_selectedKey || !app.m_connected || !app.m_selected.current()
        || VaultCatalog::keyFor(app.m_selected) != m_key || !view.known || view.open() != open) return false;
    if (open && (!app.m_ours || view.path != m_view || m_mount.isEmpty()
        || Storage::identity(m_view) != m_mount || m_mount == Storage::identity(m_runtime))) return false;
    if (m_level != WithRecovery && !m_resilient) return true;
    const auto &backups = app.m_protection;
    const auto policy = backups.m_repo.policy(app.m_selected, m_key);
    return policy.valid && backups.m_policy.valid && backups.m_key == m_key && m_recipient.size() == 32
        && policy.recipient == m_recipient && backups.m_policy.recipient == m_recipient
        && policy.guard == backups.m_policy.guard && policy.target == backups.m_policy.target
        && policy.automatic == backups.m_policy.automatic;
}

void SingleFile::openPrivate(bool inside, int index, bool recovery, bool isolate) {
    if (!available() || !m_backend->acceptsActions() || m_backend->compute()->busy()
        || (recovery && isolate)) return;
    auto *files = inside ? m_backend->desk()->vault() : m_backend->desk()->local();
    const auto folder = files->fileDirectory();
    const auto rows = files->rows();
    if (!folder.inode || !folder.current() || index < 0 || index >= rows.size()
        || files->busy() || files->inVault() != inside || !files->unchanged(index))
        return finish(tr("The file or helper changed. Select the file again."), true);
    const auto row = rows[index].toMap();
    const auto name = row["name"].toString();
    const bool pq = name.endsWith(".pqk");
    const auto path = folder.root + '/' + name;
    if (row["folder"].toBool() || row["status"] != (inside ? "inside" : "outside")
        || name.size() <= 4 || name.endsWith(".share.age")
        || (pq ? !pqAvailable() : !name.endsWith(".age") || recovery)
        || (isolate && (!m_shield || !m_shield->available() || m_shield->busy()))
        || (inside ? !bindVault(folder) || !IndividualFile::identifyVault(path, m_mount, m_token)
                   : path.startsWith(m_runtime + '/') || !IndividualFile::identify(path, m_token))
        || !files->unchanged(index))
        return finish(tr("The file or helper changed. Select the file again."), true);
    if (!pq && QFileInfo(path).size() > IndividualFile::maxPrivateAgeSize)
        return finish(tr("Private reads are limited to 64 MiB. Use Export readable copy for larger files."), true);
    m_readMode = recovery ? Check : isolate ? Isolate : Text;
    m_seal = false;
    m_inside = inside;
    m_level = pq ? PostQuantum : Unlock;
    m_path = path;
    m_portable.source = path;
    m_portable.token = m_token;
    m_portable.sourceInVault = inside;
    if (inside) m_portable.vaultFolder = folder;
    if (inside && recovery) m_backend->m_protection.documentCheckStarted();
    if (pq) askForKey();
    else preparePrompt();
}

void SingleFile::applyLevel(int index, int level) {
    applyFrom(m_backend->files(), index, level);
}

void SingleFile::applyFrom(FileBrowser *files, int index, int level, const Storage::Location &target) {
    if (!available() || !m_backend->acceptsActions() || m_backend->compute()->busy()) return;
    const auto folder = files->fileDirectory();
    const auto rows = files->rows();
    if (index < 0 || index >= rows.size() || !folder.inode || !folder.current()) {
        files->refresh();
        return finish(tr("The file or helper changed. Select the file again."), true);
    }
    const auto row = rows[index].toMap();
    const bool inside = files->inVault();
    const auto name = row["name"].toString();
    const bool portable = name.endsWith(".pqk");
    const bool encryptedName = name.endsWith(".age") || portable;
    if (row["folder"].toBool() || row["size"].toLongLong() < 0
        || row["status"] != (inside ? "inside" : "outside")
        || level < Unlock || level > Resilient || (name.endsWith(".pqkey") || name.endsWith(".identity")) || name.endsWith(".prokyon-key")
        || encryptedName != (level == Unlock)
        || (inside && !encryptedName && level != DoubleLock && level != PostQuantum))
        return finish(tr("This file cannot use that lock level."), true);
    const auto path = folder.root + '/' + name;
    if (inside && (level == PostQuantum || portable)) {
        if (!pqAvailable() || !bindVault(folder) || !files->unchanged(index)
            || !IndividualFile::identifyVault(path, m_mount, m_token))
            return finish(tr("The file or helper changed. Select the file again."), true);
        IndividualFile::PortableFile file;
        file.source = path;
        file.token = m_token;
        file.seal = !portable;
        file.vaultFolder = folder;
        file.sourceInVault = true;
        if (!portable) {
            reviewCopies({file}, false);
            return;
        }
        m_inside = true;
        m_seal = false;
        m_level = PostQuantum;
        m_portable = file;
        m_path = path;
        m_step = Destination;
        m_note.clear();
        m_failed = false;
        emit changed();
        m_picker.open(false, true, tr("Choose a private folder for the readable copy"));
        return;
    }
    if (!inside && (level == PostQuantum || portable)) {
        reviewPortable(path, level == PostQuantum);
        return;
    }
    if (!inside && level <= FileLock) {
        review(path, level == FileLock, false);
        return;
    }
    if (!m_backend->canBrowse())
        return finish(tr("Unlock the destination vault in Drive, then choose the file again."), true);
    m_inside = inside;
    m_resilient = level == Resilient;
    m_level = m_resilient ? PostQuantum : Level(level);
    m_seal = level != Unlock;
    m_view = m_backend->m_view.path;
    m_mount = Storage::identity(m_view);
    m_key = m_backend->m_selectedKey;
    if (level == WithRecovery || m_resilient) {
        if (m_backend->m_protection.backupPending())
            return finish(tr("Finish the pending backup in Protection before locking another file with recovery."), true);
        m_recipient = m_backend->m_protection.m_policy.recipient;
        if (m_recipient.size() != 32)
            return finish(tr("Lock the vault and choose Set up Ninefold in Protection. Save the recovery key offline, then unlock the vault and retry."), true);
    }
    if (!sameVault(true) || (inside && (folder.mountId != m_mount || !path.startsWith(m_view + '/'))))
        return finish(tr("The vault or drive changed. Check the connection and retry."), true);
    if (m_resilient) {
        // Never guess a destination. The caller supplies the reviewed folder.
        if (!target.inode || target.mountId != m_mount || !target.current()
            || (target.root != m_view && !target.root.startsWith(m_view + '/')))
            return finish(tr("Open the destination vault folder in Workspace, then choose Resilient again."), true);
        if (name.startsWith('.'))
            return finish(tr("Rename this hidden file before copying it into the vault."), true);
        m_vaultFolder = target;
        reviewPortable(path, true);
        return;
    }
    if (inside ? !IndividualFile::identifyVault(path, m_mount, m_token)
               : path.startsWith(m_runtime + '/') || !IndividualFile::identify(path, m_token))
        return finish(tr("Choose a regular file you own in a private, writable local folder. Links are excluded."), true);
    m_path = path;
    if (m_seal) {
        if (target.inode && (inside || target.mountId != m_mount || !target.current()
            || (target.root != m_view && !target.root.startsWith(m_view + '/'))))
            return finish(tr("The vault folder changed. Select it again."), true);
        m_output = (inside ? path : (target.inode ? target.root : m_view) + '/' + name) + ".age";
        m_destination = inside ? folder : target;
        preparePrompt();
        return;
    }
    // A readable export always needs a local directory selected in the desktop.
    m_step = Destination;
    m_failed = false;
    m_note.clear();
    emit changed();
    m_picker.open(false, true, tr("Choose a private folder for the readable copy"));
}

void SingleFile::chooseDestination(const QString &path) {
    m_destination = Backend::folderAt(path, m_runtime);
    if (!sameVault(true))
        return finish(tr("The vault or drive changed. Check the connection and retry."), true);
    if (m_level == PostQuantum) {
        m_portable.restoreFolder = m_destination;
        m_output = m_portable.output();
        if (m_output.isEmpty() || !IndividualFile::exportReady(m_output, m_destination)
            || QFileInfo::exists(m_output) || QFileInfo(m_output).isSymLink())
            return finish(tr("Choose an empty, writable destination for the restored file."), true);
        return askForKey();
    }
    const auto name = QFileInfo(m_path).fileName().chopped(4);
    if (name.isEmpty() || name.startsWith('.'))
        return finish(tr("Choose a passphrase-protected .age file."), true);
    m_output = path + '/' + name;
    if (!IndividualFile::exportReady(m_output, m_destination))
        return finish(tr("Choose a private, writable local folder you own for the readable copy."), true);
    preparePrompt();
}

bool SingleFile::preparePrompt() {
    if ((!privateRead() && (QFileInfo::exists(m_output) || QFileInfo(m_output).isSymLink()))
        || (m_resilient && (QFileInfo::exists(vaultCopy()) || QFileInfo(vaultCopy()).isSymLink()))) {
        finish(tr("The destination already exists. Rename one file first. Nothing was replaced."), true);
        return false;
    }
    m_step = Prompt;
    m_note.clear();
    m_failed = false;
    checkDelay();
    return true;
}

bool SingleFile::review(const QString &path, bool seal, bool postQuantum) {
    if (!available() || !m_backend->acceptsActions() || m_backend->compute()->busy()) return false;
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    const auto name = QFileInfo(path).fileName();
    if (postQuantum || (!seal && name.endsWith(".pqk"))) return reviewPortable(path, seal);
    if ((name.endsWith(".pqkey") || name.endsWith(".identity")) || name.endsWith(".pqk")) {
        finish(tr("Choose Unlock file for a .pqk copy and select a .pqkey when asked."), true);
        return false;
    }
    if (!seal && (!name.endsWith(".age") || name.size() <= 4)) {
        finish(tr("Choose a passphrase-protected .age file."), true);
        return false;
    }
    if (path.contains(controls) || path.startsWith(m_runtime + '/') || !IndividualFile::identify(path, m_token)) {
        finish(tr("Choose a regular file you own in a private, writable local folder. Links are excluded."), true);
        return false;
    }
    m_seal = seal;
    m_level = seal ? FileLock : Unlock;
    m_path = path;
    m_output = seal ? path + ".age" : path.chopped(4);
    return preparePrompt();
}

void SingleFile::checkDelay() {
    if (m_step != Prompt) return;
    const auto limit = m_seal ? UnlockLimit::Status{} : UnlockLimit::check(m_runtime, m_token);
    m_wait = limit.available ? limit.seconds : -1;
    if (m_wait) {
        m_note = m_wait < 0 ? tr("Could not verify the attempt limit. Check your login session before retrying.")
                            : tr("Try again in %1 s.").arg(m_wait);
        m_failed = true;
        if (!m_tick.isActive()) m_tick.start();
    } else if (m_tick.isActive()) {
        m_tick.stop();
        m_note.clear();
        m_failed = false;
    }
    emit changed();
}

bool SingleFile::submit(const QString &passphrase, const QString &repeat) {
    if (m_step != Prompt || m_wait) return false;
    auto reject = [this](const QString &reason) {
        m_note = reason;
        m_failed = true;
        emit changed();
        return false;
    };
    if (m_seal && passphrase != repeat) return reject(tr("The passphrases do not match."));
    auto secret = std::make_shared<SecretBuffer>();
    QStringEncoder encode(QStringEncoder::Utf8, QStringConverter::Flag::Stateless);
    if (!secret->data() || passphrase.size() > 255 || !passphrase.isValidUtf16()
        || encode.requiredSpace(passphrase.size()) > SecretBuffer::Capacity)
        return reject(tr("Enter one line of at most 255 UTF-8 bytes."));
    const auto size = encode.appendToBuffer(secret->data(), passphrase) - secret->data();
    if (encode.hasError() || QStringView(passphrase).trimmed().isEmpty()
        || !Storage::validPassphrase(QByteArrayView(secret->data(), size), m_seal))
        return reject(m_seal ? tr("Use at least 15 characters, at most 255 bytes, on one line.")
                             : tr("Enter your existing passphrase on one line, up to 255 bytes."));
    QString current;
    if ((!m_view.isEmpty() && !sameVault(true)) || (m_destination.inode && !m_destination.current())
        || (m_watchFrom.inode && (!m_watchFrom.current() || !m_portable.keyFolder.current()))
        || (privateRead() ? !IndividualFile::canReadPrivate(m_portable)
                          : m_level == PostQuantum && !m_watchFrom.inode && !m_portable.ready())
        || (m_resilient && !m_vaultFolder.current())
        || Storage::fileHelper() != m_helper
        || (!m_watchFrom.inode && !m_portable.document() && (!(m_inside ? IndividualFile::identifyVault(m_path, m_mount, current)
                                             : IndividualFile::identify(m_path, current)) || current != m_token))) {
        m_backend->files()->refresh();
        finish(tr("The file or helper changed. Select the file again."), true);
        return false;
    }
    if (m_level == PostQuantum && m_seal) {
        if (!m_primary) {
            m_primary = std::move(secret);
            m_primarySize = size;
            m_note.clear();
            m_failed = false;
            emit changed();
            return true;
        }
        if (QByteArrayView(m_primary->data(), m_primarySize) == QByteArrayView(secret->data(), size))
            return reject(tr("Use a different passphrase for the recovery key."));
    }
    if (m_watchFrom.inode) {
        if (!m_primary->locked() || !secret->locked())
            return reject(tr("Auto-protect needs locked memory for both passphrases. Stop and retry."));
        const bool ok = m_backend->m_desk.armWatch(m_watchFrom, m_destination,
            {m_portable.keyFolder, m_primary, secret, m_primarySize, size});
        finish(ok ? tr("Post-quantum Auto-protect started. Keep the key folder available.")
                  : tr("Could not start Auto-protect. Check both folders."), !ok);
        return ok;
    }
    if (((m_level == PostQuantum && !m_portable.vaultFolder.inode) || (m_inside && !m_seal))
        && !privateRead() && !IndividualFile::exportReady(m_output, m_destination)) {
        finish(tr("Choose a private, writable local folder you own for the readable copy."), true);
        return false;
    }
    if (m_resilient && (QFileInfo::exists(vaultCopy()) || QFileInfo(vaultCopy()).isSymLink())) {
        finish(tr("The destination already exists. Rename one file first. Nothing was replaced."), true);
        return false;
    }
    UnlockLimit::Reservation attempt;
    if (!m_seal && !UnlockLimit::reserve(m_runtime, m_token, -1, &attempt)) {
        checkDelay();
        return false;
    }
    m_step = Working;
    m_note = m_seal ? tr("Encrypting and comparing the complete file…") : tr("Authenticating and unlocking the file…");
    if (m_level == PostQuantum && m_seal)
        m_note = tr("Encrypting and verifying the file with both keys…");
    m_work = std::make_shared<Work>();
    m_work->attempt = attempt;
    m_failed = false;
    if (m_level == PostQuantum) {
        m_stream.clock.start();
        m_progressTimer.start();
        pollProgress();
    }
    emit changed();
    m_job.setFuture(QtConcurrent::run([helper=m_helper, path=m_path, token=m_token, seal=m_seal,
                                       work=m_work, secret, size, mount=m_mount, output=m_output,
                                       destination=m_destination, source=m_backend->m_selected,
                                       portable=m_portable, more=m_more, primary=std::move(m_primary), primarySize=m_primarySize,
                                       folder=m_vaultFolder, resilient=m_resilient, mode=m_readMode,
                                       backup=m_level == WithRecovery] {
        const auto bytes = QByteArrayView(secret->data(), size);
        if (mode != Export) {
            const auto result = IndividualFile::readPrivate(helper, portable, bytes, mode == Check,
                &work->cancel, &work->control, work->snapshot);
            ::explicit_bzero(secret->data(), SecretBuffer::Capacity);
            return result;
        }
        if (!portable.source.isEmpty()) {
            // Recheck the whole selection after prompting, before publishing the first copy.
            // Each worker still pins and rechecks its own input and outputs.
            for (const auto &file : more) {
                if (work->cancel) return Result::Cancelled;
                if (!file.ready()) return Result::Changed;
                for (const auto &name : {file.output(), file.keyPath, file.recoveryPath()})
                    if (QFileInfo::exists(name) || QFileInfo(name).isSymLink()) return Result::Exists;
            }
            QString stamp;
            auto result = IndividualFile::processPortable(portable,
                primary ? QByteArrayView(primary->data(), primarySize) : bytes,
                primary ? bytes : QByteArrayView{}, &work->cancel, &work->control,
                resilient ? &stamp : nullptr);
            if (result == Result::Ok) ++work->verified;
            for (const auto &file : more) {
                if (result != Result::Ok) break;
                if (work->cancel || !primary) {
                    result = Result::Cancelled;
                    break;
                }
                result = IndividualFile::processPortable(file, QByteArrayView(primary->data(), primarySize),
                    bytes, &work->cancel, &work->control);
                if (result == Result::Ok) ++work->verified;
            }
            if (primary) ::explicit_bzero(primary->data(), SecretBuffer::Capacity);
            ::explicit_bzero(secret->data(), SecretBuffer::Capacity);
            if (result == Result::Ok && resilient)
                return importArchive(*work, destination, QFileInfo(output).fileName(), stamp, folder, source);
            return result;
        }
        auto result = mount.isEmpty()
            ? IndividualFile::process(helper, path, seal, bytes, &work->cancel, work->receipt, token)
            : IndividualFile::processVault(helper, path, output, mount, seal, bytes,
                                           &work->cancel, work->receipt, token, destination);
        ::explicit_bzero(secret->data(), SecretBuffer::Capacity);
        if (result == Result::Ok && backup && !work->cancel) {
            // Bind the locked backup to the encrypted tree present during
            // file verification. A concurrent edit requires a fresh snapshot.
            work->tree = vaultFingerprint(source.cipher(), source.mountId);
            if (work->tree.isEmpty() || !IndividualFile::verifiedVaultCopy(work->receipt))
                return Result::Changed;
        }
        return result;
    }));
    return true;
}

// Worker only. The local archive and both keys are already published and
// verified. Copy exactly that archive, identified by its publication stamp.
Result SingleFile::importArchive(Work &work, const Storage::Location &local, const QString &name,
                                 const QString &stamp, const Storage::Location &folder,
                                 const Storage::Location &vault) {
    work.control.phase = Importing;
    if (work.cancel) return Result::Cancelled;
    if (stamp.isEmpty()) return Result::Changed;
    const auto copied = importListedFile(local, name, stamp, folder, [&work](qint64 done, qint64 total) {
        work.copyTotal = total;
        work.copied = done;
    }, &work.cancel);
    if (copied == ImportResult::Exists) return Result::Exists;
    if (work.cancel) return Result::Cancelled;
    if (copied != ImportResult::Ok)
        return copied == ImportResult::Changed ? Result::Changed : Result::Failed;
    work.control.phase = Binding;
    struct stat st{};
    if (::lstat(QFile::encodeName(folder.root + '/' + name).constData(), &st) || !S_ISREG(st.st_mode))
        return Result::Changed;
    // Hash the encrypted tree between identifying and comparing the copy. An
    // edit to it in between changes the stamp and fails the comparison. A later
    // edit changes the tree, so the snapshot will refuse the recorded hash.
    const auto tree = vaultFingerprint(vault.cipher(), vault.mountId);
    const bool same = !tree.isEmpty()
        && compareListedFiles(local, name, stamp, folder, listedFileStamp(st), &work.cancel) == FileMatch::Same;
    if (work.cancel) return Result::Cancelled;
    if (!same) return Result::Changed;
    work.tree = tree;
    work.imported = true;
    return Result::Ok;
}

void SingleFile::keepBoth() {
    if (m_step == Confirm)
        finish(m_level == DoubleLock
            ? tr("Double lock verified. The .age copy is inside the vault. The original is still readable.")
            : tr("Encrypted copy verified. The readable original is still in the folder."), false);
}

void SingleFile::removeOriginal() {
    if (m_step != Confirm || !m_work || !m_seal) return;
    if (m_level == DoubleLock && !sameVault(true))
        return finish(tr("The vault or drive changed. Check the connection and retry."), true);
    m_step = Removing;
    m_note = tr("Rechecking both files before removing the original…");
    emit changed();
    m_job.setFuture(QtConcurrent::run([work=m_work] {
        return IndividualFile::removeVerified(work->receipt, &work->recovery);
    }));
}

void SingleFile::clearNotice() {
    if (busy() || m_note.isEmpty()) return;
    m_note.clear();
    m_interrupted = false;
    m_failed = false;
    emit changed();
}

void SingleFile::updateStreamPhase() {
    const auto stage = m_work->control.phase.load();
    // The restore helper enters phase 5 only after authenticating the key.
    // A later cancellation or write failure isn't a bad passphrase.
    if (!m_seal && m_stream.stage < 5 && stage >= 5)
        UnlockLimit::clear(m_runtime, m_token);
    m_stream.stage = stage;
    m_stream.touch = m_work->control.touch.load();
    // The helper requests a restore touch only after authenticating the
    // passphrase. A cancelled touch must not consume a recovery attempt.
    if (!m_seal && (m_stream.touch == 3 || m_stream.touch == 12) && m_work->attempt.at >= 0)
        UnlockLimit::refund(m_runtime, m_token, m_work->attempt);
}

void SingleFile::pollProgress() {
    if (m_step != Working || m_level != PostQuantum) return;
    const auto &control = m_work->control;
    const auto elapsed = m_stream.clock.restart();
    const bool wasRunning = !paused() && !pausePending();
    updateStreamPhase();
    m_stream.cancelling = m_work->cancel.load();
    m_stream.paused = control.paused.load();
    m_stream.pending = canPause() && control.pause.load() != paused();

    // Progress spans encryption, verification and final checks. Estimate from
    // measured forward movement, excluding key setup and pause transitions.
    const auto total = control.total.load();
    const auto done = control.done.load();
    if (total && done <= total) {
        auto fraction = double(done) / double(total);
        if (!m_more.isEmpty()) {
            const auto count = 1 + m_more.size();
            fraction = qMin(1.0, (qMin<int>(m_work->verified.load(), int(count - 1)) + fraction) / count);
        }
        if (m_resilient) {
            // Reserve the last fifth for copying to the vault and reading back.
            const auto copyTotal = m_work->copyTotal.load();
            fraction *= 0.8;
            if (copyTotal > 0) fraction += 0.2 * double(m_work->copied.load()) / double(copyTotal);
        }
        if (m_stream.stage >= 2 && wasRunning && !paused() && !pausePending()) {
            if (m_stream.firstFraction < 0) m_stream.firstFraction = fraction;
            else {
                m_stream.activeMs += elapsed;
                if (fraction > progress()) ++m_stream.samples;
            }
        }
        m_stream.fraction = fraction;
    }
    emit progressChanged();
}

QString SingleFile::progressText() const {
    if (m_stream.cancelling) return tr("Cancelling…");
    switch (m_stream.touch) {
    case 1: return tr("Touch your USB key to register it.");
    case 2: return tr("Touch again to protect the file key.");
    case 3: return tr("Touch your USB key to verify access.");
    case 4: return tr("Verify on the main USB key to enroll it.");
    case 5: return tr("Verify again on your main key to protect this file.");
    case 6: return tr("Unplug the main key. Wait a moment, then plug in your spare key.");
    case 7: return tr("Verify on the spare key to enroll it.");
    case 8: return tr("Verify again on the spare key to protect this file.");
    case 9: return tr("Verify on the spare key to test file access.");
    case 10: return tr("Unplug the spare. Wait a moment, then reconnect the main key.");
    case 11: return tr("Verify on your main key to finish the check.");
    case 12: return tr("Verify on either enrolled key to open this file.");
    }
    if (pausePending()) return paused() ? tr("Resuming…") : tr("Pausing…");
    if (paused()) return tr("Paused");
    if (!m_more.isEmpty() && m_work)
        return tr("%1 of %2 verified. Originals kept.").arg(m_work->verified.load()).arg(1 + m_more.size());
    switch (m_stream.stage) {
    case 0: return tr("Preparing file…");
    case 1: return m_seal ? tr("Creating keys…") : tr("Checking the selected key…");
    case 2: return tr("Encrypting file…");
    case 3: return tr("Verifying with the file key…");
    case 4: return tr("Verifying with the recovery key…");
    case 5: return tr("Restoring file…");
    case 6: return tr("Checking both files…");
    case Publishing: return tr("Saving verified copy…");
    case Importing: return tr("Copying the .pqk into the vault…");
    case Binding: return tr("Checking the vault copy…");
    default: return {};
    }
}

QString SingleFile::timeRemaining() const {
    if (!canPause() || paused() || pausePending() || m_stream.activeMs < 1500
        || m_stream.samples < 2 || progress() <= m_stream.firstFraction || progress() >= 1)
        return {};
    const auto seconds = qint64((1 - progress()) * m_stream.activeMs
                                / (progress() - m_stream.firstFraction) / 1000) + 1;
    if (seconds >= 3600) return tr("About %1 h left").arg((seconds + 1800) / 3600);
    if (seconds >= 60) return tr("About %1 min left").arg((seconds + 30) / 60);
    return tr("About %1 s left").arg(seconds);
}

void SingleFile::togglePause() {
    if (!canPause() || pausePending() || m_work->control.phase.load() >= 7) return;
    m_work->control.pause = !paused();
    pollProgress();
}

void SingleFile::cancelForLock() {
    if (m_step == Working && m_level == PostQuantum && !m_work->cancel.load())
        m_stream.lockRequested = true;
    cancel();
}

void SingleFile::cancel() {
    if (m_step == Confirm) return keepBoth();
    if (m_step == Working) {
        // Once publication starts, let the worker finish saving verified files.
        // A Resilient job then stops before copying to the vault or locking it.
        if ((!m_resilient && m_more.isEmpty() && m_work->control.phase.load() >= Publishing) || m_work->cancel.exchange(true)) return;
        m_work->control.pause = false;
        pollProgress();
        return;
    }
    if (m_step == Removing || m_step == Saving) return;
    if (m_step == Picking || m_step == Destination || m_step == Credential) {
        m_step = Idle;
        m_picker.cancel();
        return finish({}, false);
    }
    if (m_step != Idle) finish({}, false);
}

void SingleFile::completePrivate(Result result) {
    // Consume an authenticated phase even if the job ended between timer ticks.
    if (m_level == PostQuantum) updateStreamPhase();
    else if (result == Result::NoSpace)
        UnlockLimit::refund(m_runtime, m_token, m_work->attempt);
    if (m_work->cancel || result == Result::Cancelled || m_backend->lockdown()
        || m_backend->m_lockAfter || (m_inside && !sameVault(true)))
        return finish({}, false);
    if (result == Result::NoSpace)
        return finish(tr("Private reads are limited to 64 MiB. Use Export readable copy for larger files."), true);
    if (result != Result::Ok)
        return finish(m_readMode == Check
            ? tr("Recovery not verified. Use a streaming archive, its independent recovery key and the matching passphrase.")
            : tr("No readable copy was saved. Check the credentials and file size."), true);
    UnlockLimit::clear(m_runtime, m_token);
    const auto &snapshot = m_work->snapshot;
    if (m_readMode == Check) {
        if (m_inside) m_backend->m_protection.documentVerified(m_portable.vaultFolder);
        return finish(tr("Recovery key verified for this document. No readable copy was saved."), false);
    }
    const auto label = QFileInfo(m_path).fileName().chopped(4);
    if (m_readMode == Isolate) {
        if (!m_shield || !m_shield->offerSnapshot(snapshot.fd, label))
            return finish(tr("Shield could not accept the verified file."), true);
        finish({}, false);
        if (!m_backend->lockdown()) emit privateShieldReady();
        return;
    }
    if (snapshot.fd < 0 || snapshot.size > 1024 * 1024)
        return finish(tr("Private viewing supports UTF-8 text up to 1 MiB."), true);
    QByteArray bytes(snapshot.size, Qt::Uninitialized);
    const auto wipe = qScopeGuard([&] { ::explicit_bzero(bytes.data(), size_t(bytes.size())); });
    if (::pread(snapshot.fd, bytes.data(), bytes.size(), 0) != bytes.size()
        || !bytes.isValidUtf8() || bytes.contains('\0'))
        return finish(tr("Private viewing supports UTF-8 text up to 1 MiB."), true);
    QString text = QString::fromUtf8(bytes);
    finish({}, false);
    if (!m_backend->lockdown()) emit privateTextReady(label, text);
    text.fill(QChar{});
}

void SingleFile::completed() {
    const auto result = m_job.result();
    if (privateRead() && result != Result::TouchUnavailable && result != Result::TouchPolicy)
        return completePrivate(result);
    if (m_step == Removing) {
        if (result == Result::Ok)
            return finish(m_level == DoubleLock
                ? tr("Double lock verified. The .age copy is inside the vault. Original removed.")
                : tr("File locked. Only the encrypted .age file remains in this folder."), false);
        if (!m_work->recovery.isEmpty())
            return finish(tr("Check the original at %1. The encrypted copy was kept.").arg(m_work->recovery), true);
        return finish(tr("Could not confirm removal. Check both files before continuing."), true);
    }
    if (m_level == PostQuantum) {
        updateStreamPhase(); // Short jobs may finish between timer ticks.
        if (m_resilient && m_stream.stage >= Importing) return importFinished(result);
        const auto verified = m_work->verified.load();
        const auto total = int(1 + m_more.size());
        const auto summary = tr("%1 of %2 verified. Originals kept.").arg(verified).arg(total);
        if (m_portable.vaultFolder.inode && m_seal && verified > 0) {
            m_backend->m_activity.append(Activity::Imported);
            m_backend->m_copied = result == Result::Ok;
        }
        if (result == Result::TouchUnavailable || result == Result::TouchPolicy) {
            // Missing devices can fail before the first touch prompt.
            if (!m_seal && m_work->attempt.at >= 0)
                UnlockLimit::refund(m_runtime, m_token, m_work->attempt);
            auto reason = result == Result::TouchPolicy
                ? tr("USB verification requirements differ. Use a key compatible with the selected profile. Desktop PIN entry is unavailable.")
                : tr("USB key unavailable or touch cancelled. Connect one compatible FIDO2 key.");
            if (!m_seal) reason += ' ' + tr("You can also restore with the separate recovery key and its passphrase.");
            else if (m_more.isEmpty()) reason += ' ' + tr("No encrypted copy or keys were saved.");
            else reason = summary + ' ' + reason + ' ' + tr("Check both folders for saved archives and keys.");
            return finish(reason, true, m_stream.lockRequested);
        }
        if (!m_more.isEmpty() && result != Result::Ok) {
            const auto reason = result == Result::Cancelled ? tr("Cancelled.")
                : result == Result::Exists ? tr("An archive or key with that name already exists.")
                : result == Result::NoSpace ? tr("Not enough disk space.")
                : result == Result::Changed ? tr("File or folder changed during copy.")
                : tr("Could not verify every copy.");
            return finish(summary + ' ' + reason + ' ' + tr("Check both folders for saved archives and keys."),
                          result != Result::Cancelled, m_stream.lockRequested);
        }
        if (result == Result::Ok && m_seal && (m_portable.vaultFolder.inode || !m_more.isEmpty())) {
            auto &desk = m_backend->m_desk;
            const auto notice = (m_portable.document() ? tr("Verified and saved the .pqk in the vault.") : summary)
                + ' ' + tr("Back up each pair of keys separately.");
            if (m_portable.vaultFolder.inode && !sameVault(true))
                return finish(notice + ' ' + tr("The vault connection changed after saving. Check the saved archives and keys."), true, true);
            if (m_portable.document()) {
                desk.m_draft = {};
                emit desk.saved();
            }
            if (m_closeAfter && !m_work->cancel) {
                desk.m_lockSummary = {verified, total, false, false, true};
                m_backend->m_lockAfter = true;
            }
            return finish(notice, false, m_stream.lockRequested);
        }
        if (result != Result::Ok) {
            if (m_stream.stage < Publishing) {
                const auto outcome = m_seal ? tr("No encrypted copy or keys were saved.")
                                            : tr("No restored file was saved.");
                if (result == Result::Cancelled && m_stream.lockRequested)
                    return finish(tr("Locking cancelled the file operation. %1 Retry in Files.").arg(outcome), false, true);
                if (result == Result::Cancelled)
                    return finish(tr("Cancelled. %1").arg(outcome), false,
                                  m_portable.vaultFolder.inode && !sameVault(true));
                if (result == Result::NoSpace)
                    return finish(tr("Not enough disk space. %1 Free up space and try again.").arg(outcome), true);
                return finish(m_seal
                    ? tr("Could not verify the encrypted copy. %1 The original was kept.").arg(outcome)
                    : tr("Could not restore. %1 Check the .pqk file, matching key, passphrase and destination.").arg(outcome), true);
            }
            // Publication may already have created names in either folder.
            if (result == Result::NoSpace)
                return finish(tr("Not enough disk space to finish saving. Check for files already saved before retrying."), true);
            return finish(m_seal
                ? tr("Post-quantum save did not finish. The original was kept. Check both folders for any files already saved before retrying.")
                : tr("Could not confirm the restored copy. Check the destination before retrying."), true);
        }
        if (!m_seal) {
            if (m_inside && (m_stream.lockRequested || !sameVault(true)))
                return finish(summary + ' ' + tr("Exported copies stay readable after locking."), false, true);
            return finish(tr("Verified and saved a readable copy at %1. The encrypted file was kept.").arg(m_output), false);
        }
        return finish(tr("Verified the .pqk with both keys. The original is still readable. Move the recovery key from %1 to a separate offline backup.").arg(m_portable.keyFolder.root), false);
    }
    if (result == Result::Cancelled) return finish({}, false);
    if (m_level == WithRecovery && !m_work->receipt.output.isEmpty() && (m_work->cancel || result != Result::Ok))
        return snapshotFinished(false);
    if (result == Result::Exists)
        return finish(tr("The destination already exists. Rename one file first. Nothing was replaced."), true);
    if (result != Result::Ok)
        return finish(m_seal ? tr("Could not verify the locked file. The original was kept. Check space and filesystem support.")
                             : tr("Unlock failed. Check the passphrase, file and filesystem support."), true);
    if (!m_seal) {
        UnlockLimit::clear(m_runtime, m_token);
        return finish(m_inside ? tr("Readable copy saved outside the vault. The encrypted file stays inside.")
                               : tr("File unlocked. A readable copy now sits beside the encrypted .age file."), false);
    }
    if (m_level == WithRecovery) {
        if (m_work->cancel || m_work->tree.isEmpty() || !sameVault(true)) return snapshotFinished(false);
        return lockForBackup();
    }
    if (m_level == DoubleLock && !sameVault(true))
        return finish(tr("The vault or drive changed. Check the connection and retry."), true);
    m_step = Confirm;
    if (m_work->cancel) return keepBoth();
    m_note.clear();
    emit changed();
}

void SingleFile::lockForBackup() {
    // Remember the verified tree before locking, so that a failed backup
    // can be finished later without encrypting the file again.
    m_work->pending = m_backend->m_protection.recordPending(m_work->tree);
    if (!m_work->pending)
        return finish(m_resilient
            ? tr("Could not record the pending backup. Check the verified .pqk copy in the vault, then lock the vault and create a manual snapshot in Protection. Do not encrypt the file again.") + ' ' + keyReminder()
            : tr("Could not record the pending backup. The original was kept. Check the verified .age copy in the vault, then lock the vault and create a manual snapshot in Protection. Do not encrypt the file again."), true);
    m_step = Saving;
    m_note = tr("File verified. Locking the vault for a Ninefold backup…");
    if (m_progressTimer.isActive()) {
        m_progressTimer.stop();
        m_stream = {};
        emit progressChanged();
    }
    emit changed();
    m_backend->lock();
}

// The local archive and keys are saved in every case here. Report the vault
// copy and backup separately, without calling a partial result Resilient.
void SingleFile::importFinished(Result result) {
    const bool open = sameVault(true);
    if (result == Result::Ok && !m_work->cancel && open) return lockForBackup();
    const auto copy = m_work->imported
        ? tr("The vault copy was verified, but no Ninefold backup was made.")
        : tr("The vault copy was not confirmed and no Ninefold backup was made. Check the vault folder.");
    // This notice can appear on the lock screen, so leave out paths.
    if (m_stream.lockRequested)
        return finish(tr("Locking stopped the Resilient steps. The local .pqk and both keys were saved. %1").arg(copy), false, true);
    if (m_work->cancel && open)
        return finish(tr("Cancelled.") + ' ' + copy + ' ' + keyReminder(), false);
    if (result == Result::Exists)
        return finish(tr("A file with that name is already in the vault folder. Nothing was replaced and no Ninefold backup was made.") + ' ' + keyReminder(), true);
    finish((open ? tr("Could not finish the Resilient steps.") : tr("The vault or drive changed."))
           + ' ' + copy + ' ' + keyReminder(), true);
}

void SingleFile::startSnapshot() {
    if (m_step != Saving || !sameVault(false) || m_backend->m_protection.busy())
        return snapshotFinished(false);
    m_note = tr("Vault locked. Creating and verifying the Ninefold backup…");
    emit changed();
    m_backend->m_protection.begin(Protection::Task::FileBackup);
}

void SingleFile::snapshotFinished(bool saved, bool externalFailed) {
    if (saved && sameVault(false)) {
        if (m_resilient)
            return finish((externalFailed ? tr("Local Ninefold backup verified. External backup failed.")
                                          : tr("Vault locked. Ninefold backup verified in Protection.")) + ' ' + keyReminder(), externalFailed);
        if (externalFailed)
            return finish(tr("Local Ninefold backup verified. External backup failed. The readable original remains outside."), true);
        return finish(tr("Vault locked. Ninefold backup verified in Protection. The readable original remains outside."), false);
    }
    const auto keys = m_resilient ? ' ' + keyReminder() : QString{};
    if (m_work && m_work->pending && m_backend->m_protection.backupPending())
        return finish(tr("Encrypted copy saved. Backup pending. The readable original was kept. Close open documents, lock the vault, then choose Finish backup in Protection.") + keys, true);
    finish(tr("Ninefold backup unconfirmed. The original was kept. Check the vault and Protection before retrying.") + keys, true);
}

void SingleFile::finish(const QString &text, bool error, bool interrupted) {
    // Refresh after actual file changes. Cancelling a prompt keeps the current list.
    const bool rescan = (m_step == Working && !privateRead()) || m_step == Confirm || m_step == Removing;
    // Preserve only path-free outcomes after the view has been cleared.
    if (m_step == Working && m_level == PostQuantum && m_portable.vaultFolder.inode && !m_resilient
        && (error || (m_seal && m_work->cancel)) && (m_stream.lockRequested || !sameVault(true)))
        interrupted = true;
    m_tick.stop();
    if (m_progressTimer.isActive()) {
        m_progressTimer.stop();
        m_stream = {};
        emit progressChanged();
    }
    m_step = Idle;
    m_wait = 0;
    m_primary.reset();
    m_primarySize = 0;
    m_portable = {};
    m_readMode = Export;
    m_more.clear();
    m_closeAfter = false;
    m_watchFrom = {};
    m_path.clear();
    m_token.clear();
    m_destination = {};
    m_view.clear();
    m_mount.clear();
    m_key.clear();
    m_output.clear();
    m_recipient.clear();
    m_inside = false;
    m_resilient = false;
    m_vaultFolder = {};
    m_level = FileLock;
    m_work.reset();
    m_lowSpace = false;
    m_interrupted = interrupted;
    m_note = text;
    m_failed = error;
    if (rescan) {
        m_backend->files()->refresh();
        if (!m_backend->m_lockAfter) m_backend->desk()->refresh();
    }
    emit changed();
    emit settled();
}
