// Trusted local, synthetic BGV jobs only. The evaluator is forked before we
// read an input path, parse a job, create owner keys or start packing threads.
#include "packed/owner.hpp"
#include "ninefold/ninefold_bridge.hpp"
#include "../compute/localjob.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>

namespace {
constexpr Profile wide{false};
constexpr size_t diagnostics = 4;
static_assert(Box == 73792 && 3 * Box == 221376 && 3 * Box <= nfbridge::max_payload);
static_assert((3 * Box + nfbridge::page_payload - 1) / nfbridge::page_payload == 12);

void phase(const char *name) { std::cerr << name << std::endl; }

struct Job {
    vector<Buffer> blocks;
    vector<uint16_t> expected;
    bool protect = false;
};

Job readJob(bool inlineJob) {
    QFile pipe;
    need(pipe.open(STDIN_FILENO, QIODevice::ReadOnly));
    const auto bound = inlineJob ? Compute::limit : 16384;
    const auto request = pipe.read(bound + 1);
    need(request.size() <= bound && pipe.read(1).isEmpty() && pipe.error() == QFileDevice::NoError);
    const auto input = QJsonDocument::fromJson(request).object();
    if (!inlineJob) need(input.size() == 2 && input["ninefold"].isBool() && input["path"].isString());
    const auto file = inlineJob ? input :
        QJsonDocument::fromJson(Compute::readLocal(input["path"].toString())).object();
    const auto rows = file["selections"].toArray();
    need(file.size() == 1 && !rows.empty() && rows.size() <= 32768);
    Job job;
    job.protect = !inlineJob && input["ninefold"].toBool();
    for (auto entry : rows) {
        const auto row = entry.toArray();
        need(row.size() == 3);
        const int left = row[0].toInt(-1), right = row[1].toInt(-1), flag = row[2].toInt(-1);
        need(left >= 0 && left <= 65535 && right >= 0 && right <= 65535 && (flag == 0 || flag == 1));
        const size_t i = job.expected.size() % N;
        if (!i) job.blocks.emplace_back(Raw, 0);
        auto &data = job.blocks.back();
        data[2*i] = uint8_t(left);
        data[2*i+1] = uint8_t(left >> 8);
        data[2*(N+i)] = uint8_t(right);
        data[2*(N+i)+1] = uint8_t(right >> 8);
        data[4*N+i/8] |= uint8_t(flag << (i%8));
        job.expected.push_back(uint16_t(flag ? left : right));
    }
    return job;
}

// Test executables are separate and never installed. The installed command
// understands no outage, alternate verification or alternate transport flags.
struct Options {
    bool accelerator = false, automatic = false, inlineJob = false;
#ifdef NF_FIXTURES
    unsigned missing = 0;
    bool late = false, changeReply = false, damage = false, scattered = false;
#endif
};
Options options(int argc, char **argv) {
    Options o;
    if (argc == 2 && string_view(argv[1]) == "--pipe-inline") {
        o.inlineJob = true;
        return o;
    }
    need(argc >= 2 && string_view(argv[1]) == "--pipe");
#ifdef PROKYON_SELECTION_CUDA
    if (argc == 3 && (string_view(argv[2]) == "--gpu" || string_view(argv[2]) == "--auto-gpu")) {
        o.accelerator = true;
        o.automatic = string_view(argv[2]) == "--auto-gpu";
        return o;
    }
#endif
#ifdef NF_FIXTURES
    if (argc == 3) {
        const string_view arg(argv[2]);
        if (arg == "late") o.late = true;
        else if (arg == "reply") o.changeReply = true;
        else if (arg == "damage") o.damage = true;
        else if (arg == "scattered") o.scattered = true;
        else {
            need(arg.size() == 1 && arg[0] >= '0' && arg[0] <= '5');
            o.missing = unsigned(arg[0] - '0');
        }
        return o;
    }
#endif
    need(argc == 2);
    return o;
}

struct Times {
    Tick pack = 0, storage = 0, publish = 0, arithmetic = 0, replay = 0,
         wait = 0, decode = 0, checked = 0;
};

QJsonObject selectJob(Worker &worker, const Job &job, Options options,
                      Tick start, Tick forked, Tick read) {
    need(!options.accelerator || job.protect);
    // Calibration covers one packed batch. Decide before any job is sent.
    const bool gpu = options.accelerator && (!options.automatic || job.expected.size() == N);
    worker.shared->accelerator.store(gpu, memory_order_release);
    phase("encrypt-select");
    Review replay(wide);
    Client owner;
    const auto bundle = owner.setup(wide);
    replay.setup(bundle);
    worker.setup(bundle);
    Buffer empty(Raw), q(3*Box), reply(Wide), verified(Wide), result(2*N), reference(2*N);
    Columns operands;
    Ciphertext product;
    Lane a(1, 1), b(1, 2);
    pin_lane(0);
    const Tick setup = ns();
    Tick ready = 0, storageAll = 0;
    Times measured;
    QJsonArray values;
    unsigned available = job.protect ? 9 : 0;
    for (size_t index = 0; index < diagnostics + job.blocks.size(); ++index) {
        const bool warmup = index < diagnostics;
        const bool first = index == diagnostics;
        const auto &data = warmup ? empty : job.blocks[index - diagnostics];
        if (first) ready = ns();
        const Tick begin = ns();
        if (job.protect)
            owner.build(data, q, operands, a, b);
        else
            owner.build(data, worker.writable_request(q), operands, a, b, &worker);
        const Tick packed = ns();
        Tick sealed = packed;
        if (job.protect) {
            if (first) phase("protect");
            nfbridge::Owner snapshot;
#ifdef NF_SERIAL_CONTROL
            auto stores = nfbridge::seal(q, snapshot);
#else
            auto stores = nfbridge::seal(q, snapshot, a, b);
#endif
#ifdef NF_FIXTURES
            const unsigned lost = options.late && index > diagnostics ? 5 : options.missing;
            for (unsigned j = 0; j < lost; ++j) stores[j].clear();
            if (options.damage && index > diagnostics)
                for (unsigned j = 0; j < 5; ++j) stores[j][nfbridge::offset(0,0,j)] ^= 1;
            if (options.scattered && first)
                for (unsigned j : {0u,3u,6u,8u}) stores[j][nfbridge::offset(7,3,j)] ^= 1;
#endif
            unsigned valid = 0;
#ifdef NF_SERIAL_CONTROL
            auto restored = nfbridge::restore_checked(snapshot, stores, valid);
#else
            auto restored = nfbridge::restore_checked(snapshot, stores, valid, a, b);
#endif
            nfbridge::Cleanse wipeRecovered(restored.data(), restored.size());
            available = std::min(available, valid);
            need(restored == q);
            sealed = ns();
            storageAll += sealed - packed;
            if (first) phase("restored");
            worker.send_request(restored);
        }
        const Tick sent = ns();
        if (first) phase(gpu ? "cuda-select" : "local");
        const Tick checkStart = ns();
        replay.evaluate(operands, verified, &product);
        const Tick replayed = ns();
        const Tick arithmetic = worker.receive_reply(reply, true);
        const Tick received = ns();
        if (first) phase("verify");
#ifdef NF_FIXTURES
        if (options.changeReply && index > diagnostics) worker.shared->reply[Wide-1] ^= 1;
#endif
        need(owner.open_verified(worker.shared->reply, Wide, verified, product, result, *owner.encoder[0]));
        plain(data, reference);
        need(result == reference);
        if (!index) {
            const auto before = owner.decryptions;
            memcpy(reply.data(), worker.shared->reply, Wide);
            reply.back() ^= 1;
            need(!owner.open(reply, verified, product, result, *owner.encoder[0]) && before == owner.decryptions);
        }
        if (warmup) continue;
        const auto offset = (index-diagnostics)*N;
        for (size_t i=0; i<N; ++i) {
            const auto value = unsigned(result[2*i]) | (unsigned(result[2*i+1]) << 8);
            if (offset+i < job.expected.size()) {
                need(value == job.expected[offset+i]);
                values.append(int(value));
            } else need(value == 0);
        }
        const Tick end = ns();
        measured.pack += packed-begin;
        measured.storage += sealed-packed;
        measured.publish += sent-sealed;
        measured.arithmetic += arithmetic;
        measured.replay += replayed-checkStart;
        measured.wait += received-replayed;
        measured.decode += end-received;
        measured.checked += end-begin;
    }
    need(values.size() == qsizetype(job.expected.size()));
    worker.finish();
    const QJsonObject timing{
        {"fork", qint64(forked-start)}, {"read", qint64(read-forked)}, {"setup", qint64(setup-read)},
        {"diagnostics", qint64(ready-setup)}, {"storageAll", qint64(storageAll)},
        {"pack", qint64(measured.pack)}, {"storage", qint64(measured.storage)},
        {"publish", qint64(measured.publish)}, {"arithmetic", qint64(measured.arithmetic)},
        {"replay", qint64(measured.replay)}, {"wait", qint64(measured.wait)},
        {"decode", qint64(measured.decode)}, {"checked", qint64(measured.checked)},
        {"owner", qint64(ns()-start)}
    };
    return {{"verified", true}, {"backend", gpu ? "bgv-cuda" : "bgv-cpu"}, {"ninefold", job.protect},
            {"stores", int(available)}, {"batches", int(job.blocks.size())}, {"requestBytes", int(q.size())},
            {"values", values}, {"timingNs", timing}};
}
} // namespace

int main(int argc, char **argv) {
    const Tick start = ns();
    const char *error = "selection";
    try {
        Compute::prepare();
        alarm(120);
        signal(SIGPIPE, SIG_IGN);
#ifdef PROKYON_SELECTION_CUDA
        if (argc == 2 && string_view(argv[1]) == "--probe") {
            // This process only probes hardware. It never forks or reads a job.
            const auto device = QString::fromStdString(selection_cuda::device());
            QFile self("/proc/self/exe"), cpu("/proc/cpuinfo");
            need(!device.isEmpty() && self.open(QIODevice::ReadOnly) && cpu.open(QIODevice::ReadOnly));
            QCryptographicHash hash(QCryptographicHash::Sha256);
            need(hash.addData(&self));
            for (const auto &line : cpu.read(8192).split('\n'))
                if (line.startsWith("model name") || line.startsWith("microcode")) hash.addData(line);
            configure_cpus();
            for (const auto cpuId : lane_cpus) hash.addData(QByteArray::number(cpuId) + "/");
            hash.addData(device.toUtf8());
            const QJsonObject info{{"device", device}, {"profile", QString::fromLatin1(hash.result().toHex())}};
            std::puts(QJsonDocument(info).toJson(QJsonDocument::Compact).constData());
            return 0;
        }
#endif
        const auto opt = options(argc, argv);
        configure_cpus();
        Worker worker(wide);
        const Tick forked = ns();
        phase("read");
        error = "selection-input";
        const auto job = readJob(opt.inlineJob);
        error = "selection";
        const auto report = selectJob(worker, job, opt, start, forked, ns());
        const auto bytes = QJsonDocument(report).toJson(QJsonDocument::Compact);
        return std::fwrite(bytes.data(), 1, bytes.size(), stdout) == size_t(bytes.size()) &&
               !std::fflush(stdout) ? 0 : 1;
    } catch (const nfbridge::Unavailable &) {
        error = "recovery";
    } catch (...) {}
    std::puts(QJsonDocument(QJsonObject{{"error",error}}).toJson(QJsonDocument::Compact).constData());
    return 1;
}
