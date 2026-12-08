#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <sys/mman.h>
#include <unordered_map>
#include <vector>

namespace spned {

using Sha256Digest = std::array<uint8_t, 32>;

inline Sha256Digest compute_sha256(const void* data, size_t len) {
    static constexpr uint32_t K[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    auto rotr = [](uint32_t x, int n) -> uint32_t { return (x >> n) | (x << (32 - n)); };
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };

    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t padded_len = ((len + 9 + 63) / 64) * 64;
    std::vector<uint8_t> buf(padded_len, 0);
    if (len > 0) std::memcpy(buf.data(), p, len);
    buf[len] = 0x80;
    uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    for (int i = 0; i < 8; ++i) {
        buf[padded_len - 1 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
    }

    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            size_t idx = off + i * 4;
            w[i] = (uint32_t(buf[idx]) << 24) | (uint32_t(buf[idx + 1]) << 16) |
                   (uint32_t(buf[idx + 2]) << 8) | uint32_t(buf[idx + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    Sha256Digest out;
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFu);
    }
    return out;
}

struct Sha256Hash {
    size_t operator()(const Sha256Digest& d) const noexcept {
        size_t res = 0;
        std::memcpy(&res, d.data(), sizeof(size_t));
        return res;
    }
};

struct ExecPage {
    void* ptr = nullptr;
    size_t map_bytes = 0;
    size_t code_bytes = 0;
};

// Allocates W^X page: PROT_READ|PROT_WRITE -> memcpy -> mprotect(PROT_READ|PROT_EXEC)
inline ExecPage allocate_wx_page(const std::vector<uint8_t>& machine_code) {
    size_t map_sz = ((machine_code.size() + 4095) / 4096) * 4096;
    if (map_sz == 0) map_sz = 4096;
    void* mem = mmap(nullptr, map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) return {nullptr, 0, 0};
    if (!machine_code.empty()) {
        std::memcpy(mem, machine_code.data(), machine_code.size());
    }
    if (mprotect(mem, map_sz, PROT_READ | PROT_EXEC) != 0) {
        munmap(mem, map_sz);
        return {nullptr, 0, 0};
    }
    return {mem, map_sz, machine_code.size()};
}

class ConcurrentCodeCache {
    static constexpr size_t NUM_SHARDS = 64;
    struct alignas(64) Shard {
        mutable std::shared_mutex mu;
        std::unordered_map<Sha256Digest, ExecPage, Sha256Hash> map;
    };
    std::array<Shard, NUM_SHARDS> shards_;
    mutable std::mutex uncached_mu_;
    std::vector<ExecPage> uncached_pages_;
    mutable std::atomic<uint64_t> hits_{0};
    mutable std::atomic<uint64_t> misses_{0};

    Shard& shard_for(const Sha256Digest& key) {
        return shards_[key[0] & (NUM_SHARDS - 1)];
    }
    const Shard& shard_for(const Sha256Digest& key) const {
        return shards_[key[0] & (NUM_SHARDS - 1)];
    }

public:
    ~ConcurrentCodeCache() { clear(); }

    void clear() {
        for (auto& sh : shards_) {
            std::unique_lock<std::shared_mutex> lk(sh.mu);
            for (auto& kv : sh.map) {
                if (kv.second.ptr) munmap(kv.second.ptr, kv.second.map_bytes);
            }
            sh.map.clear();
        }
        {
            std::lock_guard<std::mutex> lk(uncached_mu_);
            for (auto& pg : uncached_pages_) {
                if (pg.ptr) munmap(pg.ptr, pg.map_bytes);
            }
            uncached_pages_.clear();
        }
    }

    void* lookup(const Sha256Digest& key) const {
        const Shard& sh = shard_for(key);
        std::shared_lock<std::shared_mutex> lk(sh.mu);
        auto it = sh.map.find(key);
        if (it != sh.map.end()) {
            hits_.fetch_add(1, std::memory_order_relaxed);
            return it->second.ptr;
        }
        return nullptr;
    }

    void* insert_or_get(const Sha256Digest& key, const std::vector<uint8_t>& code) {
        Shard& sh = shard_for(key);
        std::unique_lock<std::shared_mutex> lk(sh.mu);
        auto it = sh.map.find(key);
        if (it != sh.map.end()) {
            hits_.fetch_add(1, std::memory_order_relaxed);
            return it->second.ptr;
        }
        misses_.fetch_add(1, std::memory_order_relaxed);
        ExecPage pg = allocate_wx_page(code);
        if (!pg.ptr) return nullptr;
        sh.map.emplace(key, pg);
        return pg.ptr;
    }

    void* allocate_uncached(const std::vector<uint8_t>& code) {
        ExecPage pg = allocate_wx_page(code);
        if (!pg.ptr) return nullptr;
        std::lock_guard<std::mutex> lk(uncached_mu_);
        uncached_pages_.push_back(pg);
        return pg.ptr;
    }

    uint64_t hits() const { return hits_.load(std::memory_order_relaxed); }
    uint64_t misses() const { return misses_.load(std::memory_order_relaxed); }
    size_t size() const {
        size_t total = 0;
        for (const auto& sh : shards_) {
            std::shared_lock<std::shared_mutex> lk(sh.mu);
            total += sh.map.size();
        }
        return total;
    }
};

} // namespace spned
