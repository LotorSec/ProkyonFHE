// Synthetic local benchmark. No network API or decryption endpoint.
#include "worker_channels.h"
#include <seal/seal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstring>
#include <cerrno>
#include <future>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace seal;
using Clock = std::chrono::steady_clock;
using Tick = Clock::time_point;
using Bytes = std::string;
constexpr size_t slots = 4096;
constexpr uint64_t plain_mod = 65537;
constexpr size_t max_request = 8 << 20, max_reply = 256 << 10;
// Four encrypted base-16 digits avoid wrap for any 4096 unsigned 16-bit inputs.
constexpr size_t sum_lanes = 4;
static_assert(15 * slots < plain_mod);
static_assert(SEAL_VERSION_MAJOR == 4 && SEAL_VERSION_MINOR == 1 && SEAL_VERSION_PATCH == 2);

int64_t elapsed(Tick t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
}

void require(bool ok) {
    if (!ok) throw std::runtime_error("count rejected");
}

SEALContext context() {
    EncryptionParameters params(scheme_type::bgv);
    params.set_poly_modulus_degree(slots);
    params.set_coeff_modulus(CoeffModulus::BFVDefault(slots, sec_level_type::tc128));
    params.set_plain_modulus(plain_mod);
    SEALContext ctx(params, true, sec_level_type::tc128);
    require(ctx.parameters_set() && ctx.first_context_data()->qualifiers().using_batching);
    return ctx;
}

// Each rotation doubles the covered interval in a 2 x 2048 matrix.
// Finish by swapping rows and adding. Every slot now contains the total.
Ciphertext evaluate(const SEALContext &ctx, const GaloisKeys &keys, Ciphertext total) {
    Evaluator ev(ctx);
    Ciphertext other;
    for (int step = 1; step < int(slots / 2); step *= 2) {
        ev.rotate_rows(total, step, keys, other);
        ev.add_inplace(total, other);
    }
    ev.rotate_columns(total, keys, other);
    ev.add_inplace(total, other);
    return total;
}

using Pack = std::vector<Ciphertext>;
Pack reduce(const SEALContext &ctx, const GaloisKeys &keys, const Pack &input) {
    // Each lane has its own evaluator and scratch space. The context,
    // rotation keys, and original encrypted inputs are read-only.
    Pack output(input.size());
    std::vector<std::future<Ciphertext>> pending;
    for (size_t i = 1; i < input.size(); ++i)
        pending.emplace_back(std::async(std::launch::async, [&, i] {
            return evaluate(ctx, keys, input[i]);
        }));
    output[0] = evaluate(ctx, keys, input[0]);
    for (size_t i = 1; i < input.size(); ++i) output[i] = pending[i-1].get();
    return output;
}

template<typename T>
Bytes encode(const T &value) {
    // The evaluation key dominates the packet. Serialize into its final
    // buffer so the string stream does not copy several megabytes twice.
    const auto bound = value.save_size(compr_mode_type::none);
    require(bound > 0 && size_t(bound) <= max_request);
    Bytes out(size_t(bound), '\0');
    const auto n = value.save(reinterpret_cast<seal_byte *>(out.data()), out.size(), compr_mode_type::none);
    require(n > 0 && size_t(n) <= out.size());
    out.resize(size_t(n));
    return out;
}

template<typename T>
void decode(const SEALContext &ctx, std::string_view &packet, T &value) {
    require(!packet.empty());
    const auto n = value.load(ctx, reinterpret_cast<const seal_byte *>(packet.data()), packet.size());
    require(n > 0 && size_t(n) <= packet.size());
    packet.remove_prefix(size_t(n));
}

Bytes encode_pack(const Pack &values) {
    std::ostringstream out;
    for (const auto &value : values) value.save(out, compr_mode_type::none);
    return out.str();
}

// Private socket to a single local child. Lengths are implicit in EOF.
// The worker reports diagnostics separately from the encrypted output.
void send_all(int fd, const char *p, size_t size) {
    while (size) {
        const auto n = write(fd, p, size);
        require(n > 0);
        p += n;
        size -= size_t(n);
    }
}

Bytes receive(int fd, size_t bound) {
    Bytes data;
    data.reserve(bound);
    std::array<char, 65536> block;
    for (;;) {
        const auto n = read(fd, block.data(), block.size());
        if (!n) return data;
        require(n > 0 && data.size() + size_t(n) <= bound);
        data.append(block.data(), size_t(n));
    }
}

using WorkerTimes = std::array<int64_t, 4>;
void worker(int fd, size_t lanes) {
    auto t = Clock::now();
    const auto ctx = context();
    WorkerTimes times{};
    times[0] = elapsed(t);
    const auto request = receive(fd, max_request);
    t = Clock::now();
    std::string_view in(request);
    GaloisKeys keys;
    Pack input(lanes);
    decode(ctx, in, keys);
    for (auto &item : input) {
        decode(ctx, in, item);
        require(item.parms_id() == ctx.first_parms_id() && item.size() == 2 && item.is_ntt_form());
    }
    require(in.empty());
    times[1] = elapsed(t);
    t = Clock::now();
    const auto output = reduce(ctx, keys, input);
    times[2] = elapsed(t);
    t = Clock::now();
    const auto reply = encode_pack(output);
    times[3] = elapsed(t);
    send_all(fd, reinterpret_cast<const char *>(times.data()), sizeof times);
    send_all(fd, reply.data(), reply.size());
}

void owner(int fd, pid_t pid, bool test_mismatch, Tick start, size_t lanes) {
    const auto fork_ns = elapsed(start);
    auto t = Clock::now();
    // The owner alone receives the bounded pipe, after the worker fork.
    const size_t width = lanes == 1 ? 1 : 2;
    const auto data = receive(STDIN_FILENO, slots * width);
    require(data.size() % width == 0);
    std::vector<std::vector<uint64_t>> values(lanes, std::vector<uint64_t>(slots));
    uint64_t expected = 0;
    for (size_t i = 0; i < data.size() / width; ++i) {
        uint64_t x = uint8_t(data[i * width]);
        if (width == 1) require(x <= 1);
        else x |= uint64_t(uint8_t(data[i * width + 1])) << 8;
        expected += x;
        for (size_t j = 0; j < lanes; ++j) values[j][i] = (x >> (4*j)) & 15;
    }
    const auto read_ns = elapsed(t);

    t = Clock::now();
    const auto ctx = context();
    BatchEncoder codec(ctx);
    require(codec.slot_count() == slots);
    const auto setup_ns = elapsed(t);

    t = Clock::now();
    KeyGenerator kg(ctx);
    PublicKey pk;
    kg.create_public_key(pk);
    GaloisKeys keys;
    std::vector<int> rotations{0}; // zero requests the column swap
    for (int step = 1; step < int(slots / 2); step *= 2) rotations.push_back(step);
    kg.create_galois_keys(rotations, keys);
    const auto keygen_ns = elapsed(t);

    t = Clock::now();
    Plaintext pt;
    Encryptor encrypt(ctx, pk);
    Pack input(lanes);
    for (size_t i = 0; i < lanes; ++i) {
        codec.encode(values[i], pt);
        encrypt.encrypt(pt, input[i]);
    }
    const auto encrypt_ns = elapsed(t);

    t = Clock::now();
    const auto material = encode(keys);
    const auto ciphertext = encode_pack(input);
    require(material.size() + ciphertext.size() <= max_request);
    const auto encode_ns = elapsed(t);

    t = Clock::now();
    send_all(fd, material.data(), material.size());
    send_all(fd, ciphertext.data(), ciphertext.size());
    require(shutdown(fd, SHUT_WR) == 0);
    const auto upload_ns = elapsed(t);
    t = Clock::now();
    // Overlap owner replay with worker processing for the wider operation.
    Pack replay;
    if (lanes > 1) replay = reduce(ctx, keys, input);
    const auto overlap_ns = lanes > 1 ? elapsed(t) : 0;
    t = Clock::now();
    const auto response = receive(fd, max_reply * lanes);
    const auto receive_ns = elapsed(t);
    int status;
    struct rusage child{};
    require(wait4(pid, &status, 0, &child) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    WorkerTimes times{};
    require(response.size() > sizeof times);
    std::memcpy(times.data(), response.data(), sizeof times);
    auto reply = response.substr(sizeof times);

    // Never deserialize or decrypt an arbitrary reply. Replay locally under
    // the same fixed parameters, compare all bytes and open only that replay.
    t = Clock::now();
    if (lanes == 1) replay = reduce(ctx, keys, input);
    const auto trusted = encode_pack(replay);
    if (test_mismatch) reply.back() ^= 1;
    if (reply != trusted) {
        if (test_mismatch) {
            std::cout << "{\"mismatch_rejected_before_decryption\":true}\n";
            return;
        }
        throw std::runtime_error("unverified evaluation");
    }
    require(!test_mismatch);
    const auto verify_ns = elapsed(t) + overlap_ns;

    t = Clock::now();
    Decryptor decrypt(ctx, kg.secret_key());
    uint64_t answer = 0;
    for (size_t i = 0; i < lanes; ++i) {
        decrypt.decrypt(replay[i], pt);
        std::vector<uint64_t> result;
        codec.decode(pt, result);
        const auto digit = std::accumulate(values[i].begin(), values[i].end(), uint64_t{0});
        require(result.size() == slots && std::all_of(result.begin(), result.end(),
                [digit](uint64_t x) { return x == digit; }));
        answer += result.front() << (4*i);
    }
    require(answer == expected);
    const auto check_ns = elapsed(t);
    struct rusage self{};
    require(getrusage(RUSAGE_SELF, &self) == 0);
    std::cout << (lanes == 1 ? "{\"count\":" : "{\"sum\":") << answer
              << ",\"owner_peak_kib\":" << self.ru_maxrss
              << ",\"worker_peak_kib\":" << child.ru_maxrss
              << ",\"evaluation_key_bytes\":" << material.size()
              << ",\"input_ciphertext_bytes\":" << ciphertext.size()
              << ",\"output_ciphertext_bytes\":" << reply.size()
              << ",\"diagnostic_bytes\":" << sizeof times
              << ",\"ns\":{\"fork\":" << fork_ns << ",\"owner_input\":" << read_ns
              << ",\"owner_setup\":" << setup_ns << ",\"keygen\":" << keygen_ns
              << ",\"pack_encrypt\":" << encrypt_ns << ",\"serialize\":" << encode_ns
              << ",\"upload\":" << upload_ns << ",\"wait_reply\":" << receive_ns
              << ",\"worker_setup\":" << times[0] << ",\"worker_load\":" << times[1]
              << ",\"worker_eval\":" << times[2] << ",\"worker_serialize\":" << times[3]
              << ",\"owner_replay_compare\":" << verify_ns
              << ",\"decrypt_decode_check\":" << check_ns
              << ",\"native_wall\":" << elapsed(start) << "}}\n";
}
} // namespace

int main(int argc, char **argv) try {
    const auto start = Clock::now();
    const bool test = argc == 2 && std::string_view(argv[1]) == "--test-mismatch";
    const bool sum = argc == 2 && std::string_view(argv[1]) == "--sum-u16";
    require(argc == 1 || test || sum);
    const size_t lanes = sum ? sum_lanes : 1;
    std::signal(SIGPIPE, SIG_IGN);
    alarm(20);
    rlimit no_core{0, 0};
    require(setrlimit(RLIMIT_CORE, &no_core) == 0 && prctl(PR_SET_DUMPABLE, 0L) == 0);
    int pair[2];
    require(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
    const auto parent = getpid();
    const auto pid = fork(); // Before reading the bits or making any keys.
    require(pid >= 0);
    if (!pid) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent ||
            !isolateWorkerChannels(pair[1], pair[1])) _exit(1);
        alarm(20);
        try { worker(pair[1], lanes); } catch (...) { _exit(1); }
        _exit(0);
    }
    close(pair[1]);
    try {
        owner(pair[0], pid, test, start, lanes);
    } catch (...) {
        // Also reap the worker on malformed owner inputs and broken pipes.
        close(pair[0]);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        throw;
    }
    close(pair[0]);
    return 0;
} catch (...) {
    std::cerr << "synthetic count failed\n";
    return 1;
}
