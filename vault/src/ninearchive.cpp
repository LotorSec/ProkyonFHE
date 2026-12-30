#include "ninearchive.h"
#include "../selection/ninefold/ninefold_bridge.hpp"

#include <QDir>
#include <QFile>
#include <QtEndian>
#include <sodium.h>

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <utility>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace NineArchive {
namespace {
using nfbridge::Byte;
using nfbridge::Buffer;
using Digest = std::array<Byte, crypto_hash_sha256_BYTES>;
using Integer = std::array<Byte, 8>;
constexpr size_t maxDepth = 128;
constexpr size_t maxEntries = 1'000'000;
constexpr size_t block = 128 * 1024;
constexpr quint64 chunk = nfbridge::max_payload;
constexpr quint64 maxBytes = (quint64(1) << 61) - 1; // SHA-256 uses a 64-bit bit count.
thread_local Error status = Error::None;

void require(bool ok, Error error = Error::Io) {
    if (!ok) throw error;
}

const Byte *bytes(const QByteArray &value) {
    return reinterpret_cast<const Byte *>(value.constData());
}

Integer encode(quint64 value) {
    Integer buffer{};
    qToBigEndian(value, buffer.data());
    return buffer;
}

quint64 decode(const Integer &value) {
    return qFromBigEndian<quint64>(value.data());
}

class Hash {
    crypto_hash_sha256_state state;
public:
    Hash() { crypto_hash_sha256_init(&state); }
    void add(const void *p, size_t n) {
        crypto_hash_sha256_update(&state, static_cast<const Byte *>(p), n);
    }
    Digest finish() {
        Digest digest;
        crypto_hash_sha256_final(&state, digest.data());
        return digest;
    }
};

// Version 1 uses only packed byte arrays and big-endian unsigned integers.
// Each store repeats the same sealed metadata before its share of each
// chunk. The first sealed record's SHA-256 is the externally pinned receipt.
// It commits to a fresh archive, the complete ciphertext tree and its size.
// The remaining records must identify that same archive at successive indices.
struct Archive {
    std::array<Byte, 8> magic{'P','R','O','K','9','A',0,1};
    std::array<Byte, 16> id{};
    Digest digest{};
    Integer size{};
    Integer count{};
};

struct Metadata {
    Archive archive;
    Integer index;
    Integer length;
    std::array<Byte, 16> snapshot;
    std::array<Byte, 32> seed;
};
static_assert(sizeof(Archive) == 72 && sizeof(Metadata) == 136);
using Box = std::array<Byte, sizeof(Metadata) + crypto_box_SEALBYTES>;

QByteArray pin(const Box &box) {
    Digest digest;
    crypto_hash_sha256(digest.data(), box.data(), box.size());
    return QByteArray(reinterpret_cast<const char *>(digest.data()), digest.size());
}

struct Fd {
    int fd = -1;
    explicit Fd(int value = -1) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { if (fd >= 0) ::close(fd); }
    void closeChecked() { require(::close(std::exchange(fd, -1)) == 0); }
};

// Paths to the two roots may reside on different disks. Do not follow
// symlinks on those paths or cross any mount beneath either opened root.
int openNode(int parent, const QByteArray &name, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC;
    how.mode = (flags & O_CREAT) ? 0600 : 0;
    how.resolve = RESOLVE_NO_SYMLINKS;
    if (parent != AT_FDCWD)
        how.resolve |= RESOLVE_BENEATH | RESOLVE_NO_XDEV;
    const int fd = int(syscall(SYS_openat2, parent, name.constData(), &how, sizeof(how)));
    if (fd < 0) {
        if (errno == ELOOP || errno == EXDEV || errno == ENOTDIR || errno == EEXIST)
            throw Error::Invalid;
        throw Error::Io;
    }
    return fd;
}

struct stat info(int fd) {
    struct stat st{};
    require(!fstat(fd, &st));
    return st;
}

bool same(const struct stat &a, const struct stat &b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

void unchanged(const struct stat &a, const struct stat &b) {
    require(same(a, b) && a.st_size == b.st_size &&
            a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
            a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec,
            Error::Changed);
}

// Open the inspected inode rather than resolving a path again for I/O.
int regular(int node, const struct stat &st, bool allowUnavailable = false) {
    require(S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size >= 0, Error::Invalid);
    const int fd = ::open("/proc/self/fd/" + QByteArray::number(node), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (allowUnavailable && fd < 0 && (errno == EACCES || errno == EIO)) return -1;
    require(fd >= 0);
    return fd;
}

int create(int dir, const QByteArray &name) {
    return openNode(dir, name, O_WRONLY | O_CREAT | O_EXCL);
}

struct CloseDir {
    void operator()(DIR *dir) const { closedir(dir); }
};

std::vector<QByteArray> names(int fd, size_t &remaining) {
    Fd reader(openNode(fd, ".", O_RDONLY | O_DIRECTORY));
    std::unique_ptr<DIR, CloseDir> dir(fdopendir(reader.fd));
    require(bool(dir));
    reader.fd = -1;
    std::vector<QByteArray> entries;
    for (;;) {
        errno = 0;
        const auto *entry = readdir(dir.get());
        if (!entry) {
            require(!errno);
            break;
        }
        const QByteArray name(entry->d_name);
        if (name == "." || name == "..") continue;
        require(remaining && !name.isEmpty() && name.size() <= 255, Error::Invalid);
        --remaining;
        entries.push_back(name);
    }
    std::sort(entries.begin(), entries.end());
    return entries;
}

int openRoot(const QByteArray &path) {
    const auto slash = path.lastIndexOf('/');
    const Fd parent(openNode(AT_FDCWD, path.left(slash ? slash : 1), O_PATH | O_DIRECTORY));
    return openNode(parent.fd, path.mid(slash + 1), O_RDONLY | O_DIRECTORY);
}

struct Root {
    QByteArray path;
    Fd dir;
    struct stat st{};

    Root(const QString &location, bool empty) : path(QFile::encodeName(location)) {
        require(location.size() > 1 && location.startsWith('/') && !location.contains(QChar::Null)
                && QDir::cleanPath(location) == location && QFile::decodeName(path) == location, Error::Invalid);
        dir.fd = openRoot(path);
        st = info(dir.fd);
        if (empty) {
            require(st.st_uid == geteuid() && (st.st_mode & 0777) == 0700, Error::Invalid);
            size_t none = 0;
            names(dir.fd, none);
        }
    }
    void check(bool input) const {
        const Fd current(openRoot(path));
        const auto now = info(current.fd);
        if (input) unchanged(st, now);
        else require(same(st, now), Error::Changed);
    }
};

void readExact(int fd, void *p, size_t size, Error truncated) {
    auto *target = static_cast<Byte *>(p);
    while (size) {
        const ssize_t n = ::read(fd, target, size);
        if (n < 0 && errno == EINTR) continue;
        require(n >= 0);
        require(n > 0, truncated);
        size -= n;
        target += n;
    }
}

void endOfFile(int fd) {
    Byte extra;
    ssize_t n;
    do { n = ::read(fd, &extra, 1); } while (n < 0 && errno == EINTR);
    require(n >= 0);
    require(n == 0, Error::Changed);
}

void writeExact(int fd, const Byte *p, size_t size) {
    while (size) {
        const ssize_t written = ::write(fd, p, size);
        if (written < 0 && errno == EINTR) continue;
        require(written > 0);
        p += written;
        size -= written;
    }
}

QByteArray storeName(unsigned i) {
    return "store-" + QByteArray::number(i + 1);
}

struct OutputStore {
    Fd file;
    Hash hash;

    void append(const Byte *data, size_t n) {
        writeExact(file.fd, data, n);
        hash.add(data, n);
    }

    void verify(int dir, unsigned i) {
        require(!fsync(file.fd));
        const auto st = info(file.fd);
        file.closeChecked();
        const Fd node(openNode(dir, storeName(i), O_PATH));
        const auto current = info(node.fd);
        unchanged(st, current);
        require((current.st_mode & 0777) == 0600);
        const Fd reader(regular(node.fd, current));
        Hash check;
        Buffer data(block);
        for (off_t left = st.st_size; left > 0;) {
            const size_t n = std::min<off_t>(left, data.size());
            readExact(reader.fd, data.data(), n, Error::Io);
            check.add(data.data(), n);
            left -= n;
        }
        endOfFile(reader.fd);
        unchanged(current, info(reader.fd));
        require(check.finish() == hash.finish());
    }
};

class Writer {
    const Archive archive;
    const Byte *publicKey;
    std::array<OutputStore, 9> stores;
    QByteArray receipt;
    Buffer buffer;
    quint64 index = 0;

    void flush() {
        nfbridge::Owner owner;
        const auto shares = nfbridge::seal(buffer, owner);
        Metadata meta{archive, encode(index), encode(owner.size), owner.snapshot, owner.seed};
        const nfbridge::Cleanse wipe(&meta, sizeof(meta));
        Box box;
        require(!crypto_box_seal(box.data(), reinterpret_cast<const Byte *>(&meta), sizeof(meta),
                                 publicKey), Error::Crypto);
        if (index++ == 0) receipt = pin(box);
        for (size_t i = 0; i < stores.size(); ++i) {
            stores[i].append(box.data(), box.size());
            stores[i].append(shares[i].data(), shares[i].size());
        }
        buffer.clear();
    }

public:
    Writer(int dir, const Archive &identity, const QByteArray &key) : archive(identity), publicKey(bytes(key)) {
        buffer.reserve(chunk);
        for (size_t i = 0; i < stores.size(); ++i) {
            stores[i].file.fd = create(dir, storeName(i));
            require(!fchmod(stores[i].file.fd, 0600));
        }
    }
    void append(const Byte *p, size_t size) {
        while (size) {
            const size_t n = std::min<size_t>(size, chunk - buffer.size());
            buffer.insert(buffer.end(), p, p + n);
            size -= n;
            p += n;
            if (buffer.size() == chunk) flush();
        }
    }
    QByteArray finish(int dir) {
        if (!buffer.empty()) flush();
        require(index == decode(archive.count), Error::Changed);
        for (size_t i = 0; i < stores.size(); ++i)
            stores[i].verify(dir, i);
        size_t remaining = stores.size();
        names(dir, remaining);
        require(!remaining, Error::Changed);
        require(!fsync(dir));
        return receipt;
    }
};

// Canonical tree: sorted raw basenames, depth-first. 'D' enters a directory,
// 'F' precedes a file and 'E' ends the current directory (including the root).
// D and F carry a one-byte name length and the name. Files then carry a u64
// length and exactly that many bytes. No absolute or multi-component paths.
class Tree {
    Writer *writer;
    size_t remaining = maxEntries;
    Hash hash;
    Buffer buffer = Buffer(block);
    quint64 total = 0;

    void add(const void *data, size_t n) {
        require(n <= maxBytes - total, Error::Invalid);
        total += n;
        hash.add(data, n);
        if (writer) writer->append(static_cast<const Byte *>(data), n);
    }

    void directory(int dir, const struct stat &other, size_t depth) {
        const auto before = info(dir);
        require(depth <= maxDepth && !same(before, other), Error::Invalid);
        bool config = false, iv = false;
        for (const auto &name : names(dir, remaining)) {
            const Fd node(openNode(dir, name, O_PATH));
            const auto st = info(node.fd);
            const bool folder = S_ISDIR(st.st_mode);
            const Byte prefix[]{Byte(folder ? 'D' : 'F'), Byte(name.size())};
            add(prefix, sizeof(prefix));
            add(name.constData(), name.size());
            if (folder) {
                directory(node.fd, other, depth + 1);
            } else {
                const Fd file(regular(node.fd, st));
                config |= name == "gocryptfs.conf";
                iv |= name == "gocryptfs.diriv";
                const Integer length = encode(st.st_size);
                add(length.data(), length.size());
                for (off_t left = st.st_size; left > 0;) {
                    const size_t n = std::min<off_t>(left, buffer.size());
                    readExact(file.fd, buffer.data(), n, Error::Changed);
                    add(buffer.data(), n);
                    left -= n;
                }
                endOfFile(file.fd);
            }
            unchanged(st, info(node.fd));
        }
        require(depth || (config && iv), Error::Invalid);
        add("E", 1);
        unchanged(before, info(dir));
    }

public:
    explicit Tree(Writer *sink = nullptr) : writer(sink) {}

    Archive scan(const Root &root, const Root &other) {
        directory(root.dir.fd, other.st, 0);
        Archive archive;
        archive.digest = hash.finish();
        archive.size = encode(total);
        archive.count = encode((total - 1) / chunk + 1);
        return archive;
    }
};

struct InputStore {
    Fd file;
    struct stat st{};
    bool usable = false;
};

class Reader {
    Report &report;
    std::array<InputStore, 9> stores;
    std::array<Byte, crypto_box_PUBLICKEYBYTES> publicKey{};
    const Byte *secretKey;
    Archive archive;
    quint64 next = 0;
    Buffer data;
    size_t pos = 0;
    size_t remaining = maxEntries;

    // Only a validated regular piece can be retired. Never pass a partial
    // buffer into reconstruction. Structural or identity errors stay fatal.
    bool readPiece(size_t i, Byte *dest, size_t size) {
        auto &store = stores[i];
        try {
            readExact(store.file.fd, dest, size, Error::Corrupt);
            return true;
        } catch (Error e) {
            if (e != Error::Corrupt && e != Error::Io) throw;
            store.usable = false;
            report.unreadable.append(int(i + 1));
            return false;
        }
    }

    // Pick an identical sealed record present in five stores. No dependence
    // on store-1, or on a single piece of unauthenticated size information.
    Box header() {
        std::array<Box, 9> boxes{};
        for (size_t i = 0; i < stores.size(); ++i)
            if (stores[i].usable)
                readPiece(i, boxes[i].data(), boxes[i].size());
        for (size_t i = 0; i < stores.size(); ++i) {
            if (!stores[i].usable) continue;
            unsigned copies = 0;
            for (size_t j = 0; j < stores.size(); ++j)
                if (stores[j].usable && boxes[i] == boxes[j]) ++copies;
            if (copies >= 5) return boxes[i];
        }
        throw Error::Corrupt;
    }

    void start(const Archive &first) {
        const quint64 size = decode(first.size);
        const quint64 count = decode(first.count);
        require(first.magic == archive.magic && size && size <= maxBytes &&
                count == (size - 1) / chunk + 1, Error::Corrupt);
        archive = first;
        // Each full chunk is an exact multiple of a Ninefold page.
        static_assert(chunk % nfbridge::page_payload == 0);
        const quint64 pages = (size - 1) / nfbridge::page_payload + 1;
        const quint64 expected = count * sizeof(Box) + pages * nfbridge::frame;
        unsigned available = 0;
        for (size_t i = 0; i < stores.size(); ++i) {
            auto &store = stores[i];
            if (store.usable && quint64(store.st.st_size) != expected) {
                store.usable = false;
                report.wrongLength.append(int(i+1));
            }
            if (store.usable) ++available;
        }
        require(available >= 5, Error::Corrupt);
    }

    void load(const QByteArray *receipt = nullptr) {
        const Box box = header();
        if (receipt) require(pin(box) == *receipt, Error::Corrupt);
        Metadata meta{};
        const nfbridge::Cleanse wipe(&meta, sizeof(meta));
        require(!crypto_box_seal_open(reinterpret_cast<Byte *>(&meta), box.data(), box.size(),
                                      publicKey.data(), secretKey), receipt ? Error::WrongKey : Error::Corrupt);
        if (receipt) start(meta.archive);
        require(!memcmp(&meta.archive, &archive, sizeof(archive)) && decode(meta.index) == next &&
                next < decode(archive.count) &&
                decode(meta.length) == std::min(chunk, decode(archive.size) - next * chunk), Error::Corrupt);

        nfbridge::Owner owner;
        owner.snapshot = meta.snapshot;
        owner.seed = meta.seed;
        owner.size = decode(meta.length);
        nfbridge::Stores shares;
        for (size_t i = 0; i < stores.size(); ++i) {
            if (!stores[i].usable) continue;
            shares[i].resize(nfbridge::pages(owner.size) * nfbridge::frame);
            if (!readPiece(i, shares[i].data(), shares[i].size())) shares[i].clear();
        }
        unsigned valid = 0;
        data = nfbridge::restore_checked(owner, shares, valid);
        require(valid >= 5, Error::Corrupt);
        report.minimum = std::min(report.minimum, valid);
        pos = 0;
        ++next;
    }

    size_t available() {
        if (pos == data.size()) {
            require(next < decode(archive.count), Error::Corrupt);
            load();
        }
        return data.size() - pos;
    }

    void take(void *target, size_t n) {
        auto *out = static_cast<Byte *>(target);
        while (n) {
            const auto size = std::min(n, available());
            memcpy(out, data.data() + pos, size);
            out += size;
            n -= size;
            pos += size;
        }
    }

    void directory(int dir, size_t depth) {
        require(depth <= maxDepth, Error::Corrupt);
        QByteArray previous;
        for (;;) {
            Byte type;
            take(&type, 1);
            if (type == 'E') break;
            require((type == 'D' || type == 'F') && remaining, Error::Corrupt);
            --remaining;
            Byte length;
            take(&length, 1);
            QByteArray name(length, Qt::Uninitialized);
            take(name.data(), length);
            require(name > previous && name != "." && name != ".." && !name.contains('/')
                    && !name.contains('\0'), Error::Corrupt);
            previous = name;
            if (type == 'D') {
                require(!mkdirat(dir, name.constData(), 0700));
                const Fd child(openNode(dir, name, O_RDONLY | O_DIRECTORY));
                directory(child.fd, depth + 1);
            } else {
                Integer size;
                take(size.data(), size.size());
                quint64 left = decode(size);
                require(left <= decode(archive.size), Error::Corrupt);
                Fd file(create(dir, name));
                while (left) {
                    const size_t n = std::min<quint64>(left, available());
                    writeExact(file.fd, data.data() + pos, n);
                    left -= n;
                    pos += n;
                }
                require(!fsync(file.fd));
                file.closeChecked();
            }
        }
        require(!fsync(dir));
    }

public:
    Reader(int dir, const QByteArray &key, const QByteArray &receipt, Report &result)
        : report(result), secretKey(bytes(key)) {
        require(!crypto_scalarmult_base(publicKey.data(), secretKey), Error::Crypto);
        size_t free = stores.size();
        const auto listed = names(dir, free);
        for (const auto &name : listed) {
            const int i = name.back() - '1';
            require(i >= 0 && i < int(stores.size()) && name == storeName(i), Error::Invalid);
            auto &store = stores[i];
            const Fd node(openNode(dir, name, O_PATH));
            store.st = info(node.fd);
            store.file.fd = regular(node.fd, store.st, true);
            if (store.file.fd < 0) report.unreadable.append(i + 1);
            else if (quint64(store.st.st_size) < sizeof(Box)) report.wrongLength.append(i + 1);
            else store.usable = true;
        }
        for (size_t i=0; i<stores.size(); ++i)
            if (!stores[i].st.st_ino) report.missing.append(int(i+1));
        require(listed.size() >= 5, Error::TooFewStores);
        load(&receipt);
    }

    void extract(const Root &output, const Root &package) {
        directory(output.dir.fd, 0);
        require(next == decode(archive.count) && pos == data.size(), Error::Corrupt);
        for (const auto &store : stores) {
            if (store.usable) endOfFile(store.file.fd);
            if (store.file.fd >= 0) unchanged(store.st, info(store.file.fd));
        }
        // Reopen and hash every synced file via the same canonical encoder.
        const auto checked = Tree().scan(output, package);
        require(checked.digest == archive.digest && checked.size == archive.size, Error::Corrupt);
    }
};

template<class Operation>
bool run(Operation operation) {
    try {
        require(sodium_init() >= 0, Error::Crypto);
        operation();
        status = Error::None;
        return true;
    } catch (Error e) {
        status = e;
    } catch (const nfbridge::Unavailable &) {
        status = Error::Corrupt;
    } catch (const std::bad_alloc &) {
        status = Error::Io;
    } catch (...) {
        status = Error::Crypto;
    }
    return false;
}
} // namespace

Error lastError() { return status; }

bool write(const QString &sourceDir, const QString &emptyPackageDir,
           const QByteArray &publicKey, QByteArray &receipt) {
    receipt.clear();
    return run([&] {
        require(publicKey.size() == crypto_box_PUBLICKEYBYTES, Error::Invalid);
        const Root source(sourceDir, false), output(emptyPackageDir, true);
        auto archive = Tree().scan(source, output);
        randombytes_buf(archive.id.data(), archive.id.size());
        Writer writer(output.dir.fd, archive, publicKey);
        const auto streamed = Tree(&writer).scan(source, output);
        require(archive.digest == streamed.digest && archive.size == streamed.size, Error::Changed);
        const auto result = writer.finish(output.dir.fd);
        const auto verified = Tree().scan(source, output);
        require(archive.digest == verified.digest && archive.size == verified.size, Error::Changed);
        source.check(true);
        output.check(false);
        receipt = result;
    });
}

bool restore(const QString &packageDir, const QString &emptyOutputDir,
             const QByteArray &secretKey, const QByteArray &receipt, Report *report) {
    Report local;
    if (report) *report = {};
    return run([&] {
        require(secretKey.size() == crypto_box_SECRETKEYBYTES && receipt.size() == crypto_hash_sha256_BYTES,
                Error::Invalid);
        const Root package(packageDir, false), output(emptyOutputDir, true);
        Reader reader(package.dir.fd, secretKey, receipt, report ? *report : local);
        reader.extract(output, package);
        package.check(true);
        output.check(false);
    });
}
} // namespace NineArchive
