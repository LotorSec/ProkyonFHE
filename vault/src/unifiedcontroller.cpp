#include "../compute/childprocess.h"
#include "unifiedcontroller.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>

#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
constexpr int consentSeconds = 300; // prokyon.consent.LIFETIME

// Fixed public desktop choices. These must match the broker's scalar operations.
#ifdef UNIFIED_PACKAGED
QString runtimeFile(const QString &relative) {
    return QDir::cleanPath(QCoreApplication::applicationDirPath()
                           + "/../opt/prokyon-pq/0.3.0/runtime/" + relative);
}
#endif
const QHash<QString, QString> formulas{
    {"sum", "sum(value)"},
    {"count", "sum(flag)"},
    {"weighted", "sum(0.75 × value + 0.25 × other)"},
    {"average", "mean(value)"},
};
}

UnifiedController::UnifiedController(QObject *parent)
#if defined(UNIFIED_PYTHON) && defined(UNIFIED_SCRIPT)
    : UnifiedController(QStringLiteral(UNIFIED_PYTHON), QStringLiteral(UNIFIED_SCRIPT), parent) {}
#elif defined(UNIFIED_PACKAGED)
    : UnifiedController(runtimeFile("bin/python3"),
                        runtimeFile("lib/python3.14/site-packages/tools/desktop_bridge.py"), parent) {}
#else
    : UnifiedController({}, {}, parent) {}
#endif

UnifiedController::UnifiedController(QString python, QString script, QObject *parent)
    : QObject(parent), m_python(std::move(python)), m_script(std::move(script)) {
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(60000);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        endSession(tr("The operation timed out. Start a new session to try again."));
    });
    // Check elapsed time as well as wall time, including after suspend.
    m_expiry.setInterval(1000);
    connect(&m_expiry, &QTimer::timeout, this, &UnifiedController::expireIfNeeded);
    connect(&m_picker, &Picker::chosen, this, &UnifiedController::selected);
    connect(&m_picker, &Picker::cancelled, this, [this] {
        if (m_action != "pick") return;
        m_action.clear();
        emit changed();
    });
    connect(&m_picker, &Picker::failed, this, [this] {
        if (m_action == "pick") endSession(tr("Could not select a local file."));
    });
}

UnifiedController::~UnifiedController() {
    close();
    // At application shutdown there may be no event loop left for deferred
    // cleanup. Allow the bridge to close its temporary directory on EOF.
    for (auto *process : findChildren<QProcess *>()) {
        if (process->state() != QProcess::NotRunning && !process->waitForFinished(1500)) {
            process->kill();
            process->waitForFinished(1000);
        }
    }
}

void UnifiedController::setLockdown(bool enabled) {
    if (enabled == m_lockdown) return;
    m_lockdown = enabled;
    if (enabled) close();
    else emit changed();
}

void UnifiedController::chooseFile() {
    if (m_lockdown || busy() || !m_private || m_phase != "empty") return;
    m_action = "pick";
    m_note.clear();
    emit changed();
    m_picker.open(false, false, tr("Choose a JSON array of integers"));
}

void UnifiedController::selected(const QString &path) {
    if (m_lockdown || m_action != "pick" || !m_private || m_phase != "empty") return;
    static const QRegularExpression controls("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
    if (!path.startsWith('/') || path.toUtf8().size() >= 4096 || path.contains(controls)
        || !path.endsWith(".json", Qt::CaseInsensitive) || QDir::cleanPath(path) != path
        || path.contains("/.prokyon-vault/") || path.contains("/.prokyon-recovery/")
        || QFile::decodeName(QFile::encodeName(path)) != path) {
        endSession(tr("Choose a regular local .json file outside the hidden vault directories."));
        return;
    }
    m_fileName = QFileInfo(path).fileName();
    if (start(path)) send("import");
}

bool UnifiedController::start(const QString &path) {
    const QFileInfo python(m_python), script(m_script);
    if (!python.isAbsolute() || !python.isFile() || !python.isExecutable()
        || !script.isAbsolute() || !script.isFile() || !script.isReadable()) {
        endSession(tr("The local preview tools are unavailable in this build."));
        return false;
    }
    QStringList args{"-I", "-B", m_script, "--bin-dir", QCoreApplication::applicationDirPath()};
    if (!path.isEmpty()) {
#if defined(UNIFIED_BRIDGE_SHA256) && defined(UNIFIED_COUNT_SHA256)
        QFile bridge(m_script);
        if (script.isSymLink() || script.size() > 1024 * 1024 || !bridge.open(QIODevice::ReadOnly)
            || QCryptographicHash::hash(bridge.read(1024 * 1024 + 1), QCryptographicHash::Sha256).toHex()
                != UNIFIED_BRIDGE_SHA256 || bridge.error() != QFile::NoError) {
            endSession(tr("The local file calculation tool could not be verified."));
            return false;
        }
        args << "--file-total-sha256" << QStringLiteral(UNIFIED_COUNT_SHA256);
#else
        endSession(tr("This build has no verified CPU tool for encrypted totals."));
        return false;
#endif
    }
    m_bridge = new QProcess(this);
    Prokyon::prepareChild(*m_bridge);
    if (!path.isEmpty()) {
        // Open in the child, without following links at any level. O_PATH
        // allows the bridge to reject devices and FIFOs before reading.
        auto params = m_bridge->unixProcessParameters();
        params.lowestFileDescriptorToClose = 4;
        m_bridge->setUnixProcessParameters(params);
        m_bridge->setChildProcessModifier([process = m_bridge, input = QFile::encodeName(path)] {
            open_how how{};
            how.flags = O_PATH;
            how.resolve = RESOLVE_NO_SYMLINKS;
            const int fd = int(::syscall(SYS_openat2, AT_FDCWD, input.constData(), &how, sizeof(how)));
            if (fd < 0 || ::dup2(fd, 3) < 0) process->failChildProcessModifier("open", errno);
        });
    }
    m_bridge->setWorkingDirectory(script.absolutePath());
    m_bridge->setStandardErrorFile(QProcess::nullDevice());
    connect(m_bridge, &QProcess::readyReadStandardOutput, this, &UnifiedController::receive);
    const auto failed = [this] {
        endSession(tr("The local preview stopped. Start a new session to continue."));
    };
    connect(m_bridge, &QProcess::errorOccurred, this, failed);
    connect(m_bridge, &QProcess::finished, this, failed);
    // Keep the virtual environment's executable path intact, including symlinks.
    m_bridge->start(m_python, args);
    return m_bridge != nullptr;
}

void UnifiedController::setPrivateMode(bool enabled) {
    if (m_lockdown || m_private == enabled) return;
    if (busy() || !m_fileName.isEmpty()) {
        // A result may already be on its way. Never show it after leaving.
        if (!enabled) close();
        return;
    }
    m_private = enabled;
    if (!enabled && (m_phase == "pending" || m_phase == "approved" || m_phase == "released")) {
        request("revoke");
        return;
    }
    emit changed();
}

QString UnifiedController::formula() const {
    return formulas.value(m_operation);
}

void UnifiedController::setOperation(const QString &operation) {
    if (busy() || !m_private || m_phase != "ready" || m_releaseUsed
        || operation == m_operation || !formulas.contains(operation))
        return;
    m_operation = operation;
    emit changed();
}

bool UnifiedController::request(const QString &action) {
    if (m_lockdown || busy() || expireIfNeeded()) return false;
    const bool allowed = (m_phase == "empty" && action == "create")
        || (m_phase == "ready" && (action == "verify" || action == "recover"
                                   || (m_private && !m_releaseUsed && action == "preview")))
        || (m_private && m_phase == "pending" && action == "approve")
        || (m_private && m_phase == "approved" && action == "release")
        || (action == "revoke" && (m_phase == "pending" || m_phase == "approved" || m_phase == "released"));
    if (!allowed) return false;
    if (action == "revoke" && !m_fileName.isEmpty()) {
        close();
        return true;
    }
    if (!m_bridge && (action != "create" || !start())) return false;
    return send(action);
}

bool UnifiedController::send(const QString &action) {
    if (action == "preview" || action == "import") {
        m_until = QDateTime::currentSecsSinceEpoch() + consentSeconds;
        m_lifetime.setRemainingTime(consentSeconds * 1000);
        m_expiry.start();
    }
    if (action == "revoke") {
        m_preview.clear();
        m_result.clear();
    }
    m_action = action;
    m_note.clear();
    m_deadline.start();
    const QString command = action == "preview" && m_operation != "sum" ? "preview-" + m_operation : action;
    const auto line = QJsonDocument(QJsonObject{{"action", command}}).toJson(QJsonDocument::Compact) + '\n';
    if (m_bridge->write(line) != line.size()) {
        endSession(tr("Could not contact the local preview."));
        return false;
    }
    emit changed();
    return true;
}

bool UnifiedController::expireIfNeeded() {
    if (!m_expiry.isActive() || (!m_lifetime.hasExpired() && QDateTime::currentSecsSinceEpoch() < m_until))
        return false;
    endSession(tr("The five-minute window ended. The request and answer were cleared."));
    return true;
}

void UnifiedController::receive() {
    if (expireIfNeeded()) return;
    constexpr qsizetype maxFrame = 16384;
    m_line += m_bridge->read(maxFrame + 1 - m_line.size());
    if (busy() && m_line.size() <= maxFrame) {
        const auto newline = m_line.indexOf('\n');
        if (newline < 0) return;
        if (newline + 1 == m_line.size()) {
            const auto response = QJsonDocument::fromJson(m_line).object();
            m_line.clear();
            if (response.value("ok").isBool() && !response.value("ok").toBool()) {
                endSession(response.value("note").toString(tr("The operation was declined.")));
                return;
            }
            if (accept(response)) {
                m_deadline.stop();
                m_action.clear();
                emit changed();
                return;
            }
        }
    }
    endSession(tr("Unexpected reply. The session was closed."));
}

bool UnifiedController::accept(const QJsonObject &reply) {
    const bool starting = m_action == "create" || m_action == "import";
    const QString expected = m_action == "preview" || m_action == "import" ? "pending" : m_action == "approve" ? "approved"
        : m_action == "release" ? "released" : "ready";
    const QString generation = reply.value("generation").toString();
    const QString codec = reply.value("codec").toString();
    const qint64 bytes = reply.value("bytes").toInteger();
    const qint64 stored = reply.value("stored").toInteger();
    const int pieces = reply.value("pieces").toInt();
    const QString preview = reply.value("preview").toString();
    const QString result = reply.value("result").toString();
    if (!reply.value("ok").toBool() || reply.value("state").toString() != expected
        || generation.isEmpty() || codec.isEmpty() || bytes <= 0 || stored <= 0 || pieces != 9
        || !reply.value("note").isString() || !reply.value("preview").isString()
        || !reply.value("result").isString() || (expected == "released") == result.isEmpty()
        || (expected == "ready") != preview.isEmpty())
        return false;
    if (!starting && (generation != m_generation || codec != m_codec || bytes != m_bytes || stored != m_stored))
        return false;
    // Confirm the selected operation before showing the broker's full preview.
    if (m_action == "preview" && !preview.startsWith(formula() + " · "))
        return false;
    // The owner must release the exact request displayed at approval.
    if ((m_action == "approve" || m_action == "release") && preview != m_preview)
        return false;
    if (!m_fileName.isEmpty()) {
        const int rows = reply.value("rows").toInt();
        if (rows < 8 || rows > 4096 || (!starting && rows != m_rows) || bytes > 512 * 1024
            || !preview.startsWith(QStringLiteral("sum(value) · %1 rows · value\n").arg(rows))
            || !preview.contains("\nGeneration " + generation))
            return false;
        if (expected == "released") {
            bool ok = false;
            const auto total = result.toUInt(&ok);
            if (!ok || total > unsigned(rows) * 65535 || result != QString::number(total)) return false;
        }
        m_rows = rows;
    }
    if (m_action == "revoke") m_expiry.stop();
    m_phase = expected;
    if (m_action == "release") m_releaseUsed = true;
    m_generation = generation;
    m_codec = codec;
    m_bytes = bytes;
    m_stored = stored;
    m_pieces = pieces;
    m_note = reply.value("note").toString();
    m_preview = preview;
    m_result = result;
    return true;
}

void UnifiedController::close() {
    endSession({});
}

void UnifiedController::endSession(const QString &message) {
    m_deadline.stop();
    m_expiry.stop();
    const bool interrupted = busy();
    m_action.clear();
    m_picker.cancel();
    if (m_bridge) {
        // Detach immediately so a late response cannot repopulate the UI.
        auto *process = m_bridge;
        m_bridge = nullptr;
        process->disconnect(this);
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
        } else {
            connect(process, &QProcess::finished, process, &QObject::deleteLater);
            process->closeWriteChannel();
            if (interrupted && process->state() == QProcess::Running) process->terminate();
            QTimer::singleShot(3000, process, &QProcess::kill);
        }
    }
    m_fileName.clear();
    m_line.clear();
    m_preview.clear();
    m_result.clear();
    m_generation.clear();
    m_codec.clear();
    m_private = false;
    m_operation = "sum";
    m_releaseUsed = false;
    m_bytes = m_stored = m_pieces = m_rows = 0;
    m_phase = "empty";
    m_note = message;
    emit changed();
}
