#include "childprocess.h"
#include "localjob.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/openat2.h>
#include <sys/prctl.h>
#include <unistd.h>

namespace {
using namespace Compute;
constexpr auto responseBytes = qsizetype(3 * stride * sizeof(Word));
struct Job {
    std::vector<std::vector<double>> columns;
    std::vector<double> expected;
};
double number(QJsonValue v) {
    require(v.isDouble() && std::isfinite(v.toDouble()) && std::abs(v.toDouble()) <= 100);
    return v.toDouble();
}
Job readJob(const QByteArray &data) {
    const auto request = QJsonDocument::fromJson(data).object();
    const auto inputs = request["inputs"].toArray(), weights = request["weights"].toArray();
    const double bias = number(request["bias"]);
    require(request.size() == 3 && !inputs.isEmpty() && inputs.size() <= int(slots)
            && !weights.isEmpty() && weights.size() <= maxColumns / 2 - 1);
    Job job;
    job.columns.resize(2 * (weights.size() + 1));
    for (auto entry : inputs) {
        const auto input = entry.toArray();
        require(input.size() == weights.size());
        long double value = bias;
        for (int i = 0; i < weights.size(); ++i) {
            const double x = number(input[i]), w = number(weights[i]);
            job.columns[2*i].push_back(x);
            job.columns[2*i+1].push_back(w);
            value += static_cast<long double>(x) * w;
        }
        job.columns[2*weights.size()].push_back(1);
        job.columns.back().push_back(bias);
        job.expected.push_back(double(value));
    }
    return job;
}

struct Options {
    QString path, host, config;
    bool gpu = false, pipe = false, inlineJob = false;
};
void phase(const Options &options, const char *label) {
    if (options.pipe) {
        std::fprintf(stderr, "%s\n", label);
        std::fflush(stderr);
    }
}
Options parse(const QStringList &args) {
    Options o;
    // An already authorized owner projection. This exact argument list
    // excludes a path, a remote host and all accelerator options.
    if (args == QStringList{"--pipe-inline"}) {
        o.pipe = o.inlineJob = true;
        return o;
    }
    if (args.size() == 1 && args[0] == "--pipe") {
        o.pipe = true;
        QFile input;
        require(input.open(stdin, QIODevice::ReadOnly));
        const auto bytes = input.read(32769);
        require(bytes.size() <= 32768 && input.read(1).isEmpty() && input.error() == QFileDevice::NoError);
        const auto request = QJsonDocument::fromJson(bytes).object();
        require(request.size() == 3 && request.value("path").isString() && request.value("host").isString()
                && request.value("gpu").isBool());
        o.path = request["path"].toString();
        o.host = request["host"].toString();
        o.gpu = request["gpu"].toBool();
    } else {
        for (int i = 0; i < args.size(); ++i) {
            if (args[i] == "--gpu" && !o.gpu) o.gpu = true;
            else if (args[i] == "--ssh-config" && o.config.isEmpty() && i + 1 < args.size()) {
                o.config = args[++i];
                // An explicit SSH configuration is trusted local policy.
                // Only accept an absolute, user- or system-owned regular file.
                struct stat st{};
                require(o.config.startsWith('/') && QDir::cleanPath(o.config) == o.config
                        && !o.config.contains(QChar::Null)
                        && !::stat(QFile::encodeName(o.config).constData(), &st) && S_ISREG(st.st_mode)
                        && (st.st_uid == ::getuid() || st.st_uid == 0) && !(st.st_mode & 0022));
            } else if (args[i] == "--ssh" && o.host.isEmpty() && i + 1 < args.size()) {
                o.host = args[++i];
                require(!o.host.isEmpty());
            } else if (args[i] == "--" && i + 2 == args.size()) {
                require(!args[i+1].isEmpty());
                o.path = QDir().absoluteFilePath(args[i+1]);
                break;
            } else require(false);
        }
    }
    require(!o.path.isEmpty() && (o.config.isEmpty() || !o.host.isEmpty()));
    if (!o.host.isEmpty()) {
        const QRegularExpression host(R"(\A(?:[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,63}@)?[a-zA-Z0-9][a-zA-Z0-9_.-]{0,252}\z)");
        require(host.match(o.host).hasMatch());
    }
    return o;
}

void startWorker(const Options &options, QProcess &worker) {
    worker.setStandardErrorFile(QProcess::nullDevice());
    const pid_t parent = getpid();
    worker.setChildProcessModifier([parent] {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent) _exit(1);
    });
    QString program = QCoreApplication::applicationDirPath() + "/prokyon-worker";
    QStringList args;
    if (!options.host.isEmpty()) {
        program = "/usr/bin/ssh";
        // A single fixed command over an already configured, host-verified SSH
        // connection. No filenames, model coefficients or data in the arguments.
        args = {"-T", "-a", "-x", "-oBatchMode=yes", "-oStrictHostKeyChecking=yes",
                "-oClearAllForwardings=yes", "-oForwardAgent=no", "-oPermitLocalCommand=no",
                "-oUpdateHostKeys=no", "-oControlMaster=no", "-oControlPath=none", "-oConnectTimeout=10",
                "--", options.host, ".local/bin/prokyon-worker"};
        if (!options.config.isEmpty()) args = QStringList{"-F", options.config} + args;
    }
    if (options.gpu) args << "--gpu";
    Prokyon::prepareChild(worker, !options.host.isEmpty() ? Prokyon::Child::Ssh :
                           options.gpu ? Prokyon::Child::Accelerator : Prokyon::Child::Cpu);
    worker.start(program, args);
    require(worker.waitForStarted(5000));
}

void runWorker(const Options &options, QProcess &worker, const QByteArray &packet, const seal::Ciphertext &expected) {
    if (!options.host.isEmpty()) startWorker(options, worker);
    const auto prefix = options.host.isEmpty() ? qsizetype(Header{}.size()) : 0;
    QElapsedTimer clock;
    clock.start();
    require(worker.write(packet.constData() + prefix, packet.size() - prefix) == packet.size() - prefix);
    worker.closeWriteChannel();
    // Don't deserialize or open a peer-controlled ciphertext. Compare its entire
    // fixed-length representation to the locally evaluated reply first.
    while (worker.state() != QProcess::NotRunning) {
        require(clock.elapsed() < 90000 && worker.bytesAvailable() <= responseBytes);
        worker.waitForReadyRead(500);
    }
    require(worker.exitStatus() == QProcess::NormalExit && worker.exitCode() == 0
            && worker.bytesToWrite() == 0 && worker.bytesAvailable() == responseBytes);
    phase(options, "verify");
    const QByteArray reply = worker.readAllStandardOutput();
    require(reply == QByteArray::fromRawData(reinterpret_cast<const char *>(expected.data()), responseBytes));
}

QJsonObject compute(const Options &options, const Job &data, QString &error) {
    error = "owner";
    phase(options, "encrypt");
    const auto meta = header(data.columns.size());
    QProcess worker;
    if (options.host.isEmpty()) {
        // The local evaluator only needs the existing public header to start
        // building its SEAL context. Keep all ciphertexts private until replay.
        error = "worker";
        startWorker(options, worker);
        constexpr auto count = qint64(Header{}.size());
        require(worker.write(reinterpret_cast<const char *>(meta.data()), count) == count
                && worker.waitForBytesWritten(5000) && worker.bytesToWrite() == 0);
        error = "owner";
    }
    const auto ctx = context();
    seal::KeyGenerator keys(ctx);
    seal::PublicKey pub;
    keys.create_public_key(pub);
    seal::Encryptor encrypt(ctx, pub);
    seal::CKKSEncoder encoder(ctx);
    Batch columns(data.columns.size());
    QByteArray packet(reinterpret_cast<const char *>(meta.data()), meta.size());
    for (std::size_t i = 0; i < columns.size(); ++i) {
        seal::Plaintext plain;
        encoder.encode(data.columns.at(i), scale, plain);
        encrypt.encrypt(plain, columns[i]);
        require(columns[i].size() == 2 && columns[i].parms_id() == ctx.first_parms_id());
        packet.append(reinterpret_cast<const char *>(columns[i].data()), 2 * stride * sizeof(Word));
    }
    const auto replay = evaluate(ctx, columns);
    phase(options, options.host.isEmpty() ? "local" : "ssh");
    error = "worker";
    runWorker(options, worker, packet, replay);
    error = "precision";
    seal::Decryptor decrypt(ctx, keys.secret_key());
    seal::Plaintext plaintext;
    decrypt.decrypt(replay, plaintext);
    std::vector<double> values;
    encoder.decode(plaintext, values);
    require(values.size() == slots);
    double maxError = 0;
    for (std::size_t i = 0; i < data.expected.size(); ++i) {
        const auto diff = std::abs(values[i] - data.expected[i]);
        require(std::isfinite(diff) && diff < 1e-6);
        maxError = std::max(maxError, diff);
    }
    values.resize(data.expected.size());
    QJsonArray output;
    for (double value : values) output.append(value);
    QJsonObject report{{"verified", true}, {"values", output}, {"features", int(columns.size()/2 - 1)},
                        {"gpu", options.gpu}, {"remote", !options.host.isEmpty()},
                        {"requestBytes", int(packet.size())}, {"maxError", maxError}};
    return report;
}
}

int main(int argc, char **argv) {
    QString error = "options";
    try {
        prepare();
        alarm(120);
        // Preserve the exact owner request before Qt consumes its own flags.
        QStringList args;
        for (int i = 1; i < argc; ++i) args.append(QString::fromLocal8Bit(argv[i]));
        QCoreApplication app(argc, argv);
        if (args == QStringList{"--help"}) {
            std::puts("prokyon-compute [--gpu] [--ssh USER@HOST] [--ssh-config /PATH] -- JOB.prokyon\n"
                      "Use a trusted, owner- or system-owned config without group or public write access.\n"
                      "Output is JSON. Only ciphertext and a public job header go to the selected worker.");
            return 0;
        }
        const auto options = parse(args);
        phase(options, "read");
        error = "job";
        QByteArray input;
        if (options.inlineJob) {
            QFile pipe;
            require(pipe.open(STDIN_FILENO, QIODevice::ReadOnly));
            input = pipe.read(limit + 1);
            require(input.size() <= limit && pipe.read(1).isEmpty() && pipe.error() == QFileDevice::NoError);
        } else input = readLocal(options.path);
        const auto data = readJob(input);
        const auto report = compute(options, data, error);
        std::puts(QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
        return 0;
    } catch (...) {
        std::puts(QJsonDocument(QJsonObject{{"error",error}}).toJson(QJsonDocument::Compact).constData());
        return 1;
    }
}
