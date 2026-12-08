#include "spned/spned_compiler.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <pthread.h>
#include <sched.h>
#include <string>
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

static double median_of_5(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int main(int argc, char** argv) {
    pin_cpu0();
    bool transform_mode = (argc > 1 && std::string(argv[1]) == "--mode=transform");
    std::cout << "=== Exp 3: Boundary Crossing, Batch Amortization & 16KB Morsel Breakdown ("
              << (transform_mode ? "transform_vec" : "for_bp8") << ", CPU-0 Pinned, Median-of-5) ===\n";

    SpnedEngine eng;
    const size_t MAX_N = 65536;
    void* spned_ptr = nullptr;
    if (transform_mode) {
        BufferContract c;
        c.buf_capacities = {{"arr", MAX_N}};
        c.param_intervals = {{"n", SoundInterval::exact(0, MAX_N)}};
        auto r = eng.compile_or_get(load_dsl_file("dsl/transform_vec.dsl"), c);
        assert(r.verified && r.fn_ptr);
        spned_ptr = r.fn_ptr;
    } else {
        BufferContract c;
        c.buf_capacities = {{"in", MAX_N}, {"out", MAX_N}};
        c.param_intervals = {{"n", SoundInterval::exact(0, MAX_N)}, {"base", SoundInterval::exact(1000, 1000)}};
        auto r = eng.compile_or_get(load_dsl_file("dsl/for_bp8.dsl"), c);
        assert(r.verified && r.fn_ptr);
        spned_ptr = r.fn_ptr;
    }

    auto sp_tvec = reinterpret_cast<void(*)(int32_t*, size_t)>(spned_ptr);
    auto sp_bp8  = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(spned_ptr);

#ifdef HAS_WASMTIME
    const char* wasm_path = transform_mode ? "wasm_round23_simd128.wasm" : "decoders_simd128.wasm";
    const char* wasm_fn   = transform_mode ? "transform_vec" : "for_bp";
    std::ifstream f(wasm_path, std::ios::binary | std::ios::ate);
    bool has_wasm = static_cast<bool>(f);
    wasm_engine_t* engine = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_module_t* mod = nullptr;
    wasmtime_instance_t inst{};
    const wasmtime_func_t* wfn = nullptr;
    wasmtime_extern_t fn_ext{}, mem_ext{};
    uint8_t* wmem = nullptr;
    const uint32_t OFF_IN = 1u << 20;
    const uint32_t OFF_OUT = 2u << 20;

    if (has_wasm) {
        size_t sz = static_cast<size_t>(f.tellg());
        f.seekg(0);
        std::vector<uint8_t> bytes(sz);
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
        engine = wasm_engine_new();
        {
            auto c0 = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < 20; ++i) {
                wasmtime_module_t* tm = nullptr;
                wasmtime_module_new(engine, bytes.data(), bytes.size(), &tm);
                wasmtime_module_delete(tm);
            }
            double w_cold_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - c0).count() / 20.0;
            std::cout << "[+] Wasmtime-SIMD128 Module Compile (" << wasm_path << "): "
                      << std::fixed << std::setprecision(1) << w_cold_us << " us\n\n";
        }
        store = wasmtime_store_new(engine, nullptr, nullptr);
        ctx = wasmtime_store_context(store);
        wasmtime_module_new(engine, bytes.data(), bytes.size(), &mod);
        wasmtime_instance_new(ctx, mod, nullptr, 0, &inst, nullptr);
        wasmtime_instance_export_get(ctx, &inst, wasm_fn, std::strlen(wasm_fn), &fn_ext);
        wasmtime_instance_export_get(ctx, &inst, "memory", 6, &mem_ext);
        wfn = &fn_ext.of.func;
        wmem = wasmtime_memory_data(ctx, &mem_ext.of.memory);

        std::vector<uint8_t> wu8(64, 5);
        std::vector<int32_t> wi32(64, 5);
        for (int i = 0; i < 200000; ++i) {
            if (transform_mode) {
                sp_tvec(wi32.data(), 0); sp_tvec(wi32.data(), 1);
                wasmtime_val_t wa[2] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{0}}};
                wasmtime_func_call(ctx, wfn, wa, 2, nullptr, 0, nullptr);
            } else {
                sp_bp8(wu8.data(), wi32.data(), 0, 1000); sp_bp8(wu8.data(), wi32.data(), 1, 1000);
                wasmtime_val_t wa[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},{WASMTIME_I32,{0}},{WASMTIME_I32,{1000}}};
                wasmtime_func_call(ctx, wfn, wa, 4, nullptr, 0, nullptr);
            }
        }
    }
#else
    {
        std::vector<uint8_t> wu8(64, 5);
        std::vector<int32_t> wi32(64, 5);
        for (int i = 0; i < 200000; ++i) {
            if (transform_mode) { sp_tvec(wi32.data(), 0); sp_tvec(wi32.data(), 1); }
            else { sp_bp8(wu8.data(), wi32.data(), 0, 1000); sp_bp8(wu8.data(), wi32.data(), 1, 1000); }
        }
    }
#endif

    std::cout << std::left << std::setw(10) << "Tuples" << std::setw(16) << "SPNED(ns)"
              << std::setw(20) << "WasmSIMD-Full(ns)" << std::setw(20) << "AnyBlox-View(ns)"
              << std::setw(16) << "SPNED(ns/t)" << "AnyBlox(ns/t)\n";
    std::cout << "---------------------------------------------------------------------------------------------------\n";

    std::vector<size_t> bs = {0, 1, 16, 64, 256, 1024, 4096, 16384, 65536};
    for (size_t count : bs) {
        size_t in_bytes = transform_mode ? (count * 4) : count;
        size_t out_bytes = count * 4;
        std::vector<uint8_t> in_u8(std::max<size_t>(1, count), 5);
        std::vector<int32_t> data(std::max<size_t>(1, count), 5);
        int ITERS = (count >= 16384) ? 5000 : ((count >= 4096) ? 20000 : ((count >= 256) ? 80000 : 250000));

        std::vector<double> sp_runs(5), wf_runs(5, 0.0), ab_runs(5, 0.0);
        for (int tr = 0; tr < 5; ++tr) {
            auto s1 = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < ITERS; ++i) {
                if (transform_mode) sp_tvec(data.data(), count);
                else sp_bp8(in_u8.data(), data.data(), count, 1000);
                asm volatile("" ::: "memory");
            }
            sp_runs[tr] = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s1).count() / ITERS;

#ifdef HAS_WASMTIME
            if (has_wasm) {
                wasmtime_val_t args_t[2] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(count)}}};
                wasmtime_val_t args_b[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},{WASMTIME_I32,{static_cast<int32_t>(count)}},{WASMTIME_I32,{1000}}};
                auto call_w = [&]() {
                    if (transform_mode) wasmtime_func_call(ctx, wfn, args_t, 2, nullptr, 0, nullptr);
                    else wasmtime_func_call(ctx, wfn, args_b, 4, nullptr, 0, nullptr);
                };
                const uint32_t copy_out_off = transform_mode ? OFF_IN : OFF_OUT;

                auto s2 = std::chrono::high_resolution_clock::now();
                for (int i = 0; i < ITERS; ++i) {
                    if (in_bytes) std::memcpy(wmem + OFF_IN, transform_mode ? reinterpret_cast<const void*>(data.data()) : reinterpret_cast<const void*>(in_u8.data()), in_bytes);
                    call_w();
                    if (out_bytes) std::memcpy(data.data(), wmem + copy_out_off, out_bytes);
                    asm volatile("" ::: "memory");
                }
                wf_runs[tr] = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s2).count() / ITERS;

                auto s3 = std::chrono::high_resolution_clock::now();
                for (int i = 0; i < ITERS; ++i) {
                    if (in_bytes) std::memcpy(wmem + OFF_IN, transform_mode ? reinterpret_cast<const void*>(data.data()) : reinterpret_cast<const void*>(in_u8.data()), in_bytes);
                    call_w();
                    asm volatile("" ::: "memory");
                }
                ab_runs[tr] = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s3).count() / ITERS;
            }
#else
            (void)in_bytes; (void)out_bytes;
#endif
        }
        double sp = median_of_5(sp_runs);
        double wf = median_of_5(wf_runs);
        double ab = median_of_5(ab_runs);

        std::cout << std::left << std::setw(10) << count << std::fixed << std::setprecision(2)
                  << std::setw(16) << sp << std::setw(20) << wf << std::setw(20) << ab
                  << std::setprecision(3) << std::setw(16) << (count ? sp / count : sp)
                  << (count ? ab / count : ab) << "\n";
    }

#ifdef HAS_WASMTIME
    if (has_wasm) {
        const size_t M = 4096;
        const size_t IN_B = transform_mode ? (M * 4) : M;
        const size_t OUT_B = M * 4;
        const int BI = 20000;
        std::vector<uint8_t> in_u8(M, 5);
        std::vector<int32_t> data(M, 5);
        wasmtime_val_t a0_t[2] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{0}}};
        wasmtime_val_t aM_t[2] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(M)}}};
        wasmtime_val_t a0_b[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},{WASMTIME_I32,{0}},{WASMTIME_I32,{1000}}};
        wasmtime_val_t aM_b[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},{WASMTIME_I32,{static_cast<int32_t>(M)}},{WASMTIME_I32,{1000}}};
        auto tm_ns = [&](auto fn) {
            auto t0 = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < BI; ++i) { fn(); asm volatile("" ::: "memory"); }
            return std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - t0).count() / BI;
        };
        double ffi = tm_ns([&](){ if (transform_mode) wasmtime_func_call(ctx, wfn, a0_t, 2, nullptr, 0, nullptr); else wasmtime_func_call(ctx, wfn, a0_b, 4, nullptr, 0, nullptr); });
        double cin = tm_ns([&](){ std::memcpy(wmem + OFF_IN, transform_mode ? reinterpret_cast<const void*>(data.data()) : reinterpret_cast<const void*>(in_u8.data()), IN_B); });
        double exe = tm_ns([&](){ if (transform_mode) wasmtime_func_call(ctx, wfn, aM_t, 2, nullptr, 0, nullptr); else wasmtime_func_call(ctx, wfn, aM_b, 4, nullptr, 0, nullptr); });
        double cout_v = tm_ns([&](){ std::memcpy(data.data(), wmem + (transform_mode ? OFF_IN : OFF_OUT), OUT_B); });
        std::cout << "\n[Wasm-SIMD128 16KB Morsel Breakdown]: Empty-FFI=" << std::fixed << std::setprecision(1) << ffi
                  << " ns | Copy-In=" << cin << " ns | WasmSIMD-Exec=" << (exe - ffi)
                  << " ns | Copy-Out=" << cout_v << " ns\n";
        wasmtime_module_delete(mod);
        wasmtime_store_delete(store);
        wasm_engine_delete(engine);
    }
#endif
    return 0;
}
