#pragma once

#include <string.h>
#include <sys/mman.h>

// One private mapping per secret. Locking a shared heap/stack page and later
// unlocking it could also unlock an unrelated secret on the same page.
// Locking is best effort on systems with a restricted RLIMIT_MEMLOCK.
class SecretBuffer final {
public:
    static constexpr int Capacity = 1024;

    SecretBuffer() {
        auto *page = ::mmap(nullptr, Capacity, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) return;
        m_data = static_cast<char *>(page);
        ::madvise(page, Capacity, MADV_DONTDUMP);
        ::madvise(page, Capacity, MADV_WIPEONFORK);
        m_locked = ::mlock(page, Capacity) == 0;
    }
    ~SecretBuffer() {
        if (!m_data) return;
        ::explicit_bzero(m_data, Capacity);
        // Unmapping also releases the lock.
        ::munmap(m_data, Capacity);
    }
    SecretBuffer(const SecretBuffer &) = delete;
    SecretBuffer &operator=(const SecretBuffer &) = delete;

    char *data() const { return m_data; }
    bool locked() const { return m_locked; }

private:
    char *m_data = nullptr;
    bool m_locked = false;
};
