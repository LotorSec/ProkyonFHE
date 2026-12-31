#include "backend.h"
#include "snapshot.h"

#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QScopeGuard>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

using namespace Storage;

// Folder selections are bound to a directory as well as a mount. A saved
// path is only a bookmark. Re-resolve and validate it at each selection.
Location Backend::folderAt(const QString &path, const QString &runtime) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    if (!path.startsWith('/') || path == "/" || path != QDir::cleanPath(path)
        || path.contains(controls) || !path.isValidUtf16() || path == runtime || path.startsWith(runtime + '/')
        || QFile::decodeName(QFile::encodeName(path)) != path)
        return {};
    const auto parts = path.split('/', Qt::SkipEmptyParts);
    if (parts.isEmpty() || parts.size() > 128 || parts.contains(".prokyon-vault") || parts.contains(".prokyon-recovery")
        || parts.contains("Prokyon Recovery")) return {};
    open_how how{};
    how.flags = O_PATH | O_DIRECTORY | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    int fd = ::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return {};
    const auto close = qScopeGuard([&] { ::close(fd); });
    struct stat info{};
    for (const auto &part : parts) {
        const int child = int(::syscall(SYS_openat2, fd, QFile::encodeName(part).constData(), &how, sizeof(how)));
        if (child < 0) return {};
        ::close(fd);
        fd = child;
        // Raw encrypted trees and backups are never ordinary folder roots.
        if (::fstatat(fd, "gocryptfs.conf", &info, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) return {};
    }
    struct statfs fs{};
    if (::fstatfs(fd, &fs) || fs.f_type == FUSE_SUPER_MAGIC || fs.f_type == PROC_SUPER_MAGIC
        || fs.f_type == SYSFS_MAGIC || ::fstat(fd, &info) || !info.st_ino) return {};
    Location result{path, identity(fd), info.st_ino, info.st_dev};
    return result.current() ? result : Location{};
}

QString Backend::folderId(const QString &path) {
    return "folder-" + QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString Backend::selectedId() const {
    if (folderVault()) return folderId(m_selected.root);
    return external() && m_connected ? m_selected.mountId : QString();
}

void Backend::beginFolderPick(PickMode mode) {
    refresh();
    if (!acceptsActions() || !known() || m_compute.busy() || (mode == VaultRoot ? mounted() : !canBrowse())) return;
    m_pickMode = mode;
    m_action = Pick;
    report(Idle);
    m_picker.open(false, true);
}

void Backend::chooseVaultFolder() { beginFolderPick(VaultRoot); }
void Backend::chooseImportFolder() { beginFolderPick(FolderCopy); }

void Backend::usePreviewFolder() {
    const auto folder = m_files.preview();
    selectFolder(folder, {});
}

bool Backend::selectFolder(const QString &path) {
    return selectFolder(folderAt(path, m_tools.runtime), {});
}

bool Backend::selectFolder(const Location &folder, const QString &expectedKey) {
    if (!acceptsActions() || mounted() || !known() || m_compute.busy()) return false;
    if (!folder.inode) {
        report(ErrorLocation);
        return false;
    }
    const auto checked = folderAt(folder.root, m_tools.runtime);
    if (checked.inode != folder.inode || checked.device != folder.device || checked.mountId != folder.mountId || !folder.current()) {
        report(ErrorLocation);
        return false;
    }
    const auto state = inspect(folder);
    const auto key = state == State::Ready ? VaultCatalog::keyFor(folder) : QString();
    if (state == State::Invalid || (state == State::Ready && key.isEmpty())
        || (!expectedKey.isEmpty() && expectedKey != key)) {
        report(ErrorInvalidFolder);
        return false;
    }
    // A picker can name a built-in location too. Never list it twice.
    if (folder.root == m_home.root) {
        select({});
        return m_selected.root == folder.root && m_connected;
    }
    for (const auto &device : drives()) {
        const auto drive = device.toMap();
        if (folder.root == drive["path"].toString()) {
            select(drive["id"].toString());
            return m_selected.root == folder.root && m_connected;
        }
    }
    update();
    if (mounted() || !known()) return false;
    switchLocation(folder, key);
    if (!m_connected || m_state != state) return false;
    if (exists()) rememberCurrentFolder();
    return true;
}

void Backend::rememberCurrentFolder() {
    if (!folderVault() || !exists() || !m_connected || m_selectedKey.isEmpty()) return;
    m_expectedKey = m_selectedKey;
    if (!m_catalog.rememberFolder(m_selected.root, m_selectedKey)) report(ErrorRemember);
    else emit changed();
}

bool Backend::forgetFolder(const QString &id) {
    if (!acceptsActions() || mounted() || !known() || m_compute.busy()) return false;
    const auto folders = m_catalog.folders();
    for (auto it = folders.cbegin(); it != folders.cend(); ++it) {
        if (folderId(it.key()) != id) continue;
        if (!m_catalog.forgetFolder(it.key())) return false;
        m_inventory.remove(id);
        if (selectedId() == id) select({});
        else refresh();
        return true;
    }
    return false;
}

void Backend::cancelFolder() {
    if (m_reviewSource.root.isEmpty()) return;
    m_reviewSource = {};
    m_reviewMount.clear();
    emit folderSourceChanged();
}

bool Backend::stageFolder(const Location &source) {
    cancelFolder();
    if (!canBrowse() || !source.inode || m_compute.busy() || !source.current()) return false;
    const auto checked = folderAt(source.root, m_tools.runtime);
    if (checked.inode != source.inode || checked.device != source.device || checked.mountId != source.mountId) return false;
    const auto mount = identity(m_view.path);
    if (mount.isEmpty() || mount == identity(m_tools.runtime) || mount == source.mountId
        || view(m_tools).path != m_view.path) return false;
    m_reviewSource = source;
    m_reviewMount = mount;
    emit folderSourceChanged();
    return true;
}

void Backend::reviewFolder(bool fromPreview) {
    if (stageFolder(fromPreview ? m_files.preview() : folderVault() ? m_selected : Location{}))
        emit reviewFolderRequested();
    else report(ErrorFolder);
}

bool Backend::copyFolderFromTerminal(const QString &path) {
    return stageFolder(folderAt(path, m_tools.runtime)) && confirmFolder();
}

bool Backend::confirmFolder() {
    const auto source = m_reviewSource;
    const auto mount = m_reviewMount;
    cancelFolder();
    update();
    const auto checked = folderAt(source.root, m_tools.runtime);
    if (!canBrowse() || m_compute.busy() || !source.inode || checked.inode != source.inode
        || checked.mountId != source.mountId || checked.device != source.device || !source.current() || mount.isEmpty()
        || identity(m_view.path) != mount || view(m_tools).path != m_view.path) {
        report(ErrorFolder);
        return false;
    }
    m_transfer = std::make_shared<Transfer>();
    m_transfer->folder = true;
    m_copied = false;
    m_progress = 0;
    emit progressChanged();
    launch(Import, [source, path=m_view.path, mount, transfer=m_transfer] {
        const auto result = importFolder(source.root, path, source.mountId, source.inode, source.device, mount, &transfer->cancel);
        if (result == CopyResult::Exists) transfer->result = ImportResult::Exists;
        return result == CopyResult::Ok;
    });
    return true;
}
