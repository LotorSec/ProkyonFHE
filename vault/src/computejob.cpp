#include "../compute/childprocess.h"
#include "computejob.h"
#include "privatepreferences.h"
#include "calibration.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QJsonArray>
#include <QFileInfo>
#include <QTimer>
#include <algorithm>
#include <utility>

ComputeJob::ComputeJob(Activity *activity, const QString &testHome) : m_activity(activity) {
    const auto config = personalConfigRoot(testHome);
    if (!config.isEmpty()) m_settings = config + "/prokyon-personal/compute.ini";
    if (const auto path = privatePreferences(m_settings, false); !path.isEmpty())
        m_ninefold = QSettings(path, QSettings::IniFormat).value("ninefold", false).toBool();
    connect(&m_picker, &Picker::chosen, this, &ComputeJob::selected);
    connect(&m_picker, &Picker::cancelled, this, [this] { m_picking = false; emit changed(); });
    connect(&m_picker, &Picker::failed, this, [this] {
        m_picking = false;
        m_error = "picker";
        emit changed();
    });
}
ComputeJob::~ComputeJob() {
    for (auto *probe : {m_probe, m_linearProbe}) {
        if (!probe) continue;
        probe->disconnect(this);
        probe->kill();
        probe->waitForFinished(2000);
    }
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
}
QString ComputeJob::message() const {
    if (m_error == "cuda") return tr("The GPU job failed. No results were accepted. Select Local to retry on CPU.");
    if (m_error == "selection-input") return tr("Choose a selection job with left, right and flag values.");
    if (m_error == "recovery") return tr("Ninefold could not recover the request. No results were accepted.");
    if (m_error == "selection") return tr("Local selection failed. No results were accepted.");
    if (m_error == "picker") return tr("Could not open the file chooser.");
    if (m_error == "job") return tr("Choose a valid .prokyon job with inputs, weights and bias.");
    if (m_error == "options") return tr("Enter a trusted SSH name such as user@desktop.");
    if (m_error == "precision") return tr("The accuracy check failed. No result was accepted.");
    if (!m_error.isEmpty()) return tr("No verified result. Check the worker, GPU support or SSH connection.");
    return {};
}
void ComputeJob::clearResult() {
    if (m_result.isEmpty() && m_error.isEmpty()) return;
    m_result.clear();
    m_error.clear();
    emit changed();
}
void ComputeJob::setAllowed(bool enable) {
    if (!enable) return reset();
    if (m_lockdown) return;
    if (!m_allowed) detectGpu(true);
    m_allowed = true;
    emit changed();
}
void ComputeJob::setSelection(bool enabled) {
    if (busy() || !allowed() || enabled == m_selection) return;
    m_selection = enabled;
    m_mode = Auto;
    if (m_selection && m_ninefold) detectGpu();
    m_file.clear();
    m_error.clear();
    m_result.clear();
    emit changed();
}
void ComputeJob::setNinefold(bool enabled) {
    if (busy() || !allowed() || !selection() || enabled == m_ninefold) return;
    m_ninefold = enabled;
    m_mode = Auto;
    if (enabled) detectGpu();
    const auto path = privatePreferences(m_settings, true);
    m_saveFailed = path.isEmpty();
    if (!m_saveFailed) {
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue("ninefold", enabled);
        settings.sync();
        m_saveFailed = settings.status() != QSettings::NoError || privatePreferences(path, false).isEmpty();
    }
    m_result.clear();
    m_error.clear();
    emit changed();
}
void ComputeJob::setMode(int mode) {
    if (!allowed() || !selection() || !ninefold() || busy() || mode < Auto || mode > Accelerated
        || (mode == Accelerated && m_device.isEmpty())) return;
    m_mode = mode;
    m_result.clear();
    m_error.clear();
    emit changed();
}

// An eligible device alone is insufficient. The offline benchmark receipt is
// bound to this executable, processor, three actual packing lanes and driver.
static bool preferGpu(const QString &profile) {
    const auto bin = QCoreApplication::applicationDirPath();
    const auto path = QDir::cleanPath(bin + "/../share/prokyon-personal/selection-profile.json");
    return preferGpuFromReceipt(path, profile);
}

void ComputeJob::detectGpu(bool linear) {
    // Linear and selection ship different CUDA kernels. A selection
    // calibration cannot establish that the linear worker can load its image.
    auto &pending = linear ? m_linearProbe : m_probe;
    if (pending || (!linear && m_probed)) return;
    if (linear) m_linearGpu = false;
    auto *probe = pending = new QProcess(this);
    const auto complete = [this, probe, linear](bool ok) {
        auto &active = linear ? m_linearProbe : m_probe;
        if (active != probe) return;
        active = nullptr;
        if (linear) m_linearGpu = ok && probe->readAllStandardOutput() == "linear-cuda\n";
        else m_probed = true;
        if (!linear && ok) {
            const auto info = QJsonDocument::fromJson(probe->readAllStandardOutput()).object();
            m_device = info["device"].toString().section(" / ", 0, 0);
            m_calibratedGpu = !m_device.isEmpty() && preferGpu(info["profile"].toString());
        }
        probe->deleteLater();
        emit capabilitiesChanged();
    };
    connect(probe, &QProcess::finished, this, [complete](int code, QProcess::ExitStatus status) {
        complete(code == 0 && status == QProcess::NormalExit);
    });
    connect(probe, &QProcess::errorOccurred, this, [complete](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) complete(false);
    });
    QTimer::singleShot(10000, probe, [probe] { if (probe->state() != QProcess::NotRunning) probe->kill(); });
    Prokyon::prepareChild(*probe, Prokyon::Child::Accelerator);
    probe->start(QCoreApplication::applicationDirPath() + (linear ? "/prokyon-worker" : "/prokyon-select"), {"--probe"});
    emit capabilitiesChanged();
}
void ComputeJob::stopProcess(QProcess *&process) {
    if (!process) return;
    auto *p = std::exchange(process, nullptr);
    p->disconnect(this);
    connect(p, &QProcess::finished, p, &QObject::deleteLater);
    p->kill();
    if (p->state() == QProcess::NotRunning) p->deleteLater();
}
void ComputeJob::setLockdown(bool active) {
    m_lockdown = active;
    if (!active) return;
    stopProcess(m_probe);
    stopProcess(m_linearProbe);
    m_probed = m_calibratedGpu = m_linearGpu = m_autoRequested = false;
    m_device.clear();
    reset();
    emit capabilitiesChanged();
}
void ComputeJob::stop() {
    const bool interrupted = busy();
    m_picking = false;
    m_picker.cancel();
    stopProcess(m_process);
    m_result.clear();
    m_error.clear();
    m_log.clear();
    setProgress({});
    if (interrupted) m_activity->append(Activity::Stopped);
}
void ComputeJob::cancel() {
    if (!busy()) return;
    stop();
    emit changed();
}
void ComputeJob::reset() {
    m_allowed = false;
    m_selection = false;
    m_mode = Auto;
    m_file.clear();
    stop();
    emit cleared();
    emit changed();
}

bool ComputeJob::loadLocalJob(const QString &path) {
    if (busy() || !allowed()) return false;
    const QFileInfo info(path);
    if (!info.isAbsolute() || info.isSymLink() || !info.isFile()) return false;
    selected(path);
    return !m_file.isEmpty();
}
void ComputeJob::pick() {
    if (!allowed() || busy()) return;
    m_picking = true;
    emit changed();
    m_picker.open(true);
}
void ComputeJob::selected(const QString &path) {
    if (!allowed()) return;
    m_picking = false;
    m_error.clear();
    m_result.clear();
    m_file.clear();
    const QRegularExpression invalid("[\\p{Cc}\\p{Cf}]");
    if (path.startsWith('/') && path.size() <= 4096 && path.endsWith(".prokyon", Qt::CaseInsensitive)
        && !invalid.match(path).hasMatch() && QDir::cleanPath(path) == path)
        m_file = path;
    else
        m_error = m_selection ? "selection-input" : "job";
    emit changed();
}
void ComputeJob::run(bool gpu, bool remote, const QString &host) {
    if (!allowed() || busy() || m_file.isEmpty()) return;
    clearResult();
    if (m_selection && (gpu || remote || !host.isEmpty())) {
        m_error = "selection";
        emit changed();
        return;
    }
    if (gpu && !remote && !linearGpu()) {
        m_error = "cuda";
        emit changed();
        return;
    }
    if (remote && host.trimmed().isEmpty()) {
        m_error = "options";
        emit changed();
        return;
    }
    const QJsonObject input = m_selection
        ? QJsonObject{{"path", m_file}, {"ninefold", m_ninefold}}
        : QJsonObject{{"path", m_file}, {"host", remote ? host.trimmed() : QStringLiteral("")}, {"gpu", gpu}};
    m_log.clear();
    setProgress({});
    auto *p = new QProcess(this);
    m_process = p;
    connect(p, &QProcess::readyReadStandardError, this, &ComputeJob::receive);
    connect(p, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false);
    });
    connect(p, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        finish(code == 0 && status == QProcess::NormalExit);
    });
    QStringList args{"--pipe"};
    m_autoRequested = m_selection && m_ninefold && m_mode == Auto && m_calibratedGpu;
    if (m_autoRequested) args << "--auto-gpu";
    if (m_selection && m_ninefold && m_mode == Accelerated) args << "--gpu";
    const bool accelerate = gpu || m_autoRequested || args.contains("--gpu");
    Prokyon::prepareChild(*p, remote ? Prokyon::Child::Ssh :
                          accelerate ? Prokyon::Child::Accelerator : Prokyon::Child::Cpu);
    p->start(QCoreApplication::applicationDirPath() + (m_selection ? "/prokyon-select" : "/prokyon-compute"), args);
    if (p != m_process) return;
    p->write(QJsonDocument(input).toJson(QJsonDocument::Compact));
    p->closeWriteChannel();
    emit changed();
}
void ComputeJob::setProgress(const QString &step) {
    if (m_progress == step) return;
    m_progress = step;
    emit progressChanged();
}
void ComputeJob::receive() {
    if (!m_process) return;
    m_log += m_process->readAllStandardError();
    while (m_log.contains('\n')) {
        const auto end = m_log.indexOf('\n');
        const auto token = m_log.first(end);
        m_log.remove(0, end + 1);
        if (token == "read") setProgress(m_activity->append(Activity::JobInput));
        if (token == "encrypt") setProgress(m_activity->append(Activity::SealJob));
        if (token == "encrypt-select") setProgress(m_activity->append(Activity::SelectJob));
        if (token == "protect") setProgress(m_activity->append(Activity::ProtectJob));
        if (token == "restored") setProgress(m_activity->append(Activity::RecoveredJob));
        if (token == "cuda-select") setProgress(m_activity->append(Activity::AccelerateJob));
        if (token == "local") setProgress(m_activity->append(Activity::LocalJob));
        if (token == "ssh") setProgress(m_activity->append(Activity::RemoteJob));
        if (token == "verify") setProgress(m_activity->append(Activity::Replay));
    }
}
void ComputeJob::finish(bool successful) {
    if (!m_process) return;
    receive();
    const auto report = QJsonDocument::fromJson(m_process->readAllStandardOutput()).object();
    m_process->deleteLater();
    m_process = nullptr;
    setProgress({});
    const int stores = report["stores"].toInt(-1);
    const auto values = report["values"].toArray();
    const auto count = values.size();
    const bool expectGpu = m_mode == Accelerated || (m_autoRequested && count == 4096);
    const bool matching = !m_selection || (report["backend"] == (expectGpu ? "bgv-cuda" : "bgv-cpu")
        && report["ninefold"] == QJsonValue(m_ninefold)
        && (m_ninefold ? stores >= 5 && stores <= 9 : stores == 0)
        && report["requestBytes"].toInt() == 221376 && count > 0 && count <= 32768
        && report["batches"].toInt() == (count + 4095) / 4096
        && std::all_of(values.begin(), values.end(), [](const QJsonValue &value) {
            const int choice = value.toInt(-1);
            return choice >= 0 && choice <= 65535;
        }));
    if (successful && matching && report["verified"].toBool()) {
        m_result = report.toVariantMap();
        m_activity->append(Activity::CheckedJob);
    } else {
        m_error = report.value("error").toString(m_selection ? "selection" : "worker");
        // A failed automatic job may have run on the CPU for a different
        // row count. A failure has no values from which to infer its size.
        if (m_selection && m_mode == Accelerated && m_error == "selection") m_error = "cuda";
        m_activity->append(Activity::Failed);
    }
    emit changed();
}
