#include "../compute/childprocess.h"
#include "unifiedcontroller.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QDir>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

namespace {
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
        endSession(tr("The operation timed out. Create a new example to try again."));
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

bool UnifiedController::start() {
    const QFileInfo python(m_python), script(m_script);
    if (!python.isAbsolute() || !python.isFile() || !python.isExecutable()
        || !script.isAbsolute() || !script.isFile() || !script.isReadable()) {
        endSession(tr("The local preview tools are unavailable in this build."));
        return false;
    }
    m_bridge = new QProcess(this);
    Prokyon::prepareChild(*m_bridge);
    m_bridge->setWorkingDirectory(script.absolutePath());
    m_bridge->setStandardErrorFile(QProcess::nullDevice());
    connect(m_bridge, &QProcess::readyReadStandardOutput, this, &UnifiedController::receive);
    const auto failed = [this] {
        endSession(tr("The local preview stopped. Create a new example to continue."));
    };
    connect(m_bridge, &QProcess::errorOccurred, this, failed);
    connect(m_bridge, &QProcess::finished, this, failed);
    // Keep the virtual environment's executable path intact, including symlinks.
    m_bridge->start(m_python, {"-I", "-B", m_script, "--bin-dir", QCoreApplication::applicationDirPath()});
    return m_bridge != nullptr;
}

void UnifiedController::setPrivateMode(bool enabled) {
    if (m_private == enabled) return;
    if (busy()) {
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
    if (busy()) return false;
    const bool allowed = (m_phase == "empty" && action == "create")
        || (m_phase == "ready" && (action == "verify" || action == "recover"
                                   || (m_private && !m_releaseUsed && action == "preview")))
        || (m_private && m_phase == "pending" && action == "approve")
        || (m_private && m_phase == "approved" && action == "release")
        || (action == "revoke" && (m_phase == "pending" || m_phase == "approved" || m_phase == "released"));
    if (!allowed) return false;
    if (!m_bridge && (action != "create" || !start())) return false;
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

void UnifiedController::receive() {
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
    endSession(tr("Unexpected reply. The example was closed."));
}

bool UnifiedController::accept(const QJsonObject &reply) {
    const QString expected = m_action == "preview" ? "pending" : m_action == "approve" ? "approved"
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
    if (m_action != "create" && (generation != m_generation || codec != m_codec
                                 || bytes != m_bytes || stored != m_stored))
        return false;
    // Confirm the selected operation before showing the broker's full preview.
    if (m_action == "preview" && !preview.startsWith(formula() + " · "))
        return false;
    // The owner must release the exact request displayed at approval.
    if ((m_action == "approve" || m_action == "release") && preview != m_preview)
        return false;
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
            QTimer::singleShot(3000, process, &QProcess::kill);
        }
    }
    m_action.clear();
    m_line.clear();
    m_preview.clear();
    m_result.clear();
    m_generation.clear();
    m_codec.clear();
    m_private = false;
    m_operation = "sum";
    m_releaseUsed = false;
    m_bytes = m_stored = m_pieces = 0;
    m_phase = "empty";
    m_note = message;
    emit changed();
}
