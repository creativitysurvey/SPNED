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

__attribute__((noinline)) static void nat_bp4(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + ((i & 1) ? (in[i >> 1] >> 4) : (in[i >> 1] & 0xF));
}
__attribute__((noinline)) static void nat_bp8(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + static_cast<int32_t>(in[i]);
}
__attribute__((noinline)) static void nat_bp12(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) {
        size_t bo = (i * 3) >> 1;
        uint32_t v = static_cast<uint32_t>(in[bo]) | (static_cast<uint32_t>(in[bo + 1]) << 8);
        out[i] = base + static_cast<int32_t>((i & 1) ? ((v >> 4) & 0xFFF) : (v & 0xFFF));
    }
}
__attribute__((noinline)) static void nat_bp16(const uint16_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + static_cast<int32_t>(in[i]);
}
__attribute__((noinline)) static void nat_bp24(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) {
        size_t bo = i * 3;
        uint32_t v = static_cast<uint32_t>(in[bo]) | (static_cast<uint32_t>(in[bo + 1]) << 8) |
                     (static_cast<uint32_t>(in[bo + 2]) << 16);
        out[i] = base + static_cast<int32_t>(v);
    }
}
__attribute__((noinline)) static void nat_dict32(const uint32_t* __restrict in, const int32_t* __restrict d, int32_t* __restrict out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = d[in[i]];
}
__attribute__((noinline)) static int64_t nat_sel(const int32_t* __restrict arr, size_t n, int32_t thr) {
    int64_t sum = 0;
    for (size_t i = 0; i < n; ++i) if (arr[i] < thr) sum += arr[i];
    return sum;
}

#ifdef HAS_WASMTIME
struct WasmSens {
    wasm_engine_t* engine = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_module_t* mod = nullptr;
    wasmtime_instance_t inst{};
    uint8_t* mem = nullptr;
    wasmtime_func_t f_bp4{}, f_bp8{}, f_bp12{}, f_bp16{}, f_bp24{}, f_dict32{};
    bool init(const char* path) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        size_t sz = static_cast<size_t>(f.tellg());
        f.seekg(0);
        std::vector<uint8_t> bytes(sz);
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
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
        return gf("for_bp4", f_bp4) && gf("for_bp8", f_bp8) && gf("for_bp12", f_bp12) &&
               gf("for_bp16", f_bp16) && gf("for_bp24", f_bp24) && gf("dict32_decode", f_dict32);
    }
    ~WasmSens() {
        if (mod) wasmtime_module_delete(mod);
        if (store) wasmtime_store_delete(store);
        if (engine) wasm_engine_delete(engine);
    }
};
#endif

struct Stats { double mean = 0.0, sd = 0.0; };

int main() {
    pin_cpu0();
    const size_t N = 10000000;
    const int TRIALS = 5;

    auto bench = [&](auto fn) -> Stats {
        fn();
        std::vector<double> vals;
        for (int r = 0; r < TRIALS; ++r) {
            auto t0 = std::chrono::high_resolution_clock::now();
            fn();
            asm volatile("" ::: "memory");
            double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
            vals.push_back(static_cast<double>(N) / ms / 1000.0);
        }
        double m = std::accumulate(vals.begin(), vals.end(), 0.0) / TRIALS;
        double sq = 0.0;
        for (double v : vals) sq += (v - m) * (v - m);
        return {m, std::sqrt(sq / TRIALS)};
    };

    auto fmt_s = [](Stats s) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << s.mean << "+/-" << s.sd;
        return oss.str();
    };

    SpnedEngine eng;

    bool has_ws = false;
#ifdef HAS_WASMTIME
    WasmSens ws;
    has_ws = ws.init("wasm_round23_simd128.wasm");
    const uint32_t OFF_IN   = 1u << 20;
    const uint32_t OFF_DICT = OFF_IN + 48u * 1024u * 1024u;
    const uint32_t OFF_OUT  = OFF_DICT + 16u * 1024u * 1024u;
#endif
    (void)has_ws;

    std::vector<int32_t> o_ref(N), o_cur(N);
    std::vector<uint8_t> buf(N * 3 + 16);
    for (size_t i = 0; i < buf.size(); ++i) buf[i] = static_cast<uint8_t>((i * 131 + 17) & 0xFF);

    std::cout << "=== Round 2C: Bit-Width Sensitivity Sweep (FOR+BitPack, 10M Tuples, CPU-0 Pinned, MT/s) ===\n";
    std::cout << std::left << std::setw(12) << "BitWidth" << std::setw(18) << "Native(-O3)"
              << std::setw(18) << "SPNED-JIT" << std::setw(18) << "AnyBlox(NoCpOut)" << "Wasm-SIMD(Full)\n";
    std::cout << "------------------------------------------------------------------------------------\n";

    auto compile_bp = [&](const char* path, size_t in_cap) {
        BufferContract c;
        c.buf_capacities = {{"in", static_cast<int64_t>(in_cap)}, {"out", static_cast<int64_t>(N)}};
        c.param_intervals = {{"n", SoundInterval::exact(0, N)}, {"base", SoundInterval::exact(1000, 1000)}};
        auto r = eng.compile_or_get(load_dsl_file(path), c);
        assert(r.verified && r.fn_ptr);
        return r.fn_ptr;
    };

    auto f4  = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(compile_bp("dsl/for_bp4.dsl",  N / 2 + 4));
    auto f8  = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(compile_bp("dsl/for_bp8.dsl",  N));
    auto f12 = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(compile_bp("dsl/for_bp12.dsl", N * 3 / 2 + 4));
    auto f16 = reinterpret_cast<void(*)(const uint16_t*, int32_t*, size_t, int32_t)>(compile_bp("dsl/for_bp16.dsl", N));
    auto f24 = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(compile_bp("dsl/for_bp24.dsl", N * 3 + 4));

    auto run_bw = [&](const char* nm, size_t in_bytes, auto n_fn, auto s_fn, int w_id) {
        n_fn(o_ref.data());
        s_fn(o_cur.data());
        assert(o_ref == o_cur);
        Stats nat = bench([&]() { n_fn(o_cur.data()); });
        Stats sp  = bench([&]() { s_fn(o_cur.data()); });
        Stats ab{}, wf_v{};
#ifdef HAS_WASMTIME
        if (has_ws) {
            wasmtime_func_t* wf = (w_id == 4) ? &ws.f_bp4 :
                                  (w_id == 8) ? &ws.f_bp8 :
                                  (w_id == 12) ? &ws.f_bp12 :
                                  (w_id == 16) ? &ws.f_bp16 : &ws.f_bp24;
            wasmtime_val_t args[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},{WASMTIME_I32,{static_cast<int32_t>(N)}},{WASMTIME_I32,{1000}}};
            ab   = bench([&]() { std::memcpy(ws.mem + OFF_IN, buf.data(), in_bytes); wasmtime_func_call(ws.ctx, wf, args, 4, nullptr, 0, nullptr); });
            wf_v = bench([&]() { std::memcpy(ws.mem + OFF_IN, buf.data(), in_bytes); wasmtime_func_call(ws.ctx, wf, args, 4, nullptr, 0, nullptr); std::memcpy(o_cur.data(), ws.mem + OFF_OUT, N * 4); });
        }
#else
        (void)in_bytes; (void)w_id;
#endif
        std::cout << std::left << std::setw(12) << nm
                  << std::setw(18) << fmt_s(nat)
                  << std::setw(18) << fmt_s(sp)
                  << std::setw(18) << fmt_s(ab)
                  << fmt_s(wf_v) << "\n";
    };

    run_bw("4-bit",  N / 2 + 4,     [&](int32_t* o){ nat_bp4(buf.data(), o, N, 1000); }, [&](int32_t* o){ f4(buf.data(), o, N, 1000); }, 4);
    run_bw("8-bit",  N,             [&](int32_t* o){ nat_bp8(buf.data(), o, N, 1000); }, [&](int32_t* o){ f8(buf.data(), o, N, 1000); }, 8);
    run_bw("12-bit", N * 3 / 2 + 4, [&](int32_t* o){ nat_bp12(buf.data(), o, N, 1000); }, [&](int32_t* o){ f12(buf.data(), o, N, 1000); }, 12);
    run_bw("16-bit", N * 2,         [&](int32_t* o){ nat_bp16(reinterpret_cast<const uint16_t*>(buf.data()), o, N, 1000); }, [&](int32_t* o){ f16(reinterpret_cast<const uint16_t*>(buf.data()), o, N, 1000); }, 16);
    run_bw("24-bit", N * 3 + 4,     [&](int32_t* o){ nat_bp24(buf.data(), o, N, 1000); }, [&](int32_t* o){ f24(buf.data(), o, N, 1000); }, 24);

    std::cout << "\n=== Round 2D: Dictionary Size / Cache Hierarchy GDS Sweep (32-bit uint32_t Indices, 10M Tuples, MT/s) ===\n";
    std::cout << std::left << std::setw(18) << "DictSize(Tier)" << std::setw(18) << "Native(-O3)"
              << std::setw(18) << "SPNED-SWGather" << std::setw(18) << "SPNED-HWGather" << "AnyBlox(NoCpOut)\n";
    std::cout << "------------------------------------------------------------------------------------------\n";

    std::vector<std::pair<const char*, size_t>> dtiers = {
        {"256 (1KB, L1)",    256},
        {"4K (16KB, L1)",    4096},
        {"64K (256KB, L2)",  65536},
        {"1M (4MB, L3/RAM)", 1048576}
    };
    std::string base_dict32_dsl = load_dsl_file("dsl/dict_u32.dsl");
    std::vector<uint32_t> idx32(N);

    for (auto& dt : dtiers) {
        size_t ds = dt.second;
        std::string dsl_i = base_dict32_dsl;
        dsl_i.replace(dsl_i.find("255"), 3, std::to_string(ds - 1));
        BufferContract c;
        c.buf_capacities = {{"in", N}, {"dict", static_cast<int64_t>(ds)}, {"out", N}};
        c.param_intervals = {{"n", SoundInterval::exact(0, N)}};
        auto r_sw = eng.compile_or_get(dsl_i, c, SimdPolicy::AUTO_AVX2, GatherPolicy::FORCE_SW_GATHER);
        auto r_hw = eng.compile_or_get(dsl_i, c, SimdPolicy::AUTO_AVX2, GatherPolicy::FORCE_HW_GATHER);
        assert(r_sw.verified && r_hw.verified);

        auto fd_sw = reinterpret_cast<void(*)(const uint32_t*, const int32_t*, int32_t*, size_t)>(r_sw.fn_ptr);
        auto fd_hw = reinterpret_cast<void(*)(const uint32_t*, const int32_t*, int32_t*, size_t)>(r_hw.fn_ptr);

        std::vector<int32_t> dict(ds);
        for (size_t i = 0; i < ds; ++i) dict[i] = static_cast<int32_t>(i * 7919 - 12345);
        for (size_t i = 0; i < N; ++i) idx32[i] = static_cast<uint32_t>((i * 2654435761u) & (ds - 1));

        nat_dict32(idx32.data(), dict.data(), o_ref.data(), N);
        fd_sw(idx32.data(), dict.data(), o_cur.data(), N); assert(o_ref == o_cur);
        fd_hw(idx32.data(), dict.data(), o_cur.data(), N); assert(o_ref == o_cur);

        Stats nat = bench([&]() { nat_dict32(idx32.data(), dict.data(), o_cur.data(), N); });
        Stats sw  = bench([&]() { fd_sw(idx32.data(), dict.data(), o_cur.data(), N); });
        Stats hw  = bench([&]() { fd_hw(idx32.data(), dict.data(), o_cur.data(), N); });
        Stats ab{};
#ifdef HAS_WASMTIME
        if (has_ws) {
            std::memcpy(ws.mem + OFF_DICT, dict.data(), ds * 4);
            wasmtime_val_t args[4] = {{WASMTIME_I32,{static_cast<int32_t>(OFF_IN)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_DICT)}},{WASMTIME_I32,{static_cast<int32_t>(OFF_OUT)}},{WASMTIME_I32,{static_cast<int32_t>(N)}}};
            ab = bench([&]() { std::memcpy(ws.mem + OFF_IN, idx32.data(), N * 4); wasmtime_func_call(ws.ctx, &ws.f_dict32, args, 4, nullptr, 0, nullptr); });
        }
#endif
        std::cout << std::left << std::setw(18) << dt.first
                  << std::setw(18) << fmt_s(nat)
                  << std::setw(18) << fmt_s(sw)
                  << std::setw(18) << fmt_s(hw)
                  << fmt_s(ab) << "\n";
    }

    std::cout << "\n=== Round 2E: Predicate Selectivity Sweep (10M Tuples, CPU-0 Pinned, MT/s) ===\n";
    std::cout << std::left << std::setw(14) << "Selectivity" << std::setw(18) << "Native(-O3)"
              << std::setw(18) << "SPNED-AVX2" << "SPNED-Scalar\n";
    std::cout << "-------------------------------------------------------------------\n";

    std::string sel_dsl = load_dsl_file("dsl/filter_sel.dsl");
    BufferContract c_sel;
    c_sel.buf_capacities = {{"in", N}};
    c_sel.param_intervals = {{"n", SoundInterval::exact(0, N)}, {"thr", SoundInterval::exact(0, 1000)}};
    auto r_sel_avx = eng.compile_or_get(sel_dsl, c_sel, SimdPolicy::AUTO_AVX2);
    auto r_sel_sca = eng.compile_or_get(sel_dsl, c_sel, SimdPolicy::FORCE_SCALAR);
    assert(r_sel_avx.verified && r_sel_sca.verified);
    auto fa = reinterpret_cast<int64_t(*)(const int32_t*, size_t, int32_t)>(r_sel_avx.fn_ptr);
    auto fs = reinterpret_cast<int64_t(*)(const int32_t*, size_t, int32_t)>(r_sel_sca.fn_ptr);

    std::vector<int32_t> sdata(N);
    for (size_t i = 0; i < N; ++i) sdata[i] = static_cast<int32_t>((i * 2654435761u) % 1000);
    for (int pct : {1, 10, 50, 90}) {
        int32_t thr = pct * 10;
        int64_t ref = nat_sel(sdata.data(), N, thr);
        assert(fa(sdata.data(), N, thr) == ref && fs(sdata.data(), N, thr) == ref);
        Stats nat = bench([&]() { volatile int64_t v = nat_sel(sdata.data(), N, thr); (void)v; });
        Stats avx = bench([&]() { volatile int64_t v = fa(sdata.data(), N, thr); (void)v; });
        Stats sca = bench([&]() { volatile int64_t v = fs(sdata.data(), N, thr); (void)v; });
        std::cout << std::left << std::setw(14) << (std::to_string(pct) + "%")
                  << std::setw(18) << fmt_s(nat)
                  << std::setw(18) << fmt_s(avx)
                  << fmt_s(sca) << "\n";
    }
    return 0;
}
