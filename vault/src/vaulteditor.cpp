#include "vaulteditor.h"
#include "importfile.h"
#include "vaultwrite.h"
#include "workspace.h"

#include <QFile>
#include <QFutureWatcher>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QtConcurrentRun>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
int openPinned(int parent, const QByteArray &path, int flags) {
    open_how how{};
    how.flags = O_PATH | O_CLOEXEC | flags;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD) how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    return int(::syscall(SYS_openat2, parent, path.constData(), &how, sizeof(how)));
}

QString nextRevision(const QString &source, const QString &type, const QVariantList &rows) {
    QSet<QString> names;
    for (const auto &row : rows) names.insert(row.toMap().value("name").toString());
    QString stem = source.left(source.size() - type.size() - 1);
    static const QRegularExpression revision(R"( \(([1-9][0-9]{0,6})\)$)");
    const auto match = revision.match(stem);
    int version = 2;
    if (match.hasMatch()) {
        version = match.captured(1).toInt() + 1;
        stem.truncate(match.capturedStart());
    }
    for (;;) {
        const auto suffix = " (" + QString::number(version++) + ")." + type;
        auto proposal = stem + suffix;
        if (!VaultWrite::validName(proposal)) proposal = "Note" + suffix;
        if (!names.contains(proposal)) return proposal;
    }
}
} // namespace

struct VaultEditor::Read {
    explicit Read(QObject *parent) : watcher(new QFutureWatcher<bool>(parent)) {}
    QFutureWatcher<bool> *const watcher;
    std::atomic_bool cancelled{false};
    QByteArray bytes;
    ~Read() {
        if (!bytes.isEmpty() && bytes.isDetached()) ::explicit_bzero(bytes.data(), size_t(bytes.size()));
    }

    bool read(const Storage::Location &directory, const QString &name, const QString &stamp) {
        if (cancelled || !directory.current()) return false;
        const int dir = openPinned(AT_FDCWD, QFile::encodeName(directory.root), O_DIRECTORY);
        if (dir < 0) return false;
        const auto closeDir = qScopeGuard([dir] { ::close(dir); });
        if (!directory.matches(dir)) return false;
        // Inspect with O_PATH before opening any device, pipe or file for reading.
        const int entry = openPinned(dir, QFile::encodeName(name), O_NOFOLLOW);
        if (entry < 0) return false;
        const auto closeEntry = qScopeGuard([entry] { ::close(entry); });
        struct stat st{};
        const auto matches = [&](int fd) {
            return !::fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1
                && st.st_size >= 0 && st.st_size <= VaultWrite::MaxTextBytes
                && listedFileStamp(st) == stamp && Storage::identity(fd) == directory.mountId;
        };
        if (cancelled || !matches(entry)) return false;
        const int fd = ::open("/proc/self/fd/" + QByteArray::number(entry), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) return false;
        const auto closeFile = qScopeGuard([fd] { ::close(fd); });
        if (!matches(fd)) return false;
        bytes.resize(st.st_size);
        qsizetype offset = 0;
        while (offset < bytes.size()) {
            if (cancelled) return false;
            const auto n = ::read(fd, bytes.data() + offset, qMin<qsizetype>(65536, bytes.size() - offset));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            offset += n;
        }
        return !cancelled && matches(fd) && directory.current();
    }
};

VaultEditor::VaultEditor(Workspace *desk) : m_desk(desk) {
    connect(desk, &Workspace::reset, this, &VaultEditor::clear);
    connect(desk->vault(), &FileBrowser::discarded, this, &VaultEditor::clear);
    connect(desk, &Workspace::saved, this, [this] {
        if (m_saving) clear();
    });
    connect(desk, &Workspace::changed, this, [this] {
        if (m_saving && !m_desk->running() && m_desk->error()) {
            m_saving = false;
            fail(m_desk->notice());
        }
    });
}

VaultEditor::~VaultEditor() {
    clear();
}

void VaultEditor::clear() {
    if (!m_document && !m_read && m_source.isEmpty() && m_error.isEmpty()) return;
    if (m_read) {
        // The worker owns the open directory and file until read() returns.
        // It never calls into the GUI, so lock can join it before unmounting.
        m_read->cancelled = true;
        m_read->watcher->waitForFinished();
        delete m_read->watcher;
        m_read.reset();
    }
    m_ready = m_saving = m_conflict = m_bom = m_crlf = false;
    m_directory = {};
    m_source.clear();
    m_type.clear();
    m_stamp.clear();
    m_error.clear();
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
        m_document->clear();
        m_document->clearUndoRedoStacks();
        m_document->setModified(false);
        m_document.clear();
    }
    emit changed();
    emit dismissed();
}

bool VaultEditor::current() const {
    const auto *browser = m_desk->vault();
    const auto folder = browser->fileDirectory();
    return browser->inVault() && m_desk->authorized(folder)
        && folder.root == m_directory.root && folder.mountId == m_directory.mountId
        && folder.device == m_directory.device && folder.inode == m_directory.inode;
}

bool VaultEditor::unchanged() const {
    const auto *browser = m_desk->vault();
    const auto rows = browser->rows();
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows[i].toMap();
        if (row.value("name") == m_source)
            return row.value("stamp") == m_stamp && browser->unchanged(i);
    }
    return false;
}

void VaultEditor::fail(const QString &message) {
    m_error = message;
    emit changed();
}

void VaultEditor::load(int index, QQuickTextDocument *document) {
    if (busy() || m_document) return;
    if (!document || !document->textDocument()) return fail(tr("Editor unavailable."));
    m_document = document->textDocument();
    auto *browser = m_desk->vault();
    m_directory = browser->fileDirectory();
    const auto row = browser->rows().value(index).toMap();
    const auto name = row.value("name").toString();
    const auto type = name.section('.', -1).toLower();
    if (type != "txt" && type != "md" && type != "markdown")
        return fail(tr("Choose a UTF-8 text or Markdown file."));
    if (row.value("size").toLongLong() > VaultWrite::MaxTextBytes)
        return fail(tr("This file is larger than the editor’s 1 MiB limit."));
    if (!VaultWrite::validName(name) || !name.contains('.') || !current() || !browser->unchanged(index))
        return fail(tr("Select an unchanged file in the unlocked vault."));
    m_source = name;
    m_type = type;
    m_stamp = row.value("stamp").toString();
    m_read = std::make_shared<Read>(this);
    auto *watcher = m_read->watcher;
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, job=m_read] {
        watcher->deleteLater();
        if (m_read != job) return;
        m_read.reset();
        if (!m_document || !watcher->result() || !current() || !unchanged())
            return fail(tr("The file changed or became unavailable. Refresh the folder and try again."));
        finish(job);
    });
    watcher->setFuture(QtConcurrent::run([job=m_read, folder=m_directory, name, stamp=m_stamp] {
        return job->read(folder, name, stamp);
    }));
    emit changed();
}

void VaultEditor::finish(const std::shared_ptr<Read> &job) {
    auto &bytes = job->bytes;
    if (!bytes.isValidUtf8() || bytes.contains('\0'))
        return fail(tr("Only UTF-8 text and Markdown are supported."));
    m_bom = bytes.startsWith("\xef\xbb\xbf");
    m_crlf = bytes.contains('\r');
    QString content = QString::fromUtf8(bytes);
    if (m_crlf) {
        content.replace("\r\n", "\n");
        if (content.contains('\r') || bytes.count('\r') != bytes.count('\n'))
            return fail(tr("Use consistent LF or CRLF line endings."));
    }
    // Render only plain text and reject anything Qt would silently normalize.
    m_document->setPlainText(content);
    if (content.contains(QChar::ParagraphSeparator) ||
        m_document->toRawText().replace(QChar::ParagraphSeparator, '\n') != content) {
        m_document->clear();
        return fail(tr("This text cannot be edited without changing its formatting."));
    }
    m_document->setModified(false);
    connect(m_document, &QTextDocument::modificationChanged, this, &VaultEditor::changed);
    m_ready = true;
    emit changed();
    emit loaded(nextRevision(m_source, m_type, m_desk->vault()->rows()));
}

void VaultEditor::save(const QString &name) {
    if (!ready() || busy()) return;
    if (!VaultWrite::validName(name) || name == m_source || !name.endsWith('.' + m_type))
        return fail(tr("Choose a new filename ending in .%1.").arg(m_type));
    if (!current()) return fail(tr("The vault folder is unavailable. No revision saved."));
    if (!m_conflict && !unchanged()) {
        m_conflict = true;
        return fail(tr("The original changed. Save a separate copy to keep your edits."));
    }
    if (m_document->characterCount() - 1 > VaultWrite::MaxTextBytes)
        return fail(tr("Keep the revision within 1 MiB."));
    auto text = m_document->toRawText();
    text.replace(QChar::ParagraphSeparator, '\n');
    if (m_crlf) text.replace("\n", "\r\n");
    if (m_bom) text.prepend(QChar::ByteOrderMark);
    // Delegate publication and verification to the same non-replacing writer
    // used by New file. The original is never a publication target.
    if (!m_desk->beginDraft()) return fail(m_desk->notice());
    m_error.clear();
    m_saving = true;
    if (!m_desk->save(name, m_type, text)) {
        m_saving = false;
        return fail(m_desk->notice());
    }
    emit changed();
}
