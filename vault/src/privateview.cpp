#include "privateview.h"
#include "backend.h"
#include "../compute/childprocess.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>

#include <algorithm>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utility>

namespace {
constexpr int SessionMs = 5 * 60 * 1000;
constexpr int RequestMs = 20000;
constexpr int NoteLimit = 1 << 20;
constexpr int ReplyLimit = 8 << 20; // Includes JSON escaping and the final newline.

// Count time asleep as well. The desktop's suspend handler also calls autoLock().
qint64 bootMs() {
    timespec ts{};
    if (::clock_gettime(CLOCK_BOOTTIME, &ts)) return -1;
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool verifiedEngine(QFile &file) {
#if defined(PRIVATE_ENGINE_PATH) && defined(PRIVATE_ENGINE_SHA256)
    const auto dir = QCoreApplication::applicationDirPath();
    const auto path = dir == QStringLiteral(PROKYON_BUILD_DIR) ? QStringLiteral(PRIVATE_ENGINE_PATH)
        : QDir::cleanPath(dir + "/../lib/prokyon-personal/private-view");
    if (!QDir::isAbsolutePath(path)) return false;
    const int fd = ::open(QFile::encodeName(path), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return false;
    }
    struct stat st{};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return fd >= 3 && !::fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0
        && st.st_size <= 64 * 1024 * 1024 && !(st.st_mode & (S_ISUID | S_ISGID | S_IWOTH))
        && !::faccessat(fd, "", X_OK, AT_EMPTY_PATH | AT_EACCESS)
        && hash.addData(&file) && file.error() == QFile::NoError && hash.result().toHex() == PRIVATE_ENGINE_SHA256;
#else
    Q_UNUSED(file)
    return false;
#endif
}

void wipe(QByteArray &data) {
    if (!data.isEmpty() && data.isDetached()) ::explicit_bzero(data.data(), size_t(data.size()));
    data.clear();
}

bool supported(const QString &name, qint64 size) {
    return size <= NoteLimit && !name.startsWith('.') && name.toUtf8().size() <= 175
        && (name.endsWith(".txt", Qt::CaseInsensitive) || name.endsWith(".md", Qt::CaseInsensitive)
            || name.endsWith(".markdown", Qt::CaseInsensitive));
}
}

PrivateView::PrivateView(Backend *backend) : m_app(backend) {
    QFile engine;
    m_available = verifiedEngine(engine);
    m_watch.setInterval(1000);
    connect(&m_watch, &QTimer::timeout, this, &PrivateView::check);
    connect(backend, &Backend::changed, this, &PrivateView::check);
    connect(backend, &Backend::accessEnding, this, &PrivateView::stop);
    connect(backend, &Backend::clearFields, this, &PrivateView::stop);
    connect(backend, &Backend::lockdownChanged, this, &PrivateView::stop);
}

PrivateView::~PrivateView() {
    // Backend members may already be destructed. Never notify them here.
    release();
    for (auto *child : findChildren<QProcess *>())
        if (child->state() != QProcess::NotRunning) child->waitForFinished(1000);
}

bool PrivateView::begin() {
    if (active() || !available() || !m_app->ready() || !m_app->exists() || m_app->m_selectedKey.isEmpty())
        return false;
    const auto now = bootMs();
    const auto target = m_app->m_selected;
    struct stat st{};
    if (now < 0 || ::lstat(QFile::encodeName(target.cipher()), &st) || !S_ISDIR(st.st_mode) || !st.st_ino)
        return false;
    m_target = target;
    m_cipher = {target.cipher(), target.mountId, st.st_ino, st.st_dev};
    m_key = m_app->m_selectedKey;
    m_expires = now + SessionMs;
    if (!current()) return false;
    m_step = Prompt;
    m_app->terminalAccess()->revoke();
    m_watch.start();
    emit changed();
    return active();
}

bool PrivateView::current() const {
    // The prompt itself now owns the backend's busy state. Check the
    // independent prerequisites again, including the live mount table.
    const auto now = bootMs();
    const auto &selected = m_app->m_selected;
    if (now < 0 || now >= m_expires || m_app->lockdown() || m_app->m_closing || m_app->m_lockAfter
        || m_app->m_action != Backend::None || m_app->m_single.busy() || m_app->m_protection.busy()
        || !m_app->known() || m_app->mounted() || !m_app->exists() || !m_app->m_connected
        || !m_app->m_writable || !m_app->engineReady() || m_app->m_selectedKey != m_key
        || selected.root != m_target.root || selected.mountId != m_target.mountId
        || selected.inode != m_target.inode || selected.device != m_target.device)
        return false;
    const auto view = Storage::view(m_app->m_tools);
    return view.known && !view.open() && m_cipher.current() && Storage::inspect(m_target) == Storage::State::Ready
        && VaultCatalog::keyFor(m_target) == m_key;
}

void PrivateView::check() {
    if (!active()) return;
    if (!current()) return stop();
    if (busy() && bootMs() >= m_deadline)
        fail(tr("Private view timed out. Check the drive and try again."));
}

void PrivateView::release() {
    if (auto *child = std::exchange(m_process, nullptr)) {
        child->disconnect(this);
        if (child->state() == QProcess::NotRunning) {
            child->deleteLater();
        } else {
            connect(child, &QProcess::finished, child, &QObject::deleteLater);
            connect(child, &QProcess::errorOccurred, child, [child](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) child->deleteLater();
            });
            child->kill();
        }
    }
    wipe(m_output);
    m_entries.clear();
    m_dir.clear();
    m_name.clear();
    m_blocks.clear();
}

void PrivateView::stop() {
    if (!active()) return;
    const bool pending = m_step == Opening;
    m_step = Closed;
    m_watch.stop();
    release();
    m_target = m_cipher = {};
    m_key.clear();
    m_error.clear();
    if (pending) m_app->refreshLimit(); // Cancellation never rolls back a reservation.
    emit changed();
}

void PrivateView::fail(const QString &message) {
    if (!active()) return;
    if (!current()) return stop();
    release();
    m_step = Prompt;
    m_app->refreshLimit();
    m_error = message;
    emit changed();
}

void PrivateView::unlock(const QString &password) {
    if (m_step != Prompt) return;
    if (!current()) return stop();
    if (m_app->unlockPaused()) return;
    auto utf8 = password.size() <= 255 ? password.toUtf8() : QByteArray{};
    const auto clear = qScopeGuard([&] { wipe(utf8); });
    if (!password.isValidUtf16() || QStringView(password).trimmed().isEmpty()
        || !Storage::validPassphrase(utf8, false))
        return fail(tr("Enter your passphrase on one line, up to 255 UTF-8 bytes."));
    QFile engine;
    if (!verifiedEngine(engine)) {
        m_available = false;
        return fail(tr("Could not verify the private viewer. Check the installation."));
    }
    if (!current()) return stop();
    if (!UnlockLimit::reserve(m_app->m_tools.runtime, m_key))
        return fail(tr("Could not start an unlock attempt. Check the attempt limit."));

    auto *child = m_process = new QProcess(this);
    Prokyon::prepareChild(*child);
    child->setWorkingDirectory("/");
    child->setStandardErrorFile(QProcess::nullDevice());
    // Execute the exact descriptor we hashed. FD 3 closes on successful
    // exec. Only the private stdin/stdout and discarded stderr survive.
    auto params = child->unixProcessParameters();
    params.lowestFileDescriptorToClose = 4;
    child->setUnixProcessParameters(params);
    child->setChildProcessModifier([child, fd=engine.handle(), parent=::getpid()] {
        if ((fd != 3 && ::dup3(fd, 3, O_CLOEXEC) < 0)
            || ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)
            || ::prctl(PR_SET_PDEATHSIG, SIGKILL) || ::getppid() != parent)
            child->failChildProcessModifier("private view", errno);
    });
    connect(child, &QProcess::readyReadStandardOutput, this, &PrivateView::receive);
    const auto ended = [this, child] {
        if (m_process == child) fail(tr("The private viewer stopped. Check the vault and try again."));
    };
    connect(child, &QProcess::errorOccurred, this, ended);
    connect(child, &QProcess::finished, this, ended);
    child->start("/proc/self/fd/3", {});
    if (m_process == child)
        send(Opening, {{"Op", "open"}, {"Parent", m_target.root}, {"Password", password}});
}

void PrivateView::send(Step step, const QJsonObject &request) {
    m_error.clear();
    m_step = step;
    m_deadline = bootMs() + RequestMs;
    auto line = QJsonDocument(request).toJson(QJsonDocument::Compact);
    line.append('\n');
    const auto count = m_process->write(line.constData(), line.size());
    const bool sent = count == line.size();
    wipe(line);
    if (!sent) return fail(tr("Could not contact the private viewer."));
    emit changed();
}

void PrivateView::list() {
    m_entries.clear();
    send(Listing, {{"Op", "list"}, {"Dir", QJsonArray::fromStringList(m_dir)}});
}

void PrivateView::choose(int index) {
    if (m_step != Browsing || index < 0 || index >= m_entries.size()) return;
    if (!current()) return stop();
    const auto item = m_entries.at(index).toMap();
    if (!item.value("supported").toBool()) return;
    const auto name = item.value("name").toString();
    if (item.value("folder").toBool()) {
        m_dir.append(name);
        return list();
    }
    m_name = name;
    send(Reading, {{"Op", "read"}, {"Dir", QJsonArray::fromStringList(m_dir)}, {"Name", name}});
}

void PrivateView::back() {
    if (m_step != Showing && m_step != Browsing) return;
    if (!current()) return stop();
    if (m_step == Showing) {
        m_blocks.clear();
        m_name.clear();
        m_step = Browsing;
        emit changed();
    } else if (!m_dir.isEmpty()) {
        m_dir.removeLast();
        list();
    }
}

void PrivateView::receive() {
    if (!m_process) return;
    const auto invalid = tr("Could not verify the private viewer’s response.");
    if (!busy() || m_process->bytesAvailable() > ReplyLimit - m_output.size()) return fail(invalid);
    const auto start = m_output.size();
    m_output += m_process->readAllStandardOutput();
    const auto newline = m_output.indexOf('\n', start);
    if (newline < 0) return;
    if (newline != m_output.size() - 1 || !m_output.isValidUtf8()) return fail(invalid);
    const auto reply = QJsonDocument::fromJson(m_output).object();
    wipe(m_output);
    check();
    if (!busy()) return;
    if (!reply.value("ok").isBool()) return fail(invalid);
    if (!reply.value("ok").toBool()) {
        if (m_step == Opening) return fail(tr("Could not open this vault. Check the passphrase and close other sessions."));
        if (m_step == Listing) return fail(tr("Could not verify this folder. Check the drive and file types."));
        m_name.clear();
        m_error = tr("Could not verify this note. Choose an unchanged UTF-8 text file up to 1 MiB.");
        m_step = Browsing;
    } else if (m_step == Opening) {
        UnlockLimit::clear(m_app->m_tools.runtime, m_key);
        m_app->refreshLimit();
        return list();
    } else if (m_step == Listing) {
        if (!loadEntries(reply)) return fail(invalid);
        m_step = Browsing;
    } else {
        if (!loadText(reply)) return fail(invalid);
        m_step = Showing;
    }
    check();
    if (active()) emit changed();
}

bool PrivateView::loadEntries(const QJsonObject &reply) {
    const auto entries = reply.value("entries");
    if (!entries.isArray() || entries.toArray().size() > 20000) return false;
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    for (const auto &value : entries.toArray()) {
        const auto item = value.toObject();
        const auto name = item.value("name").toString();
        const auto size = item.value("size").toInteger(-1);
        if (!item.value("folder").isBool() || size < 0 || !name.isValidUtf16() || name.trimmed().isEmpty()
            || name == "." || name == ".." || name.contains('/') || name.contains(controls) || name.toUtf8().size() > 255)
            return false;
        const bool folder = item.value("folder").toBool();
        m_entries.append(QVariantMap{{"name", name}, {"folder", folder},
                                     {"supported", folder ? m_dir.size() < 64 : supported(name, size)}});
    }
    std::sort(m_entries.begin(), m_entries.end(), [](const QVariant &a, const QVariant &b) {
        const auto left = a.toMap(), right = b.toMap();
        if (left.value("folder") != right.value("folder")) return left.value("folder").toBool();
        return left.value("name").toString().compare(right.value("name").toString(), Qt::CaseInsensitive) < 0;
    });
    return true;
}

bool PrivateView::loadText(const QJsonObject &reply) {
    const auto value = reply.value("text");
    if (!value.isString()) return false;
    auto text = value.toString();
    if (!text.isValidUtf16() || text.contains(QChar::Null) || text.toUtf8().size() > NoteLimit) return false;
    // Virtualize long notes. Bound the text laid out in any single QML item,
    // preferring natural line breaks and preserving empty paragraphs.
    text.replace("\r\n", "\n");
    constexpr int chunk = 4096;
    qsizetype start = 0;
    while (start + chunk < text.size()) {
        const auto newline = QStringView(text).sliced(start, chunk + 1).lastIndexOf('\n');
        auto end = start + (newline < 0 ? chunk : newline);
        if (text.at(end).isLowSurrogate()) --end;
        m_blocks.append(text.sliced(start, end - start));
        start = end + (text.at(end) == '\n');
    }
    if (!text.isEmpty()) m_blocks.append(text.sliced(start));
    return true;
}
