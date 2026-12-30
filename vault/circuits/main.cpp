// Trusted-host owner and worker for a single checked circuit request.
#include "engine.hpp"
#include <cerrno>
#include <csignal>
#include <iostream>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace circuits;
using Bytes = std::vector<seal::seal_byte>;

void read_exact(int fd, void *data, std::size_t count) {
    auto *p = static_cast<char *>(data);
    while (count) {
        const auto n = read(fd, p, count);
        if (n < 0 && errno == EINTR) continue;
        require(n > 0, "Missing circuit data.");
        p += n;
        count -= n;
    }
}

void send_exact(int fd, const void *data, std::size_t count) {
    auto *p = static_cast<const char *>(data);
    while (count) {
        const auto n = send(fd, p, count, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        require(n > 0, "Circuit peer closed the connection.");
        p += n;
        count -= n;
    }
}

template<class T> Bytes serialize(const T &object) {
    constexpr auto compression = seal::compr_mode_type::none;
    Bytes bytes(object.save_size(compression));
    bytes.resize(object.save(bytes.data(), bytes.size(), compression));
    return bytes;
}

template<class T> void send_object(int fd, const T &object) {
    const auto bytes = serialize(object);
    const std::uint64_t size = bytes.size();
    send_exact(fd, &size, sizeof(size));
    send_exact(fd, bytes.data(), bytes.size());
}

Bytes receive(int fd, std::size_t limit) {
    std::uint64_t size;
    read_exact(fd, &size, sizeof(size));
    require(size > 0 && size <= limit, "Invalid frame length.");
    Bytes bytes(size);
    read_exact(fd, bytes.data(), bytes.size());
    return bytes;
}

template<class T> void load(int fd, const SEALContext &ctx, T &object) {
    // The largest frame is the relinearization key at the fixed CKKS profile.
    const auto bytes = receive(fd, 32U << 20);
    const auto count = object.load(ctx, bytes.data(), bytes.size());
    require(count > 0 && static_cast<std::size_t>(count) == bytes.size(), "Invalid SEAL frame.");
}

// A normal request has one plan. A batch session holds exactly one encrypted
// tile and accepts new public plans with the same scheme and dimensions.
std::string read_plan(int fd) {
    std::uint32_t size;
    read_exact(fd, &size, sizeof(size));
    require(size <= (512U << 10), "Invalid program length.");
    std::string header(size, '\0');
    if (size) read_exact(fd, header.data(), size);
    return header;
}

template<class Eval>
void plans(const Program &shape, bool batch, int fd, bool owner_side, Eval execute) {
    if (!batch) {
        execute(shape);
        return;
    }
    for (;;) {
        auto text = read_plan(owner_side ? STDIN_FILENO : fd);
        if (owner_side) {
            const std::uint32_t size = text.size();
            send_exact(fd, &size, sizeof(size));
            if (size) send_exact(fd, text.data(), size);
        }
        if (text.empty()) return;
        const Program plan(text);
        require(plan.width == shape.width && plan.rows == shape.rows &&
                plan.approximate == shape.approximate, "Incompatible batch query.");
        execute(plan);
    }
}

void worker(const Program &program, int fd, bool batch) {
    const auto ctx = program.context();
    seal::RelinKeys keys;
    if (program.needs_relin || (batch && program.approximate)) load(fd, ctx, keys);
    for (int start = 0; start < program.rows; start += program.slots()) {
        Batch columns(program.width + 1);
        for (auto &x : columns) load(fd, ctx, x);
        if (batch) send_exact(fd, "B", 1);
        plans(program, batch, fd, false, [&](const Program &plan) {
            Engine engine(plan, ctx);
            for (const auto &x : engine.evaluate(columns, keys)) send_object(fd, x);
        });
    }
}

void write_values(const Values &values) {
    std::cout.write(reinterpret_cast<const char *>(values.data()), values.size() * sizeof(double));
    std::cout.flush();
    require(bool(std::cout), "Failed to return circuit results.");
}

Values owner(const Program &program, int fd, bool batch) {
    const auto ctx = program.context();
    Engine engine(program, ctx);
    seal::KeyGenerator keygen(ctx);
    seal::PublicKey pub;
    keygen.create_public_key(pub);
    seal::Encryptor encrypt(ctx, pub);
    seal::Decryptor decrypt(ctx, keygen.secret_key());
    seal::RelinKeys keys;
    if (program.needs_relin || (batch && program.approximate)) {
        keygen.create_relin_keys(keys);
        send_object(fd, keys);
    }
    Values result(batch ? 0 : program.rows * program.outputs.size());
    for (int start = 0; start < program.rows; start += program.slots()) {
        const int count = std::min(program.slots(), program.rows - start);
        Values rows(count * program.width);
        read_exact(STDIN_FILENO, rows.data(), rows.size() * sizeof(double));
        for (double value : rows) {
            require(std::isfinite(value) && std::abs(value) <= 1e6 &&
                    (program.approximate || (value >= 0 && value < modulus && std::trunc(value) == value)),
                    "Invalid circuit input.");
        }
        Batch columns(program.width + 1);
        Values column(program.slots(), 0);
        for (int j = 0; j <= program.width; ++j) {
            for (int i = 0; i < count; ++i)
                column[i] = j == program.width ? 0 : rows[i * program.width + j];
            encrypt.encrypt(engine.encode(column), columns[j]);
            send_object(fd, columns[j]);
        }
        if (batch) {
            char ready;
            read_exact(fd, &ready, 1);
            require(ready == 'B', "Worker failed to retain batch.");
            std::cout.put(ready).flush();
        }
        plans(program, batch, fd, true, [&](const Program &plan) {
            // Verify all serialized outputs for this tile before opening any.
            Engine evaluator(plan, ctx);
            const auto replay = evaluator.evaluate(columns, keys);
            for (const auto &expected : replay) {
                const auto bytes = serialize(expected);
                require(receive(fd, bytes.size()) == bytes, "Ciphertext replay mismatch.");
            }
            if (batch) result.resize(count * replay.size());
            for (std::size_t j = 0; j < replay.size(); ++j) {
                Plaintext p;
                decrypt.decrypt(replay[j], p);
                auto decoded = engine.decode(p);
                require(decoded.size() == std::size_t(program.slots()), "Invalid decoded size.");
                for (int i = 0; i < count; ++i) {
                    require(std::isfinite(decoded[i]), "Non-finite circuit output.");
                    result[(start + i) * replay.size() + j] = decoded[i];
                }
            }
            if (batch) write_values(result);
        });
    }
    char extra;
    require(read(STDIN_FILENO, &extra, 1) == 0, "Trailing input data.");
    return result;
}

void wait_for(pid_t pid) {
    int status = 0;
    pid_t child;
    do {
        child = waitpid(pid, &status, 0);
    } while (child < 0 && errno == EINTR);
    require(child == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "Circuit worker did not exit cleanly.");
}
} // namespace

int main(int argc, char **argv) try {
    const rlimit disabled{0, 0};
    require(setrlimit(RLIMIT_CORE, &disabled) == 0, "Cannot disable core dumps.");
    // Read only the public plan before fork. Unbuffered reads prevent lookahead
    // into the owner's plaintext. Keys and all input buffers follow the fork.
    const bool batch = argc == 2 && std::string(argv[1]) == "--batch";
    require(argc == 1 || batch, "Unknown worker option.");
    auto header = read_plan(STDIN_FILENO);
    if (batch) {
        require(header.compare(0, 5, "PFB1 ") == 0, "Missing batch header.");
        header.replace(0, 4, "PFC2");
    }
    const Program program(header);
    require(!batch || program.rows <= program.slots(), "Batch must fit one tile.");
    int channel[2];
    require(socketpair(AF_UNIX, SOCK_STREAM, 0, channel) == 0, "Cannot open local socket.");
    auto pid = fork();
    require(pid >= 0, "Cannot start circuit worker.");
    if (!pid) {
        close(channel[0]);
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
        try {
            worker(program, channel[1], batch);
            _exit(0);
        } catch (const std::exception &e) {
            std::cerr << "Worker error: " << e.what() << '\n';
            _exit(1);
        }
    }
    close(channel[1]);
    Values result;
    try {
        result = owner(program, channel[0], batch);
    } catch (...) {
        close(channel[0]);
        kill(pid, SIGKILL);
        int status;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        throw;
    }
    close(channel[0]);
    wait_for(pid);
    if (!batch) write_values(result);
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
