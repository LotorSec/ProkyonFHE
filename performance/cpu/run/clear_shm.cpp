// Single outstanding request, directly mapped natural-size plaintext frames.
// Build on Linux with C++17. Only public, synthetic clear-control inputs enter the map.
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <new>
#include <sched.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using Byte = std::uint8_t;
using Tick = std::uint64_t;
constexpr size_t slots = 4096;
constexpr size_t column = 2 * slots;
using Request = std::array<Byte, 2 * column + slots / 8>;
using Answer = std::array<Byte, column>;
using Setup = std::array<Byte, 128>;
struct Frames {
  static_assert(std::atomic<unsigned>::is_always_lock_free);
  std::atomic<unsigned> state{0};
  alignas(64) Request request;
  alignas(64) Answer reply;
};
Tick now() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}
void require(bool ok, const char* why) {
  if (!ok) throw std::runtime_error(why);
}
std::array<int, 3> lane_cpus() {
  cpu_set_t available;
  require(!sched_getaffinity(0, sizeof(available), &available), "could not read affinity");
  std::array<int, 3> cpus{};
  size_t n = 0;
  for (int i = 0; i < CPU_SETSIZE && n < cpus.size(); ++i)
    if (CPU_ISSET(i, &available)) cpus[n++] = i;
  require(n == cpus.size(), "need three allowed CPU IDs");
  return cpus;
}
void pin(int cpu) {
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  require(!sched_setaffinity(0, sizeof(set), &set), "could not pin role");
}
void put(int fd, const void* data, size_t bytes) {
  auto p = static_cast<const Byte*>(data);
  while (bytes) {
    const auto n = write(fd, p, bytes);
    if (n < 0 && errno == EINTR) continue;
    require(n > 0, "write failed");
    p += n;
    bytes -= n;
  }
}
void get(int fd, void* data, size_t bytes) {
  auto p = static_cast<Byte*>(data);
  while (bytes) {
    const auto n = read(fd, p, bytes);
    if (n < 0 && errno == EINTR) continue;
    require(n > 0, "read failed");
    p += n;
    bytes -= n;
  }
}
Setup profile() {
  Setup result{};
  const std::string tag = "natural-clear-4096x16-v1";
  std::copy(tag.begin(), tag.end(), result.begin());
  return result;
}
void worker_selection(const Request& in, Answer& out) {
  const Byte* left = in.data(), *right = left + column, *flag = right + column;
  for (size_t i = 0; i < slots; ++i) {
    auto* source = ((flag[i / 8] >> (i % 8)) & 1) ? left : right;
    std::memcpy(out.data() + 2*i, source + 2*i, 2);
  }
}
void retained_replay(const Request& raw, Answer& out) {
  // Byte-mask traversal of each packed flag group, independent of worker addressing.
  const Byte* left = raw.data(), *right = left + column, *selector = right + column;
  for (size_t g = 0; g < slots / 8; ++g) {
    auto bits = selector[g];
    for (size_t j = 0; j < 8; ++j) {
      const size_t off = 2*(8*g + j);
      const auto mask = static_cast<Byte>(0u - (bits & 1u));
      out[off] = right[off] ^ ((left[off] ^ right[off]) & mask);
      out[off + 1] = right[off + 1] ^ ((left[off + 1] ^ right[off + 1]) & mask);
      bits >>= 1;
    }
  }
}
void plain_reference(const Request& in, Answer& out) {
  for (size_t i = 0; i < slots; ++i) {
    size_t index = 2 * (i + (1 - ((in[4 * slots + i / 8] >> (i % 8)) & 1)) * slots);
    out[2*i] = in[index];
    out[2*i + 1] = in[index + 1];
  }
}
bool checked_open(const Answer& peer, const Answer& replay, Answer& plain, size_t& opens) {
  if (peer != replay) return false;
  ++opens;
  // Two little-endian bytes already represent an in-range uint16.
  plain = replay;
  return true;
}
void worker(int input, int output, Frames* frames, int cpu) {
  pin(cpu);
  put(output, "R", 1);
  char tag;
  get(input, &tag, 1);
  require(tag == 'S', "missing setup");
  Setup setup;
  get(input, setup.data(), setup.size());
  require(setup == profile(), "bad setup");
  put(output, "A", 1);
  for (;;) {
    get(input, &tag, 1);
    if (tag == 'X') return;
    require(tag == 'Q' && frames->state.load(std::memory_order_acquire) == 1, "bad request state");
    auto t = now();
    worker_selection(frames->request, frames->reply);
    Tick elapsed = now() - t;
    frames->state.store(2, std::memory_order_release);
    put(output, &elapsed, sizeof(elapsed));
  }
}
}

int main(int argc, char** argv) try {
  require(argc == 4, "usage: clear_shm N FIXTURE OUTPUT");
  const size_t n = std::stoul(argv[1]);
  require(n > 0 && n <= 100000, "invalid sample count");
  const auto cpus = lane_cpus();
  void* addr = mmap(nullptr, sizeof(Frames), PROT_READ|PROT_WRITE, MAP_ANONYMOUS|MAP_SHARED, -1, 0);
  require(addr != MAP_FAILED, "mmap failed");
  auto* shared = new(addr) Frames;
  int a[2], b[2];
  require(!pipe(a) && !pipe(b), "pipe failed");
  auto pid = fork();
  require(pid >= 0, "fork failed");
  if (!pid) {
    close(a[1]); close(b[0]);
    try { worker(a[0], b[1], shared, cpus[2]); _exit(0); } catch (...) { _exit(2); }
  }
  close(a[0]); close(b[1]);
  pin(cpus[0]);
  char tag;
  get(b[0], &tag, 1);
  require(tag == 'R', "worker unavailable");
  auto setup = profile();
  put(a[1], "S", 1); put(a[1], setup.data(), setup.size());
  get(b[0], &tag, 1);
  require(tag == 'A', "setup refused");
  std::ifstream source(argv[2], std::ios::binary);
  std::ofstream output(argv[3], std::ios::binary);
  require(source.good() && output.good(), "file unavailable");
  Request retained;
  Answer snapshot, replay, clear, oracle;
  size_t opens = 0;
  std::cerr << "transport=direct_natural_shm pin_lanes=" << cpus[0] << ',' << cpus[1] << ',' << cpus[2]
            << " owner_cpu=" << cpus[0] << " worker_cpu=" << cpus[2]
            << " request_bytes=" << retained.size()+1 << " response_bytes=" << clear.size()+sizeof(Tick)
            << " setup_bytes=" << setup.size()+2 << '\n';
  std::cout << "sample,total_ns,checked_total_ns,arithmetic_ns\n";
  for (size_t i = 0; i < n + 4; ++i) {
    require(bool(source.read(reinterpret_cast<char*>(retained.data()), retained.size())), "short fixture");
    const auto start = now();
    shared->request = retained;
    shared->state.store(1, std::memory_order_release);
    put(a[1], "Q", 1);
    retained_replay(retained, replay);
    Tick elapsed;
    get(b[0], &elapsed, sizeof(elapsed));
    require(shared->state.load(std::memory_order_acquire) == 2, "bad reply state");
    snapshot = shared->reply;
    require(checked_open(snapshot, replay, clear, opens), "full reply mismatch");
    const auto opened = now();
    plain_reference(retained, oracle);
    require(clear == oracle, "plaintext oracle mismatch");
    const auto checked = now();
    if (i == 0) {
      size_t before = opens;
      snapshot.back() ^= 1;
      require(!checked_open(snapshot, replay, clear, opens) && before == opens, "negative test failed");
      std::cerr << "mismatched_reply=rejected_before_decode\n";
    }
    if (i >= 4) {
      output.write(reinterpret_cast<const char*>(clear.data()), clear.size());
      std::cout << i-4 << ',' << opened-start << ',' << checked-start << ',' << elapsed << '\n';
    }
  }
  output.close();
  require(!output.fail() && opens == n+4, "output or decode count failed");
  put(a[1], "X", 1);
  close(a[1]); close(b[0]);
  int status;
  require(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "worker failure");
  shared->~Frames();
  require(!munmap(shared, sizeof(Frames)), "munmap failed");
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
