#include <iostream>
#include <fstream>
#include <chrono>
#include <vector>
#include <cstring>
#include <iomanip>
#include <sys/mman.h>
#include <wasm.h>
#include <wasmtime.h>

class SpnedBatchJIT {
    uint8_t* code;
public:
    SpnedBatchJIT() {
        std::vector<uint8_t> b;
        auto emit8 = [&](uint8_t v) { b.push_back(v); };
        auto emit32 = [&](int32_t v) { uint32_t u=(uint32_t)v; emit8(u&255); emit8((u>>8)&255); emit8((u>>16)&255); emit8((u>>24)&255); };
        emit8(0x48); emit8(0x85); emit8(0xF6);
        emit8(0x74); size_t p_zero = b.size(); emit8(0x00);
        emit8(0x48); emit8(0x31); emit8(0xC9);
        emit8(0x48); emit8(0x89); emit8(0xF2);
        emit8(0x48); emit8(0x83); emit8(0xE2); emit8(0xF8);
        emit8(0xB8); emit32(10);
        emit8(0xC5); emit8(0xF9); emit8(0x6E); emit8(0xD0);
        emit8(0xC4); emit8(0xE2); emit8(0x7D); emit8(0x58); emit8(0xD2);
        size_t vec_loop = b.size();
        emit8(0x48); emit8(0x39); emit8(0xD1);
        emit8(0x73); size_t p_tail = b.size(); emit8(0x00);
        emit8(0xC5); emit8(0xFE); emit8(0x6F); emit8(0x04); emit8(0x8F);
        emit8(0xC5); emit8(0xFD); emit8(0xFE); emit8(0xC2);
        emit8(0xC5); emit8(0xFD); emit8(0x72); emit8(0xF0); emit8(0x01);
        emit8(0xC5); emit8(0xFE); emit8(0x7F); emit8(0x04); emit8(0x8F);
        emit8(0x48); emit8(0x83); emit8(0xC1); emit8(0x08);
        emit8(0xEB); emit8((uint8_t)(vec_loop - (b.size() + 1)));
        b[p_tail] = (uint8_t)(b.size() - (p_tail + 1));
        size_t tail_loop = b.size();
        emit8(0x48); emit8(0x39); emit8(0xF1);
        emit8(0x73); size_t p_done = b.size(); emit8(0x00);
        emit8(0x8B); emit8(0x04); emit8(0x8F);
        emit8(0x83); emit8(0xC0); emit8(0x0A);
        emit8(0xD1); emit8(0xE0);
        emit8(0x89); emit8(0x04); emit8(0x8F);
        emit8(0x48); emit8(0xFF); emit8(0xC1);
        emit8(0xEB); emit8((uint8_t)(tail_loop - (b.size() + 1)));
        b[p_done] = (uint8_t)(b.size() - (p_done + 1));
        emit8(0xC5); emit8(0xF8); emit8(0x77);
        b[p_zero] = (uint8_t)(b.size() - (p_zero + 1));
        emit8(0xC3);
        code = (uint8_t*)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        std::memcpy(code, b.data(), b.size());
        mprotect(code, 4096, PROT_READ | PROT_EXEC);
    }
    ~SpnedBatchJIT() { munmap(code, 4096); }
    typedef void (*Fn)(int*, size_t);
    Fn get() const { return (Fn)code; }
};

int main() {
    std::cout << "=== Exp 3 (Unified Wasm-SIMD128): Boundary Crossing & 16KB Morsel Breakdown ===\n";
    std::ifstream f("wasm_round23_simd128.wasm", std::ios::binary | std::ios::ate);
    size_t sz = (size_t)f.tellg(); f.seekg(0);
    std::vector<uint8_t> bytes(sz); f.read((char*)bytes.data(), (std::streamsize)sz);

    SpnedBatchJIT jit;
    auto spned_fn = jit.get();
    wasm_engine_t* engine = wasm_engine_new();

    // Also measure real Wasmtime cold-start compilation latency (wasmtime_module_new)
    {
        auto c0 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < 20; ++i) {
            wasmtime_module_t* tm = nullptr;
            wasmtime_module_new(engine, bytes.data(), bytes.size(), &tm);
            wasmtime_module_delete(tm);
        }
        double w_cold_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - c0).count() / 20.0;
        std::cout << "[+] Wasmtime-SIMD128 Cold-Start Compile (wasmtime_module_new): "
                  << std::fixed << std::setprecision(1) << w_cold_us << " us\n\n";
    }

    wasmtime_store_t* store = wasmtime_store_new(engine, nullptr, nullptr);
    wasmtime_context_t* ctx = wasmtime_store_context(store);
    wasmtime_module_t* mod = nullptr;
    wasmtime_module_new(engine, bytes.data(), bytes.size(), &mod);
    wasmtime_instance_t inst;
    wasmtime_instance_new(ctx, mod, nullptr, 0, &inst, nullptr);
    wasmtime_extern_t fn_ext, mem_ext;
    wasmtime_instance_export_get(ctx, &inst, "transform_vec", 13, &fn_ext);
    wasmtime_instance_export_get(ctx, &inst, "memory", 6, &mem_ext);
    const wasmtime_func_t* wfn = &fn_ext.of.func;
    uint8_t* wmem = wasmtime_memory_data(ctx, &mem_ext.of.memory);
    const uint32_t OFF = 1u << 20;

    {
        std::vector<int> warm(64, 5);
        wasmtime_val_t wa[2] = {{WASMTIME_I32,{(int32_t)OFF}},{WASMTIME_I32,{0}}};
        for (int i = 0; i < 200000; ++i) {
            spned_fn(warm.data(), 0); spned_fn(warm.data(), 1);
            wasmtime_func_call(ctx, wfn, wa, 2, nullptr, 0, nullptr);
        }
    }

    std::cout << std::left << std::setw(10) << "Tuples" << std::setw(16) << "SPNED(ns)"
              << std::setw(20) << "WasmSIMD-Full(ns)" << std::setw(20) << "AnyBlox-View(ns)"
              << std::setw(16) << "SPNED(ns/t)" << "AnyBlox(ns/t)\n";
    std::cout << "---------------------------------------------------------------------------------------------------\n";

    std::vector<size_t> bs = {0, 1, 16, 64, 256, 1024, 4096, 16384, 65536};
    for (size_t count : bs) {
        size_t nbytes = count * 4;
        std::vector<int> data(count == 0 ? 1 : count, 5);
        int ITERS = (count >= 16384) ? 5000 : ((count >= 4096) ? 20000 : ((count >= 256) ? 80000 : 300000));
        wasmtime_val_t args[2] = {{WASMTIME_I32,{(int32_t)OFF}},{WASMTIME_I32,{(int32_t)count}}};

        auto s1 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) { spned_fn(data.data(), count); asm volatile("" ::: "memory"); }
        double sp = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s1).count() / ITERS;

        auto s2 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) {
            if (nbytes) std::memcpy(wmem + OFF, data.data(), nbytes);
            wasmtime_func_call(ctx, wfn, args, 2, nullptr, 0, nullptr);
            if (nbytes) std::memcpy(data.data(), wmem + OFF, nbytes);
            asm volatile("" ::: "memory");
        }
        double wf = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s2).count() / ITERS;

        auto s3 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) {
            if (nbytes) std::memcpy(wmem + OFF, data.data(), nbytes);
            wasmtime_func_call(ctx, wfn, args, 2, nullptr, 0, nullptr);
            asm volatile("" ::: "memory");
        }
        double ab = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s3).count() / ITERS;

        std::cout << std::left << std::setw(10) << count << std::fixed << std::setprecision(2)
                  << std::setw(16) << sp << std::setw(20) << wf << std::setw(20) << ab
                  << std::setprecision(3) << std::setw(16) << (count ? sp/count : sp)
                  << (count ? ab/count : ab) << "\n";
    }

    const size_t M = 4096, B = M * 4;
    const int BI = 20000;
    std::vector<int> data(M, 5);
    wasmtime_val_t a0[2] = {{WASMTIME_I32,{(int32_t)OFF}},{WASMTIME_I32,{0}}};
    wasmtime_val_t aM[2] = {{WASMTIME_I32,{(int32_t)OFF}},{WASMTIME_I32,{(int32_t)M}}};
    auto tm_ns = [&](auto fn) {
        auto t0 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < BI; ++i) { fn(); asm volatile("" ::: "memory"); }
        return std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - t0).count() / BI;
    };
    double ffi = tm_ns([&](){ wasmtime_func_call(ctx, wfn, a0, 2, nullptr, 0, nullptr); });
    double cin = tm_ns([&](){ std::memcpy(wmem + OFF, data.data(), B); });
    double exe = tm_ns([&](){ wasmtime_func_call(ctx, wfn, aM, 2, nullptr, 0, nullptr); });
    double cout_v = tm_ns([&](){ std::memcpy(data.data(), wmem + OFF, B); });
    std::cout << "\n[Wasm-SIMD128 16KB Morsel Breakdown]: Empty-FFI=" << std::fixed << std::setprecision(1) << ffi
              << " ns | Copy-In=" << cin << " ns | WasmSIMD-Exec=" << (exe - ffi)
              << " ns | Copy-Out=" << cout_v << " ns\n";

    wasmtime_module_delete(mod); wasmtime_store_delete(store); wasm_engine_delete(engine);
    return 0;
}
