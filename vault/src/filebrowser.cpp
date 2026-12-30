#include "filebrowser.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QtConcurrentRun>
#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace {
int openPath(int parent, const QByteArray &path, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD)
        how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(::syscall(SYS_openat2, parent, path.constData(), &how, sizeof(how)));
}

bool displayable(const QString &name) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    return !name.isEmpty() && !name.startsWith('.') && !name.contains(controls);
}

// Opaque to QML. A replaced, rewritten, renamed or re-permissioned file differs.
QString stamp(const struct stat &st) {
    return QStringLiteral("%1:%2:%3:%4.%5:%6.%7")
        .arg(quint64(st.st_dev)).arg(quint64(st.st_ino)).arg(qint64(st.st_size))
        .arg(qint64(st.st_mtim.tv_sec)).arg(qint64(st.st_mtim.tv_nsec))
        .arg(qint64(st.st_ctim.tv_sec)).arg(qint64(st.st_ctim.tv_nsec));
}
} // namespace

FileBrowser::FileBrowser(Storage::Tools tools) : m_tools(std::move(tools)) {
    connect(&m_picker, &Picker::chosen, this, [this](const QString &path) {
        if (!m_picking) return;
        m_picking = false;
        start(path);
    });
    connect(&m_picker, &Picker::cancelled, this, [this] {
        if (!m_picking) return;
        m_picking = false;
        emit changed();
    });
    connect(&m_picker, &Picker::failed, this, [this] {
        if (!m_picking) return;
        m_picking = false;
        fail();
    });
}

FileBrowser::~FileBrowser() {
    if (m_scan) m_scan->store(true);
}

Storage::Location FileBrowser::preview() const {
    return inVault() ? Storage::Location{} : fileDirectory();
}

Storage::Location FileBrowser::fileDirectory() const {
    if (busy() || !hasFolder() || m_current.nodes.isEmpty() || !currentView()) return {};
    const auto path = canGoUp() ? m_current.root + '/' + m_current.steps.join('/') : m_current.root;
    return {path, m_current.mount, m_current.nodes.last().inode, m_current.nodes.last().device};
}

QString FileBrowser::folder() const {
    if (!hasFolder()) return {};
    if (canGoUp()) return m_current.steps.last();
    return m_current.root == m_view ? tr("Vault") : QFileInfo(m_current.root).fileName();
}

void FileBrowser::clear() {
    m_picking = false;
    m_picker.cancel();
    if (m_scan) m_scan->store(true);
    m_scan.reset();
    m_current = {};
    m_failed = false;
    emit discarded();
    emit changed();
}

void FileBrowser::setView(const QString &path) {
    const auto mount = path.isEmpty() ? QString() : Storage::identity(path);
    if (!path.isEmpty() && path == m_view && mount == m_viewMount && currentView()) return;
    const bool previewBeforeUnlock = m_view.isEmpty() && hasFolder() && !inVault() && !busy();
    m_view.clear();
    m_viewMount.clear();
    if (!mount.isEmpty() && mount != Storage::identity(m_tools.runtime) && Storage::view(m_tools).path == path) {
        m_view = path;
        m_viewMount = mount;
        // Recheck the original mount and directory before redisplaying a
        // preview across unlock. Lock and drive changes still clear it.
        if (previewBeforeUnlock) return refresh();
    }
    clear();
}

bool FileBrowser::currentView() const {
    const auto view = Storage::view(m_tools);
    return view.known && view.path == m_view && (m_view.isEmpty() || Storage::identity(m_view) == m_viewMount);
}

void FileBrowser::fail() {
    m_current = {};
    m_failed = true;
    emit discarded();
    emit changed();
}

void FileBrowser::chooseFolder() {
    if (busy()) return;
    m_failed = false;
    m_picking = true;
    m_picker.open(false, true);
    emit changed();
}

void FileBrowser::showVault() {
    if (busy()) return;
    if (m_view.isEmpty()) return fail();
    start(m_view);
}

void FileBrowser::start(const QString &root) {
    if (!root.startsWith('/') || root == "/" || QDir::cleanPath(root) != root
        || QFile::decodeName(QFile::encodeName(root)) != root)
        return fail();
    for (const auto &part : root.split('/', Qt::SkipEmptyParts))
        if (!displayable(part)) return fail();
    Snapshot next;
    next.root = root;
    next.inside = !m_view.isEmpty() && (root == m_view || root.startsWith(m_view + '/'));
    if (next.inside) next.mount = m_viewMount;
    else if (root.startsWith(m_tools.runtime + "/Prokyon-")) return fail();
    emit discarded();
    scan(next);
}

void FileBrowser::enter(int index) {
    if (busy() || index < 0 || index >= m_current.rows.size()) return;
    const auto name = m_current.rows[index].toMap()["name"].toString();
    if (!m_current.children.contains(name)) return;
    auto next = m_current;
    next.steps.append(name);
    next.nodes.append(next.children.value(name));
    emit discarded();
    scan(next);
}

void FileBrowser::up() {
    if (busy() || !canGoUp()) return;
    auto next = m_current;
    next.steps.removeLast();
    next.nodes.removeLast();
    emit discarded();
    scan(next);
}

void FileBrowser::refresh() {
    if (!busy() && hasFolder()) scan(m_current);
}

bool FileBrowser::unchanged(int index) const {
    if (index < 0 || index >= m_current.rows.size()) return false;
    const auto row = m_current.rows[index].toMap();
    const auto expected = row["stamp"].toString();
    const auto location = fileDirectory();
    if (expected.isEmpty() || location.root.isEmpty()) return false;
    const int dir = openPath(AT_FDCWD, QFile::encodeName(location.root), O_PATH | O_DIRECTORY);
    if (dir < 0) return false;
    const auto closeDir = qScopeGuard([dir] { ::close(dir); });
    if (!location.matches(dir)) return false;
    const int item = openPath(dir, QFile::encodeName(row["name"].toString()), O_PATH | O_NOFOLLOW);
    if (item < 0) return false;
    const auto closeItem = qScopeGuard([item] { ::close(item); });
    struct stat st{};
    return ::fstat(item, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && stamp(st) == expected;
}

void FileBrowser::scan(Snapshot next) {
    if (!currentView()) return fail();
    next.children.clear();
    next.rows.clear();
    next.truncated = false;
    next.partial = false;
    next.hidden = 0;
    m_current = {};
    m_failed = false;
    m_scan = std::make_shared<std::atomic_bool>(false);
    auto *watcher = new QFutureWatcher<Snapshot>(this);
    connect(watcher, &QFutureWatcher<Snapshot>::finished, this, [this, watcher, token = m_scan] {
        watcher->deleteLater();
        if (token != m_scan) return; // A lock, navigation or new session superseded this scan.
        m_scan.reset();
        const auto result = watcher->result();
        if (result.root.isEmpty() || !currentView()) return fail();
        m_current = result;
        emit changed();
    });
    watcher->setFuture(QtConcurrent::run(&FileBrowser::readFolder, std::move(next), m_scan));
    emit changed();
}

FileBrowser::Snapshot FileBrowser::readFolder(Snapshot folder, const Cancellation &cancel) {
    if (cancel->load()) return {};
    const auto path = QFile::encodeName(folder.root);
    const int root = openPath(AT_FDCWD, path, O_PATH | O_DIRECTORY);
    if (root < 0) return {};
    const auto closeRoot = qScopeGuard([root] { ::close(root); });
    struct stat base{};
    const auto mount = Storage::identity(root);
    if (mount.isEmpty() || (!folder.mount.isEmpty() && mount != folder.mount) || ::fstat(root, &base))
        return {};
    folder.mount = mount;
    if (folder.nodes.isEmpty()) folder.nodes.append(Snapshot::Node{base.st_ino, base.st_dev});
    if (!folder.nodes.first().matches(base.st_ino, base.st_dev)) return {};

    const auto relative = folder.steps.isEmpty() ? QByteArray(".") : QFile::encodeName(folder.steps.join('/'));
    const int fd = openPath(root, relative, O_DIRECTORY | O_RDONLY);
    if (fd < 0) return {};
    DIR *stream = ::fdopendir(fd);
    if (!stream) {
        ::close(fd);
        return {};
    }
    const auto closeStream = qScopeGuard([stream] { ::closedir(stream); });
    struct stat dir{}, marker{};
    struct statfs filesystem{};
    if (::fstat(fd, &dir) || !folder.nodes.last().matches(dir.st_ino, dir.st_dev) || ::fstatfs(fd, &filesystem))
        return {};
    // Don't present the raw backing directory of a vault or backup as ordinary files.
    if (!folder.inside && (::fstatat(fd, "gocryptfs.conf", &marker, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT))
        return {};
    // An unrelated FUSE mount (e.g. the desktop document portal) can alias a
    // different filesystem, so do not infer a protection state for its items.
    const QString status = folder.inside ? "inside" : filesystem.f_type == FUSE_SUPER_MAGIC ? "unknown" : "outside";
    int examined = 0;
    for (;;) {
        if (cancel->load()) return {};
        errno = 0;
        const auto *entry = ::readdir(stream);
        if (!entry) {
            if (errno) return {};
            break;
        }
        if (++examined > 2048) {
            folder.truncated = folder.partial = true;
            break;
        }
        const QByteArray raw(entry->d_name);
        if (raw == "." || raw == "..") continue;
        const auto name = QFile::decodeName(raw);
        if (!displayable(name) || QFile::encodeName(name) != raw) {
            if (raw != ".prokyon-vault") ++folder.hidden;
            continue;
        }
        if (folder.rows.size() == 500) {
            folder.truncated = true;
            continue; // Keep counting the entries that are left out.
        }
        // O_PATH inspects metadata without opening devices, pipes or file contents.
        const int item = openPath(fd, raw, O_PATH | O_NOFOLLOW);
        struct stat st{};
        const bool known = item >= 0 && ::fstat(item, &st) == 0;
        if (item >= 0) ::close(item);
        const bool child = known && S_ISDIR(st.st_mode);
        const bool regular = known && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size >= 0;
        if (child) folder.children.insert(name, {st.st_ino, st.st_dev});
        folder.rows.append(QVariantMap{{"name", name}, {"folder", child}, {"size", qint64(regular ? st.st_size : -1)},
                                      {"status", child || regular ? status : QStringLiteral("unknown")},
                                      {"stamp", regular ? stamp(st) : QString()}});
    }
    std::sort(folder.rows.begin(), folder.rows.end(), [](const QVariant &a, const QVariant &b) {
        const auto left = a.toMap(), right = b.toMap();
        if (left["folder"] != right["folder"]) return left["folder"].toBool();
        return QString::localeAwareCompare(left["name"].toString(), right["name"].toString()) < 0;
    });
    // A folder may be renamed or replaced during enumeration. Do not publish
    // the old listing under the new name, even on the same mounted volume.
    if (cancel->load()) return {};
    const int current = openPath(AT_FDCWD, path, O_DIRECTORY | O_PATH);
    if (current < 0) return {};
    const auto closeCurrent = qScopeGuard([current] { ::close(current); });
    struct stat check{};
    if (Storage::identity(current) != mount || ::fstat(current, &check) || check.st_ino != base.st_ino || check.st_dev != base.st_dev)
        return {};
    const int target = openPath(current, relative, O_PATH | O_DIRECTORY);
    if (target < 0) return {};
    const auto closeTarget = qScopeGuard([target] { ::close(target); });
    if (::fstat(target, &check) || check.st_ino != dir.st_ino || check.st_dev != dir.st_dev) return {};
    return folder;
}
