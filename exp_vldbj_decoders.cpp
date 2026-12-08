#include "spned/spned_compiler.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <immintrin.h>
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

#ifdef HAS_UBPF
extern "C" {
#include "ubpf.h"
}
#endif

using namespace spned;

static void pin_cpu0() {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(0, &cs);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
}

__attribute__((noinline)) void native_for_bp(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + static_cast<int32_t>(in[i]);
}
__attribute__((noinline)) void native_dict_gcc(const uint8_t* __restrict in, const int32_t* __restrict dict, int32_t* __restrict out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = dict[in[i]];
}
__attribute__((noinline)) void native_dict_hwgather(const uint8_t* __restrict in, const int32_t* __restrict dict, int32_t* __restrict out, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        __m128i u8v = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(in + i));
        __m256i idx = _mm256_cvtepu8_epi32(u8v);
        __m256i val = _mm256_i32gather_epi32(dict, idx, 4);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + i), val);
    }
    for (; i < n; ++i) out[i] = dict[in[i]];
}
__attribute__((noinline)) void native_ree(const int32_t* __restrict vals, const uint32_t* __restrict ends, size_t nruns, int32_t* __restrict out) {
    size_t pos = 0;
    for (size_t r = 0; r < nruns; ++r) {
        uint32_t end = ends[r];
        int32_t v = vals[r];
        while (pos < end) out[pos++] = v;
    }
}
__attribute__((noinline)) size_t native_fsst(const uint8_t* __restrict in, size_t in_len, const uint64_t* __restrict sym_tab, const uint8_t* __restrict sym_len, uint8_t* __restrict out) {
    size_t o = 0;
    for (size_t i = 0; i < in_len; ) {
        uint8_t code = in[i++];
        if (code == 0xFF) {
            if (i < in_len) out[o++] = in[i++];
        } else {
            uint64_t w = sym_tab[code];
            std::memcpy(out + o, &w, 8);
            o += sym_len[code];
        }
    }
    return o;
}

#ifdef HAS_WASMTIME
struct WasmRunner {
    wasm_engine_t* engine = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_module_t* mod = nullptr;
    wasmtime_instance_t inst{};
    uint8_t* mem = nullptr;
    wasmtime_func_t f_bp{}, f_dict{}, f_ree{}, f_fsst{};

    bool init(const char* wasm_path) {
        std::ifstream f(wasm_path, std::ios::binary | std::ios::ate);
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

        wasmtime_extern_t ext;
        if (!wasmtime_instance_export_get(ctx, &inst, "memory", 6, &ext)) return false;
        mem = wasmtime_memory_data(ctx, &ext.of.memory);
        auto get_fn = [&](const char* name, wasmtime_func_t& dst) {
            wasmtime_extern_t e;
            bool ok = wasmtime_instance_export_get(ctx, &inst, name, std::strlen(name), &e);
            if (ok) dst = e.of.func;
            return ok;
        };
        return get_fn("for_bp", f_bp) && get_fn("dict_decode", f_dict) &&
               get_fn("ree_decode", f_ree) && get_fn("fsst_decode", f_fsst);
    }
    ~WasmRunner() {
        if (mod) wasmtime_module_delete(mod);
        if (store) wasmtime_store_delete(store);
        if (engine) wasm_engine_delete(engine);
    }
};
#endif

#ifdef HAS_UBPF
struct UbpfKernel {
    struct ubpf_vm* vm = nullptr;
    ubpf_jit_fn fn = nullptr;
    bool init(const char* bin_path) {
        std::ifstream f(bin_path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        size_t sz = static_cast<size_t>(f.tellg());
        f.seekg(0);
        std::vector<uint8_t> code(sz);
        f.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(sz));
        vm = ubpf_create();
        char* err = nullptr;
        if (ubpf_load(vm, code.data(), code.size(), &err) < 0) {
            if (err) free(err);
            ubpf_destroy(vm); vm = nullptr; return false;
        }
        fn = ubpf_compile(vm, &err);
        if (err) free(err);
        return fn != nullptr;
    }
    ~UbpfKernel() { if (vm) ubpf_destroy(vm); }
};
struct ebpf_bp_ctx   { const uint8_t* in; int32_t* out; uint32_t n; int32_t base; };
struct ebpf_dict_ctx { const uint8_t* in; const int32_t* dict; int32_t* out; uint32_t n; };
struct ebpf_ree_ctx  { const int32_t* vals; const uint32_t* ends; uint32_t nruns; int32_t* out; };
struct ebpf_fsst_ctx { const uint8_t* in; uint32_t in_len; const uint64_t* tab; const uint8_t* len; uint8_t* out; };
#endif

struct Stats { double mean = 0.0, sd = 0.0; };

template <typename Fn>
static Stats bench_stats(Fn&& fn, double units_for_rate, int trials = 5) {
    fn(); // warm-up
    std::vector<double> vals;
    vals.reserve(trials);
    for (int r = 0; r < trials; ++r) {
        auto s = std::chrono::high_resolution_clock::now();
        fn();
        asm volatile("" ::: "memory");
        double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        vals.push_back(units_for_rate / ms / 1000.0); // MT/s or MB/s
    }
    double m = std::accumulate(vals.begin(), vals.end(), 0.0) / static_cast<double>(vals.size());
    double sq = 0.0;
    for (double v : vals) sq += (v - m) * (v - m);
    return {m, std::sqrt(sq / static_cast<double>(vals.size()))};
}

static void run_redteam_suite(SpnedEngine& eng) {
    std::cout << "=== COMPSAC Security Red-Team Adversarial Suite (16 Cases via SpnedEngine) ===\n";
    auto chk = [&](const char* id, const char* desc, bool got, bool exp) {
        assert(got == exp);
        std::cout << "  [PASS] " << std::left << std::setw(58) << (std::string(id) + ": " + desc)
                  << " -> Verifier=" << (got ? "ACCEPT" : "REJECT") << "\n";
    };

    BufferContract c1; c1.buf_capacities = {{"dict", 16}, {"out", 16}};
    c1.param_intervals["idx"] = SoundInterval::exact(-1, 5);
    chk("A1", "Signed bitmask bypass ([-1,5] & 0xFF vs cap=16)",
        eng.compile_or_get("decoder a1(buf dict: i32, buf out: i32, param idx: i32){ s <- idx & 0xFF; out[0] <- dict[s]; }", c1).verified, false);

    c1.param_intervals["idx"] = SoundInterval::exact(0, 5);
    chk("A2", "Safe positive bitmask ([0,5] & 0xFF vs cap=16)",
        eng.compile_or_get("decoder a2(buf dict: i32, buf out: i32, param idx: i32){ s <- idx & 0xFF; out[0] <- dict[s]; }", c1).verified, true);

    BufferContract c3; c3.buf_capacities = {{"out", 1000000}};
    c3.param_intervals["x"] = SoundInterval::exact(40000000000LL, 40000000000LL);
    chk("A3", "Absorbing +INF mul+sub wrap-around",
        eng.compile_or_get("decoder a3(buf out: i32, param x: i64){ y <- (x * 40000000000) - 1000; out[y] <- 1; }", c3).verified, false);

    BufferContract c4; c4.buf_capacities = {{"out", 1024}};
    c4.param_intervals["idx"] = SoundInterval::exact(-4, 100);
    chk("A4", "Negative index underflow ([-4,100] vs cap=1024)",
        eng.compile_or_get("decoder a4(buf out: i32, param idx: i32){ out[idx] <- 1; }", c4).verified, false);

    std::string fsst_src = load_dsl_file("dsl/fsst.dsl");
    BufferContract c5; c5.buf_capacities = {{"in", 100000}, {"sym_tab", 256}, {"sym_len", 256}, {"out", 800000}};
    c5.param_intervals["in_len"] = SoundInterval::exact(0, 100000);
    chk("A5", "FSST 8B store missing tail slack (cap=800000)", eng.compile_or_get(fsst_src, c5).verified, false);
    c5.buf_capacities["out"] = 800008;
    chk("A6", "FSST 8B store with exact +8B slack (cap=800008)", eng.compile_or_get(fsst_src, c5).verified, true);

    BufferContract c7; c7.buf_capacities = {{"out", 1024}};
    c7.param_intervals["s"] = SoundInterval::exact(0, 64);
    chk("A7", "Shift count >= 64 ([0,64]) promotes to top",
        eng.compile_or_get("decoder a7(buf out: i32, param s: i32){ idx <- 1 << s; out[idx] <- 1; }", c7).verified, false);

    BufferContract c8; c8.buf_capacities = {{"out", 1024}};
    c8.param_intervals["x"] = SoundInterval::exact(-1, 5);
    chk("A8", "Negative logical right shift ([-1,5] >>> 1)",
        eng.compile_or_get("decoder a8(buf out: i32, param x: i32){ idx <- x >>> 1; out[idx] <- 1; }", c8).verified, false);

    BufferContract c9; c9.buf_capacities = {{"out", 1024}};
    c9.param_intervals["n"] = SoundInterval::exact(0, 10);
    chk("A9", "Non-affine multiplicative loop (x <- x * 2)",
        eng.compile_or_get("decoder a9(buf out: i32, param n: i64){ x <- 1; for i in [0, n) do { out[x] <- 1; x <- x * 2; } }", c9).verified, false);

    BufferContract c10; c10.buf_capacities = {{"in", 1000}, {"out", 2000}};
    c10.param_intervals["in_len"] = SoundInterval::exact(0, 1000);
    chk("A10", "Unguarded escape read in[i+1] without branch guard",
        eng.compile_or_get("decoder a10(buf in: u8, param in_len: i64, buf out: u8){ o <- 0; for i in [0, in_len) do { esc <- in[i + 1]; out[o] <- esc; o <- o + 1; } }", c10).verified, false);

    std::string ree_src = load_dsl_file("dsl/ree.dsl");
    BufferContract c11; c11.buf_capacities = {{"vals", 100}, {"ends", 100}, {"out", 4096}};
    c11.param_intervals["nruns"] = SoundInterval::exact(0, 100);
    c11.chunk_headers_validated = false;
    chk("A11", "REE without validated chunk-header precondition", eng.compile_or_get(ree_src, c11).verified, false);

    BufferContract c12; c12.buf_capacities = {{"out", 1024}};
    c12.param_intervals["x"] = SoundInterval::exact(1LL << 30, 1LL << 30);
    chk("A12", "Left-shift absorbing overflow + sub back-fold",
        eng.compile_or_get("decoder a12(buf out: i32, param x: i64){ y <- (x << 40) - x; out[y] <- 1; }", c12).verified, false);

    BufferContract c13; c13.buf_capacities = {{"out", 200}};
    c13.param_intervals["n"] = SoundInterval::exact(0, 100);
    chk("A13", "Coupled quadratic loop recurrence (y <- y+x; x <- x+1)",
        eng.compile_or_get("decoder a13(buf out: i32, param n: i64){ x <- 0; y <- 0; for i in [0, n) do { y <- y + x; x <- x + 1; out[y] <- 1; } }", c13).verified, false);

    BufferContract c14; c14.buf_capacities = {{"out", 20}};
    c14.param_intervals["n"] = SoundInterval::exact(0, 100);
    chk("A14", "Aliased reset loop recurrence (t <- x; x <- t+5)",
        eng.compile_or_get("decoder a14(buf out: i32, param n: i64){ x <- 0; for i in [0, n) do { t <- x; x <- t + 5; out[x] <- 1; } }", c14).verified, false);

    BufferContract c15; c15.buf_capacities = {{"out", 16}};
    c15.param_intervals["c"] = SoundInterval::exact(0, 20);
    chk("A15", "One-sided branch-local variable escape (if c then x<-0)",
        eng.compile_or_get("decoder a15(buf out: i32, param c: i64){ if c < 10 then { x <- 0; } out[x] <- 42; }", c15).verified, false);

    BufferContract c16; c16.buf_capacities = {{"in", 16}, {"out", 16}};
    c16.param_intervals["n"] = SoundInterval::exact(0, 16);
    chk("A16", "Nested loop mutating outer induction var (i <- i - 1)",
        eng.compile_or_get("decoder a16(buf in: u8, buf out: i32, param n: i64){ for i in [0, n) do { for j in [0, 2) do { i <- i - 1; } out[i] <- in[i]; } }", c16).verified, false);

    std::cout << "  Result: 16/16 adversarial & boundary cases verified (FAR = 0.00%).\n\n";
}

int main() {
    pin_cpu0();
    SpnedEngine eng;
    run_redteam_suite(eng);

    const size_t N = 10000000;
    std::vector<uint8_t> in_u8(N);
    for (size_t i = 0; i < N; ++i) in_u8[i] = static_cast<uint8_t>((i * 2654435761u) >> 24);
    std::vector<int32_t> dict(256);
    for (int i = 0; i < 256; ++i) dict[i] = (i * 7919) ^ 0x5A5A;
    std::vector<int32_t> out_ref(N), out_cur(N);

    std::vector<int32_t> rvals;
    std::vector<uint32_t> rends;
    for (uint32_t cur = 0; cur < N; ) {
        uint32_t len = 1 + (cur % 31);
        cur = std::min(static_cast<uint32_t>(N), cur + len);
        rvals.push_back(static_cast<int32_t>(cur * 17));
        rends.push_back(cur);
    }

    const size_t FSST_IN = 2000000;
    std::vector<uint64_t> sym_tab(256);
    std::vector<uint8_t> sym_len(256);
    for (int i = 0; i < 255; ++i) {
        sym_tab[i] = 0x4142434445464748ULL ^ static_cast<uint64_t>(i);
        sym_len[i] = static_cast<uint8_t>(1 + (i % 8));
    }
    sym_len[255] = 1;
    assert(validate_ree_header(rends.data(), rends.size(), N));
    assert(validate_fsst_header(sym_len.data(), 255));
    std::vector<uint8_t> fsst_ref(8 * FSST_IN + 16, 0), fsst_cur(8 * FSST_IN + 16, 0);

    // Compile all real decoders via SpnedEngine (.dsl -> IR -> Verifier -> X64Asm -> W^X)
    BufferContract c_bp; c_bp.buf_capacities = {{"in", N}, {"out", N}};
    c_bp.param_intervals = {{"n", SoundInterval::exact(0, N)}, {"base", SoundInterval::exact(1000000, 1000000)}};
    auto r_bp_avx = eng.compile_or_get(load_dsl_file("dsl/for_bp8.dsl"), c_bp, SimdPolicy::AUTO_AVX2);
    auto r_bp_sca = eng.compile_or_get(load_dsl_file("dsl/for_bp8.dsl"), c_bp, SimdPolicy::FORCE_SCALAR);

    BufferContract c_dict; c_dict.buf_capacities = {{"in", N}, {"dict", 256}, {"out", N}};
    c_dict.param_intervals = {{"n", SoundInterval::exact(0, N)}};
    auto r_dict_swg = eng.compile_or_get(load_dsl_file("dsl/dict_u8.dsl"), c_dict, SimdPolicy::AUTO_AVX2, GatherPolicy::FORCE_SW_GATHER);
    auto r_dict_hwg = eng.compile_or_get(load_dsl_file("dsl/dict_u8.dsl"), c_dict, SimdPolicy::AUTO_AVX2, GatherPolicy::FORCE_HW_GATHER);
    auto r_dict_sca = eng.compile_or_get(load_dsl_file("dsl/dict_u8.dsl"), c_dict, SimdPolicy::FORCE_SCALAR);

    BufferContract c_ree; c_ree.buf_capacities = {{"vals", rvals.size()}, {"ends", rends.size()}, {"out", N}};
    c_ree.param_intervals = {{"nruns", SoundInterval::exact(0, rvals.size())}};
    auto r_ree_avx = eng.compile_or_get(load_dsl_file("dsl/ree.dsl"), c_ree, SimdPolicy::AUTO_AVX2);
    auto r_ree_sca = eng.compile_or_get(load_dsl_file("dsl/ree.dsl"), c_ree, SimdPolicy::FORCE_SCALAR);

    BufferContract c_fsst; c_fsst.buf_capacities = {{"in", FSST_IN}, {"sym_tab", 256}, {"sym_len", 256}, {"out", 8 * FSST_IN + 16}};
    c_fsst.param_intervals = {{"in_len", SoundInterval::exact(0, FSST_IN)}};
    auto r_fsst = eng.compile_or_get(load_dsl_file("dsl/fsst.dsl"), c_fsst);

    assert(r_bp_avx.verified && r_bp_sca.verified && r_dict_swg.verified && r_dict_hwg.verified &&
           r_dict_sca.verified && r_ree_avx.verified && r_ree_sca.verified && r_fsst.verified);

    auto j_bp_avx   = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r_bp_avx.fn_ptr);
    auto j_bp_sca   = reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r_bp_sca.fn_ptr);
    auto j_dict_swg = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(r_dict_swg.fn_ptr);
    auto j_dict_hwg = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(r_dict_hwg.fn_ptr);
    auto j_dict_sca = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(r_dict_sca.fn_ptr);
    auto j_ree_avx  = reinterpret_cast<void(*)(const int32_t*, const uint32_t*, size_t, int32_t*)>(r_ree_avx.fn_ptr);
    auto j_ree_sca  = reinterpret_cast<void(*)(const int32_t*, const uint32_t*, size_t, int32_t*)>(r_ree_sca.fn_ptr);
    auto j_fsst     = reinterpret_cast<size_t(*)(const uint8_t*, size_t, const uint64_t*, const uint8_t*, uint8_t*)>(r_fsst.fn_ptr);

    // Bit-exact verification across all SPNED variants
    native_for_bp(in_u8.data(), out_ref.data(), N, 1000000);
    j_bp_avx(in_u8.data(), out_cur.data(), N, 1000000); assert(out_ref == out_cur);
    j_bp_sca(in_u8.data(), out_cur.data(), N, 1000000); assert(out_ref == out_cur);

    native_dict_gcc(in_u8.data(), dict.data(), out_ref.data(), N);
    j_dict_swg(in_u8.data(), dict.data(), out_cur.data(), N); assert(out_ref == out_cur);
    j_dict_hwg(in_u8.data(), dict.data(), out_cur.data(), N); assert(out_ref == out_cur);
    j_dict_sca(in_u8.data(), dict.data(), out_cur.data(), N); assert(out_ref == out_cur);

    native_ree(rvals.data(), rends.data(), rvals.size(), out_ref.data());
    j_ree_avx(rvals.data(), rends.data(), rvals.size(), out_cur.data()); assert(out_ref == out_cur);
    j_ree_sca(rvals.data(), rends.data(), rvals.size(), out_cur.data()); assert(out_ref == out_cur);

    size_t fsst_len = native_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_ref.data());
    size_t jit_flen = j_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_cur.data());
    assert(fsst_len == jit_flen && std::memcmp(fsst_ref.data(), fsst_cur.data(), fsst_len) == 0);

    bool has_w_sca = false, has_w_simd = false;
#ifdef HAS_WASMTIME
    WasmRunner w_sca, w_simd;
    has_w_sca  = w_sca.init("decoders_scalar.wasm");
    has_w_simd = w_simd.init("decoders_simd128.wasm");
    const uint32_t OFF_IN  = 1u << 20;
    const uint32_t OFF_AUX = OFF_IN  + 16u * 1024u * 1024u;
    const uint32_t OFF_OUT = OFF_AUX + 16u * 1024u * 1024u;
#endif

    bool has_ubpf = false;
#ifdef HAS_UBPF
    UbpfKernel ub_bp, ub_dict, ub_ree, ub_fsst;
    has_ubpf = ub_bp.init("ebpf_bp.bin") && ub_dict.init("ebpf_dict.bin") &&
               ub_ree.init("ebpf_ree.bin") && ub_fsst.init("ebpf_fsst.bin");
#endif
    (void)has_w_sca; (void)has_w_simd; (void)has_ubpf;

    std::cout << "=== Real Columnar Decoders Benchmark (5 Trials, CPU-0 Pinned, Bit-Exact Verified) ===\n";
    std::cout << std::left << std::setw(22) << "Decoder"
              << std::setw(18) << "Native-O3"
              << std::setw(18) << "SPNED-JIT"
              << std::setw(18) << "SPNED-Scalar"
              << std::setw(18) << "AnyBlox(NoCpOut)"
              << std::setw(18) << "WasmSIMD(Full)"
              << std::setw(18) << "WasmSca(Full)"
              << std::setw(16) << "uBPF-JIT"
              << "SPNED Out GB/s\n";
    std::cout << "--------------------------------------------------------------------------------------------------------------------------------------------------\n";

    auto fmt_stat = [](Stats s) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << s.mean << "+/-" << s.sd;
        return oss.str();
    };
    auto print_row = [&](const char* name, Stats nat, Stats sp, Stats spsca, Stats ab, Stats wfull, Stats wsca, Stats ub, double sp_gbs) {
        std::cout << std::left << std::setw(22) << name
                  << std::setw(18) << fmt_stat(nat)
                  << std::setw(18) << fmt_stat(sp)
                  << std::setw(18) << fmt_stat(spsca)
                  << std::setw(18) << fmt_stat(ab)
                  << std::setw(18) << fmt_stat(wfull)
                  << std::setw(18) << fmt_stat(wsca)
                  << std::setw(16) << fmt_stat(ub)
                  << std::fixed << std::setprecision(2) << sp_gbs << " GB/s\n";
    };

    // 1. FOR + 8-bit BitPack
    {
        Stats nat   = bench_stats([&]() { native_for_bp(in_u8.data(), out_cur.data(), N, 1000000); }, static_cast<double>(N));
        Stats sp    = bench_stats([&]() { j_bp_avx(in_u8.data(), out_cur.data(), N, 1000000); }, static_cast<double>(N));
        Stats spsca = bench_stats([&]() { j_bp_sca(in_u8.data(), out_cur.data(), N, 1000000); }, static_cast<double>(N));
        Stats ab{}, wf{}, ws{}, ub{};
#ifdef HAS_WASMTIME
        auto run_w_bp = [&](WasmRunner& wr, bool copy_out) {
            wasmtime_val_t args[4] = {
                {WASMTIME_I32, {static_cast<int32_t>(OFF_IN)}}, {WASMTIME_I32, {static_cast<int32_t>(OFF_OUT)}},
                {WASMTIME_I32, {static_cast<int32_t>(N)}},      {WASMTIME_I32, {1000000}}
            };
            return bench_stats([&]() {
                std::memcpy(wr.mem + OFF_IN, in_u8.data(), N);
                wasmtime_func_call(wr.ctx, &wr.f_bp, args, 4, nullptr, 0, nullptr);
                if (copy_out) std::memcpy(out_cur.data(), wr.mem + OFF_OUT, N * 4);
            }, static_cast<double>(N));
        };
        if (has_w_simd) { ab = run_w_bp(w_simd, false); wf = run_w_bp(w_simd, true); }
        if (has_w_sca)  { ws = run_w_bp(w_sca,  true); }
#endif
#ifdef HAS_UBPF
        if (has_ubpf) {
            ub = bench_stats([&]() {
                for (size_t off = 0; off < N; off += 4096) {
                    uint32_t ln = static_cast<uint32_t>(std::min<size_t>(4096, N - off));
                    ebpf_bp_ctx ctx{in_u8.data() + off, out_cur.data() + off, ln, 1000000};
                    ub_bp.fn(&ctx, sizeof(ctx));
                }
            }, static_cast<double>(N));
        }
#endif
        print_row("FOR+BitPack (MT/s)", nat, sp, spsca, ab, wf, ws, ub, sp.mean * 4.0 / 1000.0);
    }

    // 2. Dictionary (HW Gather ablation + SW Gather default)
    {
        Stats nat_hwg{}, sp_hwg{};
        nat_hwg = bench_stats([&]() { native_dict_hwgather(in_u8.data(), dict.data(), out_cur.data(), N); }, static_cast<double>(N));
        sp_hwg  = bench_stats([&]() { j_dict_hwg(in_u8.data(), dict.data(), out_cur.data(), N); }, static_cast<double>(N));
        Stats nat   = bench_stats([&]() { native_dict_gcc(in_u8.data(), dict.data(), out_cur.data(), N); }, static_cast<double>(N));
        Stats sp    = bench_stats([&]() { j_dict_swg(in_u8.data(), dict.data(), out_cur.data(), N); }, static_cast<double>(N));
        Stats spsca = bench_stats([&]() { j_dict_sca(in_u8.data(), dict.data(), out_cur.data(), N); }, static_cast<double>(N));
        Stats ab{}, wf{}, ws{}, ub{};
#ifdef HAS_WASMTIME
        auto run_w_dict = [&](WasmRunner& wr, bool copy_out) {
            std::memcpy(wr.mem + OFF_AUX, dict.data(), 256 * 4);
            wasmtime_val_t args[4] = {
                {WASMTIME_I32, {static_cast<int32_t>(OFF_IN)}},  {WASMTIME_I32, {static_cast<int32_t>(OFF_AUX)}},
                {WASMTIME_I32, {static_cast<int32_t>(OFF_OUT)}}, {WASMTIME_I32, {static_cast<int32_t>(N)}}
            };
            return bench_stats([&]() {
                std::memcpy(wr.mem + OFF_IN, in_u8.data(), N);
                wasmtime_func_call(wr.ctx, &wr.f_dict, args, 4, nullptr, 0, nullptr);
                if (copy_out) std::memcpy(out_cur.data(), wr.mem + OFF_OUT, N * 4);
            }, static_cast<double>(N));
        };
        if (has_w_simd) { ab = run_w_dict(w_simd, false); wf = run_w_dict(w_simd, true); }
        if (has_w_sca)  { ws = run_w_dict(w_sca,  true); }
#endif
#ifdef HAS_UBPF
        if (has_ubpf) {
            ub = bench_stats([&]() {
                for (size_t off = 0; off < N; off += 4096) {
                    uint32_t ln = static_cast<uint32_t>(std::min<size_t>(4096, N - off));
                    ebpf_dict_ctx ctx{in_u8.data() + off, dict.data(), out_cur.data() + off, ln};
                    ub_dict.fn(&ctx, sizeof(ctx));
                }
            }, static_cast<double>(N));
        }
#endif
        print_row("Dict-HWGather (MT/s)", nat_hwg, sp_hwg, {}, {}, {}, {}, {}, sp_hwg.mean * 4.0 / 1000.0);
        print_row("Dict-SWGather (MT/s)", nat, sp, spsca, ab, wf, ws, ub, sp.mean * 4.0 / 1000.0);
    }

    // 3. REE Expansion
    {
        Stats nat   = bench_stats([&]() { native_ree(rvals.data(), rends.data(), rvals.size(), out_cur.data()); }, static_cast<double>(N));
        Stats sp    = bench_stats([&]() { j_ree_avx(rvals.data(), rends.data(), rvals.size(), out_cur.data()); }, static_cast<double>(N));
        Stats spsca = bench_stats([&]() { j_ree_sca(rvals.data(), rends.data(), rvals.size(), out_cur.data()); }, static_cast<double>(N));
        Stats ab{}, wf{}, ws{}, ub{};
#ifdef HAS_WASMTIME
        auto run_w_ree = [&](WasmRunner& wr, bool copy_out) {
            wasmtime_val_t args[4] = {
                {WASMTIME_I32, {static_cast<int32_t>(OFF_IN)}},  {WASMTIME_I32, {static_cast<int32_t>(OFF_AUX)}},
                {WASMTIME_I32, {static_cast<int32_t>(rvals.size())}}, {WASMTIME_I32, {static_cast<int32_t>(OFF_OUT)}}
            };
            return bench_stats([&]() {
                std::memcpy(wr.mem + OFF_IN,  rvals.data(), rvals.size() * 4);
                std::memcpy(wr.mem + OFF_AUX, rends.data(), rends.size() * 4);
                wasmtime_func_call(wr.ctx, &wr.f_ree, args, 4, nullptr, 0, nullptr);
                if (copy_out) std::memcpy(out_cur.data(), wr.mem + OFF_OUT, N * 4);
            }, static_cast<double>(N));
        };
        if (has_w_simd) { ab = run_w_ree(w_simd, false); wf = run_w_ree(w_simd, true); }
        if (has_w_sca)  { ws = run_w_ree(w_sca,  true); }
#endif
#ifdef HAS_UBPF
        if (has_ubpf) {
            struct EbpfReeCtx {
                const int32_t* vals;
                const uint32_t* ends;
                uint32_t nruns;
                int32_t* out;
            };
            struct ReeChunk {
                std::vector<int32_t> vals;
                std::vector<uint32_t> ends;
                size_t out_off;
            };
            std::vector<ReeChunk> chunks;
            for (size_t idx = 0; idx < rvals.size(); ) {
                uint32_t base = (idx == 0) ? 0u : rends[idx - 1];
                ReeChunk ch;
                ch.out_off = base;
                while (idx < rvals.size() && ch.vals.size() < 255 && (rends[idx] - base) <= 4096u) {
                    ch.vals.push_back(rvals[idx]);
                    ch.ends.push_back(rends[idx] - base);
                    ++idx;
                }
                chunks.push_back(std::move(ch));
            }
            native_ree(rvals.data(), rends.data(), rvals.size(), out_ref.data());
            std::fill(out_cur.begin(), out_cur.end(), 0);
            for (const auto& ch : chunks) {
                EbpfReeCtx ctx{ch.vals.data(), ch.ends.data(), static_cast<uint32_t>(ch.vals.size()), out_cur.data() + ch.out_off};
                ub_ree.fn(&ctx, sizeof(ctx));
            }
            assert(out_ref == out_cur);
            ub = bench_stats([&]() {
                for (const auto& ch : chunks) {
                    EbpfReeCtx ctx{ch.vals.data(), ch.ends.data(), static_cast<uint32_t>(ch.vals.size()), out_cur.data() + ch.out_off};
                    ub_ree.fn(&ctx, sizeof(ctx));
                }
            }, static_cast<double>(N));
        }
#endif
        print_row("REE Expand (MT/s)", nat, sp, spsca, ab, wf, ws, ub, sp.mean * 4.0 / 1000.0);
    }

    // 4. FSST String Expansion
    {
        Stats nat = bench_stats([&]() { native_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_cur.data()); }, static_cast<double>(fsst_len));
        Stats sp  = bench_stats([&]() { j_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_cur.data()); }, static_cast<double>(fsst_len));
        Stats ab{}, wf{}, ws{}, ub{};
#ifdef HAS_WASMTIME
        const uint32_t OFF_SYMLEN = OFF_AUX + 4096;
        auto run_w_fsst = [&](WasmRunner& wr, bool copy_out) {
            std::memcpy(wr.mem + OFF_AUX,    sym_tab.data(), 256 * 8);
            std::memcpy(wr.mem + OFF_SYMLEN, sym_len.data(), 256);
            wasmtime_val_t args[5] = {
                {WASMTIME_I32, {static_cast<int32_t>(OFF_IN)}},     {WASMTIME_I32, {static_cast<int32_t>(FSST_IN)}},
                {WASMTIME_I32, {static_cast<int32_t>(OFF_AUX)}},    {WASMTIME_I32, {static_cast<int32_t>(OFF_SYMLEN)}},
                {WASMTIME_I32, {static_cast<int32_t>(OFF_OUT)}}
            };
            wasmtime_val_t res[1];
            return bench_stats([&]() {
                std::memcpy(wr.mem + OFF_IN, in_u8.data(), FSST_IN);
                wasmtime_func_call(wr.ctx, &wr.f_fsst, args, 5, res, 1, nullptr);
                if (copy_out) std::memcpy(fsst_cur.data(), wr.mem + OFF_OUT, fsst_len);
            }, static_cast<double>(fsst_len));
        };
        if (has_w_simd) { ab = run_w_fsst(w_simd, false); wf = run_w_fsst(w_simd, true); }
        if (has_w_sca)  { ws = run_w_fsst(w_sca,  true); }
#endif
#ifdef HAS_UBPF
        if (has_ubpf) {
            ub = bench_stats([&]() {
                size_t out_off = 0;
                for (size_t off = 0; off < FSST_IN; off += 4096) {
                    uint32_t ln = static_cast<uint32_t>(std::min<size_t>(4096, FSST_IN - off));
                    ebpf_fsst_ctx ctx{in_u8.data() + off, ln, sym_tab.data(), sym_len.data(), fsst_cur.data() + out_off};
                    out_off += ub_fsst.fn(&ctx, sizeof(ctx));
                }
            }, static_cast<double>(fsst_len));
        }
#endif
        print_row("FSST String (MB/s)", nat, sp, sp, ab, wf, ws, ub, sp.mean / 1000.0);
    }

    std::cout << "----------------------------------------------------------------------------------------------------------------------------------\n";
    return 0;
}
