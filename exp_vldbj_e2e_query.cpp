#include <iostream>
#include <fstream>
#include <vector>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <cstdint>
#include <cassert>
#include <numeric>
#include <algorithm>
#include <sys/mman.h>
#include <immintrin.h>
#include <wasm.h>
#include <wasmtime.h>

class Q6Jit {
    std::vector<void*> pages;
    void* alloc_exec(const std::vector<uint8_t>& c) {
        void* m = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        std::memcpy(m, c.data(), c.size());
        mprotect(m, 4096, PROT_READ | PROT_EXEC);
        pages.push_back(m);
        return m;
    }
public:
    ~Q6Jit() { for (void* p : pages) munmap(p, 4096); }
    void* emit_bp() {
        return alloc_exec({
            0xc5,0xf9,0x6e,0xd1, 0xc4,0xe2,0x7d,0x58,0xd2,
            0x48,0x31,0xc9, 0x49,0x89,0xd0, 0x49,0x83,0xe0,0xf8,
            0x4c,0x39,0xc1, 0x73,0x15,
            0xc4,0xe2,0x7d,0x31,0x04,0x0f, 0xc5,0xfd,0xfe,0xc2,
            0xc5,0xfe,0x7f,0x04,0x8e, 0x48,0x83,0xc1,0x08, 0xeb,0xe6,
            0x48,0x39,0xd1, 0x73,0x14, 0x0f,0xb6,0x04,0x0f,
            0xc4,0xc1,0x79,0x7e,0xd1, 0x44,0x01,0xc8,
            0x89,0x04,0x8e, 0x48,0xff,0xc1, 0xeb,0xe7, 0xc5,0xf8,0x77, 0xc3
        });
    }
    void* emit_dict() {
        return alloc_exec({
            0x4d,0x31,0xc0,0x49,0x89,0xc9,0x49,0x83,0xe1,0xf8,0x4d,0x39,0xc8,0x73,0x77,
            0x42,0x0f,0xb6,0x04,0x07,0x46,0x0f,0xb6,0x54,0x07,0x01,0x46,0x0f,0xb6,0x5c,0x07,0x02,
            0xc5,0xf9,0x6e,0x04,0x86,0x42,0x0f,0xb6,0x44,0x07,0x03,
            0xc4,0xa3,0x79,0x22,0x04,0x96,0x01,0x46,0x0f,0xb6,0x54,0x07,0x04,
            0xc4,0xa3,0x79,0x22,0x04,0x9e,0x02,0x46,0x0f,0xb6,0x5c,0x07,0x05,
            0xc4,0xe3,0x79,0x22,0x04,0x86,0x03,0x42,0x0f,0xb6,0x44,0x07,0x06,
            0xc4,0xa1,0x79,0x6e,0x0c,0x96,0x46,0x0f,0xb6,0x54,0x07,0x07,
            0xc4,0xa3,0x71,0x22,0x0c,0x9e,0x01,
            0xc4,0xe3,0x71,0x22,0x0c,0x86,0x02,
            0xc4,0xa3,0x71,0x22,0x0c,0x96,0x03,
            0xc4,0xa1,0x7a,0x7f,0x04,0x82,
            0xc4,0xa1,0x7a,0x7f,0x4c,0x82,0x10,
            0x49,0x83,0xc0,0x08,0xeb,0x84,
            0x49,0x39,0xc8,0x73,0x11,
            0x42,0x0f,0xb6,0x04,0x07,0x8b,0x04,0x86,0x42,0x89,0x04,0x82,0x49,0xff,0xc0,0xeb,0xea,0xc3
        });
    }
    void* emit_ree() {
        return alloc_exec({
            0x4d,0x31,0xc0,0x4d,0x31,0xc9,0x49,0x39,0xd0,0x73,0x49,
            0x46,0x8b,0x14,0x86,0xc4,0xa2,0x7d,0x58,0x04,0x87,0x42,0x8b,0x04,0x87,
            0x4d,0x8d,0x59,0x08,0x4d,0x39,0xd3,0x77,0x0c,
            0xc4,0xa1,0x7e,0x7f,0x04,0x89,0x49,0x83,0xc1,0x08,0xeb,0xeb,
            0x4d,0x8d,0x59,0x04,0x4d,0x39,0xd3,0x77,0x0a,
            0xc4,0xa1,0x7a,0x7f,0x04,0x89,0x49,0x83,0xc1,0x04,
            0x4d,0x39,0xd1,0x73,0x09,0x42,0x89,0x04,0x89,0x49,0xff,0xc1,0xeb,0xf2,
            0x49,0xff,0xc0,0xeb,0xb2,0xc5,0xf8,0x77,0xc3
        });
    }
};

struct WasmQ6 {
    wasm_engine_t* engine = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_module_t* mod = nullptr;
    wasmtime_instance_t inst;
    uint8_t* mem = nullptr;
    wasmtime_func_t f_bp, f_dict, f_ree;
    bool init(const char* path) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        size_t sz = (size_t)f.tellg(); f.seekg(0);
        std::vector<uint8_t> bytes(sz); f.read((char*)bytes.data(), (std::streamsize)sz);
        engine = wasm_engine_new();
        store = wasmtime_store_new(engine, nullptr, nullptr);
        ctx = wasmtime_store_context(store);
        if (wasmtime_module_new(engine, bytes.data(), bytes.size(), &mod) != nullptr) return false;
        if (wasmtime_instance_new(ctx, mod, nullptr, 0, &inst, nullptr) != nullptr) return false;
        wasmtime_extern_t e;
        if (!wasmtime_instance_export_get(ctx, &inst, "memory", 6, &e)) return false;
        mem = wasmtime_memory_data(ctx, &e.of.memory);
        auto gf = [&](const char* nm, wasmtime_func_t& dst) {
            wasmtime_extern_t ex;
            bool ok = wasmtime_instance_export_get(ctx, &inst, nm, std::strlen(nm), &ex);
            if (ok) dst = ex.of.func;
            return ok;
        };
        return gf("for_bp", f_bp) && gf("dict_decode", f_dict) && gf("ree_decode", f_ree);
    }
    ~WasmQ6() {
        if (mod) wasmtime_module_delete(mod);
        if (store) wasmtime_store_delete(store);
        if (engine) wasm_engine_delete(engine);
    }
};

__attribute__((noinline)) static void nat_bp(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + (int32_t)in[i];
}
__attribute__((noinline)) static void nat_dict(const uint8_t* __restrict in, const int32_t* __restrict d, int32_t* __restrict out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = d[in[i]];
}
__attribute__((noinline)) static void nat_ree(const int32_t* __restrict v, const uint32_t* __restrict e, size_t nr, int32_t* __restrict out) {
    size_t pos = 0;
    for (size_t r = 0; r < nr; ++r) { uint32_t end = e[r]; int32_t val = v[r]; while (pos < end) out[pos++] = val; }
}
__attribute__((noinline)) static int64_t eval_q6_agg(const int32_t* __restrict qty, const int32_t* __restrict disc,
                                                     const int32_t* __restrict dt,  const int32_t* __restrict price, size_t n) {
    int64_t sum = 0;
    for (size_t i = 0; i < n; ++i) {
        if (dt[i] >= 19940101 && dt[i] <= 19941231 && disc[i] >= 5 && disc[i] <= 7 && qty[i] < 24) {
            sum += (int64_t)price[i] * (int64_t)disc[i];
        }
    }
    return sum;
}

int main() {
    std::cout << "=== VLDBJ End-to-End Vectorized Analytical Query (TPC-H Q6-Style, 10M Rows, 4096-Tuple Morsels) ===\n";

    {
        const int C_ITERS = 200;
        auto c0 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < C_ITERS; ++i) {
            Q6Jit tmp;
            void* p1 = tmp.emit_bp();
            void* p2 = tmp.emit_dict();
            void* p3 = tmp.emit_ree();
            asm volatile("" : : "r"(p1), "r"(p2), "r"(p3) : "memory");
        }
        double cold_3_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - c0).count() / C_ITERS;
        std::cout << "[+] Cold-Start JIT Compile (3 decoders: emit + mmap + mprotect + munmap): "
                  << std::fixed << std::setprecision(2) << cold_3_us << " us (" << (cold_3_us / 3.0) << " us/decoder)\n\n";
    }

    const size_t N = 10000000;
    const size_t MORSEL = 4096;
    const int TRIALS = 5;
    std::vector<uint8_t> c_qty(N), c_disc(N);
    std::vector<int32_t> dict_disc(256), price(N);
    for (int i = 0; i < 256; ++i) dict_disc[i] = i % 11;
    for (size_t i = 0; i < N; ++i) {
        c_qty[i] = (uint8_t)(i % 50);
        c_disc[i] = (uint8_t)((i * 37) & 0xFF);
        price[i] = (int32_t)(1000 + (i % 90000));
    }
    size_t nmorsels = (N + MORSEL - 1) / MORSEL;
    std::vector<std::vector<int32_t>> rvals(nmorsels);
    std::vector<std::vector<uint32_t>> rends(nmorsels);
    for (size_t m = 0; m < nmorsels; ++m) {
        size_t len = std::min(MORSEL, N - m * MORSEL);
        uint32_t cur = 0;
        while (cur < len) {
            cur = std::min((uint32_t)len, cur + 64u);
            int32_t yr = 1993 + (int32_t)((m + cur) % 4);
            rvals[m].push_back(yr * 10000 + 615);
            rends[m].push_back(cur);
        }
    }

    Q6Jit jit;
    auto j_bp   = (void(*)(const uint8_t*, int32_t*, size_t, int32_t))jit.emit_bp();
    auto j_dict = (void(*)(const uint8_t*, const int32_t*, int32_t*, size_t))jit.emit_dict();
    auto j_ree  = (void(*)(const int32_t*, const uint32_t*, size_t, int32_t*))jit.emit_ree();

    WasmQ6 w_simd, w_sca;
    bool has_simd = w_simd.init("decoders_simd128.wasm");
    bool has_sca  = w_sca.init("decoders_scalar.wasm");

    std::vector<int32_t> b_qty(MORSEL), b_disc(MORSEL), b_dt(MORSEL);

    auto run_native = [&]() {
        int64_t total = 0;
        for (size_t m = 0; m < nmorsels; ++m) {
            size_t off = m * MORSEL, len = std::min(MORSEL, N - off);
            nat_bp(c_qty.data() + off, b_qty.data(), len, 1);
            nat_dict(c_disc.data() + off, dict_disc.data(), b_disc.data(), len);
            nat_ree(rvals[m].data(), rends[m].data(), rvals[m].size(), b_dt.data());
            total += eval_q6_agg(b_qty.data(), b_disc.data(), b_dt.data(), price.data() + off, len);
        }
        return total;
    };

    auto run_spned = [&]() {
        int64_t total = 0;
        for (size_t m = 0; m < nmorsels; ++m) {
            size_t off = m * MORSEL, len = std::min(MORSEL, N - off);
            j_bp(c_qty.data() + off, b_qty.data(), len, 1);
            j_dict(c_disc.data() + off, dict_disc.data(), b_disc.data(), len);
            j_ree(rvals[m].data(), rends[m].data(), rvals[m].size(), b_dt.data());
            total += eval_q6_agg(b_qty.data(), b_disc.data(), b_dt.data(), price.data() + off, len);
        }
        return total;
    };

    const uint32_t OFF_IN1  = 1u << 20;
    const uint32_t OFF_IN2  = OFF_IN1 + 65536;
    const uint32_t OFF_DICT = OFF_IN2 + 65536;
    const uint32_t OFF_RV   = OFF_DICT + 4096;
    const uint32_t OFF_RE   = OFF_RV + 65536;
    const uint32_t OFF_O1   = OFF_RE + 65536;
    const uint32_t OFF_O2   = OFF_O1 + 65536;
    const uint32_t OFF_O3   = OFF_O2 + 65536;

    auto run_wasm = [&](WasmQ6& w, bool copy_out) {
        std::memcpy(w.mem + OFF_DICT, dict_disc.data(), 256 * 4);
        int64_t total = 0;
        for (size_t m = 0; m < nmorsels; ++m) {
            size_t off = m * MORSEL, len = std::min(MORSEL, N - off);
            std::memcpy(w.mem + OFF_IN1, c_qty.data() + off, len);
            std::memcpy(w.mem + OFF_IN2, c_disc.data() + off, len);
            std::memcpy(w.mem + OFF_RV,  rvals[m].data(), rvals[m].size() * 4);
            std::memcpy(w.mem + OFF_RE,  rends[m].data(), rends[m].size() * 4);

            wasmtime_val_t a1[4] = {{WASMTIME_I32,{(int32_t)OFF_IN1}},{WASMTIME_I32,{(int32_t)OFF_O1}},{WASMTIME_I32,{(int32_t)len}},{WASMTIME_I32,{1}}};
            wasmtime_val_t a2[4] = {{WASMTIME_I32,{(int32_t)OFF_IN2}},{WASMTIME_I32,{(int32_t)OFF_DICT}},{WASMTIME_I32,{(int32_t)OFF_O2}},{WASMTIME_I32,{(int32_t)len}}};
            wasmtime_val_t a3[4] = {{WASMTIME_I32,{(int32_t)OFF_RV}},{WASMTIME_I32,{(int32_t)OFF_RE}},{WASMTIME_I32,{(int32_t)rvals[m].size()}},{WASMTIME_I32,{(int32_t)OFF_O3}}};
            wasmtime_func_call(w.ctx, &w.f_bp, a1, 4, nullptr, 0, nullptr);
            wasmtime_func_call(w.ctx, &w.f_dict, a2, 4, nullptr, 0, nullptr);
            wasmtime_func_call(w.ctx, &w.f_ree, a3, 4, nullptr, 0, nullptr);

            if (copy_out) {
                std::memcpy(b_qty.data(),  w.mem + OFF_O1, len * 4);
                std::memcpy(b_disc.data(), w.mem + OFF_O2, len * 4);
                std::memcpy(b_dt.data(),   w.mem + OFF_O3, len * 4);
                total += eval_q6_agg(b_qty.data(), b_disc.data(), b_dt.data(), price.data() + off, len);
            } else {
                total += eval_q6_agg((const int32_t*)(w.mem + OFF_O1), (const int32_t*)(w.mem + OFF_O2),
                                     (const int32_t*)(w.mem + OFF_O3), price.data() + off, len);
            }
        }
        return total;
    };

    int64_t ref_rev = run_native();
    assert(run_spned() == ref_rev);

    auto measure = [&](const char* label, auto fn, double nat_ms) {
        int64_t chk = fn();
        assert(chk == ref_rev);
        double sum_ms = 0.0;
        for (int r = 0; r < TRIALS; ++r) {
            auto s = std::chrono::high_resolution_clock::now();
            int64_t v = fn();
            asm volatile("" : : "r"(v) : "memory");
            sum_ms += std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        }
        double avg_ms = sum_ms / TRIALS;
        double mt = N / avg_ms / 1000.0;
        double ratio = (nat_ms > 0.0) ? (avg_ms / nat_ms) : 1.0;
        std::cout << std::left << std::setw(34) << label
                  << std::fixed << std::setprecision(2) << std::setw(12) << avg_ms
                  << std::setprecision(1) << std::setw(14) << mt
                  << std::setprecision(2) << ratio << "x\n";
        return avg_ms;
    };

    std::cout << std::left << std::setw(34) << "Execution Engine"
              << std::setw(12) << "Time (ms)"
              << std::setw(14) << "Scan (MT/s)"
              << "Slowdown vs Native\n";
    std::cout << "--------------------------------------------------------------------------\n";
    double nat_ms = measure("Native C++ (-O3 -mavx2)", run_native, 0.0);
    measure("SPNED-AVX2 (Verified Zero-Copy)", run_spned, nat_ms);
    if (has_simd) {
        measure("Wasm-SIMD128 (AnyBlox View)", [&]() { return run_wasm(w_simd, false); }, nat_ms);
        measure("Wasm-SIMD128 (Full Copy)",    [&]() { return run_wasm(w_simd, true);  }, nat_ms);
    }
    if (has_sca) {
        measure("Wasm-Scalar (Full Copy)",     [&]() { return run_wasm(w_sca,  true);  }, nat_ms);
    }
    std::cout << "--------------------------------------------------------------------------\n";
    std::cout << "[+] Exact Q6 Revenue Checksum = " << ref_rev << "\n";
    return 0;
}
