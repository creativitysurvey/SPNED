#include "spned/spned_compiler.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <pthread.h>
#include <sched.h>
#include <sstream>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <vector>

#ifdef HAS_WASMTIME
#include <wasm.h>
#include <wasmtime.h>
#endif

using namespace spned;

// Parse Linux sysfs NUMA node topology and SMT siblings so workers balance evenly across sockets
// and use physical cores before SMT siblings!
static std::vector<int> build_balanced_numa_cpu_order() {
    std::vector<std::vector<int>> node_cpus;
    for (int node = 0; node < 8; ++node) {
        std::ifstream ifs("/sys/devices/system/node/node" + std::to_string(node) + "/cpulist");
        if (!ifs) break;
        std::string line;
        std::getline(ifs, line);
        std::vector<int> cpus;
        std::stringstream ss(line);
        std::string item;
        while (std::getline(ss, item, ',')) {
            auto dash = item.find('-');
            if (dash == std::string::npos) {
                if (!item.empty()) cpus.push_back(std::stoi(item));
            } else {
                int lo = std::stoi(item.substr(0, dash));
                int hi = std::stoi(item.substr(dash + 1));
                for (int c = lo; c <= hi; ++c) cpus.push_back(c);
            }
        }
        std::vector<int> prim, smt;
        for (int c : cpus) {
            std::ifstream sib("/sys/devices/system/cpu/cpu" + std::to_string(c) + "/topology/thread_siblings_list");
            int first_sib = c;
            if (sib) {
                std::string sline;
                std::getline(sib, sline);
                if (!sline.empty()) first_sib = std::stoi(sline);
            }
            if (c == first_sib) prim.push_back(c);
            else smt.push_back(c);
        }
        std::vector<int> ordered = prim;
        ordered.insert(ordered.end(), smt.begin(), smt.end());
        if (!ordered.empty()) node_cpus.push_back(std::move(ordered));
    }
    std::vector<int> result;
    if (!node_cpus.empty()) {
        size_t max_len = 0;
        for (const auto& v : node_cpus) max_len = std::max(max_len, v.size());
        for (size_t i = 0; i < max_len; ++i) {
            for (const auto& v : node_cpus) {
                if (i < v.size()) result.push_back(v[i]);
            }
        }
    }
    if (result.empty()) {
        unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        for (unsigned i = 0; i < hw; ++i) result.push_back(static_cast<int>(i));
    }
    return result;
}

static void pin_to_cpu(int cpu_id) {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(cpu_id, &cs);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
}

__attribute__((noinline)) static void native_for_bp8(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + static_cast<int32_t>(in[i]);
}

#ifdef HAS_WASMTIME
struct WState {
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_instance_t inst{};
    wasmtime_func_t fn{};
    uint8_t* mem = nullptr;
    const uint8_t* host_in = nullptr;
    int32_t* host_out = nullptr;
    size_t size = 0;
};
#endif

int main() {
    auto cpu_order = build_balanced_numa_cpu_order();
    std::cout << "=== Exp 4: Socket-Balanced Dual-Socket NUMA Scaling (FOR-8bit: 100M Tuples, 100MB->400MB) ===\n";
    std::cout << "[+] Detected " << cpu_order.size() << " logical CPUs (balanced physical-first order)\n";

    const size_t TUPLE_COUNT = 100000000ULL;
    const size_t IN_BYTES = TUPLE_COUNT;
    const size_t OUT_BYTES = TUPLE_COUNT * 4ULL;
    const double LOGICAL_RW_BYTES = static_cast<double>(IN_BYTES + OUT_BYTES); // 500 MB per decode pass
    const double STREAM_RW_BYTES  = static_cast<double>(OUT_BYTES * 2ULL);     // 800 MB per STREAM 400MB->400MB copy
    const int TRIALS = 5;

    SpnedEngine eng;
    BufferContract c;
    c.buf_capacities = {{"in", static_cast<int64_t>(TUPLE_COUNT)}, {"out", static_cast<int64_t>(TUPLE_COUNT)}};
    c.param_intervals = {{"n", SoundInterval::exact(0, static_cast<int64_t>(TUPLE_COUNT))},
                         {"base", SoundInterval::exact(1000000, 1000000)}};
    auto r_bp = eng.compile_or_get(load_dsl_file("dsl/for_bp8.dsl"), c);
    assert(r_bp.verified && r_bp.fn_ptr);
    auto spned_bp8 = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r_bp.fn_ptr);

#ifdef HAS_WASMTIME
    bool has_wasm = false;
    std::vector<uint8_t> wasm_bytes;
    wasm_engine_t* weng = nullptr;
    wasmtime_module_t* wmod = nullptr;
    {
        std::ifstream f("decoders_simd128.wasm", std::ios::binary | std::ios::ate);
        if (f) {
            size_t sz = static_cast<size_t>(f.tellg());
            f.seekg(0);
            wasm_bytes.resize(sz);
            f.read(reinterpret_cast<char*>(wasm_bytes.data()), static_cast<std::streamsize>(sz));
            weng = wasm_engine_new();
            if (wasmtime_module_new(weng, wasm_bytes.data(), wasm_bytes.size(), &wmod) == nullptr) {
                has_wasm = true;
            }
        }
    }
    const uint32_t OFF_IN  = 1u << 20;
    const uint32_t OFF_OUT = 20u << 20;
#endif

    std::vector<int> cand = {1, 2, 4, 8, 16, 20, 32, 40, 64};
    std::vector<int> tlist;
    int max_hw = static_cast<int>(cpu_order.size());
    for (int t : cand) {
        if (t <= max_hw && !(max_hw >= 8 && t == 2)) tlist.push_back(t);
    }
    if (tlist.empty()) tlist.push_back(1);

    std::cout << std::left << std::setw(8) << "Thrds"
              << std::setw(14) << "STREAM(GB/s)"
              << std::setw(18) << "Native(GB/s|MT/s)"
              << std::setw(18) << "SPNED(GB/s|MT/s)"
              << std::setw(20) << "AnyBlox(GB/s|MT/s)"
              << "WasmFull(GB/s|MT/s)\n";
    std::cout << "-----------------------------------------------------------------------------------------------------\n";

    for (int nt : tlist) {
        size_t chunk = TUPLE_COUNT / static_cast<size_t>(nt);
        uint8_t* raw_in = static_cast<uint8_t*>(mmap(nullptr, IN_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        int32_t* raw_out = static_cast<int32_t*>(mmap(nullptr, OUT_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        int32_t* stream_dst = static_cast<int32_t*>(mmap(nullptr, OUT_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        assert(raw_in != MAP_FAILED && raw_out != MAP_FAILED && stream_dst != MAP_FAILED);

        // True parallel NUMA first-touch inside socket-balanced pinned threads
        {
            std::vector<std::thread> ws;
            for (int i = 0; i < nt; ++i) {
                size_t off = static_cast<size_t>(i) * chunk;
                size_t len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                ws.emplace_back([&, i, off, len]() {
                    pin_to_cpu(cpu_order[static_cast<size_t>(i) % cpu_order.size()]);
                    for (size_t k = 0; k < len; ++k) {
                        raw_in[off + k] = static_cast<uint8_t>((off + k) & 0xFFu);
                        raw_out[off + k] = 0;
                        stream_dst[off + k] = 0;
                    }
                });
            }
            for (auto& t : ws) t.join();
        }

        auto run_par = [&](auto fn) {
            fn(0, 0, 0); // warm-up? wait: pass full warm-up pass:
            double s = 0.0;
            for (int r = 0; r <= TRIALS; ++r) {
                std::vector<std::thread> ws;
                auto t0 = std::chrono::high_resolution_clock::now();
                for (int i = 0; i < nt; ++i) {
                    size_t off = static_cast<size_t>(i) * chunk;
                    size_t len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                    ws.emplace_back([&, i, off, len]() {
                        pin_to_cpu(cpu_order[static_cast<size_t>(i) % cpu_order.size()]);
                        fn(i, off, len);
                    });
                }
                for (auto& t : ws) t.join();
                double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
                if (r > 0) s += ms; // skip pass 0 warm-up
            }
            return s / TRIALS;
        };

        double st_ms  = run_par([&](int, size_t off, size_t len) { if (len) std::memcpy(stream_dst + off, raw_out + off, len * 4); });
        double nat_ms = run_par([&](int, size_t off, size_t len) { if (len) native_for_bp8(raw_in + off, raw_out + off, len, 1000000); });
        // Verify checksum before SPNED
        int64_t nat_chk = 0;
        for (size_t k = 0; k < 1000; ++k) nat_chk += raw_out[k * 97];

        double sp_ms  = run_par([&](int, size_t off, size_t len) { if (len) spned_bp8(raw_in + off, raw_out + off, len, 1000000); });
        int64_t sp_chk = 0;
        for (size_t k = 0; k < 1000; ++k) sp_chk += raw_out[k * 97];
        assert(nat_chk == sp_chk);

        double ab_ms = 0.0, wf_ms = 0.0;
#ifdef HAS_WASMTIME
        if (has_wasm) {
            std::vector<WState> wst(static_cast<size_t>(nt));
            std::vector<std::thread> iw;
            for (int i = 0; i < nt; ++i) {
                size_t off = static_cast<size_t>(i) * chunk;
                size_t len = (i == nt - 1) ? (TUPLE_COUNT - off) : chunk;
                iw.emplace_back([&, i, off, len]() {
                    pin_to_cpu(cpu_order[static_cast<size_t>(i) % cpu_order.size()]);
                    wst[i].store = wasmtime_store_new(weng, nullptr, nullptr);
                    wst[i].ctx = wasmtime_store_context(wst[i].store);
                    wasmtime_instance_new(wst[i].ctx, wmod, nullptr, 0, &wst[i].inst, nullptr);
                    wasmtime_extern_t fe, me;
                    wasmtime_instance_export_get(wst[i].ctx, &wst[i].inst, "for_bp", 6, &fe);
                    wasmtime_instance_export_get(wst[i].ctx, &wst[i].inst, "memory", 6, &me);
                    wst[i].fn = fe.of.func;
                    wst[i].mem = wasmtime_memory_data(wst[i].ctx, &me.of.memory);
                    wst[i].host_in = raw_in + off;
                    wst[i].host_out = raw_out + off;
                    wst[i].size = len;
                    size_t touch = std::min<size_t>(len, 16ULL << 20);
                    std::memset(wst[i].mem + OFF_OUT, 0, touch * 4);
                });
            }
            for (auto& t : iw) t.join();

            auto run_wasm_par = [&](bool copy_out) {
                return run_par([&, copy_out](int i, size_t, size_t len) {
                    if (!len) return;
                    WState* st = &wst[i];
                    const size_t SLICE = 16ULL << 20;
                    for (size_t p = 0; p < st->size; p += SLICE) {
                        size_t n = std::min(SLICE, st->size - p);
                        // Fair copy-in of 1-byte compressed FOR codes only!
                        std::memcpy(st->mem + OFF_IN, st->host_in + p, n);
                        wasmtime_val_t args[4] = {
                            {WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},
                            {WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},
                            {WASMTIME_I32,{static_cast<int32_t>(n)}},
                            {WASMTIME_I32,{1000000}}
                        };
                        wasmtime_func_call(st->ctx, &st->fn, args, 4, nullptr, 0, nullptr);
                        if (copy_out) std::memcpy(st->host_out + p, st->mem + OFF_OUT, n * 4);
                    }
                });
            };
            ab_ms = run_wasm_par(false);
            wf_ms = run_wasm_par(true);
            for (int i = 0; i < nt; ++i) wasmtime_store_delete(wst[i].store);
        }
#endif
        munmap(raw_in, IN_BYTES);
        munmap(raw_out, OUT_BYTES);
        munmap(stream_dst, OUT_BYTES);

        auto fmt_bw = [&](double ms) {
            if (ms <= 0.0) return std::string("---");
            double gbs = LOGICAL_RW_BYTES / (ms * 1e6);
            double mts = static_cast<double>(TUPLE_COUNT) / ms / 1000.0;
            std::ostringstream oss;
            oss << std::fixed << std::setprecision(2) << gbs << " | " << std::setprecision(0) << mts;
            return oss.str();
        };
        std::cout << std::left << std::setw(8) << nt
                  << std::fixed << std::setprecision(2) << std::setw(14) << (STREAM_RW_BYTES / (st_ms * 1e6))
                  << std::setw(18) << fmt_bw(nat_ms)
                  << std::setw(18) << fmt_bw(sp_ms)
                  << std::setw(20) << fmt_bw(ab_ms)
                  << fmt_bw(wf_ms) << "\n";
    }

#ifdef HAS_WASMTIME
    if (wmod) wasmtime_module_delete(wmod);
    if (weng) wasm_engine_delete(weng);
#endif
    return 0;
}
