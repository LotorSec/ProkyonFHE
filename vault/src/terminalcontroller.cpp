#include "terminalcontroller.h"
#include "backend.h"
#include "secretbuffer.h"
#include "theme.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QJsonObject>
#include <QStringDecoder>
#include <QTimer>
#include <new>

namespace {
QString target(const Backend &backend) {
    const auto id = backend.external() || backend.folderVault() ? backend.selectedId() : QStringLiteral("home");
    if (id.isEmpty()) return {};
    // A folder ID is a stable bookmark. Also bind the prompt to the actual
    // directory, including a new location that has no vault fingerprint yet.
    const auto location = backend.folderVault() ? id + ":" + backend.folderIdentity() : id;
    return location + ":" + backend.currentVault()["key"].toString();
}

QJsonObject failure(const QString &reason) {
    return {{"ok", false}, {"error", reason}};
}

QJsonObject listing(const FileBrowser *files) {
    if (files->failed() || !files->hasFolder()) return failure("No readable folder. Select a folder or unlock a vault.");
    QJsonArray rows;
    for (const auto &entry : files->rows()) {
        auto row = QJsonObject::fromVariantMap(entry.toMap());
        row.remove("stamp"); // Local identity for pending UI choices only.
        rows.append(row);
    }
    return {{"ok", true}, {"folder", files->folder()}, {"inVault", files->inVault()},
            {"truncated", files->truncated()}, {"rows", rows}};
}
}

TerminalController::TerminalController(Backend &backend, Theme &theme, QQuickWindow &window)
    : m_backend(backend), m_theme(theme), m_window(window) {
    connect(&m_window, SIGNAL(terminalDecision(bool)), this, SLOT(decide(bool)));
    // Qt can keep a closing prompt visible during its exit transition.
    // Complete a terminal lock only after the dialog has actually gone.
    connect(&m_window, SIGNAL(dialogOpenChanged()), this, SLOT(settle()), Qt::QueuedConnection);
    // The passphrase is a borrowed view of the channel's temporary buffer.
    connect(&m_channel, &LocalChannel::requested, this, &TerminalController::request, Qt::DirectConnection);
    // Let the complete backend transition (especially a deferred lock) finish
    // before answering. Don't block the event loop waiting for helper processes.
    const auto forgetReview = [this] { m_reviewPath.clear(); };
    connect(&backend, &Backend::accessEnding, this, forgetReview);
    connect(&backend, &Backend::clearFields, this, forgetReview);
    connect(&backend, &Backend::lockdownChanged, this, [this](bool active) {
        m_channel.cancelIncompleteRequests();
        if (!active) return;
        m_reviewPath.clear();
        m_recoveryId.clear();
        decide(false);
        if (m_pending && m_operation != "lock") {
            LocalChannel::finish(m_pending, failure("Emergency lockdown interrupted the request. Check the desktop for the outcome."));
            m_pending.clear();
        }
    });
    connect(&backend, &Backend::changed, this, &TerminalController::settle, Qt::QueuedConnection);
    connect(backend.files(), &FileBrowser::changed, this, &TerminalController::settle, Qt::QueuedConnection);
    connect(backend.compute(), &ComputeJob::changed, this, &TerminalController::settle, Qt::QueuedConnection);
}

void TerminalController::show(const QString &section) {
    QMetaObject::invokeMethod(&m_window, "terminalView", Q_ARG(QString, section));
}

QJsonObject TerminalController::status() const {
    auto &b = m_backend;
    const auto *job = m_backend.compute();
    const bool ready = b.ready() && !job->busy() && !m_window.property("modalOpen").toBool();
    const QString section = m_window.property("auxiliary").toString();
    QJsonObject result{{"ok", true}, {"engineReady", b.engineReady()}, {"mountKnown", b.known()},
            {"openViews", b.known() ? int(b.mounted()) : -1}, {"externalDrives", b.drives().size()},
            {"lockState", b.lockState()}, {"lockRetry", b.lockRetry()},
            {"drive", b.folderVault() ? b.folderRoot() : b.label()},
            {"target", target(b)}, {"vaultState", b.currentVault()["status"].toString()},
            {"canCreate", ready && !b.exists()}, {"canUnlock", ready && b.exists()},
            {"scanning", b.scanning()}, {"busy", b.busy() || job->busy() || m_backend.files()->busy()},
            {"compute", job->allowed()}, {"ninefold", job->ninefold()},
            {"computePreferenceSaved", !job->saveFailed()}, {"appearanceSaved", !m_theme.saveFailed()},
            {"linearGpu", job->allowed() && job->linearGpu()}, {"linearProbing", job->linearProbing()},
            {"deletionGuard", b.protection()->guarded()}, {"autoSnapshots", b.protection()->automatic()},
            {"ninefoldSnapshots", b.protection()->ninefold()}, {"externalBackups", b.protection()->enrolled()},
            {"theme", m_theme.darkMode() ? "dark" : "light"},
            {"motion", m_theme.reduceMotion() ? "reduced" : "normal"},
            {"sidebar", m_theme.sidebarCollapsed() ? "collapsed" : "expanded"},
            {"activityVisible", m_window.property("activityExpanded").toBool()},
            {"activityPreference", !m_theme.activityCollapsed()},
            {"view", !section.isEmpty() ? section : m_window.property("computing").toBool() ? "compute" : "drive"}};
    if (b.external()) result.insert("driveStatus", b.currentVault()["driveStatus"].toString());
    if (b.exists() && !b.mounted()) {
        result.insert("unlockAttemptsRemaining", b.attemptsRemaining());
        if (b.unlockPaused()) {
            result.insert("unlockWaitSeconds", b.unlockWait());
            result.insert("unlockNotice", b.message());
        }
    }
    if (b.folderSaveWarning()) result.insert("warning", b.message());
    return result;
}

void TerminalController::waitFor(QLocalSocket *socket, const QString &operation) {
    m_pending = socket;
    m_operation = operation;
    QTimer::singleShot(0, this, &TerminalController::settle);
}

bool TerminalController::queueReview(const QString &path) {
    // A file manager request may arrive during a startup backup. Hold only
    // one path in memory and drop it on lock. No transfer starts here.
    if (m_backend.lockdown() || !m_reviewPath.isEmpty() || !m_backend.desk()->requestPath().isEmpty()
        || path.isEmpty() || path.size() > 4096) return false;
    m_reviewPath = path;
    QTimer::singleShot(0, this, &TerminalController::settle);
    return true;
}

void TerminalController::settle() {
    if (!m_reviewPath.isEmpty() && !m_requesting && !m_pending
        && !m_window.property("modalOpen").toBool() && !m_backend.busy() && !m_backend.compute()->busy()) {
        const auto path = std::exchange(m_reviewPath, {});
        show("workspace");
        if (!m_backend.desk()->offer(path)) m_backend.desk()->offerRejected();
    }
    if (!m_pending) return;
    auto &b = m_backend;
    auto *job = b.compute();
    QJsonObject result;
    if (m_operation == "history") {
        if (b.protection()->listing()) return;
        result = {{"ok", true}, {"history", QJsonArray::fromVariantList(b.protection()->history())}};
    } else if (m_operation == "recover") {
        if (b.protection()->listing()) return;
        if (b.terminalAccess()->allows(m_pending) && !m_window.property("modalOpen").toBool()
            && b.protection()->recover(m_recoveryId))
            result = {{"ok",true},{"reviewRequested",true}};
        else result = failure("Check history and select an available version.");
        m_recoveryId.clear();
    } else if (m_operation == "snapshot") {
        if (b.protection()->busy()) return;
        result = b.protection()->failed() ? failure("Snapshot not confirmed. Check Protection.")
            : QJsonObject{{"ok",true},{"verified",true}};
    } else if (m_operation == "files") {
        if (b.files()->busy()) return;
        result = listing(b.files());
    } else if (m_operation == "run") {
        if (job->busy()) return;
        result = job->result().value("verified").toBool()
            ? QJsonObject{{"ok", true}, {"result", QJsonObject::fromVariantMap(job->result())}}
            : failure(job->message().isEmpty() ? QStringLiteral("Job cancelled or cleared.") : job->message());
    } else {
        if (b.busy() || (m_operation == "lock" && m_window.property("dialogOpen").toBool())) return;
        bool ok = !b.failed();
        if (m_operation == "lock") ok = b.known() && !b.mounted();
        if (m_operation == "create") ok = ok && b.exists() && !b.mounted();
        if (m_operation == "unlock") ok = ok && b.canBrowse();
        if (m_operation == "copy") ok = ok && b.copied();
        if (m_operation == "backup") ok = b.backupVerified();
        if (m_operation == "restore") ok = b.restoreVerified();
        if (m_operation == "check") ok = b.sampleVerified();
        result = ok ? status() : failure(b.message().isEmpty() ? QStringLiteral("Operation did not complete.") : b.message());
        if (m_operation == "lock") {
            result = {{"ok", ok}, {"mountKnown", b.known()}, {"openViews", b.known() ? int(b.mounted()) : -1},
                      {"paired", false}};
            if (!ok && m_retryLock) b.setLockRetry(true);
            result.insert("lockState", b.lockState());
            if (m_retryLock) result.insert("retrying", b.lockRetry());
            if (!ok) result.insert("error", "Lock not confirmed. Check the desktop.");
        }
        if (m_operation == "check") result.insert("fheSelfCheckPassed", ok);
        if (m_operation == "copy") result.insert("verified", ok);
    }
    if (m_operation != "lock" && !b.terminalAccess()->allows(m_pending)) {
        // A transfer can finish after pairing expires. Keep its verified
        // outcome, but don't disclose the current GUI state to a past shell.
        if (m_operation == "copy" || m_operation == "backup" || m_operation == "restore") {
            const bool ok = result["ok"].toBool();
            result = {{"ok", ok}, {"verified", ok}, {"paired", false}};
            if (!ok) result.insert("error", "Transfer not verified. Terminal access ended. Check the desktop.");
        } else if (b.terminalBlocked()) {
            result = failure("Terminal control suspended. Check the desktop app and unlock the affected vault there.");
        } else {
            result = failure("Terminal access ended. Check the desktop for the result.");
        }
    }
    auto *client = m_pending.data();
    m_pending.clear();
    LocalChannel::finish(client, result);
    if (!m_reviewPath.isEmpty()) QTimer::singleShot(0, this, &TerminalController::settle);
}

void TerminalController::decide(bool approved) {
    auto *socket = m_requesting.data();
    m_requesting.clear();
    if (!socket) return;
    const bool allowed = approved && !m_backend.terminalBlocked() && socket->state() == QLocalSocket::ConnectedState
        && m_requestLabel == TerminalAccess::peerLabel(socket) && m_backend.terminalAccess()->approve(socket);
    LocalChannel::finish(socket, allowed ? QJsonObject{{"ok", true}, {"paired", true},
                         {"terminal", m_backend.terminalAccess()->label()}} : failure("Terminal access was not granted."));
}

void TerminalController::request(QLocalSocket *socket, const QStringList &args, QByteArray password) {
    const auto reject = [socket](const QString &why) { LocalChannel::finish(socket, failure(why)); };
    const auto invalid = [&] { reject("Invalid arguments or unavailable action. See prokyon --help."); };
    auto *access = m_backend.terminalAccess();
    const auto done = [&] {
        auto reply = status();
        const bool paired = !m_backend.terminalBlocked() && access->allows(socket);
        if (!paired) {
            // A pre-approval query may report only what standalone status shows.
            for (const auto &key : reply.keys())
                if (!QStringList{"ok", "engineReady", "mountKnown", "openViews", "externalDrives", "lockState"}.contains(key))
                    reply.remove(key);
        }
        if (m_backend.lockdown()) reply.insert("lockdown", true);
        else if (m_backend.terminalBlocked()) reply.insert("terminalSuspended", true);
        reply.insert("paired", paired);
        LocalChannel::finish(socket, reply);
    };
    auto &b = m_backend;
    auto *job = b.compute();
    const auto cmd = args.value(0), arg = args.value(1);
    const auto n = args.size();
    if ((cmd == "create" || cmd == "unlock") != !password.isEmpty()) return invalid();
    if (cmd == "status" && n == 1) return done();
    if (cmd == "open" && n == 1) {
        m_window.showNormal();
        m_window.requestActivate();
        return done();
    }
    const bool locking = cmd == "lock" && (n == 1 || (n == 2 && arg == "retry"));
    if (b.lockdown() && !locking)
        return reject("Emergency lockdown. Resume access in the desktop app before pairing again.");
    if (b.terminalBlocked() && !locking)
        return reject("Terminal control suspended. Check the desktop app and unlock the affected vault there.");
    // The same executable may raise a review dialog without pairing. Never
    // return a listing, decision, path validation or transfer result to it.
    if (cmd == "review-protection" && n == 2) {
        m_window.showNormal();
        m_window.requestActivate();
        if (!queueReview(arg)) return reject("Finish the current file review first.");
        return LocalChannel::finish(socket, {{"ok", true}});
    }
    if (cmd == "connect" && n == 2) {
        if (m_requesting || m_pending || b.busy() || job->busy() || m_window.property("modalOpen").toBool())
            return reject("Finish the open dialog or operation first.");
        const QString terminal = TerminalAccess::peerLabel(socket);
        if (terminal.isEmpty() || arg.size() != 6 || arg.contains(QRegularExpression("[^0-9]")))
            return reject("Run prokyon connect in a foreground terminal.");
        m_requesting = socket;
        m_requestLabel = terminal;
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            if (m_requesting == socket) QMetaObject::invokeMethod(&m_window, "dismissTerminal");
        });
        m_window.showNormal();
        m_window.requestActivate();
        if (!QMetaObject::invokeMethod(&m_window, "askTerminal", Q_ARG(QString, terminal), Q_ARG(QString, arg)))
            decide(false);
        return;
    }
    if (!locking) {
        if (!access->allows(socket)) return reject("Terminal access is off. Run prokyon connect and approve it in the desktop.");
        if (cmd == "disconnect" && n == 1) {
            access->revoke();
            return done();
        }
        access->touch();
    }
    if (cmd == "vaults" && n == 1) {
        QJsonArray list;
        for (const auto &record : b.vaults()) {
            auto row = QJsonObject::fromVariantMap(record.toMap());
            row.remove("key");
            if (row["id"].toString().isEmpty() && row["status"] != "offline") row["id"] = "home";
            list.append(row);
        }
        return LocalChannel::finish(socket, {{"ok", true}, {"scanning", b.scanning()}, {"vaults", list}, {"backupName", b.backupName()},
                                             {"canBackup", b.canBackup()}, {"canRestore", b.canRestore()}});
    }
    if (cmd == "activity" && n == 1)
        return LocalChannel::finish(socket, {{"ok", true}, {"lines", QJsonArray::fromVariantList(b.activity()->lines())}});
    if (cmd == "lock" && n == 2 && arg == "cancel") {
        b.setLockRetry(false);
        return done();
    }
    if (locking) {
        if (m_pending) LocalChannel::finish(m_pending, failure("Interrupted by lock. Check status."));
        m_pending.clear();
        m_retryLock = n == 2;
        b.autoLock();
        return waitFor(socket, cmd);
    }
    if (cmd == "compute" && n == 2 && (arg == "off" || arg == "cancel")) {
        if (arg == "off") job->reset();
        else job->cancel();
        return done();
    }
    if (m_pending || b.busy() || job->busy() || m_window.property("modalOpen").toBool())
        return reject("An operation or dialog is active. Finish it first, or request lock.");
    if (cmd == "quit" && n == 1) {
        if (!b.known() || b.mounted()) return reject("Lock the vault before quitting.");
        done();
        QTimer::singleShot(0, this, [this] {
            if (!m_backend.lockdown()) m_window.close();
        });
        return;
    }
    if (cmd == "history" && n == 1) {
        b.protection()->refresh();
        return waitFor(socket,cmd);
    }
    if (cmd == "snapshot" && n == 1) {
        if (!b.protection()->snapshot()) return reject("Select a locked vault first.");
        return waitFor(socket,cmd);
    }
    if (cmd == "recover" && n == 2) {
        show("protection");
        m_window.showNormal();
        m_window.requestActivate();
        m_recoveryId = arg;
        b.protection()->refresh();
        return waitFor(socket,cmd);
    }
    if (cmd == "refresh" && n == 1) {
        b.refresh();
    } else if (cmd == "show" && n == 2 && QStringList{"workspace", "drive", "vaults", "files", "protection", "compute", "activity", "settings"}.contains(arg)) {
        show(arg);
        m_window.showNormal();
        m_window.requestActivate();
    } else if (cmd == "theme" && n == 2 && (arg == "light" || arg == "dark")) {
        m_theme.setDarkMode(arg == "dark");
    } else if (cmd == "motion" && n == 2 && (arg == "reduced" || arg == "normal")) {
        m_theme.setReduceMotion(arg == "reduced");
    } else if (cmd == "sidebar" && n == 2 && (arg == "expand" || arg == "collapse")) {
        m_theme.setSidebarCollapsed(arg == "collapse");
    } else if (cmd == "activity" && n == 2) {
        if (arg == "clear") b.activity()->clear();
        else if (arg == "show" || arg == "hide")
            QMetaObject::invokeMethod(&m_window, "terminalActivity", Q_ARG(bool, arg == "show"));
        else return invalid();
    } else if (cmd == "select" && n == 3 && arg == "folder" && !b.mounted() && b.known()) {
        if (!b.selectFolder(args[2]) || (!b.unlockPaused() && (b.failed() || !b.ready())))
            return reject("Folder unavailable. Check the folder and vault status.");
        show("drive");
    } else if (cmd == "select" && n == 2 && !arg.isEmpty() && !b.mounted() && b.known()) {
        b.select(arg == "home" ? QString() : arg);
        const bool selected = arg == "home" ? !b.external() && !b.folderVault() : b.selectedId() == arg;
        if (!selected || (b.folderVault() && !b.unlockPaused() && (b.failed() || !b.ready())))
            return reject("Location unavailable. Refresh and list vaults.");
        show("drive");
    } else if (cmd == "forget-folder" && n == 2 && !b.mounted() && b.known()) {
        if (!b.forgetFolder(arg)) return reject("Could not forget this folder. Check the ID in vaults.");
        show("vaults");
    } else if ((cmd == "create" || cmd == "unlock") && n == 2) {
        b.refresh();
        const bool creating = cmd == "create";
        if (!b.ready() || b.exists() == creating || target(b) != arg || !password.isValidUtf8())
            return reject("The selected location or its state changed. Check status and retry.");
        show("drive");
        // Decode directly into guarded storage. submit consumes the text
        // synchronously and owns any data needed by the worker.
        SecretBuffer decoded;
        constexpr qsizetype capacity = SecretBuffer::Capacity / sizeof(QChar);
        QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
        if (!decoded.data() || decoder.requiredSpace(password.size()) > capacity)
            return reject("Could not allocate a passphrase buffer.");
        auto *const begin = new (decoded.data()) QChar[capacity];
        const auto end = decoder.appendToBuffer(begin, password);
        if (decoder.hasError()) return reject("Invalid passphrase encoding.");
        const auto text = QString::fromRawData(begin, end - begin);
        b.submitFromTerminal(creating, text);
        return waitFor(socket, cmd);
    } else if (((cmd == "lock-file" || cmd == "unlock-file") && n == 2)
               || (cmd == "lock-file" && n == 3 && (arg == "--post-quantum" || arg == "--age"))) {
        const bool seal = cmd == "lock-file";
        const bool postQuantum = seal && (n == 2 || arg == "--post-quantum");
        show("files");
        if (!b.singleFile()->review(args.last(), seal, postQuantum)) {
            if ((postQuantum || (!seal && args.last().endsWith(".pqk"))) && !b.singleFile()->pqAvailable())
                return reject("Post-quantum file support is unavailable. Check the desktop installation.");
            return reject("Could not open the file review. Check the file and desktop.");
        }
        m_window.showNormal();
        m_window.requestActivate();
        return LocalChannel::finish(socket, {{"ok", true}, {"reviewRequested", true}});
    } else if (((cmd == "copy" || cmd == "copy-folder") && n == 2)
               || ((cmd == "copy" || cmd == "copy-folder") && n == 3 && arg == "--vault-only")) {
        if (!b.canBrowse()) return reject("Unlock a vault before copying.");
        if (cmd == "copy-folder" && n == 2) {
            // Recursive imports use vault protection alone. Require review or
            // an explicit --vault-only choice before starting that transfer.
            if (!queueReview(arg)) return reject("Finish the current file review first.");
            m_window.showNormal();
            m_window.requestActivate();
            return LocalChannel::finish(socket, {{"ok", true}, {"reviewRequested", true}});
        }
        show("drive");
        if (cmd == "copy" && n == 2) {
            if (!b.singleFile()->pqAvailable())
                return reject("Post-quantum file support is unavailable. Check the desktop installation.");
            if (!b.copyFromTerminal(arg))
                return reject("Could not open post-quantum review. Check the source and the vault.");
            m_window.showNormal();
            m_window.requestActivate();
            return LocalChannel::finish(socket, {{"ok", true}, {"reviewRequested", true}});
        }
        const bool started = cmd == "copy" ? b.copyFromTerminal(args.last(), true) : b.copyFolderFromTerminal(args.last());
        if (!started) return reject("Could not start a verified copy. Check the source and the vault.");
        return waitFor(socket, "copy");
    } else if (cmd == "browse" && n == 1 && b.canBrowse()) {
        if (!b.browse()) return reject(b.message());
    } else if (cmd == "files") {
        auto *files = b.files();
        if (n == 2 && arg == "clear") {
            files->clear();
            return done();
        }
        if (files->busy()) return reject("Folder is busy.");
        show("files");
        if (n == 1 && files->hasFolder()) return LocalChannel::finish(socket, listing(files));
        if ((n == 1 || (n == 2 && arg == "vault")) && b.canBrowse()) files->showVault();
        else if (n == 3 && arg == "folder") files->chooseLocalFolder(args[2]);
        else if (n == 2 && arg == "refresh" && files->hasFolder()) files->refresh();
        else if (n == 2 && arg == "up" && files->canGoUp()) files->up();
        else if (n == 3 && arg == "enter") {
            bool ok = false;
            const int index = args[2].toInt(&ok);
            if (!ok || index < 0 || index >= files->rows().size()) return invalid();
            const auto row = files->rows()[index].toMap();
            if (!row["folder"].toBool() || row["status"] == "unknown") return invalid();
            files->enter(index);
        } else return invalid();
        return waitFor(socket, cmd);
    } else if (cmd == "check" && n == 1 && b.known() && !b.mounted()) {
        show("drive");
        b.runSample();
        return waitFor(socket, cmd);
    } else if ((cmd == "backup" && n == 2) || (cmd == "restore" && n == 3)) {
        const bool restore = cmd == "restore";
        if (b.scanning()) return reject("Drive inventory still updating. Wait for scanning to be false in vaults.");
        if (arg.isEmpty() || arg != b.selectedId() || !b.external() ||
            (restore ? !b.canRestore() || b.backupName() != args[2] : !b.canBackup())) return invalid();
        show("drive");
        b.transfer(restore, args.value(2));
        return waitFor(socket, cmd);
    } else if ((cmd == "label" && n >= 2 && n <= 4) || (cmd == "unlabel" && n == 1)) {
        const bool pin = n >= 3 && args.last() == "--pin";
        if ((cmd == "label" && (arg.trimmed().isEmpty() || n - int(pin) > 3)) || !b.known()
            || (b.mounted() && !b.canBrowse())) return invalid();
        b.refresh();
        if (!b.labelVault(b.currentVault()["key"].toString(), arg, n - int(pin) == 3 ? args[2] : QString(), pin))
            return reject("No selected vault or label could not be saved.");
        show("vaults");
    } else if (cmd == "compute" && n == 2 && arg == "on") {
        show("compute");
    } else if (cmd == "ninefold" && n == 2 && (arg == "on" || arg == "off") && job->allowed()) {
        show("compute");
        job->setSelection(true);
        job->setNinefold(arg == "on");
    } else if (cmd == "run" && (n == 3 || n == 4) && (arg == "linear" || arg == "selection")) {
        if (!job->allowed()) return reject("Enable Compute first with compute on.");
        if (!args[2].endsWith(".prokyon", Qt::CaseInsensitive)) return invalid();
        const auto mode = args.value(3, "auto");
        if (mode != "auto" && mode != "cpu" && mode != "gpu") return invalid();
        show("compute");
        job->setSelection(arg == "selection");
        if (job->selection() && mode == "gpu" && (!job->ninefold() || job->device().isEmpty()))
            return reject("GPU selection needs Ninefold and a detected GPU. Allow detection to finish before retrying.");
        if (job->selection() && job->ninefold())
            job->setMode(mode == "auto" ? ComputeJob::Auto : mode == "gpu" ? ComputeJob::Accelerated : ComputeJob::Local);
        const bool linearGpu = !job->selection() && mode == "gpu";
        if (linearGpu && !job->linearGpu())
            return reject(job->linearProbing() ? "Allow local GPU detection to finish before retrying."
                                              : "Local linear GPU unavailable. Choose CPU to run locally.");
        QMetaObject::invokeMethod(&m_window, "localTarget", Q_ARG(bool, linearGpu));
        if (!job->loadLocalJob(args[2])) return reject("Expected a regular .prokyon job file.");
        job->run(linearGpu, false, {});
        return waitFor(socket, cmd);
    } else {
        return invalid();
    }
    done();
}
