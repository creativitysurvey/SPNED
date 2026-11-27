#include <iostream>
#include <vector>
#include <thread>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <numeric>
#include <cmath>
#include <sys/mman.h>
#include <pthread.h>
#include <wasm.h>
#include <wasmtime.h>

class RealAVX2JitEngine {
    uint8_t* code;
public:
    RealAVX2JitEngine() {
        std::vector<uint8_t> buf;
        auto emit8 = [&](uint8_t b) { buf.push_back(b); };
        auto emit32 = [&](int32_t v) {
            uint32_t u = (uint32_t)v;
            emit8(u & 0xFF); emit8((u >> 8) & 0xFF); emit8((u >> 16) & 0xFF); emit8((u >> 24) & 0xFF);
        };
        emit8(0x48); emit8(0x31); emit8(0xC9);
        emit8(0x48); emit8(0x89); emit8(0xF2);
        emit8(0x48); emit8(0x83); emit8(0xE2); emit8(0xF8);
        emit8(0xB8); emit32(10);
        emit8(0xC5); emit8(0xF9); emit8(0x6E); emit8(0xD0);
        emit8(0xC4); emit8(0xE2); emit8(0x7D); emit8(0x58); emit8(0xD2);

        size_t vec_loop = buf.size();
        emit8(0x48); emit8(0x39); emit8(0xD1);
        emit8(0x73); size_t p_tail = buf.size(); emit8(0x00);
        emit8(0xC5); emit8(0xFE); emit8(0x6F); emit8(0x04); emit8(0x8F);
        emit8(0xC5); emit8(0xFD); emit8(0xFE); emit8(0xC2);
        emit8(0xC5); emit8(0xFD); emit8(0x72); emit8(0xF0); emit8(0x01);
        emit8(0xC5); emit8(0xFE); emit8(0x7F); emit8(0x04); emit8(0x8F);
        emit8(0x48); emit8(0x83); emit8(0xC1); emit8(0x08);
        emit8(0xEB); emit8((uint8_t)(vec_loop - (buf.size() + 1)));

        buf[p_tail] = (uint8_t)(buf.size() - (p_tail + 1));
        size_t tail_loop = buf.size();
        emit8(0x48); emit8(0x39); emit8(0xF1);
        emit8(0x73); size_t p_done = buf.size(); emit8(0x00);
        emit8(0x8B); emit8(0x04); emit8(0x8F);
        emit8(0x83); emit8(0xC0); emit8(0x0A);
        emit8(0xD1); emit8(0xE0);
        emit8(0x89); emit8(0x04); emit8(0x8F);
        emit8(0x48); emit8(0xFF); emit8(0xC1);
        emit8(0xEB); emit8((uint8_t)(tail_loop - (buf.size() + 1)));

        buf[p_done] = (uint8_t)(buf.size() - (p_done + 1));
        emit8(0xC5); emit8(0xF8); emit8(0x77);
        emit8(0xC3);

        code = (uint8_t*)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        std::memcpy(code, buf.data(), buf.size());
        mprotect(code, 4096, PROT_READ | PROT_EXEC);
    }
    ~RealAVX2JitEngine() { munmap(code, 4096); }
    typedef void (*DecodeFunc)(int*, size_t);
    DecodeFunc get_func() const { return (DecodeFunc)code; }
};

static void pin_thread(int id) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    unsigned int hw = std::thread::hardware_concurrency();
    CPU_SET(id % (hw ? hw : 64), &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
}

struct WasmThreadState {
    wasmtime_store_t* store;
    wasmtime_context_t* ctx;
    wasmtime_instance_t instance;
    wasmtime_func_t func;
    uint8_t* memory;
    int* host_chunk;
    size_t size;
};

int main() {
    std::cout << "=== Exp 4: True Parallel NUMA First-Touch Scalability (100M Tuples = 400MB Array / 800MB R+W) ===\n";
    const size_t TUPLE_COUNT = 100000000ULL;
    const size_t TOTAL_BYTES = TUPLE_COUNT * sizeof(int);
    const int TRIALS = 5;
    RealAVX2JitEngine jit;

    wasm_engine_t* engine = wasm_engine_new();
    const char* wat = "(module (memory (export \"mem\") 6400) (func (export \"run\") (param $len i32) (local $i i32) (local $ptr i32) (loop $my_loop (if (i32.lt_s (local.get $i) (local.get $len)) (then (local.set $ptr (i32.mul (local.get $i) (i32.const 4))) (i32.store (local.get $ptr) (i32.mul (i32.add (i32.load (local.get $ptr)) (i32.const 10)) (i32.const 2))) (local.set $i (i32.add (local.get $i) (i32.const 1))) (br $my_loop))))))";
    wasm_byte_vec_t wasm_bytes;
    wasmtime_wat2wasm(wat, strlen(wat), &wasm_bytes);
    wasmtime_module_t* module = nullptr;
    wasmtime_module_new(engine, (uint8_t*)wasm_bytes.data, wasm_bytes.size, &module);

    std::vector<int> thread_counts = {1, 4, 8, 16, 32, 64};
    std::cout << "--------------------------------------------------------------------------------------------------------\n";
    std::cout << std::left << std::setw(9) << "Threads"
              << std::setw(44) << "SPNED-AVX2 (MT/s | Ingest GB/s | DRAM R+W GB/s)"
              << "Wasmtime SFI (MT/s | Ingest GB/s)\n";
    std::cout << "--------------------------------------------------------------------------------------------------------\n";

    for (int nt : thread_counts) {
        size_t chunk = TUPLE_COUNT / nt;
        int* raw = (int*)mmap(nullptr, TOTAL_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

        {
            std::vector<std::thread> init_workers;
            for (int i = 0; i < nt; ++i) {
                size_t off = i * chunk;
                size_t len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                init_workers.emplace_back([=]() {
                    pin_thread(i);
                    int* p = raw + off;
                    for (size_t k = 0; k < len; ++k) p[k] = 5;
                });
            }
            for (auto& t : init_workers) t.join();
        }

        std::vector<double> sp_mts, wa_mts;
        for (int r = 0; r < TRIALS; ++r) {
            std::vector<std::thread> workers;
            auto s = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < nt; ++i) {
                size_t off = i * chunk;
                size_t len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                workers.emplace_back([=, &jit]() {
                    pin_thread(i);
                    jit.get_func()(raw + off, len);
                });
            }
            for (auto& t : workers) t.join();
            double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
            sp_mts.push_back(TUPLE_COUNT / ms / 1000.0);
        }

        std::vector<WasmThreadState> wstates(nt);
        for (int i = 0; i < nt; ++i) {
            size_t off = i * chunk;
            size_t len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
            wstates[i].store = wasmtime_store_new(engine, nullptr, nullptr);
            wstates[i].ctx = wasmtime_store_context(wstates[i].store);
            wasmtime_instance_new(wstates[i].ctx, module, nullptr, 0, &wstates[i].instance, nullptr);
            wasmtime_extern_t run_ext, mem_ext;
            wasmtime_instance_export_get(wstates[i].ctx, &wstates[i].instance, "run", 3, &run_ext);
            wasmtime_instance_export_get(wstates[i].ctx, &wstates[i].instance, "mem", 3, &mem_ext);
            wstates[i].func = run_ext.of.func;
            wstates[i].memory = wasmtime_memory_data(wstates[i].ctx, &mem_ext.of.memory);
            wstates[i].host_chunk = raw + off;
            wstates[i].size = len;
        }

        for (int r = 0; r < TRIALS; ++r) {
            std::vector<std::thread> workers;
            auto s = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < nt; ++i) {
                workers.emplace_back([=, &wstates]() {
                    pin_thread(i);
                    WasmThreadState* st = &wstates[i];
                    std::memcpy(st->memory, st->host_chunk, st->size * 4);
                    wasmtime_val_t args[1], results[1];
                    args[0].kind = WASMTIME_I32; args[0].of.i32 = (int32_t)st->size;
                    wasmtime_func_call(st->ctx, &st->func, args, 1, results, 0, nullptr);
                    std::memcpy(st->host_chunk, st->memory, st->size * 4);
                });
            }
            for (auto& t : workers) t.join();
            double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
            wa_mts.push_back(TUPLE_COUNT / ms / 1000.0);
        }

        for (int i = 0; i < nt; ++i) wasmtime_store_delete(wstates[i].store);
        munmap(raw, TOTAL_BYTES);

        double sp_m = std::accumulate(sp_mts.begin(), sp_mts.end(), 0.0) / TRIALS;
        double wa_m = std::accumulate(wa_mts.begin(), wa_mts.end(), 0.0) / TRIALS;
        double sp_ing_gb = sp_m * 4.0 / 1000.0;
        double sp_rw_gb  = sp_m * 8.0 / 1000.0;
        double wa_ing_gb = wa_m * 4.0 / 1000.0;

        char sp_buf[80], wa_buf[80];
        snprintf(sp_buf, sizeof(sp_buf), "%7.1f MT/s | %5.2f GB/s | %6.2f GB/s", sp_m, sp_ing_gb, sp_rw_gb);
        snprintf(wa_buf, sizeof(wa_buf), "%7.1f MT/s | %5.2f GB/s", wa_m, wa_ing_gb);
        std::cout << std::left << std::setw(9) << nt << std::setw(44) << sp_buf << wa_buf << "\n";
    }
    std::cout << "--------------------------------------------------------------------------------------------------------\n";

    wasm_byte_vec_delete(&wasm_bytes);
    wasmtime_module_delete(module);
    wasm_engine_delete(engine);
    return 0;
}
