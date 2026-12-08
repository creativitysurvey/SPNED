#include "spned/spned_compiler.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <pthread.h>
#include <sched.h>
#include <vector>

#ifdef HAS_WASMTIME
#include <wasm.h>
#include <wasmtime.h>
#endif

using namespace spned;

static void pin_cpu0() {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(0, &cs);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
}

#ifdef HAS_WASMTIME
struct WasmQ6 {
    wasm_engine_t* engine = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_module_t* mod = nullptr;
    wasmtime_instance_t inst{};
    uint8_t* mem = nullptr;
    wasmtime_func_t f_bp{}, f_dict{}, f_ree{};
    void reset() {
        if (mod) { wasmtime_module_delete(mod); mod = nullptr; }
        if (store) { wasmtime_store_delete(store); store = nullptr; }
        if (engine) { wasm_engine_delete(engine); engine = nullptr; }
        ctx = nullptr;
        mem = nullptr;
    }
    bool init(const char* path) {
        reset();
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        size_t sz = static_cast<size_t>(f.tellg());
        f.seekg(0);
        std::vector<uint8_t> bytes(sz);
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
        engine = wasm_engine_new();
        store = wasmtime_store_new(engine, nullptr, nullptr);
        ctx = wasmtime_store_context(store);
        if (wasmtime_module_new(engine, bytes.data(), bytes.size(), &mod) != nullptr) { reset(); return false; }
        if (wasmtime_instance_new(ctx, mod, nullptr, 0, &inst, nullptr) != nullptr) { reset(); return false; }
        wasmtime_extern_t e;
        if (!wasmtime_instance_export_get(ctx, &inst, "memory", 6, &e)) { reset(); return false; }
        mem = wasmtime_memory_data(ctx, &e.of.memory);
        auto gf = [&](const char* nm, wasmtime_func_t& dst) {
            wasmtime_extern_t ex;
            bool ok = wasmtime_instance_export_get(ctx, &inst, nm, std::strlen(nm), &ex);
            if (ok) dst = ex.of.func;
            return ok;
        };
        if (!(gf("for_bp", f_bp) && gf("dict_decode", f_dict) && gf("ree_decode", f_ree))) { reset(); return false; }
        return true;
    }
    ~WasmQ6() { reset(); }
};
#endif

__attribute__((noinline)) static void nat_bp(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + static_cast<int32_t>(in[i]);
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
            sum += static_cast<int64_t>(price[i]) * static_cast<int64_t>(disc[i]);
        }
    }
    return sum;
}

int main() {
    pin_cpu0();
    std::cout << "=== COMPSAC End-to-End Vectorized Analytical Query (TPC-H Q6-Style, 10M Rows, 4096-Tuple Morsels) ===\n";

    std::string d_bp   = load_dsl_file("dsl/for_bp8.dsl");
    std::string d_dict = load_dsl_file("dsl/dict_u8.dsl");
    std::string d_ree  = load_dsl_file("dsl/ree.dsl");

    const size_t N = 10000000;
    const size_t MORSEL = 4096;
    const int TRIALS = 5;

    BufferContract c_bp;   c_bp.buf_capacities   = {{"in", MORSEL}, {"out", MORSEL}};
    c_bp.param_intervals = {{"n", SoundInterval::exact(0, MORSEL)}, {"base", SoundInterval::exact(1, 1)}};
    BufferContract c_dict; c_dict.buf_capacities = {{"in", MORSEL}, {"dict", 256}, {"out", MORSEL}};
    c_dict.param_intervals = {{"n", SoundInterval::exact(0, MORSEL)}};
    BufferContract c_ree;  c_ree.buf_capacities  = {{"vals", MORSEL}, {"ends", MORSEL}, {"out", MORSEL}};
    c_ree.param_intervals = {{"nruns", SoundInterval::exact(0, MORSEL)}};

    // Apples-to-apples cold-start timing: full parse + verify + codegen + mmap/mprotect + munmap for ALL 3 decoders
    {
        SpnedEngine cold_eng;
        const int C_ITERS = 100;
        double sum_parse = 0, sum_verify = 0, sum_codegen = 0, sum_total = 0;
        for (int i = 0; i < C_ITERS; ++i) {
            auto r1 = cold_eng.compile_or_get(d_bp,   c_bp,   SimdPolicy::AUTO_AVX2, GatherPolicy::AUTO, true, true);
            auto r2 = cold_eng.compile_or_get(d_dict, c_dict, SimdPolicy::AUTO_AVX2, GatherPolicy::AUTO, true, true);
            auto r3 = cold_eng.compile_or_get(d_ree,  c_ree,  SimdPolicy::AUTO_AVX2, GatherPolicy::AUTO, true, true);
            assert(r1.verified && r2.verified && r3.verified);
            sum_parse   += r1.parse_us   + r2.parse_us   + r3.parse_us;
            sum_verify  += r1.verify_us  + r2.verify_us  + r3.verify_us;
            sum_codegen += r1.codegen_wx_us + r2.codegen_wx_us + r3.codegen_wx_us;
            sum_total   += r1.total_us   + r2.total_us   + r3.total_us;
            SpnedEngine::free_uncached_page(r1);
            SpnedEngine::free_uncached_page(r2);
            SpnedEngine::free_uncached_page(r3);
        }
        std::cout << std::fixed << std::setprecision(2)
                  << "[+] SPNED Full End-to-End Cold-Start (3 Q6 decoders: parse=" << (sum_parse / C_ITERS)
                  << " us, verify=" << (sum_verify / C_ITERS)
                  << " us, codegen+W^X=" << (sum_codegen / C_ITERS)
                  << " us, total=" << (sum_total / C_ITERS)
                  << " us / " << (sum_total / C_ITERS / 3.0) << " us per decoder)\n";
    }

    SpnedEngine eng;
    auto r1 = eng.compile_or_get(d_bp, c_bp);
    auto r2 = eng.compile_or_get(d_dict, c_dict);
    auto r3 = eng.compile_or_get(d_ree, c_ree);
    assert(r1.verified && r2.verified && r3.verified);
    auto j_bp   = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r1.fn_ptr);
    auto j_dict = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(r2.fn_ptr);
    auto j_ree  = reinterpret_cast<void(*)(const int32_t*, const uint32_t*, size_t, int32_t*)>(r3.fn_ptr);

    std::vector<uint8_t> c_qty(N), c_disc(N);
    std::vector<int32_t> dict_disc(256), price(N);
    for (int i = 0; i < 256; ++i) dict_disc[i] = i % 11;
    for (size_t i = 0; i < N; ++i) {
        c_qty[i]  = static_cast<uint8_t>(i % 50);
        c_disc[i] = static_cast<uint8_t>((i * 37) & 0xFF);
        price[i]  = static_cast<int32_t>(1000 + (i % 90000));
    }
    size_t nmorsels = (N + MORSEL - 1) / MORSEL;
    std::vector<std::vector<int32_t>> rvals(nmorsels);
    std::vector<std::vector<uint32_t>> rends(nmorsels);
    for (size_t m = 0; m < nmorsels; ++m) {
        size_t len = std::min(MORSEL, N - m * MORSEL);
        uint32_t cur = 0;
        while (cur < len) {
            cur = std::min(static_cast<uint32_t>(len), cur + 64u);
            int32_t yr = 1993 + static_cast<int32_t>((m + cur) % 4);
            rvals[m].push_back(yr * 10000 + 615);
            rends[m].push_back(cur);
        }
    }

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

    int64_t ref_rev = run_native();
    assert(run_spned() == ref_rev);

    auto measure = [&](const char* label, auto fn, double nat_ms) {
        int64_t chk = fn();
        assert(chk == ref_rev);
        std::vector<double> ms_list;
        for (int r = 0; r < TRIALS; ++r) {
            auto s = std::chrono::high_resolution_clock::now();
            int64_t v = fn();
            asm volatile("" : : "r"(v) : "memory");
            ms_list.push_back(std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count());
        }
        double avg_ms = std::accumulate(ms_list.begin(), ms_list.end(), 0.0) / TRIALS;
        double sq = 0.0;
        for (double x : ms_list) sq += (x - avg_ms) * (x - avg_ms);
        double sd = std::sqrt(sq / TRIALS);
        double mt = static_cast<double>(N) / avg_ms / 1000.0;
        double ratio = (nat_ms > 0.0) ? (avg_ms / nat_ms) : 1.0;
        std::cout << std::left << std::setw(34) << label
                  << std::fixed << std::setprecision(2) << avg_ms << "+/-" << std::setw(8) << sd
                  << std::setprecision(1) << std::setw(14) << mt
                  << std::setprecision(2) << ratio << "x\n";
        return avg_ms;
    };

#ifdef HAS_WASMTIME
    {
        const char* q6_wasm = "q6_decoders_simd128.wasm";
        std::ifstream f(q6_wasm, std::ios::binary | std::ios::ate);
        if (!f) { q6_wasm = "decoders_simd128.wasm"; f.open(q6_wasm, std::ios::binary | std::ios::ate); }
        if (f) {
            size_t sz = static_cast<size_t>(f.tellg()); f.seekg(0);
            std::vector<uint8_t> bytes(sz); f.read(reinterpret_cast<char*>(bytes.data()), sz);
            wasm_engine_t* weng = wasm_engine_new();
            auto c0 = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < 20; ++i) {
                wasmtime_module_t* tm = nullptr;
                wasmtime_module_new(weng, bytes.data(), bytes.size(), &tm);
                wasmtime_module_delete(tm);
            }
            double w_cold_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - c0).count() / 20.0;
            std::cout << "[+] Wasmtime-SIMD128 Cold-Start (" << q6_wasm << ", 3 Q6 decoders): "
                      << std::fixed << std::setprecision(1) << w_cold_us << " us\n\n";
            wasm_engine_delete(weng);
        }
    }
#endif

    std::cout << std::left << std::setw(34) << "Execution Engine"
              << std::setw(15) << "Time (ms)"
              << std::setw(14) << "Scan (MT/s)"
              << "Slowdown vs Native\n";
    std::cout << "--------------------------------------------------------------------------\n";
    double nat_ms = measure("Native C++ (-O3 -mavx2)", run_native, 0.0);
    measure("SPNED-AVX2 (Verified Zero-Copy)", run_spned, nat_ms);

#ifdef HAS_WASMTIME
    WasmQ6 w_simd, w_sca;
    bool has_simd = w_simd.init("q6_decoders_simd128.wasm") || w_simd.init("decoders_simd128.wasm");
    bool has_sca  = w_sca.init("decoders_scalar.wasm");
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

            wasmtime_val_t a1[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN1)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_O1)}},{WASMTIME_I32,{static_cast<int32_t>(len)}},{WASMTIME_I32,{1}}};
            wasmtime_val_t a2[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN2)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_DICT)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_O2)}},{WASMTIME_I32,{static_cast<int32_t>(len)}}};
            wasmtime_val_t a3[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_RV)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_RE)}},{WASMTIME_I32,{static_cast<int32_t>(rvals[m].size())}},{WASMTIME_I32,{static_cast<int32_t>(OFF_O3)}}};
            wasmtime_func_call(w.ctx, &w.f_bp, a1, 4, nullptr, 0, nullptr);
            wasmtime_func_call(w.ctx, &w.f_dict, a2, 4, nullptr, 0, nullptr);
            wasmtime_func_call(w.ctx, &w.f_ree, a3, 4, nullptr, 0, nullptr);

            if (copy_out) {
                std::memcpy(b_qty.data(),  w.mem + OFF_O1, len * 4);
                std::memcpy(b_disc.data(), w.mem + OFF_O2, len * 4);
                std::memcpy(b_dt.data(),   w.mem + OFF_O3, len * 4);
                total += eval_q6_agg(b_qty.data(), b_disc.data(), b_dt.data(), price.data() + off, len);
            } else {
                total += eval_q6_agg(reinterpret_cast<const int32_t*>(w.mem + OFF_O1),
                                     reinterpret_cast<const int32_t*>(w.mem + OFF_O2),
                                     reinterpret_cast<const int32_t*>(w.mem + OFF_O3),
                                     price.data() + off, len);
            }
        }
        return total;
    };
    if (has_simd) {
        measure("Wasm-SIMD128 (AnyBlox View)", [&]() { return run_wasm(w_simd, false); }, nat_ms);
        measure("Wasm-SIMD128 (Full Copy)",    [&]() { return run_wasm(w_simd, true);  }, nat_ms);
    }
    if (has_sca) {
        measure("Wasm-Scalar (Full Copy)",     [&]() { return run_wasm(w_sca,  true);  }, nat_ms);
    }
#endif
    std::cout << "--------------------------------------------------------------------------\n";
    std::cout << "[+] Exact Q6 Revenue Checksum = " << ref_rev << "\n";
    return 0;
}
