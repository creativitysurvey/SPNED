#include <iostream>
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
        auto emit32 = [&](int32_t v) {
            uint32_t u = (uint32_t)v;
            emit8(u & 0xFF); emit8((u >> 8) & 0xFF); emit8((u >> 16) & 0xFF); emit8((u >> 24) & 0xFF);
        };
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
    std::cout << "=== Exp 3 (VLDBJ): Boundary Crossing, Batch Amortization & FFI Breakdown ===\n";
    std::vector<size_t> batch_tuples = {0, 1, 16, 64, 256, 1024, 4096, 16384, 65536};
    SpnedBatchJIT jit;
    auto spned_fn = jit.get();

    wasm_engine_t* engine = wasm_engine_new();
    wasmtime_store_t* store = wasmtime_store_new(engine, nullptr, nullptr);
    wasmtime_context_t* ctx = wasmtime_store_context(store);

    const char* wat =
        "(module"
        "  (memory (export \"mem\") 1000)"
        "  (func (export \"run\") (param $len i32)"
        "    (local $i i32) (local $ptr i32)"
        "    (loop $my_loop"
        "      (if (i32.lt_s (local.get $i) (local.get $len))"
        "        (then"
        "          (local.set $ptr (i32.mul (local.get $i) (i32.const 4)))"
        "          (i32.store (local.get $ptr) (i32.mul (i32.add (i32.load (local.get $ptr)) (i32.const 10)) (i32.const 2)))"
        "          (local.set $i (i32.add (local.get $i) (i32.const 1)))"
        "          (br $my_loop)"
        "        )))))";

    wasm_byte_vec_t wasm_bytes;
    wasmtime_wat2wasm(wat, strlen(wat), &wasm_bytes);
    wasmtime_module_t* module = nullptr;
    wasmtime_module_new(engine, (uint8_t*)wasm_bytes.data, wasm_bytes.size, &module);
    wasmtime_instance_t instance;
    wasmtime_instance_new(ctx, module, nullptr, 0, &instance, nullptr);

    wasmtime_extern_t run_extern, mem_extern;
    wasmtime_instance_export_get(ctx, &instance, "run", 3, &run_extern);
    wasmtime_instance_export_get(ctx, &instance, "mem", 3, &mem_extern);

    const wasmtime_func_t* wasm_func = &run_extern.of.func;
    uint8_t* wasm_memory = wasmtime_memory_data(ctx, &mem_extern.of.memory);

    {
        std::vector<int> warm(64, 5);
        wasmtime_val_t wa[1], wr[1];
        wa[0].kind = WASMTIME_I32; wa[0].of.i32 = 0;
        for (int i = 0; i < 200000; ++i) {
            spned_fn(warm.data(), 0);
            spned_fn(warm.data(), 1);
            wasmtime_func_call(ctx, wasm_func, wa, 1, wr, 0, nullptr);
            asm volatile("" ::: "memory");
        }
    }

    std::cout << std::left << std::setw(10) << "Tuples"
              << std::setw(12) << "Bytes"
              << std::setw(16) << "SPNED(ns)"
              << std::setw(18) << "Wasm-Full(ns)"
              << std::setw(18) << "Wasm-NoCpOut(ns)"
              << std::setw(16) << "SPNED(ns/t)"
              << "Wasm-Full(ns/t)\n";
    std::cout << "--------------------------------------------------------------------------------------------------------\n";

    for (size_t count : batch_tuples) {
        size_t bytes = count * 4;
        std::vector<int> data(count == 0 ? 1 : count, 5);
        int ITERS = 300000;
        if (count >= 256) ITERS = 80000;
        if (count >= 4096) ITERS = 20000;
        if (count >= 16384) ITERS = 5000;

        wasmtime_val_t args[1], results[1];
        args[0].kind = WASMTIME_I32; args[0].of.i32 = (int32_t)count;

        for (int i = 0; i < 1000; ++i) {
            spned_fn(data.data(), count);
            wasmtime_func_call(ctx, wasm_func, args, 1, results, 0, nullptr);
        }

        auto s1 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) {
            spned_fn(data.data(), count);
            asm volatile("" : : "r"(data.data()) : "memory");
        }
        double spned_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s1).count() / ITERS;

        auto s2 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) {
            if (bytes > 0) std::memcpy(wasm_memory, data.data(), bytes);
            wasmtime_func_call(ctx, wasm_func, args, 1, results, 0, nullptr);
            if (bytes > 0) std::memcpy(data.data(), wasm_memory, bytes);
            asm volatile("" ::: "memory");
        }
        double wasm_full_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s2).count() / ITERS;

        auto s3 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) {
            if (bytes > 0) std::memcpy(wasm_memory, data.data(), bytes);
            wasmtime_func_call(ctx, wasm_func, args, 1, results, 0, nullptr);
            asm volatile("" ::: "memory");
        }
        double wasm_nocpout_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - s3).count() / ITERS;

        double sp_t = (count == 0) ? spned_ns : (spned_ns / count);
        double wf_t = (count == 0) ? wasm_full_ns : (wasm_full_ns / count);

        std::cout << std::left << std::setw(10) << count
                  << std::setw(12) << bytes
                  << std::fixed << std::setprecision(2)
                  << std::setw(16) << spned_ns
                  << std::setw(18) << wasm_full_ns
                  << std::setw(18) << wasm_nocpout_ns
                  << std::setprecision(3)
                  << std::setw(16) << sp_t
                  << wf_t << "\n";
    }
    std::cout << "--------------------------------------------------------------------------------------------------------\n";

    {
        const size_t M = 4096, B = M * 4;
        const int ITERS = 20000;
        std::vector<int> data(M, 5);
        wasmtime_val_t args[1], results[1], a0[1];
        args[0].kind = WASMTIME_I32; args[0].of.i32 = (int32_t)M;
        a0[0].kind = WASMTIME_I32;   a0[0].of.i32 = 0;

        auto t_ffi = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) { wasmtime_func_call(ctx, wasm_func, a0, 1, results, 0, nullptr); asm volatile("" ::: "memory"); }
        double ffi_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - t_ffi).count() / ITERS;

        auto t_cpin = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) { std::memcpy(wasm_memory, data.data(), B); asm volatile("" ::: "memory"); }
        double cpin_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - t_cpin).count() / ITERS;

        auto t_exec = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) { wasmtime_func_call(ctx, wasm_func, args, 1, results, 0, nullptr); asm volatile("" ::: "memory"); }
        double exec_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - t_exec).count() / ITERS;

        auto t_cpout = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) { std::memcpy(data.data(), wasm_memory, B); asm volatile("" ::: "memory"); }
        double cpout_ns = std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - t_cpout).count() / ITERS;

        std::cout << "\n[Wasmtime 16KB Morsel Breakdown]: Empty-FFI=" << std::fixed << std::setprecision(1) << ffi_ns
                  << " ns | Copy-In=" << cpin_ns << " ns | Wasm-Exec=" << (exec_ns - ffi_ns)
                  << " ns | Copy-Out=" << cpout_ns << " ns\n";
    }

    wasm_byte_vec_delete(&wasm_bytes);
    wasmtime_module_delete(module);
    wasmtime_store_delete(store);
    wasm_engine_delete(engine);
    return 0;
}
