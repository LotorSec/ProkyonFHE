// Reuse the tested worker, packing logic and circuit without modifying the
// benchmark source. This entry point serves one batch and returns actual CKKS
// outputs to Python, instead of emitting timing records.
#define COMPUTE_FILE "candidate.inc"
#define main prokyon_benchmark_main
#include "service.cpp"
#undef main
#include <sys/resource.h>

namespace {
D read_array(size_t count) {
    D data(count);
    cin.read(reinterpret_cast<char *>(data.data()), count * sizeof(double));
    check(bool(cin));
    for (double v : data) check(std::isfinite(v));
    return data;
}

void evaluate_once(Pipe channel) {
    // Only the owner has the plaintext input pipe. Read after fork so the
    // worker cannot inherit these input buffers or the new secret key.
    auto input = read_array(elts);
    auto truth = read_array(2 * elts);
    auto coeff = read_array(17);
    check(cin.peek() == EOF);

    auto ctx = context();
    KeyGenerator keys(ctx);
    PublicKey pub;
    keys.create_public_key(pub);
    Encryptor encrypt(ctx, pub);
    Decryptor decrypt(ctx, keys.secret_key());
    CKKSEncoder codec(ctx);
    auto rel = keys.create_relin_keys();
    U key_size = rel.save(reinterpret_cast<seal::seal_byte *>(channel.data),
                          capacity, compr_mode_type::none);
    check(key_size + coeff.size() * sizeof(double) < capacity);
    memcpy(channel.data + key_size, coeff.data(), coeff.size() * sizeof(double));
    channel.give(Control{0, 10, key_size});
    check(channel.take().a == key_size);

    // The scale must follow the original service's degree-eight evaluation.
    const auto &primes = ctx.first_context_data()->parms().coeff_modulus();
    const size_t n = primes.size();
    const double centered =
        (log2(S / 4) + log2(coeff[10]) +
         4 * log2(double(primes[n - 1].value())) +
         2 * log2(double(primes[n - 2].value())) +
         log2(double(primes[n - 3].value()))) / 8;
    V encrypted(16), softmax, layernorm;
    double encode_time, encrypt_time;
    prepare(input, exp2(centered) / 4, encrypted, codec, encrypt,
            encode_time, encrypt_time);
    auto bytes = transfer<true>(channel.data, capacity, encrypted, ctx, 1, 1, true);
    channel.give(Control{1, 2, bytes});
    auto r = channel.take();
    check(r.seq == 1 && r.mode == 2 && r.a < capacity && r.b <= capacity - r.a);
    check(r.rs == 40 && r.rl == 16);
    transfer<false>(channel.data, r.a, softmax, ctx, 1, 2, 2);
    transfer<false>(channel.data + r.a, r.b, layernorm, ctx, 1, 3, 2);
    channel.give(Control{2, 100});

    D output(2 * elts);
    decode_pair(softmax, layernorm, output, codec, decrypt);
    double soft_err, norm_err, sum_err;
    validate(output, truth, soft_err, norm_err, sum_err);
    cout.write(reinterpret_cast<const char *>(output.data()), output.size() * sizeof(double));
    cout.flush();
    check(bool(cout));
}
}  // namespace

int main() try {
    const rlimit no_core{0, 0};
    check(setrlimit(RLIMIT_CORE, &no_core) == 0);
    auto memory = static_cast<unsigned char *>(mmap(
        nullptr, capacity, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    check(memory != MAP_FAILED);
    int fd[2];
    check(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fd) == 0);
    auto pid = fork();
    check(pid >= 0);
    if (pid == 0) {
        close(fd[0]);
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
        try {
            worker({fd[1], memory});
            _exit(0);
        } catch (const std::exception &e) {
            cerr << "Worker failed. " << e.what() << endl;
            _exit(1);
        }
    }
    close(fd[1]);
    try {
        evaluate_once({fd[0], memory});
    } catch (...) {
        close(fd[0]);
        waitpid(pid, nullptr, 0);
        throw;
    }
    close(fd[0]);
    int status = 0;
    check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    munmap(memory, capacity);
    return 0;
} catch (const std::exception &e) {
    cerr << e.what() << endl;
    return 1;
}
