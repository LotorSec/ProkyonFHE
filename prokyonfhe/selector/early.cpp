// ProkyonFHE BGV packed selection. Synthetic input and private local pipes
// only. All cryptographic operations and object serialization use Microsoft
// SEAL.
#include <algorithm>
#include <array>
#include <sched.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <seal/seal.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <new>
#include <immintrin.h>
#include <atomic>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <zstd.h>

using namespace seal;
using namespace std;
using Buffer = vector<uint8_t>;
using Tick = uint64_t;
constexpr size_t N = 4096, Box = 64 + 4096 * 2 * 9, Wide = 64 + 4096 * 3 * 9,
                 Raw = 4 * N + N / 8;
// SEAL 4.1.2 stock BGV profile.
constexpr parms_id_type profile = {
    5946744716145037824ULL, 17664627374079235316ULL, 3292574313583339886ULL,
    12425408003209267489ULL};
Tick ns() {
  return chrono::duration_cast<chrono::nanoseconds>(
             chrono::steady_clock::now().time_since_epoch())
      .count();
}
void need(bool ok) {
  if (!ok)
    throw runtime_error("local benchmark contract failed");
}
bool option_enabled(const char *name) {
  const char *value = std::getenv(name);
  return value && std::strcmp(value, "1") == 0;
}
// The measured one-client affinity variant assigns producer lanes to distinct
// allowed CPUs. After packing, the worker and the replay use distinct CPUs.
std::array<int, 3> lane_cpus{-1, -1, -1};
void configure_cpus() {
  if (!option_enabled("PROKYON_PIN_LANES"))
    return;
  cpu_set_t available;
  need(sched_getaffinity(0, sizeof(available), &available) == 0);
  size_t seen = 0;
  for (int cpu = 0; cpu < CPU_SETSIZE && seen < lane_cpus.size(); ++cpu)
    if (CPU_ISSET(cpu, &available))
      lane_cpus[seen++] = cpu;
  need(seen == lane_cpus.size());
}
void pin_lane(int role) {
  if (role < 0 || lane_cpus[role] < 0)
    return;
  cpu_set_t target;
  CPU_ZERO(&target);
  CPU_SET(lane_cpus[role], &target);
  need(sched_setaffinity(0, sizeof(target), &target) == 0);
}
void put(int fd, const void *data, size_t count) {
  auto p = static_cast<const uint8_t *>(data);
  while (count) {
    auto n = write(fd, p, count);
    if (n < 0 && errno == EINTR)
      continue;
    need(n > 0);
    count -= n;
    p += n;
  }
}
void get(int fd, void *data, size_t count) {
  auto p = static_cast<uint8_t *>(data);
  while (count) {
    auto n = read(fd, p, count);
    if (n < 0 && errno == EINTR)
      continue;
    need(n > 0);
    count -= n;
    p += n;
  }
}
struct Profile {
  bool compact;
  size_t setup() const { return compact ? 320 * 1024 : 128; }
  size_t reply() const { return compact ? Box : Wide; }
};
EncryptionParameters params() {
  EncryptionParameters p(scheme_type::bgv);
  p.set_poly_modulus_degree(N);
  p.set_coeff_modulus(CoeffModulus::BFVDefault(N, sec_level_type::tc128));
  p.set_plain_modulus(65537);
  need(p.parms_id() == profile);
  return p;
}
// A reversible byte shuffle on the opaque, uncompressed SEAL byte stream.
// Every position, including the tail, is preserved. Zstd runs on the result.
void transpose(const uint8_t *src, uint8_t *dst, size_t bytes, bool inverse) {
  size_t words = bytes / 8;
  for (size_t j = 0; j < 8; ++j) {
    if (inverse) {
      for (size_t i = 0; i < words; ++i)
        dst[i * 8 + j] = src[j * words + i];
    } else {
      for (size_t i = 0; i < words; ++i)
        dst[j * words + i] = src[i * 8 + j];
    }
  }
  memcpy(dst + words * 8, src + words * 8, bytes % 8);
}
constexpr size_t MaxObject = 1024 * 1024;
template <class T> size_t save_frame(const T &obj, uint8_t *buf, size_t limit) {
  size_t bound = obj.save_size(compr_mode_type::none);
  need(bound <= MaxObject);
  thread_local vector<seal_byte> bytes;
  thread_local Buffer packed;
  bytes.resize(bound);
  auto used =
      size_t(obj.save(bytes.data(), bytes.size(), compr_mode_type::none));
  need(used && used <= bound);
  packed.resize(used);
  transpose(reinterpret_cast<const uint8_t *>(bytes.data()), packed.data(),
            used, false);
  size_t n = ZSTD_compress(buf + 4, limit - 4, packed.data(), used, 1);
  need(!ZSTD_isError(n) && n > 0 && n + 4 <= limit);
  for (int j = 0; j < 4; j++)
    buf[j] = uint8_t(n >> (24 - 8 * j));
  memset(buf + 4 + n, 0, limit - 4 - n);
  return n;
}
template <class T>
void load_frame(const SEALContext &ctx, const uint8_t *b, size_t size, T &obj) {
  size_t n = 0;
  for (int j = 0; j < 4; j++)
    n = n * 256 + b[j];
  need(n && n <= size - 4);
  need(all_of(b + 4 + n, b + size, [](uint8_t v) { return v == 0; }));
  auto length = ZSTD_getFrameContentSize(b + 4, n);
  need(length > 0 && length <= MaxObject &&
       ZSTD_findFrameCompressedSize(b + 4, n) == n);
  thread_local Buffer packed;
  thread_local vector<seal_byte> bytes;
  bytes.resize(length);
  packed.resize(length);
  need(ZSTD_decompress(packed.data(), length, b + 4, n) == length);
  transpose(packed.data(), reinterpret_cast<uint8_t *>(bytes.data()), length,
            true);
  need(size_t(obj.load(ctx, bytes.data(), length)) == length);
}
#include "frame36.hpp"

using Columns = array<Ciphertext, 3>;
class Lane {
  mutex m;
  condition_variable cv;
  deque<function<void()>> jobs;
  const size_t capacity;
  bool stop = false;
  thread runner;

public:
  explicit Lane(size_t capacity = 1, int cpu_role = -1)
      : capacity(capacity), runner([this, cpu_role] {
          pin_lane(cpu_role);
          for (;;) {
            unique_lock<mutex> lock(m);
            cv.wait(lock, [this] { return stop || !jobs.empty(); });
            if (stop && jobs.empty())
              return;
            auto next = move(jobs.front());
            jobs.pop_front();
            lock.unlock();
            next();
          }
        }) {}
  template <typename F> auto submit(F f) {
    using R = invoke_result_t<F>;
    auto task = make_shared<packaged_task<R()>>(move(f));
    auto result = task->get_future();
    {
      lock_guard<mutex> guard(m);
      need(jobs.size() < capacity && !stop);
      jobs.emplace_back([task] { (*task)(); });
    }
    cv.notify_one();
    return result;
  }
  ~Lane() {
    {
      lock_guard<mutex> guard(m);
      stop = true;
    }
    cv.notify_one();
    runner.join();
  }
};
struct Review {
  SEALContext ctx;
  Evaluator eval;
  RelinKeys keys;
  Profile mode;
  Review(Profile p)
      : ctx(params(), true, sec_level_type::tc128), eval(ctx), mode(p) {
    need(ctx.parameters_set());
  }
  void setup(const Buffer &s) {
    need(s.size() == mode.setup());
    if (mode.compact)
      load_frame(ctx, s.data(), s.size(), keys);
    else {
      // The worker already has the public profile. Confirm its exact ID, no
      // keys sent.
      need(memcmp(s.data(), profile.data(), sizeof(profile)) == 0);
      need(all_of(s.begin() + sizeof(profile), s.end(),
                  [](uint8_t b) { return b == 0; }));
    }
  }
  Tick evaluate(Columns &operands, uint8_t *out, size_t size, Ciphertext *local_result = nullptr) {
    auto &[left, right, flag] = operands;
    need(left.size() == 2 && right.size() == 2 && flag.size() == 2);
    auto start = ns();
    Ciphertext product;
    if (local_result) {
      // Replay the entire operation independently on the owner's retained
      // encryptions. The worker receives only the serialized request.
      Ciphertext diff;
      eval.sub(left, right, diff);
      eval.multiply_inplace(diff, flag);
      product = move(diff);
      if (mode.compact)
        eval.relinearize_inplace(product, keys);
      eval.add_inplace(product, right);
    } else {
      eval.sub_inplace(left, right);
      eval.multiply_inplace(flag, left);
      if (mode.compact)
        eval.relinearize_inplace(flag, keys);
      eval.add_inplace(flag, right);
      product = move(flag);
    }
    auto elapsed = ns() - start;
    need(product.size() == (mode.compact ? 2 : 3) && size == mode.reply());
    save_frame(product, out, size);
    if (local_result)
      *local_result = move(product);
    return elapsed;
  }
  Tick evaluate(Columns &operands, Buffer &out, Ciphertext *local_result = nullptr) {
    return evaluate(operands, out.data(), out.size(), local_result);
  }
  Tick compute(const uint8_t *q, uint8_t *out, size_t size) {
    Columns inputs;
    for (size_t i = 0; i < inputs.size(); ++i)
      load_frame(ctx, q + i * Box, Box, inputs[i]);
    return evaluate(inputs, out, size);
  }

};
// One outstanding job per peer. The pipes carry doorbells, the map contains
// only serialized ciphertexts and a lock-free delivery flag. Both mapped
// payload areas are created before there is an owner key or a raw fixture.
struct SharedFrames {
  static_assert(std::atomic<unsigned>::is_always_lock_free);
  std::atomic<unsigned> state{0};
  std::atomic<unsigned> ready{0};
  alignas(64) uint8_t request[3 * Box];
  alignas(64) uint8_t reply[Wide];
};
void worker(int input, int output, Profile mode, SharedFrames *shared) {
  pin_lane(2);
  Review w(mode);
  Buffer init(mode.setup()), q(3 * Box), reply(mode.reply());
  put(output, "R", 1);
  bool ready = false;
  for (;;) {
    char cmd;
    get(input, &cmd, 1);
    if (cmd == 'X')
      return;
    if (cmd == 'S') {
      get(input, init.data(), init.size());
      w.setup(init);
      ready = true;
      put(output, "A", 1);
      continue;
    }
    need(cmd == 'Q' && ready);
    Tick elapsed;
    if (shared) {
      need(shared->state.load(memory_order_acquire) == 1);
      // The first signal is posted by the packing thread sharing this core.
      // Each private unpack starts only after that column's release.
      Columns incoming;
      unsigned seen=0; const auto start=ns();
      for (size_t spins=0;seen!=7;++spins) {
        const auto now=shared->ready.load(memory_order_acquire);
        need((now&2) && !(now&~7u));
        unsigned fresh=now&~seen;
        if(!fresh) {
          _mm_pause();
          if(spins%32768==32767) {
            if(ns()-start>5000000000ULL || getppid()==1) throw runtime_error("owner exited");
            sched_yield();
          }
          continue;
        }
        for(unsigned i=0;i<3;++i)if(fresh&(1u<<i))
          load_frame(w.ctx,shared->request+i*Box,Box,incoming[i]);
        seen=now;
      }
      elapsed = w.evaluate(incoming,shared->reply,mode.reply());
      shared->state.store(2, memory_order_release);
      put(output, &elapsed, sizeof(elapsed));
    } else {
      get(input, q.data(), q.size());
      elapsed = w.compute(q.data(), reply.data(), reply.size());
      put(output, &elapsed, sizeof(elapsed));
      put(output, reply.data(), reply.size());
    }
  }
}
struct Worker {
  int up, down;
  pid_t pid;
  const bool direct = option_enabled("PROKYON_DIRECT");
  SharedFrames *shared = nullptr;
  explicit Worker(Profile mode) {
    need(!direct || option_enabled("PROKYON_SHM"));
    if (option_enabled("PROKYON_SHM")) {
      void *storage = mmap(nullptr, sizeof(SharedFrames), PROT_READ | PROT_WRITE,
                           MAP_SHARED | MAP_ANONYMOUS, -1, 0);
      need(storage != MAP_FAILED);
      shared = new (storage) SharedFrames;
    }
    int a[2], b[2];
    if (option_enabled("PROKYON_SOCKET")) {
      need(socketpair(AF_UNIX, SOCK_STREAM, 0, a) == 0 &&
           socketpair(AF_UNIX, SOCK_STREAM, 0, b) == 0);
    } else {
      need(pipe(a) == 0 && pipe(b) == 0);
    }
    pid = fork();
    need(pid >= 0);
    if (pid == 0) {
      close(a[1]);
      close(b[0]);
      // In CLI mode only the owner may read or write the caller's clear pipes.
      if (option_enabled("PROKYON_OWNER_STREAM")) {
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
      }
      try {
        worker(a[0], b[1], mode, shared);
        _exit(0);
      } catch (const exception &e) {
        cerr << "child " << e.what() << endl;
        _exit(2);
      }
    }
    close(a[0]);
    close(b[1]);
    up = a[1];
    down = b[0];
    char ready;
    get(down, &ready, 1);
    need(ready == 'R');
  }
  void setup(const Buffer &s) {
    put(up, "S", 1);
    put(up, s.data(), s.size());
    char response;
    get(down, &response, 1);
    need(response == 'A');
  }
  uint8_t *writable_request(Buffer &q) {
    need(q.size() == 3 * Box);
    return direct ? shared->request : q.data();
  }
  void send_request(const Buffer &q, bool prepared_in_place = false) {
    if (shared) {
      need(q.size() == sizeof(shared->request));
      if (!prepared_in_place)
        memcpy(shared->request, q.data(), q.size());
      shared->state.store(1, memory_order_release);
    }
    put(up, "Q", 1);
    if (!shared)
      put(up, q.data(), q.size());
  }
  Tick receive_reply(Buffer &r) {
    Tick t;
    get(down, &t, 8);
    if (shared) {
      need(shared->state.load(memory_order_acquire) == 2 &&
           r.size() <= sizeof(shared->reply));
      memcpy(r.data(), shared->reply, r.size());
    } else {
      get(down, r.data(), r.size());
    }
    return t;
  }
  Tick run(const Buffer &q, Buffer &r, bool prepared_in_place = false) {
    send_request(q, prepared_in_place);
    return receive_reply(r);
  }
  void finish() {
    put(up, "X", 1);
    close(up);
    close(down);
    int status = 0;
    need(waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
    if (shared) {
      shared->~SharedFrames();
      need(munmap(shared, sizeof(SharedFrames)) == 0);
      shared = nullptr;
    }
  }
};
struct Client {
  const bool owner_only = option_enabled("PROKYON_OWNER_ONLY");
  SEALContext ctx{params(), true, sec_level_type::tc128};
  KeyGenerator gen{ctx};
  PublicKey pub;
  array<unique_ptr<BatchEncoder>, 3> encoder;
  array<unique_ptr<Encryptor>, 3> enc;
  Decryptor dec{ctx, gen.secret_key()};
  size_t decryptions = 0;
  Client() {
    need(ctx.parameters_set());
    if (!owner_only)
      gen.create_public_key(pub);
    for (int i = 0; i < 3; i++) {
      encoder[i] = make_unique<BatchEncoder>(ctx);
      if (owner_only)
        enc[i] = make_unique<Encryptor>(ctx, gen.secret_key());
      else
        enc[i] = make_unique<Encryptor>(ctx, pub);
    }
  }
  Buffer setup(Profile mode) {
    Buffer s(mode.setup());
    if (mode.compact) {
      RelinKeys keys;
      gen.create_relin_keys(keys);
      save_frame(keys, s.data(), s.size());
    } else
      memcpy(s.data(), profile.data(), sizeof(profile));
    return s;
  }
  void column(const Buffer &raw, size_t col, uint8_t *out, Ciphertext &sealed) {
    vector<uint64_t> vals(N);
    if (col == 2)
      for (size_t i = 0; i < N; i++)
        vals[i] = (raw[4 * N + i / 8] >> (i % 8)) & 1;
    else
      for (size_t i = 0; i < N; i++) {
        size_t j = 2 * (N * col + i);
        vals[i] = raw[j] + 256u * raw[j + 1];
      }
    Plaintext plain(MemoryPoolHandle::ThreadLocal());
    encoder[col]->encode(vals, plain);
    if (owner_only) {
      // The destination-taking overload materializes the full ciphertext.
      enc[col]->encrypt_symmetric(plain, sealed, MemoryPoolHandle::ThreadLocal());
    } else {
      enc[col]->encrypt(plain, sealed, MemoryPoolHandle::ThreadLocal());
    }
    save_frame(sealed, out, Box);
  }
  void build(const Buffer &raw, uint8_t *out, Columns &inputs, Lane &first, Lane &second, Worker *early=nullptr) {
    if(early) {
       need(early->direct && early->shared && out==early->shared->request);
       early->shared->ready.store(0,memory_order_relaxed);
       early->shared->state.store(1,memory_order_release);
    }
    auto finish=[&](size_t col) {
       column(raw,col,out+col*Box,inputs[col]);
       if(early) {
         early->shared->ready.fetch_or(1u<<col,memory_order_release);
         if(col==1)put(early->up,"Q",1);
       }
    };
    if (option_enabled("PROKYON_SERIAL_PACK")) {
      for (size_t col = 0; col < inputs.size(); ++col)
        column(raw, col, out + col * Box, inputs[col]);
      return;
    }
    auto a = first.submit([&] { finish(0); });
    future<void> b;
    try {
      b = second.submit([&] { finish(1); });
      finish(2);
      a.get();
      b.get();
    } catch (...) {
      // Futures from packaged_task do not join on destruction. Both writers
      // must release their references before the caller can discard the batch.
      if (a.valid()) a.wait();
      if (b.valid()) b.wait();
      throw;
    }
  }
  void build(const Buffer &raw, Buffer &q, Columns &inputs, Lane &first, Lane &second) {
    build(raw, q.data(), inputs, first, second);
  }
  bool open(const Buffer &reply, const Buffer &checked, const Ciphertext &verified, Buffer &out,
            BatchEncoder &decoder) {
    if (reply != checked)
      return false;
    // Only the independently computed product is decrypted, after every wire byte agrees.
    Plaintext p;
    vector<uint64_t> clear;
    decryptions++;
    dec.decrypt(verified, p);
    decoder.decode(p, clear);
    need(clear.size() == N);
    for (size_t i = 0; i < N; i++) {
      need(clear[i] < 65536);
      out[2 * i] = clear[i] & 255;
      out[2 * i + 1] = clear[i] >> 8;
    }
    return true;
  }
};
void plain(const Buffer &input, Buffer &out) {
  for (size_t j = 0; j < N; j++) {
    size_t index = 2 * (j + (1 - ((input[4 * N + j / 8] >> (j % 8)) & 1)) * N);
    out[2 * j] = input[index];
    out[2 * j + 1] = input[index + 1];
  }
}
struct Batch {
  Columns operands;
  Ciphertext product;
  Buffer data, request, reply, verified, result, reference;
  future<void> completed;
  explicit Batch(Profile mode)
      : data(Raw), request(3 * Box), reply(mode.reply()), verified(mode.reply()),
        result(2 * N), reference(2 * N) {}
};

// A slot belongs to a single batch until comparison, decryption and the
// clear-reference check finish. Each FIFO lane owns its mutable SEAL objects.
// The owner admits at most 'depth' batches across all three lanes together.
void pipelined(Profile mode, size_t trials, size_t depth, Worker &process,
               Tick startup, ifstream &file, ofstream &output) {
  auto setup_start = ns();
  Client owner;
  Review reviewer(mode);
  BatchEncoder decoder(owner.ctx);
  auto bundle = owner.setup(mode);
  reviewer.setup(bundle);
  process.setup(bundle);
  cerr << "startup_ns=" << startup << " session_setup_ns=" << ns() - setup_start
       << " request_bytes=" << 3 * Box + 1
       << " response_bytes=" << mode.reply() + 8
       << " setup_bytes=" << bundle.size() + 2 << endl;

  vector<Batch> slots;
  slots.reserve(depth);
  for (size_t i = 0; i < depth; ++i)
    slots.emplace_back(mode);
  Lane first_column, second_column, transport(depth), replay(depth), checking(depth);
  auto drain = [&] {
    for (auto &batch : slots)
      if (batch.completed.valid())
        batch.completed.get();
  };

  for (size_t i = 0; i < 4 + trials; ++i) {
    if (i == 4) {
      drain();
      if (std::getenv("PROKYON_TEST_BARRIER")) {
        cerr << "ready" << endl;
        char go;
        get(STDIN_FILENO, &go, 1);
        need(go == 'G');
      }
    }
    Batch &batch = slots[i % depth];
    if (batch.completed.valid())
      batch.completed.get();
    need(bool(file.read(reinterpret_cast<char *>(batch.data.data()), Raw)));
    auto start = ns();
    owner.build(batch.data, batch.request, batch.operands, first_column, second_column);
    auto dispatched = ns();
    auto result = transport.submit([&] {
      auto arithmetic = process.run(batch.request, batch.reply);
      return make_pair(arithmetic, ns());
    });
    auto verified = replay.submit([&] {
      auto before = ns();
      reviewer.evaluate(batch.operands, batch.verified, &batch.product);
      return ns() - before;
    });
    batch.completed = checking.submit([&, i, start, dispatched,
                                       result = move(result),
                                       verified = move(verified)]() mutable {
      auto [arithmetic, delivered] = result.get();
      auto replay_time = verified.get();
      auto joined = ns();
      need(owner.open(batch.reply, batch.verified, batch.product, batch.result, decoder));
      auto done = ns();
      plain(batch.data, batch.reference);
      need(batch.result == batch.reference);
      auto oracle_done = ns();
      if (i == 0) {
        auto before = owner.decryptions;
        batch.reply.back() ^= 1;
        need(!owner.open(batch.reply, batch.verified, batch.product, batch.result, decoder) &&
             owner.decryptions == before);
        batch.reply.back() ^= 1;
        cerr << "mismatched_reply=rejected_before_decryption" << endl;
      }
      if (i < 4)
        return;
      if (i == 4)
        cerr << "first_ns=" << start << endl;
      if (i == 3 + trials)
        cerr << "last_ns=" << done << endl;
      output.write(reinterpret_cast<const char *>(batch.result.data()),
                   batch.result.size());
      cout << "warm," << i - 4 << "," << done - start << ",0,0,0,"
           << dispatched - start << "," << delivered - dispatched << ","
           << arithmetic << "," << replay_time << "," << joined - dispatched
           << "," << done - joined << "," << oracle_done - done << "," << oracle_done - start << "\n";
    });
  }
  drain();
}

int main(int argc, char **argv) try {
  need(argc == 6 || argc == 7);
  size_t depth = 1;
  if (argc == 7) {
    string requested = argv[6];
    need(requested == "1" || requested == "2" || requested == "3");
    depth = size_t(requested[0] - '0');
  }
  string mode_name = argv[1];
  need(mode_name == "wide" || mode_name == "compact");
  Profile m{mode_name == "compact"};
  size_t trials = stoul(argv[2]), fresh = stoul(argv[3]);
  need(trials > 0 && trials <= 100000 && fresh <= trials);
  need(depth == 1 || fresh == 0);
  need(depth == 1 || !option_enabled("PROKYON_DIRECT"));
  need(depth==1 && option_enabled("PROKYON_DIRECT") && option_enabled("PROKYON_SHM") &&
       option_enabled("PROKYON_PIN_LANES") && option_enabled("PROKYON_INLINE_REPLAY") &&
       !option_enabled("PROKYON_SERIAL_PACK") && !option_enabled("PROKYON_OWNER_ONLY"));
  signal(SIGPIPE, SIG_IGN);
  configure_cpus();
  auto t0 = ns();
  Worker process(m);
  auto init = ns() - t0;
  // All owner material and client threads come into existence after the worker
  // fork.
  // Keep timing diagnostics separate from binary results on the owner pipe.
  if (option_enabled("PROKYON_OWNER_STREAM"))
    cout.rdbuf(cerr.rdbuf());
  ifstream file(argv[4], ios::binary);
  ofstream output(argv[5], ios::binary);
  need(file.good() && output.good());
  cout << "phase,sample,total_ns,setup_ns,keygen_ns,transfer_load_ns,pack_"
          "encrypt_ns,worker_ns,arithmetic_ns,verifier_ns,join_ns,checked_"
          "decode_ns,plain_ns,checked_total_ns\n";
  const bool inline_replay = depth == 1 && option_enabled("PROKYON_INLINE_REPLAY");
  cerr << "encryption_mode="
       << (option_enabled("PROKYON_OWNER_ONLY") ? "owner_symmetric_full" : "public_key")
       << " transport=" << (option_enabled("PROKYON_SHM") ? "shared_ciphertext" :
                             option_enabled("PROKYON_SOCKET") ? "unix_stream" : "pipe")
       << " direct_request=" << (process.direct ? 1 : 0)
       << " pin_lanes=" << lane_cpus[0] << "," << lane_cpus[1] << "," << lane_cpus[2]
       << " packing=" << (option_enabled("PROKYON_SERIAL_PACK") ? "serial" : "parallel")
       << " replay_schedule=" << (inline_replay ? "inline_after_send" : "asynchronous")
       << endl;
  if (depth > 1) {
    pipelined(m, trials, depth, process, init, file, output);
    output.close();
    need(!output.fail());
    process.finish();
    return 0;
  }
  Review reviewer(m);
  Buffer data(Raw), q(3 * Box), reply(m.reply()), verified(m.reply()),
      result(2 * N), ref(2 * N);
  Columns operands;
  Ciphertext product;
  unique_ptr<Client> owner;
  // On a failed pipe or replay, join pending jobs before freeing their inputs.
  Lane a(1, 1), b(1, 2);
  optional<Lane> replay;
  if (!inline_replay)
    replay.emplace(1, 1);
  pin_lane(0);
  for (size_t i = 0; i < 4 + trials + fresh; i++) {
    need(bool(file.read(reinterpret_cast<char *>(data.data()), Raw)));
    bool cold = i >= 4 + trials;
    if (i == 4 && std::getenv("PROKYON_TEST_BARRIER")) {
      std::cerr << "ready" << std::endl;
      char go;
      get(STDIN_FILENO, &go, 1);
      need(go == 'G');
    }
    auto start = ns();
    Tick setup = 0, kg = 0, transfer = 0;
    if (i == 0 || cold) {
      auto next = make_unique<Client>();
      auto bundle = next->setup(m);
      auto ready = ns();
      reviewer.setup(bundle);
      process.setup(bundle);
      auto end = ns();
      kg = ready - start;
      transfer = end - ready;
      setup = end - start;
      owner.swap(next);
      if (!i)
        cerr << "startup_ns=" << init << " session_setup_ns=" << setup
             << " request_bytes=" << q.size() + 1
             << " response_bytes=" << reply.size() + 8
             << " setup_bytes=" << bundle.size() + 2 << endl;
    }
    auto pack = ns();
    owner->build(data, process.writable_request(q), operands, a, b, &process);
    auto dispatched = ns();
    auto verify = [&] {
      auto t = ns();
      reviewer.evaluate(operands, verified, &product);
      return ns() - t;
    };
    Tick eval, delivered, rv, joined;
    if (inline_replay) {
      // Worker already signalled by packing lane 1.
      rv = verify();
      eval = process.receive_reply(reply);
      delivered = joined = ns();
    } else {
      auto pending = replay->submit(verify);
      eval = process.run(q, reply, process.direct);
      delivered = ns();
      rv = pending.get();
      joined = ns();
    }
    need(owner->open(reply, verified, product, result, *owner->encoder[0]));
    auto done = ns();
    auto beginPlain = ns();
    plain(data, ref);
    auto stopPlain = ns();
    need(result == ref);
    auto checked_done = ns();
    if (i == 0) {
      auto before = owner->decryptions;
      reply.back() ^= 1;
      need(!owner->open(reply, verified, product, result, *owner->encoder[0]) &&
           before == owner->decryptions);
      reply.back() ^= 1;
      cerr << "mismatched_reply=rejected_before_decryption" << endl;
    }
    if (i < 4)
      continue;
    if (i == 4)
      std::cerr << "first_ns=" << start << std::endl;
    if (i == trials + 3)
      std::cerr << "last_ns=" << done << std::endl;
    output.write(reinterpret_cast<const char *>(result.data()), result.size());
    cout << (cold ? "cold" : "warm") << "," << (cold ? i - 4 - trials : i - 4)
         << "," << done - start << "," << setup << "," << kg << "," << transfer
         << "," << dispatched - pack << "," << delivered - dispatched << ","
         << eval << "," << rv << "," << joined - dispatched << ","
         << done - joined << "," << stopPlain - beginPlain << "," << checked_done - start << "\n";
  }
  output.close();
  need(!output.fail());
  process.finish();
  return 0;
} catch (const exception &e) {
  cerr << "stopped: " << e.what() << endl;
  return 1;
}
