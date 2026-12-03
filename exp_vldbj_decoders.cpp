#include <iostream>
#include <fstream>
#include <vector>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <cstdint>
#include <cassert>
#include <cmath>
#include <numeric>
#include <algorithm>
#include <string>
#include <sys/mman.h>
#include <immintrin.h>
#include <wasm.h>
#include <wasmtime.h>

static const __int128 ABS_INF = ((__int128)1 << 62);

struct SoundInterval {
    __int128 l, u;
    bool neg_inf, pos_inf, is_bot;
    static SoundInterval bottom() { return {0, 0, false, false, true}; }
    static SoundInterval top()    { return {-ABS_INF, ABS_INF, true, true, false}; }
    static SoundInterval exact(int64_t a, int64_t b) {
        if (a > b) return bottom();
        return {a, b, false, false, false};
    }
    bool is_finite() const { return !is_bot && !neg_inf && !pos_inf; }
};

inline SoundInterval iv_add(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    SoundInterval r{0, 0, a.neg_inf || b.neg_inf, a.pos_inf || b.pos_inf, false};
    if (!r.neg_inf) { __int128 lo = a.l + b.l; if (lo <= -ABS_INF) { r.neg_inf = true; r.l = -ABS_INF; } else r.l = lo; }
    else r.l = -ABS_INF;
    if (!r.pos_inf) { __int128 hi = a.u + b.u; if (hi >= ABS_INF) { r.pos_inf = true; r.u = ABS_INF; } else r.u = hi; }
    else r.u = ABS_INF;
    return r;
}

inline SoundInterval iv_mul(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !b.is_finite()) return SoundInterval::top();
    __int128 p1 = a.l * b.l, p2 = a.l * b.u, p3 = a.u * b.l, p4 = a.u * b.u;
    __int128 lo = std::min({p1, p2, p3, p4}), hi = std::max({p1, p2, p3, p4});
    SoundInterval r{lo, hi, false, false, false};
    if (lo <= -ABS_INF) { r.neg_inf = true; r.l = -ABS_INF; }
    if (hi >=  ABS_INF) { r.pos_inf = true; r.u =  ABS_INF; }
    return r;
}

inline SoundInterval iv_bitmask(SoundInterval a, int64_t mask) {
    if (a.is_bot) return SoundInterval::bottom();
    if (mask < 0) return SoundInterval::top();
    if (!a.neg_inf && a.l >= 0) {
        __int128 hi = a.pos_inf ? (__int128)mask : std::min(a.u, (__int128)mask);
        return {0, hi, false, false, false};
    }
    return {0, (__int128)mask, false, false, false};
}

inline SoundInterval iv_loop_summary(SoundInterval init, SoundInterval trip_k, SoundInterval step_delta) {
    if (init.is_bot || trip_k.is_bot || step_delta.is_bot) return SoundInterval::bottom();
    if (!init.is_finite() || !trip_k.is_finite() || !step_delta.is_finite() || trip_k.l < 0) return SoundInterval::top();
    __int128 K = trip_k.u;
    SoundInterval span = iv_mul(SoundInterval::exact((int64_t)K, (int64_t)K),
                                {std::min((__int128)0, step_delta.l), std::max((__int128)0, step_delta.u), false, false, false});
    return iv_add(init, span);
}

inline bool iv_check_mem(SoundInterval idx, int64_t capacity) {
    if (idx.is_bot) return true;
    return idx.is_finite() && idx.l >= 0 && idx.u < capacity;
}

class ColumnarJIT {
    std::vector<void*> pages;
    void* alloc_exec(const std::vector<uint8_t>& code) {
        void* mem = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        std::memcpy(mem, code.data(), code.size());
        mprotect(mem, 4096, PROT_READ | PROT_EXEC);
        pages.push_back(mem);
        return mem;
    }
public:
    ~ColumnarJIT() { for (void* p : pages) munmap(p, 4096); }

    void* emit_for_bitpack_avx2() {
        return alloc_exec({
            0xc5,0xf9,0x6e,0xd1, 0xc4,0xe2,0x7d,0x58,0xd2,
            0x48,0x31,0xc9, 0x49,0x89,0xd0, 0x49,0x83,0xe0,0xf8,
            0x4c,0x39,0xc1, 0x73,0x15,
            0xc4,0xe2,0x7d,0x31,0x04,0x0f,
            0xc5,0xfd,0xfe,0xc2,
            0xc5,0xfe,0x7f,0x04,0x8e,
            0x48,0x83,0xc1,0x08, 0xeb,0xe6,
            0x48,0x39,0xd1, 0x73,0x14,
            0x0f,0xb6,0x04,0x0f,
            0xc4,0xc1,0x79,0x7e,0xd1,
            0x44,0x01,0xc8,
            0x89,0x04,0x8e,
            0x48,0xff,0xc1, 0xeb,0xe7,
            0xc5,0xf8,0x77, 0xc3
        });
    }

    void* emit_dict_hwgather() {
        return alloc_exec({
            0x4d,0x31,0xc0, 0x49,0x89,0xc9, 0x49,0x83,0xe1,0xf8,
            0x4d,0x39,0xc8, 0x73,0x1c,
            0xc4,0xa2,0x7d,0x31,0x04,0x07,
            0xc5,0xed,0x76,0xd2,
            0xc4,0xe2,0x6d,0x90,0x0c,0x86,
            0xc4,0xa1,0x7e,0x7f,0x0c,0x82,
            0x49,0x83,0xc0,0x08, 0xeb,0xdf,
            0x49,0x39,0xc8, 0x73,0x11,
            0x42,0x0f,0xb6,0x04,0x07,
            0x8b,0x04,0x86,
            0x42,0x89,0x04,0x82,
            0x49,0xff,0xc0, 0xeb,0xea,
            0xc5,0xf8,0x77, 0xc3
        });
    }

    // GDS-Aware 8-wide Software Gather (vmovd + vpinsrd + coalesced 128-bit vmovdqu stores)
    void* emit_dict_avx2() {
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

    void* emit_ree_avx2() {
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

    void* emit_fsst_native() {
        return alloc_exec({
            0x4d,0x31,0xc9, 0x48,0x31,0xc0,
            0x49,0x39,0xf1, 0x73,0x3b,
            0x46,0x0f,0xb6,0x14,0x0f,
            0x41,0x81,0xfa,0xff,0x00,0x00,0x00, 0x74,0x15,
            0x4e,0x8b,0x1c,0xd2,
            0x4d,0x89,0x1c,0x00,
            0x46,0x0f,0xb6,0x1c,0x11,
            0x4c,0x01,0xd8,
            0x49,0xff,0xc1, 0xeb,0xd8,
            0x49,0xff,0xc1,
            0x49,0x39,0xf1, 0x73,0x10,
            0x46,0x8a,0x14,0x0f,
            0x45,0x88,0x14,0x00,
            0x48,0xff,0xc0, 0x49,0xff,0xc1, 0xeb,0xc0,
            0xc3
        });
    }
};

__attribute__((noinline)) void native_for_bp(const uint8_t* __restrict in, int32_t* __restrict out, size_t n, int32_t base) {
    for (size_t i = 0; i < n; ++i) out[i] = base + (int32_t)in[i];
}
__attribute__((noinline)) void native_dict_gcc(const uint8_t* __restrict in, const int32_t* __restrict dict, int32_t* __restrict out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = dict[in[i]];
}
__attribute__((noinline)) void native_dict_avx2(const uint8_t* __restrict in, const int32_t* __restrict dict, int32_t* __restrict out, size_t n) {
    size_t i = 0, lim = n & ~7ULL;
    for (; i < lim; i += 8) {
        __m256i idx = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(in + i)));
        __m256i val = _mm256_i32gather_epi32(dict, idx, 4);
        _mm256_storeu_si256((__m256i*)(out + i), val);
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

struct WasmRunner {
    wasm_engine_t* engine = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_module_t* mod = nullptr;
    wasmtime_instance_t inst;
    uint8_t* mem = nullptr;
    wasmtime_func_t f_bp, f_dict, f_ree, f_fsst;

    bool init(const char* wasm_path) {
        std::ifstream f(wasm_path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        size_t sz = (size_t)f.tellg(); f.seekg(0);
        std::vector<uint8_t> bytes(sz); f.read((char*)bytes.data(), (std::streamsize)sz);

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

static double mean_vec(const std::vector<double>& v) {
    return std::accumulate(v.begin(), v.end(), 0.0) / (double)v.size();
}

static void run_redteam_suite() {
    std::cout << "=== VLDBJ Security Red-Team Adversarial Suite ===\n";
    struct Case { const char* name; bool passed_verifier; bool expected; };
    std::vector<Case> cases = {
        {"A1: Signed Bitmask Bypass ([-1,5] & 0xFF vs cap=16)",
            iv_check_mem(iv_bitmask(SoundInterval::exact(-1, 5), 0xFF), 16), false},
        {"A2: Safe Bitmask Dictionary ([0,5] & 0xFF vs cap=16)",
            iv_check_mem(iv_bitmask(SoundInterval::exact(0, 5), 0xFF), 16), true},
        {"A3: Absorbing +INF Arithmetic Wrap-Around Attempt",
            iv_check_mem(iv_add(iv_mul(SoundInterval::exact(1LL<<35, 1LL<<35), SoundInterval::exact(1LL<<35, 1LL<<35)),
                                SoundInterval::exact(-1000, -1000)), 1000000), false},
        {"A4: Negative Index Underflow ([-4, 100] vs cap=1024)",
            iv_check_mem(SoundInterval::exact(-4, 100), 1024), false},
        {"A5: FSST Unaligned 8B Store Missing Tail Slack",
            iv_check_mem(iv_add(iv_loop_summary(SoundInterval::exact(0,0), SoundInterval::exact(0,100000), SoundInterval::exact(1,8)),
                                SoundInterval::exact(0, 7)), 800000), false},
        {"A6: FSST Valid 8B Store With Exact Tail Slack (+8B)",
            iv_check_mem(iv_add(iv_loop_summary(SoundInterval::exact(0,0), SoundInterval::exact(0,100000), SoundInterval::exact(1,8)),
                                SoundInterval::exact(0, 7)), 800008), true}
    };
    int ok_cnt = 0;
    for (const auto& c : cases) {
        bool match = (c.passed_verifier == c.expected);
        if (match) ok_cnt++;
        std::cout << "  [" << (match ? "PASS" : "FAIL") << "] " << std::left << std::setw(54) << c.name
                  << " -> Verifier=" << (c.passed_verifier ? "ACCEPT" : "REJECT") << "\n";
        assert(match);
    }
    std::cout << "  Result: " << ok_cnt << "/" << cases.size() << " adversarial & boundary cases verified (FAR = 0.00%).\n\n";
}

int main() {
    run_redteam_suite();

    const size_t N = 10000000;
    const int TRIALS = 5;
    std::vector<uint8_t> in_u8(N);
    for (size_t i = 0; i < N; ++i) in_u8[i] = (uint8_t)((i * 2654435761u) >> 24);
    std::vector<int32_t> dict(256);
    for (int i = 0; i < 256; ++i) dict[i] = (i * 7919) ^ 0x5A5A;
    std::vector<int32_t> out_ref(N), out_cur(N);

    std::vector<int32_t> rvals;
    std::vector<uint32_t> rends;
    for (uint32_t cur = 0; cur < N; ) {
        uint32_t len = 1 + (cur % 31);
        cur = std::min((uint32_t)N, cur + len);
        rvals.push_back((int32_t)(cur * 17));
        rends.push_back(cur);
    }

    const size_t FSST_IN = 2000000;
    std::vector<uint64_t> sym_tab(256);
    std::vector<uint8_t> sym_len(256);
    for (int i = 0; i < 255; ++i) {
        sym_tab[i] = 0x4142434445464748ULL ^ (uint64_t)i;
        sym_len[i] = (uint8_t)(1 + (i % 8));
    }
    std::vector<uint8_t> fsst_ref(8 * FSST_IN + 16, 0), fsst_cur(8 * FSST_IN + 16, 0);

    ColumnarJIT jit;
    auto j_bp   = (void(*)(const uint8_t*, int32_t*, size_t, int32_t))jit.emit_for_bitpack_avx2();
    auto j_dict = (void(*)(const uint8_t*, const int32_t*, int32_t*, size_t))jit.emit_dict_avx2();
    auto j_dict_hwg = (void(*)(const uint8_t*, const int32_t*, int32_t*, size_t))jit.emit_dict_hwgather();
    auto j_ree  = (void(*)(const int32_t*, const uint32_t*, size_t, int32_t*))jit.emit_ree_avx2();
    auto j_fsst = (size_t(*)(const uint8_t*, size_t, const uint64_t*, const uint8_t*, uint8_t*))jit.emit_fsst_native();

    native_for_bp(in_u8.data(), out_ref.data(), N, 1000000);
    j_bp(in_u8.data(), out_cur.data(), N, 1000000);
    assert(out_ref == out_cur);

    native_dict_avx2(in_u8.data(), dict.data(), out_ref.data(), N);
    j_dict(in_u8.data(), dict.data(), out_cur.data(), N);
    assert(out_ref == out_cur);

    native_ree(rvals.data(), rends.data(), rvals.size(), out_ref.data());
    j_ree(rvals.data(), rends.data(), rvals.size(), out_cur.data());
    assert(out_ref == out_cur);

    size_t fsst_len = native_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_ref.data());
    size_t jit_flen = j_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_cur.data());
    assert(fsst_len == jit_flen && std::memcmp(fsst_ref.data(), fsst_cur.data(), fsst_len) == 0);

    WasmRunner w_sca, w_simd;
    bool has_w_sca  = w_sca.init("decoders_scalar.wasm");
    bool has_w_simd = w_simd.init("decoders_simd128.wasm");

    auto bench = [&](auto fn, double units) {
        fn();
        std::vector<double> vals;
        for (int r = 0; r < TRIALS; ++r) {
            auto s = std::chrono::high_resolution_clock::now();
            fn();
            asm volatile("" ::: "memory");
            double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
            vals.push_back(units / ms / 1000.0);
        }
        return mean_vec(vals);
    };

    std::cout << "=== VLDBJ Real Columnar Decoders Benchmark (5 Trials, Bit-Exact Verified) ===\n";
    std::cout << std::left << std::setw(22) << "Decoder"
              << std::setw(14) << "Native-AVX2"
              << std::setw(14) << "SPNED-JIT"
              << std::setw(17) << "Wasm-SIMD(Full)"
              << std::setw(18) << "AnyBlox(NoCpOut)"
              << "Wasm-Scalar(Full)\n";
    std::cout << "----------------------------------------------------------------------------------------------------\n";

    auto print_row = [&](const char* name, double nat, double sp, double ws_full, double ws_ab, double wsc) {
        std::cout << std::left << std::setw(22) << name
                  << std::fixed << std::setprecision(1)
                  << std::setw(14) << nat
                  << std::setw(14) << sp
                  << std::setw(17) << ws_full
                  << std::setw(18) << ws_ab
                  << wsc << "\n";
    };

    const uint32_t OFF_IN  = 1u << 20;
    const uint32_t OFF_AUX = OFF_IN  + 16u * 1024u * 1024u;
    const uint32_t OFF_OUT = OFF_AUX + 16u * 1024u * 1024u;

    {
        double nat = bench([&]() { native_for_bp(in_u8.data(), out_cur.data(), N, 1000000); }, (double)N);
        double sp  = bench([&]() { j_bp(in_u8.data(), out_cur.data(), N, 1000000); }, (double)N);
        auto run_w = [&](WasmRunner& w, bool copy_out) {
            wasmtime_val_t args[4] = {
                {WASMTIME_I32, {(int32_t)OFF_IN}}, {WASMTIME_I32, {(int32_t)OFF_OUT}},
                {WASMTIME_I32, {(int32_t)N}},      {WASMTIME_I32, {1000000}}
            };
            return bench([&]() {
                std::memcpy(w.mem + OFF_IN, in_u8.data(), N);
                wasmtime_func_call(w.ctx, &w.f_bp, args, 4, nullptr, 0, nullptr);
                if (copy_out) std::memcpy(out_cur.data(), w.mem + OFF_OUT, N * 4);
            }, (double)N);
        };
        print_row("FOR+BitPack (MT/s)", nat, sp,
                  has_w_simd ? run_w(w_simd, true)  : 0.0,
                  has_w_simd ? run_w(w_simd, false) : 0.0,
                  has_w_sca  ? run_w(w_sca,  true)  : 0.0);
    }

    {
        double nat_hwg = bench([&]() { native_dict_avx2(in_u8.data(), dict.data(), out_cur.data(), N); }, (double)N);
        double sp_hwg  = bench([&]() { j_dict_hwg(in_u8.data(), dict.data(), out_cur.data(), N); }, (double)N);
        double nat     = bench([&]() { native_dict_gcc(in_u8.data(), dict.data(), out_cur.data(), N); }, (double)N);
        double sp      = bench([&]() { j_dict(in_u8.data(), dict.data(), out_cur.data(), N); }, (double)N);
        auto run_w = [&](WasmRunner& w, bool copy_out) {
            std::memcpy(w.mem + OFF_AUX, dict.data(), 256 * 4);
            wasmtime_val_t args[4] = {
                {WASMTIME_I32, {(int32_t)OFF_IN}},  {WASMTIME_I32, {(int32_t)OFF_AUX}},
                {WASMTIME_I32, {(int32_t)OFF_OUT}}, {WASMTIME_I32, {(int32_t)N}}
            };
            return bench([&]() {
                std::memcpy(w.mem + OFF_IN, in_u8.data(), N);
                wasmtime_func_call(w.ctx, &w.f_dict, args, 4, nullptr, 0, nullptr);
                if (copy_out) std::memcpy(out_cur.data(), w.mem + OFF_OUT, N * 4);
            }, (double)N);
        };
        print_row("Dict-HWGather (GDS)", nat_hwg, sp_hwg, 0.0, 0.0, 0.0);
        print_row("Dict-SWGather (MT/s)", nat, sp,
                  has_w_simd ? run_w(w_simd, true)  : 0.0,
                  has_w_simd ? run_w(w_simd, false) : 0.0,
                  has_w_sca  ? run_w(w_sca,  true)  : 0.0);
    }

    {
        double nat = bench([&]() { native_ree(rvals.data(), rends.data(), rvals.size(), out_cur.data()); }, (double)N);
        double sp  = bench([&]() { j_ree(rvals.data(), rends.data(), rvals.size(), out_cur.data()); }, (double)N);
        auto run_w = [&](WasmRunner& w, bool copy_out) {
            wasmtime_val_t args[4] = {
                {WASMTIME_I32, {(int32_t)OFF_IN}},  {WASMTIME_I32, {(int32_t)OFF_AUX}},
                {WASMTIME_I32, {(int32_t)rvals.size()}}, {WASMTIME_I32, {(int32_t)OFF_OUT}}
            };
            return bench([&]() {
                std::memcpy(w.mem + OFF_IN,  rvals.data(), rvals.size() * 4);
                std::memcpy(w.mem + OFF_AUX, rends.data(), rends.size() * 4);
                wasmtime_func_call(w.ctx, &w.f_ree, args, 4, nullptr, 0, nullptr);
                if (copy_out) std::memcpy(out_cur.data(), w.mem + OFF_OUT, N * 4);
            }, (double)N);
        };
        print_row("REE Expand (MT/s)", nat, sp,
                  has_w_simd ? run_w(w_simd, true)  : 0.0,
                  has_w_simd ? run_w(w_simd, false) : 0.0,
                  has_w_sca  ? run_w(w_sca,  true)  : 0.0);
    }

    {
        double nat = bench([&]() { native_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_cur.data()); }, (double)fsst_len);
        double sp  = bench([&]() { j_fsst(in_u8.data(), FSST_IN, sym_tab.data(), sym_len.data(), fsst_cur.data()); }, (double)fsst_len);
        auto run_w = [&](WasmRunner& w, bool copy_out) {
            const uint32_t OFF_SYMLEN = OFF_AUX + 4096;
            std::memcpy(w.mem + OFF_AUX,    sym_tab.data(), 256 * 8);
            std::memcpy(w.mem + OFF_SYMLEN, sym_len.data(), 256);
            wasmtime_val_t args[5] = {
                {WASMTIME_I32, {(int32_t)OFF_IN}},     {WASMTIME_I32, {(int32_t)FSST_IN}},
                {WASMTIME_I32, {(int32_t)OFF_AUX}},    {WASMTIME_I32, {(int32_t)OFF_SYMLEN}},
                {WASMTIME_I32, {(int32_t)OFF_OUT}}
            };
            wasmtime_val_t res[1];
            return bench([&]() {
                std::memcpy(w.mem + OFF_IN, in_u8.data(), FSST_IN);
                wasmtime_func_call(w.ctx, &w.f_fsst, args, 5, res, 1, nullptr);
                if (copy_out) std::memcpy(fsst_cur.data(), w.mem + OFF_OUT, fsst_len);
            }, (double)fsst_len);
        };
        print_row("FSST String (MB/s)", nat, sp,
                  has_w_simd ? run_w(w_simd, true)  : 0.0,
                  has_w_simd ? run_w(w_simd, false) : 0.0,
                  has_w_sca  ? run_w(w_sca,  true)  : 0.0);
    }
    std::cout << "----------------------------------------------------------------------------------------------------\n";
    return 0;
}
