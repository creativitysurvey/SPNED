#include <iostream>
#include <fstream>
#include <vector>
#include <thread>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <numeric>
#include <sys/mman.h>
#include <pthread.h>
#include <wasm.h>
#include <wasmtime.h>

class RealAVX2JitEngine {
    uint8_t* code;
public:
    RealAVX2JitEngine() {
        std::vector<uint8_t> buf;
        auto e8 = [&](uint8_t b){ buf.push_back(b); };
        auto e32 = [&](int32_t v){ uint32_t u=(uint32_t)v; e8(u&255); e8((u>>8)&255); e8((u>>16)&255); e8((u>>24)&255); };
        e8(0x48); e8(0x31); e8(0xC9); e8(0x48); e8(0x89); e8(0xF2); e8(0x48); e8(0x83); e8(0xE2); e8(0xF8);
        e8(0xB8); e32(10); e8(0xC5); e8(0xF9); e8(0x6E); e8(0xD0); e8(0xC4); e8(0xE2); e8(0x7D); e8(0x58); e8(0xD2);
        size_t vl = buf.size();
        e8(0x48); e8(0x39); e8(0xD1); e8(0x73); size_t pt = buf.size(); e8(0x00);
        e8(0xC5); e8(0xFE); e8(0x6F); e8(0x04); e8(0x8F); e8(0xC5); e8(0xFD); e8(0xFE); e8(0xC2);
        e8(0xC5); e8(0xFD); e8(0x72); e8(0xF0); e8(0x01); e8(0xC5); e8(0xFE); e8(0x7F); e8(0x04); e8(0x8F);
        e8(0x48); e8(0x83); e8(0xC1); e8(0x08); e8(0xEB); e8((uint8_t)(vl - (buf.size() + 1)));
        buf[pt] = (uint8_t)(buf.size() - (pt + 1));
        size_t tl = buf.size();
        e8(0x48); e8(0x39); e8(0xF1); e8(0x73); size_t pd = buf.size(); e8(0x00);
        e8(0x8B); e8(0x04); e8(0x8F); e8(0x83); e8(0xC0); e8(0x0A); e8(0xD1); e8(0xE0);
        e8(0x89); e8(0x04); e8(0x8F); e8(0x48); e8(0xFF); e8(0xC1); e8(0xEB); e8((uint8_t)(tl - (buf.size() + 1)));
        buf[pd] = (uint8_t)(buf.size() - (pd + 1));
        e8(0xC5); e8(0xF8); e8(0x77); e8(0xC3);
        code = (uint8_t*)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        std::memcpy(code, buf.data(), buf.size());
        mprotect(code, 4096, PROT_READ | PROT_EXEC);
    }
    ~RealAVX2JitEngine() { munmap(code, 4096); }
    typedef void (*DecodeFunc)(int*, size_t);
    DecodeFunc get_func() const { return (DecodeFunc)code; }
};

__attribute__((noinline)) static void native_fn(int* __restrict arr, size_t n) {
    for (size_t i = 0; i < n; ++i) arr[i] = (arr[i] + 10) * 2;
}
static void pin_thread(int id) {
    cpu_set_t cs; CPU_ZERO(&cs);
    unsigned int hw = std::thread::hardware_concurrency();
    CPU_SET(id % (hw ? hw : 64), &cs);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
}
struct WState {
    wasmtime_store_t* store; wasmtime_context_t* ctx; wasmtime_instance_t inst;
    wasmtime_func_t fn; uint8_t* mem; int* host_chunk; size_t size;
};

int main() {
    std::cout << "=== Exp 4 (Unified Wasm-SIMD128 + AnyBlox View): Dual-Socket NUMA Scaling (100M Tuples / 400MB) ===\n";
    std::ifstream f("wasm_round23_simd128.wasm", std::ios::binary | std::ios::ate);
    size_t sz = (size_t)f.tellg(); f.seekg(0);
    std::vector<uint8_t> bytes(sz); f.read((char*)bytes.data(), (std::streamsize)sz);

    const size_t TUPLE_COUNT = 100000000ULL, TOTAL_BYTES = TUPLE_COUNT * 4;
    const int TRIALS = 5;
    const uint32_t OFF = 1u << 20;
    RealAVX2JitEngine jit;
    wasm_engine_t* engine = wasm_engine_new();
    wasmtime_module_t* mod = nullptr;
    wasmtime_module_new(engine, bytes.data(), bytes.size(), &mod);

    std::cout << std::left << std::setw(8) << "Thrds" << std::setw(14) << "STREAM(GB/s)"
              << std::setw(18) << "Native(R+W GB/s)" << std::setw(18) << "SPNED(R+W GB/s)"
              << std::setw(22) << "AnyBlox-SIMD(MT/s)" << "WasmSIMD-Full(MT/s)\n";
    std::cout << "-----------------------------------------------------------------------------------------------------\n";

    for (int nt : {1, 4, 8, 16, 20, 32, 40, 64}) {
        size_t chunk = TUPLE_COUNT / nt;
        int* raw = (int*)mmap(nullptr, TOTAL_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        int* dst = (int*)mmap(nullptr, TOTAL_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        {
            std::vector<std::thread> ws;
            for (int i = 0; i < nt; ++i) {
                size_t off = i * chunk, len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                ws.emplace_back([=](){ pin_thread(i); for (size_t k = 0; k < len; ++k) { raw[off+k] = 5; dst[off+k] = 0; } });
            }
            for (auto& t : ws) t.join();
        }
        auto run_par = [&](auto fn) {
            double s = 0.0;
            for (int r = 0; r < TRIALS; ++r) {
                std::vector<std::thread> ws;
                auto t0 = std::chrono::high_resolution_clock::now();
                for (int i = 0; i < nt; ++i) {
                    size_t off = i * chunk, len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                    ws.emplace_back([=](){ pin_thread(i); fn(i, off, len); });
                }
                for (auto& t : ws) t.join();
                s += std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
            }
            return s / TRIALS;
        };
        double st_ms  = run_par([&](int, size_t off, size_t len){ std::memcpy(dst+off, raw+off, len*4); });
        double nat_ms = run_par([&](int, size_t off, size_t len){ native_fn(raw+off, len); });
        double sp_ms  = run_par([&](int, size_t off, size_t len){ jit.get_func()(raw+off, len); });

        // Note: each Wasm instance has 128MB linear mem, so at nt=1 (400MB chunk) we process in 16M-tuple (64MB) slices!
        std::vector<WState> wst(nt);
        {
            std::vector<std::thread> iw;
            for (int i = 0; i < nt; ++i) {
                size_t off = i * chunk, len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                iw.emplace_back([=, &wst](){
                    pin_thread(i);
                    wst[i].store = wasmtime_store_new(engine, nullptr, nullptr);
                    wst[i].ctx = wasmtime_store_context(wst[i].store);
                    wasmtime_instance_new(wst[i].ctx, mod, nullptr, 0, &wst[i].inst, nullptr);
                    wasmtime_extern_t fe, me;
                    wasmtime_instance_export_get(wst[i].ctx, &wst[i].inst, "transform_vec", 13, &fe);
                    wasmtime_instance_export_get(wst[i].ctx, &wst[i].inst, "memory", 6, &me);
                    wst[i].fn = fe.of.func;
                    wst[i].mem = wasmtime_memory_data(wst[i].ctx, &me.of.memory);
                    wst[i].host_chunk = raw + off;
                    wst[i].size = len;
                    size_t touch = std::min(len, (size_t)(16ULL << 20));
                    std::memset(wst[i].mem + OFF, 0, touch * 4);
                });
            }
            for (auto& t : iw) t.join();
        }
        auto run_wasm_par = [&](bool copy_out) {
            return run_par([&, copy_out](int i, size_t, size_t) {
                WState* st = &wst[i];
                const size_t SLICE = 16ULL << 20;
                for (size_t p = 0; p < st->size; p += SLICE) {
                    size_t n = std::min(SLICE, st->size - p);
                    std::memcpy(st->mem + OFF, st->host_chunk + p, n * 4);
                    wasmtime_val_t args[2] = {{WASMTIME_I32,{(int32_t)OFF}},{WASMTIME_I32,{(int32_t)n}}};
                    wasmtime_func_call(st->ctx, &st->fn, args, 2, nullptr, 0, nullptr);
                    if (copy_out) std::memcpy(st->host_chunk + p, st->mem + OFF, n * 4);
                }
            });
        };
        double ab_ms = run_wasm_par(false);
        double wf_ms = run_wasm_par(true);

        for (int i = 0; i < nt; ++i) wasmtime_store_delete(wst[i].store);
        munmap(raw, TOTAL_BYTES); munmap(dst, TOTAL_BYTES);

        std::cout << std::left << std::setw(8) << nt << std::fixed << std::setprecision(2)
                  << std::setw(14) << ((2.0 * TOTAL_BYTES) / (st_ms * 1e6))
                  << std::setw(18) << ((2.0 * TOTAL_BYTES) / (nat_ms * 1e6))
                  << std::setw(18) << ((2.0 * TOTAL_BYTES) / (sp_ms * 1e6))
                  << std::setprecision(1)
                  << std::setw(22) << (TUPLE_COUNT / ab_ms / 1000.0)
                  << (TUPLE_COUNT / wf_ms / 1000.0) << "\n";
    }
    wasmtime_module_delete(mod); wasm_engine_delete(engine);
    return 0;
}
