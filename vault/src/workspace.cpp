#include "workspace.h"
#include "backend.h"
#include "secretbuffer.h"
#include "vaultwrite.h"
#include <QDesktopServices>
#include <QUrl>
#include <QFileInfo>
#include <QDir>
#include <unistd.h>
#include <sys/stat.h>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QStringEncoder>

using Storage::Location;
namespace {
bool same(const Location &a, const Location &b) {
    return a.root == b.root && a.device == b.device && a.inode == b.inode && a.mountId == b.mountId;
}
bool validFolders(const QStringList &names) {
    if (names.size() > 20) return false;
    QSet<QString> seen;
    for (const auto &name : names) {
        if (!VaultWrite::validName(name) || seen.contains(name)) return false;
        seen.insert(name);
    }
    return true;
}
bool ordinary(const QVariantMap &row) {
    const auto name = row["name"].toString();
    return !row["stamp"].toString().isEmpty() && !row["folder"].toBool()
        && !(name.endsWith(".pqkey") || name.endsWith(".identity")) && !name.endsWith(".prokyon-key");
}
}

struct Workspace::Work {
    enum Kind { Save, Folders, Compare, Copy } kind;
    std::atomic_bool cancel{false};
    Location local, vault;
    bool automatic = false, exporting = false, lockAfter = false, cleared = false;
    bool protectedWatch = false;
    QStringList folders;
    QString name, type, text;
    QVariantList rows;
    QVariantMap matches;
    QString helper, reason;
    std::shared_ptr<SecretBuffer> secret;
    std::shared_ptr<WatchKeys> watchKeys;
    qsizetype length = 0;
    int done = 0;
    bool execute(const Storage::Tools &tools, const QString &view, const Location &selected, const QString &key);
};

Workspace::Workspace(Backend *backend, const Storage::Tools &tools)
    : m_backend(backend), m_local(tools), m_vault(tools), m_inbox(tools) {
    connect(&m_inbox, &Inbox::changed, this, [this] {
        if (!m_inbox.active()) m_watchKeys.reset();
    });
    connect(&m_inbox, &Inbox::candidate, this, [this](const QVariantMap &row) {
        if (running() || !m_backend->acceptsActions() || m_backend->compute()->busy() || !m_plan.isEmpty()
            || !m_requestPath.isEmpty()) return;
        if (m_inbox.postQuantum() != bool(m_watchKeys)
            || !authorized(m_inbox.to()) || !same(m_inbox.from(),
                Backend::folderAt(m_inbox.source(), m_backend->m_tools.runtime))) {
            m_inbox.stop(tr("Auto-protect stopped. Choose the folders again."));
            return;
        }
        auto job = std::make_shared<Work>();
        job->kind = Work::Copy;
        job->automatic = true;
        job->protectedWatch = m_inbox.postQuantum();
        job->watchKeys = m_watchKeys;
        job->local = m_inbox.from();
        job->vault = m_inbox.to();
        job->rows = {row};
        m_inbox.accept(row["name"].toString());
        emit automaticCopyStarting();
        run(job, tr("Auto-protect is verifying a new file…"));
    });
    for (auto *browser : {&m_local, &m_vault}) {
        connect(browser, &FileBrowser::changed, this, [this] {
            m_matches.clear();
            discardPlan();
        });
    }
    connect(&m_local, &FileBrowser::changed, this, [this] {
        if (m_local.inVault()) {
            m_local.clear();
            fail(tr("Choose a folder outside the unlocked vault."));
        }
    });
    connect(&m_vault, &FileBrowser::changed, this, [this] {
        if (!m_vault.inVault() || m_vault.canGoUp() || m_starters.isEmpty()
            || m_starterKey != m_key || !authorized(m_vault.fileDirectory())) return;
        const auto names = std::exchange(m_starters, {});
        m_starterKey.clear();
        if (beginDraft()) addFolders(names);
    });
    connect(backend, &Backend::clearFields, this, [this] {
        stopInbox();
        clear();
        m_setup = false;
        m_starters.clear();
        m_starterKey.clear();
        m_label.clear();
    });
}

bool Workspace::fail(const QString &reason) {
    m_notice = reason;
    m_error = true;
    emit changed();
    return false;
}

void Workspace::dismiss() {
    if (running()) return;
    m_notice.clear();
    m_error = false;
    emit changed();
}

void Workspace::activate(bool active) {
    m_active = active;
    if (!active) clear();
    else if (m_backend->canBrowse() && !m_view.isEmpty() && !m_vault.hasFolder()) m_vault.showVault();
}

void Workspace::clear() {
    dismissRequest();
    if (m_work) {
        m_work->cleared = true;
        cancel();
    }
    m_draft = {};
    m_matches.clear();
    m_local.clear();
    m_vault.clear();
    dismiss();
    emit reset();
}

void Workspace::setView(const QString &path) {
    if (path.isEmpty()) { stopInbox(); clear(); }
    else dismiss();
    m_view = path;
    m_mount = path.isEmpty() ? QString() : Storage::identity(path);
    m_key = path.isEmpty() ? QString() : m_backend->m_selectedKey;
    m_local.setView(path);
    m_vault.setView(path);
    if (!path.isEmpty() && (m_active || (!m_starters.isEmpty() && m_starterKey == m_key)))
        m_vault.showVault();
}

void Workspace::visit(int place) {
    if (!m_backend->acceptsActions() || m_local.busy()) return;
    using Paths = QStandardPaths;
    static constexpr Paths::StandardLocation places[] = {
        Paths::HomeLocation, Paths::DocumentsLocation, Paths::DownloadLocation, Paths::PicturesLocation
    };
    if (place < 0 || place >= 4) return;
    const auto path = place ? Paths::writableLocation(places[place]) : m_backend->m_home.root;
    if (!Backend::folderAt(path, m_backend->m_tools.runtime).inode) {
        fail(tr("This location is unavailable. Choose a different folder."));
        return;
    }
    dismiss();
    m_local.chooseLocalFolder(path);
}

bool Workspace::openFolder() {
    const auto location = m_vault.fileDirectory();
    if (!authorized(location) || !QDesktopServices::openUrl(QUrl::fromLocalFile(location.root)))
        return fail(tr("Could not open this vault folder in the file manager."));
    return true;
}

void Workspace::refresh() {
    if (!m_active || !m_backend->acceptsActions()) return;
    if (m_local.hasFolder()) m_local.refresh();
    if (m_backend->canBrowse() && !m_vault.busy()) {
        if (m_vault.hasFolder()) m_vault.refresh();
        else m_vault.showVault();
    }
}

bool Workspace::authorized(const Location &folder) const {
    return m_backend->canBrowse() && !m_key.isEmpty() && m_key == m_backend->m_selectedKey
        && m_view == m_backend->m_view.path && !m_mount.isEmpty() && m_mount == folder.mountId
        && folder.inode && (folder.root == m_view || folder.root.startsWith(m_view + '/'))
        && folder.current() && m_backend->m_selected.current()
        && VaultCatalog::keyFor(m_backend->m_selected) == m_key;
}

void Workspace::protect(bool inside, int index, int level) {
    auto *browser = inside ? &m_vault : &m_local;
    const auto target = m_vault.fileDirectory();
    const bool inView = inside || level == 2 || level == 3 || level == 5;
    if (browser->inVault() != inside || !browser->unchanged(index) || (inView && !authorized(target))) {
        fail(tr("Select the file again and check the vault is open."));
        return;
    }
    dismiss();
    m_backend->m_single.applyFrom(browser, index, level, !inside && inView ? target : Location{});
}

bool Workspace::protectSelection(bool inside, const QVariantList &indices) {
    auto &browser = inside ? m_vault : m_local;
    if (browser.inVault() != inside) return fail(tr("The selection changed. Select the files again."));
    return reviewCopies(browser, indices, inside ? browser.fileDirectory() : Location{}, false);
}

bool Workspace::sendProtected(bool lockAfter) {
    if (m_export || m_plan.isEmpty() || !same(m_to, m_vault.fileDirectory())
        || !same(m_from, m_local.preview()) || !m_from.current() || !authorized(m_to))
        return fail(tr("Folders or selection changed. Review the transfer again."));
    QVariantList indices;
    for (const auto &value : std::as_const(m_plan)) indices.append(value.toMap().value("index"));
    const auto target = m_to;
    const bool ok = reviewCopies(m_local, indices, target, lockAfter);
    if (ok) discardPlan();
    return ok;
}

bool Workspace::reviewCopies(FileBrowser &source, const QVariantList &indices,
                             const Location &target, bool lockAfter) {
    if (indices.isEmpty() || indices.size() > 500 || !m_backend->acceptsActions() || m_backend->compute()->busy()
        || source.busy() || (target.inode && !authorized(target)))
        return fail(tr("Select the file again and check the vault is open."));
    const auto parent = source.fileDirectory();
    const auto rows = source.rows();
    QList<IndividualFile::PortableFile> files;
    for (const auto &value : indices) {
        bool valid = false;
        const int index = value.toInt(&valid);
        const auto row = rows.value(index).toMap();
        if (!valid || !ordinary(row) || row["status"] != (source.inVault() ? "inside" : "outside"))
            return fail(tr("Select individual regular files."));
        IndividualFile::PortableFile file;
        file.source = parent.root + '/' + row["name"].toString();
        file.seal = true;
        file.vaultFolder = target;
        file.sourceInVault = source.inVault();
        if (!(file.sourceInVault ? IndividualFile::identifyVault(file.source, target.mountId, file.token)
                                 : IndividualFile::identify(file.source, file.token))
            || !source.unchanged(index))
            return fail(tr("A file changed. Refresh and review the selection."));
        files.append(file);
    }
    dismiss();
    return m_backend->m_single.reviewCopies(std::move(files), lockAfter);
}

bool Workspace::validSetup(const QString &label, const QStringList &folders) {
    static const QRegularExpression controls(R"([\p{Cc}\p{Cf}\p{Zl}\p{Zp}])");
    if (m_backend->exists() || !m_backend->ready() || !validFolders(folders)
        || label.contains(controls) || !label.isValidUtf16() || label.trimmed().size() > 40) return fail(tr("Check the location, vault label and folder names."));
    return true;
}

void Workspace::createVault(const QString &label, const QStringList &folders,
                            const QString &password, const QString &repeat, bool xchacha) {
    if (!setup(label, folders)) return;
    m_backend->submit(true, password, repeat, xchacha);
    if (m_backend->m_action != Backend::Init) initialized(false);
}

bool Workspace::setup(const QString &label, const QStringList &folders) {
    if (!validSetup(label, folders)) return false;
    m_setupTarget = m_backend->m_selected;
    m_setup = true;
    m_label = label.trimmed();
    m_starters = folders;
    m_starterKey.clear();
    return true;
}

void Workspace::initialized(bool ok) {
    if (!std::exchange(m_setup, false)) return;
    if (!ok || !same(m_setupTarget, m_backend->m_selected) || m_backend->m_selectedKey.isEmpty()) {
        m_starters.clear();
        m_label.clear();
        return;
    }
    m_starterKey = m_backend->m_selectedKey;
    const bool named = m_label.isEmpty() || m_backend->labelVault(m_starterKey, m_label, {}, false);
    m_label.clear();
    if (!named) fail(tr("Vault created. Set a shorter local name in Vaults."));
    else if (!m_starters.isEmpty()) {
        m_notice = tr("Vault created. Unlock now to add the selected folders during this session.");
        m_error = false;
        emit changed();
    }
    emit created();
}

bool Workspace::beginDraft() {
    m_draft = m_vault.fileDirectory();
    if (!authorized(m_draft)) return fail(tr("Open a vault folder first."));
    dismiss();
    return true;
}

bool Workspace::addFolders(const QStringList &folders) {
    if (folders.isEmpty() || !validFolders(folders)) return fail(tr("Choose unique, valid folder names."));
    if (!authorized(m_draft) || !same(m_draft, m_vault.fileDirectory()))
        return fail(tr("The destination changed. Choose the folder again."));
    auto job = std::make_shared<Work>();
    job->kind = Work::Folders;
    job->folders = folders;
    job->vault = m_draft;
    run(job, tr("Creating folders in the vault…"));
    return true;
}

bool Workspace::saveProtected(const QString &name, const QString &type, const QString &text) {
    if (!authorized(m_draft) || !same(m_draft, m_vault.fileDirectory()))
        return fail(tr("The destination changed. Choose the folder again."));
    IndividualFile::PortableFile file;
    file.vaultFolder = m_draft;
    if (!file.setDocument(name, type, text))
        return fail(tr("Use a valid name and at most 1 MiB of text."));
    dismiss();
    return m_backend->m_single.reviewCopies({file}, false);
}

bool Workspace::save(const QString &name, const QString &type, const QString &text) {
    if (!authorized(m_draft) || !same(m_draft, m_vault.fileDirectory()))
        return fail(tr("The destination changed. Choose the folder again."));
    if (!VaultWrite::validName(name) || text.size() > VaultWrite::MaxTextBytes)
        return fail(tr("Use a valid name and at most 1 MiB of text."));
    auto job = std::make_shared<Work>();
    job->kind = Work::Save;
    job->vault = m_draft;
    job->name = name;
    job->type = type;
    job->text = text;
    run(job, tr("Saving in the vault…"));
    return true;
}

void Workspace::discardPlan() {
    m_plan.clear();
    m_from = m_to = {};
    emit changed();
}

bool Workspace::locations() {
    m_from = m_local.preview();
    m_to = m_vault.fileDirectory();
    if (!authorized(m_to)) return fail(tr("Choose a folder in the unlocked vault."));
    if (!m_from.inode || !same(m_from, Backend::folderAt(m_from.root, m_backend->m_tools.runtime)))
        return fail(tr("Choose a local folder on the left."));
    return true;
}

// Capture the exact listing for review. Any rescan invalidates the whole plan.
bool Workspace::prepare(const QVariantList &indices, bool exporting) {
    discardPlan();
    if (!locations()) return false;
    const auto rows = exporting ? m_vault.rows() : m_local.rows();
    if (indices.isEmpty() || indices.size() > 500) return fail(tr("Choose between 1 and 500 files."));
    QVariantList plan;
    QSet<int> seen;
    for (const auto &value : indices) {
        bool valid;
        const auto index = value.toInt(&valid);
        auto row = rows.value(index).toMap();
        const auto name = row["name"].toString();
        if (!valid || seen.contains(index) || !ordinary(row)) return fail(tr("Select individual regular files."));
        if (exporting && name.endsWith(".age"))
            return fail(tr("Use Unlock file to open a separately locked file."));
        seen.insert(index);
        row.insert("index", index);
        plan.append(row);
    }
    m_export = exporting;
    m_plan = plan;
    dismiss();
    return true;
}

bool Workspace::transfer(const QVariantList &levels, bool lockAfter, const QString &password, const QString &repeat) {
    if (m_plan.isEmpty() || levels.size() != m_plan.size() || !authorized(m_to)
        || !same(m_to, m_vault.fileDirectory()) || !same(m_from, m_local.preview()) || !m_from.current())
        return fail(tr("Folders or selection changed. Review the transfer again."));
    auto job = std::make_shared<Work>();
    job->kind = Work::Copy;
    job->local = m_from;
    job->vault = m_to;
    job->exporting = m_export;
    job->lockAfter = lockAfter;
    auto &source = m_export ? m_vault : m_local;
    QSet<QString> names;
    for (const auto &v : (m_export ? m_local.rows() : m_vault.rows()))
        names.insert(v.toMap()["name"].toString());
    for (qsizetype i = 0; i < levels.size(); ++i) {
        auto row = m_plan[i].toMap();
        const int level = levels[i].toInt();
        auto name = row["name"].toString();
        const int index = row["index"].toInt();
        if (level == 2 && !m_export) {
            if (name.endsWith(".age") || name.endsWith(".pqk"))
                return fail(tr("Use Vault for files already locked separately."));
            // Verify once during review. The worker checks again before each use.
            if (job->helper.isEmpty()) job->helper = Storage::fileHelper();
            QString token;
            if (job->helper.isEmpty() || !IndividualFile::identify(m_from.root + '/' + name, token))
                return fail(tr("Double lock needs the file helper and a private, writable source folder."));
            row.insert("token", token);
            name += ".age";
        } else if (level != 1) return fail(tr("Choose a supported protection level."));
        if (!source.unchanged(index)) return fail(tr("A file changed. Refresh and review the selection."));
        if (names.contains(name)) return fail(tr("A destination name is taken. Choose a different folder or selection."));
        names.insert(name);
        job->rows.append(row);
    }
    if (!job->helper.isEmpty()) {
        if (password != repeat || password.size() > 255 || !password.isValidUtf16() || password.trimmed().isEmpty())
            return fail(tr("Enter the same separate file passphrase twice."));
        job->secret = std::make_shared<SecretBuffer>();
        QStringEncoder encoder(QStringEncoder::Utf8, QStringConverter::Flag::Stateless);
        if (!job->secret->data() || encoder.requiredSpace(password.size()) > SecretBuffer::Capacity)
            return fail(tr("Could not prepare the passphrase."));
        auto data = job->secret->data();
        job->length = encoder.appendToBuffer(data, password) - data;
        if (encoder.hasError() || !Storage::validPassphrase(QByteArrayView(data, job->length), true))
            return fail(tr("Use a file passphrase of at least 15 characters."));
    }
    discardPlan();
    run(job, tr("Copying and verifying files (%1)…").arg(job->rows.size()));
    return true;
}

void Workspace::compare() {
    discardPlan();
    if (!locations()) return;
    auto job = std::make_shared<Work>();
    job->kind = Work::Compare;
    job->local = m_from;
    job->vault = m_to;
    QHash<QString, QString> targets;
    for (const auto &v : m_vault.rows()) {
        const auto row = v.toMap();
        targets.insert(row["name"].toString(), ordinary(row) ? row["stamp"].toString() : QString());
    }
    for (const auto &v : m_local.rows()) {
        auto row = v.toMap();
        const auto name = row["name"].toString();
        if (!ordinary(row)) {
            if (targets.remove(name)) job->matches.insert(name, "unknown");
            continue;
        }
        if (!targets.contains(name)) {
            job->matches.insert(name, m_vault.truncated() ? "unknown" : "missing");
            continue;
        }
        const auto other = targets.take(name);
        if (other.isEmpty()) {
            job->matches.insert(name, "unknown");
            continue;
        }
        row.insert("other", other);
        job->rows.append(row);
    }
    for (auto it = targets.cbegin(); it != targets.cend(); ++it)
        if (!it.value().isEmpty()) job->matches.insert(it.key(), m_local.truncated() ? "unknown" : "missing");
    run(job, tr("Comparing file contents in these two folders…"));
}

void Workspace::cancel() {
    if (m_work) m_work->cancel = true;
}

void Workspace::run(const std::shared_ptr<Work> &job, const QString &message) {
    m_backend->m_single.clearNotice();
    m_work = job;
    m_notice = message;
    m_error = false;
    if (!job->automatic) m_matches.clear();
    m_backend->launch(Backend::DeskJob, [job, tools=m_backend->m_tools, view=m_view,
                                      selected=m_backend->m_selected, key=m_key] {
        const bool ok = job->execute(tools, view, selected, key);
        job->secret.reset();
        job->watchKeys.reset();
        job->text.clear();
        return ok;
    });
    emit changed();
}

bool Workspace::Work::execute(const Storage::Tools &tools, const QString &view,
                              const Location &selected, const QString &key) {
    const auto current = [&] {
        return !cancel && !view.isEmpty() && Storage::view(tools).path == view
            && Storage::identity(view) == vault.mountId && vault.current() && selected.current()
            && VaultCatalog::keyFor(selected) == key;
    };
    if (!current()) return false;
    if (kind == Save || kind == Folders) {
        if (kind == Save) folders = {name};
        for (const auto &item : std::as_const(folders)) {
            if (!current()) return false;
            const auto r = VaultWrite::create(vault, item, kind == Save ? type : "folder", text);
            if (r == VaultWrite::Result::Exists && kind == Folders) {
                reason = tr("Existing names were skipped.");
                continue;
            }
            if (r != VaultWrite::Result::Ok) {
                reason = r == VaultWrite::Result::Exists ? tr("That name is taken. Choose another.")
                    : r == VaultWrite::Result::Invalid ? tr("Check the name, file type and 1 MiB text limit.")
                    : tr("Save unconfirmed. Check the folder before retrying.");
                return false;
            }
            ++done;
        }
        return current();
    }
    for (const auto &v : std::as_const(rows)) {
        if (!current() || !local.current()) return false;
        const auto row = v.toMap();
        const auto leaf = row["name"].toString(), stamp = row["stamp"].toString();
        if (kind == Compare) {
            const auto match = compareListedFiles(local, leaf, stamp, vault, row["other"].toString(), &cancel);
            matches.insert(leaf, match == FileMatch::Same ? "same" : match == FileMatch::Different ? "different" : "unknown");
        } else if (protectedWatch) {
            if (!watchKeys) return false;
            if (QFile::encodeName(leaf + ".recovery.pqkey").size() > 255) {
                reason = tr("Shorten the filename to leave room for the encrypted copy, keys and restored name.");
                return false;
            }
            IndividualFile::PortableFile file;
            file.source = local.root + '/' + leaf;
            file.seal = true;
            file.keyFolder = watchKeys->directory;
            file.keyPath = file.keyFolder.root + '/' + leaf + ".pqkey";
            file.vaultFolder = vault;
            struct stat info{};
            if (!IndividualFile::identify(file.source, file.token)) {
                reason = tr("Use a regular file you own without group or public write access.");
                return false;
            }
            if (::lstat(QFile::encodeName(file.source), &info) || listedFileStamp(info) != stamp
                || !local.current() || !current()) {
                reason = tr("File or folder changed during copy.");
                return false;
            }
            const auto result = IndividualFile::processPortable(file,
                QByteArrayView(watchKeys->owner->data(), watchKeys->ownerLength),
                QByteArrayView(watchKeys->recovery->data(), watchKeys->recoveryLength), &cancel);
            if (result != IndividualFile::Result::Ok) {
                reason = result == IndividualFile::Result::Exists
                    ? tr("An archive or key with that name already exists.") : tr("Post-quantum copy failed. Check the keys and free space.");
                return false;
            }
        } else if (row.contains("token")) {
            if (!secret || helper.isEmpty() || helper != Storage::fileHelper()) return false;
            IndividualFile::Receipt receipt;
            const auto result = IndividualFile::processVault(helper, local.root + '/' + leaf,
                vault.root + '/' + leaf + ".age", vault.mountId, true, QByteArrayView(secret->data(), length),
                &cancel, receipt, row["token"].toString(), vault);
            if (result != IndividualFile::Result::Ok || !IndividualFile::verifiedVaultCopy(receipt)) return false;
        } else {
            const auto r = exporting && leaf.endsWith(".pqk") ? exportPortablePackage(vault, leaf, stamp, local, &cancel)
                         : exporting ? exportListedFile(vault, leaf, stamp, local, {}, &cancel)
                                     : importListedFile(local, leaf, stamp, vault, {}, &cancel);
            if (r != ImportResult::Ok) {
                reason = r == ImportResult::Exists ? tr("Destination exists.")
                    : r == ImportResult::Changed ? tr("File or folder changed during copy.")
                    : exporting ? tr("Check the file and choose a private local folder with temporary file support.")
                    : tr("Check the source, destination and free space.");
                return false;
            }
        }
        ++done;
    }
    return current() && local.current();
}

void Workspace::finished(bool ok) {
    const auto job = std::exchange(m_work, {});
    ok = ok && !job->cleared && authorized(job->vault);
    if (job->automatic) m_inbox.complete(ok, job->reason);
    if (job->kind == Work::Copy) {
        // A completed file can outlive a cancelled batch. Record that fact
        // without marking an incomplete import as a completed vault workflow.
        if (!job->exporting) m_backend->m_copied = ok;
        if (job->done > 0)
            m_backend->m_activity.append(job->exporting ? Activity::Exported : Activity::Imported);
        if (job->cleared || (ok && job->lockAfter)) {
            m_lockSummary = {job->done, int(job->rows.size()), job->exporting, job->cleared,
                             job->protectedWatch && job->done > 0};
            if (!job->cleared) m_backend->m_lockAfter = true;
            else {
                m_backend->m_activity.append(Activity::TransferInterrupted);
                // An independent unmount does not dispatch a Close job.
                if (!m_backend->mounted() || !m_backend->m_lockAfter) {
                    locked(m_backend->known() && !m_backend->mounted());
                    return;
                }
            }
        }
    }
    if (job->cleared) {
        dismiss();
        return;
    }
    m_error = !ok;
    if (job->kind == Work::Compare) {
        if (ok && same(m_local.preview(), job->local) && same(m_vault.fileDirectory(), job->vault)) {
            m_matches = job->matches;
            m_notice = tr("Same-name files compared: %1. Subfolders excluded. Refresh to clear.").arg(job->done);
        } else m_notice = tr("Comparison stopped. Refresh to try again.");
    } else if (job->kind == Work::Copy) {
        m_notice = tr("%1 of %2 verified. Originals kept.").arg(job->done).arg(job->rows.size());
        if (!ok) m_notice += ' ' + (job->cancel ? tr("Stopped.") : tr("Transfer incomplete. ") + job->reason);
        if (job->exporting) m_notice += ' ' + tr("Exported copies stay readable after locking.");
        if (job->protectedWatch && job->done > 0) m_notice += ' ' + tr("Back up each pair of keys separately.");
        if (!m_backend->m_lockAfter && m_active) {
            if (!job->automatic) refresh();
            else {
                if (same(m_local.preview(), job->local)) m_local.refresh();
                if (same(m_vault.fileDirectory(), job->vault)) m_vault.refresh();
                emit automaticCopyFinished();
            }
        }
    } else if (ok) {
        m_notice = job->kind == Work::Folders ? tr("Folders created: %1. ").arg(job->done) + job->reason
                                             : tr("Saved in the vault.");
        m_draft = {};
        emit saved();
        if (m_active) m_vault.refresh();
        else m_vault.clear();
    } else m_notice = job->reason.isEmpty() ? tr("Save stopped. Check the folder before retrying.") : job->reason;
    emit changed();
}


// Only the completed unmount can confirm a lock. No file names survive it.
void Workspace::locked(bool ok) {
    const auto result = std::exchange(m_lockSummary, {});
    if (!result.total || !m_active) return;
    if (result.interrupted) {
        m_notice = ok ? tr("Vault locked. Transfer interrupted.") : tr("Transfer interrupted.");
        m_notice += ' ' + tr("%1 of %2 verified. Originals kept.").arg(result.verified).arg(result.total);
    } else if (ok) {
        m_notice = tr("Vault locked. Verified copies: %1. Originals kept.").arg(result.verified);
    } else {
        m_notice = tr("%1 of %2 verified. Originals kept.").arg(result.verified).arg(result.total);
    }
    if (result.postQuantum) m_notice += ' ' + tr("Back up each pair of keys separately.");
    if (result.exporting) m_notice += ' ' + tr("Exported copies stay readable after locking.");
    m_error = result.interrupted || !ok;
    emit changed();
}

bool Workspace::inboxLocations() {
    if (m_inbox.active() || running() || !locations()) return false;
    const auto from = m_from;
    // Do not implicitly grant the entire home folder or an externally writable inbox.
    struct stat info{};
    if (from.root == m_backend->m_home.root || from.root == QDir::homePath()
        || ::lstat(QFile::encodeName(from.root), &info) || info.st_uid != getuid()
        || (info.st_mode & 0022) || !S_ISDIR(info.st_mode) || !from.current())
        return fail(tr("Choose a dedicated folder you own that others cannot write to."));
    return true;
}

bool Workspace::startInbox() {
    if (!inboxLocations()) return false;
    const auto from = m_from, to = m_to;
    discardPlan();
    m_watchKeys.reset();
    m_inbox.start(from, to, m_view, m_vault.breadcrumb());
    return m_inbox.active();
}

bool Workspace::startProtectedInbox() {
    if (!inboxLocations()) return false;
    const auto from = m_from, to = m_to;
    discardPlan();
    return m_backend->m_single.beginWatch(from, to);
}

bool Workspace::armWatch(const Location &from, const Location &to, const WatchKeys &keys) {
    // SingleFile is still prompting, so canBrowse() would report busy here.
    if (m_inbox.active() || running() || !same(from, m_local.preview()) || !same(to, m_vault.fileDirectory())
        || !from.current() || !to.current() || !keys.directory.current() || to.mountId != m_mount
        || m_key.isEmpty() || m_key != m_backend->m_selectedKey || !keys.owner || !keys.recovery
        || !keys.owner->locked() || !keys.recovery->locked()) return false;
    m_watchKeys = std::make_shared<WatchKeys>(keys);
    m_inbox.start(from, to, m_view, m_vault.breadcrumb(), true);
    return m_inbox.active();
}

void Workspace::stopInbox() {
    if (m_work && m_work->automatic) cancel();
    m_inbox.stop();
}

void Workspace::dismissRequest() {
    if (m_requestPath.isEmpty()) return;
    m_requestSource = {};
    m_requestPath.clear();
    m_requestStamp.clear();
    m_requestFolder = false;
    emit requestChanged();
}

bool Workspace::offer(const QString &path) {
    // A file manager can ask for a review. It cannot choose a vault, unlock
    // anything, or start a transfer. Preserve that rule for a second instance.
    if (!m_requestPath.isEmpty() || !m_backend->acceptsActions() || m_backend->compute()->busy()
        || !m_plan.isEmpty() || !path.startsWith('/') || path.size() > 4096
        || QDir::cleanPath(path) != path || QFile::decodeName(QFile::encodeName(path)) != path
        || path.contains(QRegularExpression(R"([\p{Cc}\p{Cf}\p{Zl}\p{Zp}])"))) return false;
    const QFileInfo item(path);
    const auto leaf = item.fileName();
    if (leaf.startsWith('.') || leaf.endsWith(".prokyon-key") || (leaf.endsWith(".pqkey") || leaf.endsWith(".identity"))
        || leaf == "gocryptfs.conf" || leaf == "gocryptfs.diriv") return false;
    struct stat info{};
    if (::lstat(QFile::encodeName(path), &info)) return false;
    const bool folder = S_ISDIR(info.st_mode);
    if (!folder && (!S_ISREG(info.st_mode) || info.st_nlink != 1)) return false;
    const auto source = Backend::folderAt(folder ? path : item.path(), m_backend->m_tools.runtime);
    if (!source.inode || !source.current() || (folder && source.root == m_backend->m_home.root)) return false;
    m_requestSource = source;
    m_requestFolder = folder;
    m_requestStamp = listedFileStamp(info);
    m_requestPath = path;
    emit requestChanged();
    return true;
}

bool Workspace::protectRequest() {
    const auto path = m_requestPath;
    if (path.isEmpty() || m_requestFolder || running() || !m_backend->acceptsActions()) return false;
    IndividualFile::PortableFile file;
    file.source = path;
    file.vaultFolder = m_vault.fileDirectory();
    file.seal = true;
    struct stat info{};
    if (!authorized(file.vaultFolder) || !m_requestSource.current()
        || !IndividualFile::identify(path, file.token) || ::lstat(QFile::encodeName(path), &info)
        || listedFileStamp(info) != m_requestStamp)
        return fail(tr("The item changed. Select it again in your file manager."));
    dismissRequest();
    return m_backend->m_single.reviewCopies({file}, false);
}

bool Workspace::acceptRequest(bool standalone) {
    const auto path = m_requestPath;
    const auto item = QFileInfo(path);
    const auto source = m_requestSource;
    const auto folder = m_requestFolder;
    const auto stamp = m_requestStamp;
    if (path.isEmpty() || running() || !m_backend->acceptsActions() || m_backend->compute()->busy()) return false;
    dismissRequest();
    struct stat info{};
    if (!source.current() || !same(source, Backend::folderAt(source.root, m_backend->m_tools.runtime))
        || ::lstat(QFile::encodeName(path), &info) || listedFileStamp(info) != stamp)
        return fail(tr("The item changed. Select it again in your file manager."));
    if (standalone && !folder) return m_backend->m_single.review(path, true, true);
    if (folder) {
        if (standalone || !m_backend->stageFolder(source)) return fail(tr("Unlock a vault and choose the folder again."));
        emit m_backend->reviewFolderRequested();
        return true;
    }
    const auto to = m_vault.fileDirectory();
    if (!authorized(to)) return fail(tr("Select a folder in the unlocked vault first."));
    auto job = std::make_shared<Work>();
    job->kind = Work::Copy;
    job->local = source;
    job->vault = to;
    job->rows = {QVariantMap{{"name", item.fileName()}, {"stamp", stamp}}};
    run(job, tr("Copying and verifying the selected file…"));
    return true;
}
