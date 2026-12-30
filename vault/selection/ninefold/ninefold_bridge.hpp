#pragma once
// Owner-side AES protection for encrypted selection requests in memory
// and chunks of signed vault snapshots. Callers own storage and key custody.
#include "erasure.hpp"
#include <algorithm>
#include <memory>
#include <future>
#include <vector>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>

namespace nfbridge {
using Buffer = std::vector<Byte>;
using Stores = std::array<Buffer, 9>;
constexpr unsigned page_payload = 73 * 256, max_payload = page_payload * 16;
constexpr unsigned sealed = 19200, tag = 16, frame = 4096;
constexpr char domain[] = "ninefold-v1\0aes";
static_assert(sizeof(domain) - 1 == 15);
using Binding = std::array<Byte, 35>;
struct Unavailable : std::runtime_error {
    Unavailable() : std::runtime_error("No verified Ninefold page") {}
};
inline void check(bool ok) {
    if (!ok) throw std::runtime_error("Ninefold provider failure");
}
inline unsigned pages(std::size_t n) {
    if (!n || n > max_payload) throw std::invalid_argument("Expected 1..299008 bytes");
    return unsigned((n + page_payload - 1) / page_payload);
}
// These objects have fixed lifetimes. Avoid copying owner secrets, and
// wipe intermediate material even if an OpenSSL operation throws.
struct Cleanse {
    void *data;
    std::size_t size;
    Cleanse(void *p, std::size_t n) : data(p), size(n) {}
    Cleanse(const Cleanse&) = delete;
    Cleanse& operator=(const Cleanse&) = delete;
    ~Cleanse() { if (size) OPENSSL_cleanse(data, size); }
};

struct Owner {
    Owner() = default;
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    std::array<Byte, 16> snapshot{};
    std::array<Byte, 32> seed{};
    std::size_t size = 0;
    ~Owner() { OPENSSL_cleanse(seed.data(), seed.size()); }
    Binding binding(unsigned page) const {
        Binding b{};
        std::memcpy(b.data(), domain, 15);
        std::memcpy(b.data() + 15, snapshot.data(), 16);
        b[32] = Byte(pages(size)); b[34] = Byte(page);
        return b;
    }
};
template<class T, void(*Release)(T*)>
using Managed = std::unique_ptr<T, decltype(Release)>;

// One operation, one immutable snapshot. Keys never go into the nine stores.
class PageKeys {
    std::array<Byte, 64> keys{};
    Cleanse wipeKeys{keys.data(), keys.size()};
    Managed<EVP_MAC, EVP_MAC_free> algo{EVP_MAC_fetch(nullptr,"HMAC",nullptr),EVP_MAC_free};
    Managed<EVP_MAC_CTX, EVP_MAC_CTX_free> mac{nullptr,EVP_MAC_CTX_free};
public:
    explicit PageKeys(const Owner& owner) {
        Managed<EVP_PKEY_CTX, EVP_PKEY_CTX_free> kdf{
            EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF,nullptr), EVP_PKEY_CTX_free};
        std::size_t len = keys.size();
        check(kdf && algo && EVP_PKEY_derive_init(kdf.get()) > 0 &&
              EVP_PKEY_CTX_set_hkdf_md(kdf.get(),EVP_sha256()) > 0 &&
              EVP_PKEY_CTX_set1_hkdf_salt(kdf.get(),owner.snapshot.data(),16) > 0 &&
              EVP_PKEY_CTX_set1_hkdf_key(kdf.get(),owner.seed.data(),32) > 0 &&
              EVP_PKEY_CTX_add1_hkdf_info(kdf.get(),reinterpret_cast<const Byte*>(domain),15) > 0 &&
              EVP_PKEY_derive(kdf.get(),keys.data(),&len) > 0 && len == keys.size());
        mac.reset(EVP_MAC_CTX_new(algo.get()));
        char digest[] = "SHA256";
        OSSL_PARAM params[] = {OSSL_PARAM_construct_utf8_string("digest",digest,0), OSSL_PARAM_construct_end()};
        check(mac && EVP_MAC_init(mac.get(),keys.data()+32,32,params)==1);
    }
    std::array<Byte,32> auth(const Binding& b, unsigned stripe, unsigned worker, const Byte* part) {
        Byte coords[]{Byte(stripe),Byte(worker)};
        std::array<Byte,32> out{};
        std::size_t len = 0;
        check(EVP_MAC_init(mac.get(),nullptr,0,nullptr)==1 &&
              EVP_MAC_update(mac.get(),b.data(),b.size())==1 &&
              EVP_MAC_update(mac.get(),coords,sizeof(coords))==1 &&
              EVP_MAC_update(mac.get(),part,slice)==1 &&
              EVP_MAC_final(mac.get(),out.data(),&len,out.size())==1 && len==out.size());
        return out;
    }
    // AES-GCM. Fresh snapshot seed, one unique nonce per page, original AAD.
    void crypt(bool encrypt, const Binding& binding, std::array<Byte,sealed>& buf) {
        Managed<EVP_CIPHER_CTX, EVP_CIPHER_CTX_free> ctx{EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free};
        std::array<Byte,12> nonce{};
        nonce.back() = binding.back();
        constexpr int size = sealed-tag;
        int count = 0, extra = 0;
        check(ctx && EVP_CipherInit_ex(ctx.get(),EVP_aes_256_gcm(),nullptr,keys.data(),nonce.data(),encrypt)==1 &&
              EVP_CipherUpdate(ctx.get(),nullptr,&count,binding.data(),int(binding.size()))==1 &&
              EVP_CipherUpdate(ctx.get(),buf.data(),&count,buf.data(),size)==1 && count==size);
        if (!encrypt)
            check(EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_SET_TAG,tag,buf.data()+size)==1);
        if (EVP_CipherFinal_ex(ctx.get(),buf.data()+count,&extra)!=1 || extra!=0)
            throw Unavailable();
        if (encrypt)
            check(EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_GET_TAG,tag,buf.data()+size)==1);
    }
};

inline unsigned offset(unsigned p, unsigned s, unsigned w) {
    return p*frame + ((s+16*w/9)%16)*256;
}
// Only opt into page parallelism on a machine with spare unpinned CPUs.
// New tasks join before returning, including on exceptions. No shared EVP state.
template<typename Work>
inline void process_pages(const Owner& owner, unsigned count, Work work) {
    auto run = [&](unsigned begin, unsigned step) {
        PageKeys keys(owner);
        for (unsigned p=begin; p<count; p+=step) work(p,keys);
    };
#if defined(NF_PARALLEL)
    if (count >= 8) {
        std::array<std::future<void>,3> other;
        for (unsigned lane=1; lane<4; ++lane)
            other[lane-1] = std::async(std::launch::async,run,lane,4);
        run(0,4);
        for (auto& job : other) job.get();
        return;
    }
#endif
    run(0,1);
}

// The selector has already waited for its two owner-side column packing
// lanes before calling roundtrip. Reuse them for disjoint page ranges while
// the evaluator is idle. Keys and EVP state remain local to each invocation.
template<typename Work, typename Lane>
inline void process_pages(const Owner& owner, unsigned count, Work work, Lane& a, Lane& b) {
    if (count < 3) {
        process_pages(owner,count,work);
        return;
    }
    auto run = [&](unsigned lane) {
        PageKeys keys(owner);
        for (unsigned p=lane; p<count; p+=3) work(p,keys);
    };
    auto first = a.submit([&] { run(1); });
    std::future<void> second;
    try {
        second = b.submit([&] { run(2); });
        run(0);
        first.get();
        second.get();
    } catch (...) {
        // A packaged_task future can be destroyed without waiting. No
        // writer may outlive the arrays, input buffers or owner it uses.
        if (first.valid()) first.wait();
        if (second.valid()) second.wait();
        throw;
    }
}

#ifdef NF_BATCH
extern "C" int nf_batch(const Byte*, Byte*, unsigned) noexcept;
#endif
template<typename... Lanes>
inline Stores seal(const Buffer& input, Owner& owner, Lanes&... lanes) {
    const unsigned count = pages(input.size());
    owner.size = input.size();
    check(RAND_bytes(owner.snapshot.data(),16)==1 && RAND_priv_bytes(owner.seed.data(),32)==1);
    Stores stores;
    for (auto& worker: stores) worker.resize(count*frame);
#ifdef NF_BATCH
    Buffer sealed_pages(count*sealed), parity(count*16*960);
#endif
    process_pages(owner,count,[&](unsigned p, PageKeys& keys) {
        std::size_t cursor = p*page_payload;
        const auto binding = owner.binding(p);
        std::array<Byte,sealed> body{};
        Cleanse wipePage(body.data(), body.size());
        for (unsigned i = 0; i < 256 && cursor < input.size(); ++i) {
            auto n = std::min<std::size_t>(73,input.size()-cursor);
            body[i*74] = Byte(n);
            std::memcpy(body.data()+74*i+1,input.data()+cursor,n);
            cursor += n;
        }
        keys.crypt(true,binding,body);
#ifdef NF_BATCH
        std::memcpy(sealed_pages.data()+p*sealed,body.data(),sealed);
    },lanes...);
    if (nf_batch(sealed_pages.data(),parity.data(),count*16)!=0)
        throw std::runtime_error("Batch parity failed");
    process_pages(owner,count,[&](unsigned p, PageKeys& keys) {
        const auto binding = owner.binding(p);
        std::array<Byte,sealed> body{};
        Cleanse wipePage(body.data(), body.size());
        std::memcpy(body.data(),sealed_pages.data()+p*sealed,sealed);
#endif
        for (unsigned s = 0; s < 16; ++s) {
            Bytes5 src{};
            for (unsigned i = 0; i < 5; ++i) src[i] = body.data()+(s*5+i)*slice;
            for (unsigned w = 0; w < 9; ++w) {
                auto part = stores[w].data()+offset(p,s,w);
                if (w < 5) std::memcpy(part,src[w],slice);
#ifdef NF_BATCH
                else std::memcpy(part,parity.data()+((p*16+s)*4+(w-5))*slice,slice);
#else
                else combine(part,src,31,w);
#endif
                auto h = keys.auth(binding,s,w,part);
                std::memcpy(part+slice,h.data(),tag);
            }
        }
    },lanes...);
    return stores;
}

template<typename... Lanes>
inline Buffer restore_checked(const Owner& owner, const Stores& stores, unsigned &available, Lanes&... lanes) {
    available = 0;
    const unsigned count = pages(owner.size);
    // Disjoint pages have disjoint counters, even on the parallel path.
    std::array<unsigned,16> healthy{};
    healthy.fill(9);
    Buffer result(owner.size);
    Cleanse discardPartial(result.data(), result.size());
    process_pages(owner,count,[&](unsigned p, PageKeys& keys) {
        std::size_t cursor = p*page_payload;
        const auto binding = owner.binding(p);
        std::array<Byte,sealed> body{};
        Cleanse wipePage(body.data(), body.size());
        for (unsigned s = 0; s < 16; ++s) {
            std::array<const Byte*,9> verified{};
            Bytes5 first{};
            unsigned n = 0, mask = 0, accepted = 0;
            for (unsigned w = 0; w < 9; ++w) {
                if (stores[w].size()!=frame*count) continue;
                const auto part = stores[w].data()+offset(p,s,w);
                auto h = keys.auth(binding,s,w,part);
                if (CRYPTO_memcmp(h.data(),part+slice,tag)!=0) continue;
                verified[w] = part;
                ++accepted;
                if (n < 5) { first[n++] = part; mask |= 1u<<w; }
            }
            if (n != 5) throw Unavailable();
            healthy[p] = std::min(healthy[p], accepted);
            // Reconstruct missing data and validate every authenticated extra.
            std::array<Byte,slice> extra{};
            for (unsigned w = 0; w < 9; ++w) {
                auto dest = w < 5 ? body.data()+(s*5+w)*slice : extra.data();
                if (mask & (1u<<w)) {
                    if (w < 5) std::memcpy(dest,verified[w],slice);
                } else if (w < 5 || verified[w]) {
                    combine(dest,first,mask,w);
                    if (verified[w] && CRYPTO_memcmp(dest,verified[w],slice)!=0)
                        throw Unavailable();
                }
            }
        }
        keys.crypt(false,binding,body);
        for (unsigned i = 0; i < 256; ++i) {
            const auto n = std::min<std::size_t>(73,owner.size-cursor);
            if (body[i*74]!=n) throw Unavailable();
            auto start = body.data()+74*i+1;
            if (n) std::memcpy(result.data()+cursor,start,n);
            cursor += n;
        }
    },lanes...);
    available = *std::min_element(healthy.begin(),healthy.end());
    discardPartial.size = 0; // Ownership passes to the caller.
    return result;
}

template<typename... Lanes>
inline Buffer restore(const Owner& owner, const Stores& stores, Lanes&... lanes) {
    unsigned available = 0;
    return restore_checked(owner,stores,available,lanes...);
}

template<typename... Lanes>
inline Buffer roundtrip(const Buffer& input, unsigned missing=0, Lanes&... lanes) {
    if (missing>9) throw std::invalid_argument("invalid worker count");
    Owner owner;
    auto stores = seal(input,owner,lanes...);
    for (unsigned i=0; i<missing; ++i) stores[i].clear();
    return restore(owner,stores,lanes...);
}
} // namespace nfbridge
