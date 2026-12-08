#include "spned/spned_compiler.hpp"
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <vector>

#ifdef HAS_WASMTIME
#include <wasm.h>
#include <wasmtime.h>
#endif

using namespace spned;

typedef void (*Bp8Fn)(const uint8_t*, int32_t*, size_t, int32_t);
typedef void (*Bp16Fn)(const uint16_t*, int32_t*, size_t, int32_t);
typedef void (*DictFn)(const uint8_t*, const int32_t*, int32_t*, size_t);
typedef void (*ReeFn)(const int32_t*, const uint32_t*, size_t, int32_t*);

static SpnedEngine* g_eng = nullptr;
static Bp8Fn  g_bp8  = nullptr;
static Bp16Fn g_bp16 = nullptr;
static DictFn g_dict = nullptr;
static ReeFn  g_ree  = nullptr;

#ifdef HAS_WASMTIME
static wasm_engine_t* g_weng = nullptr;
static wasmtime_store_t* g_wstore = nullptr;
static wasmtime_context_t* g_wctx = nullptr;
static wasmtime_module_t* g_wmod = nullptr;
static wasmtime_instance_t g_winst{};
static uint8_t* g_wmem = nullptr;
static wasmtime_func_t g_wbp8{}, g_wbp16{}, g_wdict{}, g_wree{};

static const uint32_t W_OFF_IN1  = 1u << 20;
static const uint32_t W_OFF_IN2  = 16u << 20;
static const uint32_t W_OFF_IN3  = 32u << 20;
static const uint32_t W_OFF_DICT = 48u << 20;
static const uint32_t W_OFF_RV   = 49u << 20;
static const uint32_t W_OFF_RE   = 52u << 20;
static const uint32_t W_OFF_O1   = 56u << 20;
static const uint32_t W_OFF_O2   = 80u << 20;
static const uint32_t W_OFF_O3   = 104u << 20;
static const uint32_t SLOT_STRIDE = 4u << 20;
#endif

extern "C" {

int spned_init(const char* wasm_path) {
    if (!g_eng) {
        g_eng = new SpnedEngine();
        const int64_t MAX_RG = 262144;
        BufferContract c_bp;
        c_bp.buf_capacities = {{"in", MAX_RG}, {"out", MAX_RG}};
        c_bp.param_intervals = {{"n", SoundInterval::exact(0, MAX_RG)},
                                {"base", SoundInterval::exact(-1000000, 1000000)}};
        auto r8  = g_eng->compile_or_get(load_dsl_file("dsl/for_bp8.dsl"),  c_bp);
        auto r16 = g_eng->compile_or_get(load_dsl_file("dsl/for_bp16.dsl"), c_bp);

        BufferContract c_dict;
        c_dict.buf_capacities = {{"in", MAX_RG}, {"dict", 256}, {"out", MAX_RG}};
        c_dict.param_intervals = {{"n", SoundInterval::exact(0, MAX_RG)}};
        auto rd = g_eng->compile_or_get(load_dsl_file("dsl/dict_u8.dsl"), c_dict);

        BufferContract c_ree;
        c_ree.buf_capacities = {{"vals", MAX_RG}, {"ends", MAX_RG}, {"out", MAX_RG}};
        c_ree.param_intervals = {{"nruns", SoundInterval::exact(0, MAX_RG)}};
        auto rr = g_eng->compile_or_get(load_dsl_file("dsl/ree.dsl"), c_ree);

        if (!(r8.verified && r16.verified && rd.verified && rr.verified)) return 0;
        g_bp8  = reinterpret_cast<Bp8Fn>(r8.fn_ptr);
        g_bp16 = reinterpret_cast<Bp16Fn>(r16.fn_ptr);
        g_dict = reinterpret_cast<DictFn>(rd.fn_ptr);
        g_ree  = reinterpret_cast<ReeFn>(rr.fn_ptr);
    }
#ifdef HAS_WASMTIME
    if (!g_weng && wasm_path && wasm_path[0]) {
        std::ifstream f(wasm_path, std::ios::binary | std::ios::ate);
        if (!f) return 0;
        size_t sz = static_cast<size_t>(f.tellg()); f.seekg(0);
        std::vector<uint8_t> bytes(sz);
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
        g_weng = wasm_engine_new();
        g_wstore = wasmtime_store_new(g_weng, nullptr, nullptr);
        g_wctx = wasmtime_store_context(g_wstore);
        if (wasmtime_module_new(g_weng, bytes.data(), bytes.size(), &g_wmod) != nullptr) return 0;
        if (wasmtime_instance_new(g_wctx, g_wmod, nullptr, 0, &g_winst, nullptr) != nullptr) return 0;
        wasmtime_extern_t e;
        if (!wasmtime_instance_export_get(g_wctx, &g_winst, "memory", 6, &e)) return 0;
        g_wmem = wasmtime_memory_data(g_wctx, &e.of.memory);
        auto gf = [&](const char* nm, wasmtime_func_t& dst) {
            wasmtime_extern_t ex;
            bool ok = wasmtime_instance_export_get(g_wctx, &g_winst, nm, std::strlen(nm), &ex);
            if (ok) dst = ex.of.func;
            return ok;
        };
        if (!(gf("for_bp", g_wbp8) && gf("for_bp16", g_wbp16) && gf("dict_decode", g_wdict) && gf("ree_decode", g_wree))) return 0;
    }
#else
    (void)wasm_path;
#endif
    return 1;
}

void spned_decode_sorted(const uint8_t* c_qty, int32_t base_qty,
                         const uint8_t* c_disc, const int32_t* dict_disc,
                         const int32_t* r_vals, const uint32_t* r_ends, size_t nruns,
                         size_t n, int32_t* o_qty, int32_t* o_disc, int32_t* o_date) {
    g_bp8(c_qty, o_qty, n, base_qty);
    g_dict(c_disc, dict_disc, o_disc, n);
    g_ree(r_vals, r_ends, nruns, o_date);
}

void spned_decode_unsorted(const uint8_t* c_qty, int32_t base_qty,
                           const uint8_t* c_disc, const int32_t* dict_disc,
                           const uint16_t* c_day, int32_t base_day,
                           size_t n, int32_t* o_qty, int32_t* o_disc, int32_t* o_day) {
    g_bp8(c_qty, o_qty, n, base_qty);
    g_dict(c_disc, dict_disc, o_disc, n);
    g_bp16(c_day, o_day, n, base_day);
}

void wasm_decode_sorted(const uint8_t* c_qty, int32_t base_qty,
                        const uint8_t* c_disc, const int32_t* dict_disc,
                        const int32_t* r_vals, const uint32_t* r_ends, size_t nruns,
                        size_t n, uint32_t slot, int copy_out,
                        int32_t* o_qty, int32_t* o_disc, int32_t* o_date,
                        uint64_t* out_ptrs_3) {
#ifdef HAS_WASMTIME
    uint32_t o1 = W_OFF_O1 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o2 = W_OFF_O2 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o3 = W_OFF_O3 + (slot & 3u) * SLOT_STRIDE;
    std::memcpy(g_wmem + W_OFF_IN1, c_qty, n);
    std::memcpy(g_wmem + W_OFF_IN2, c_disc, n);
    std::memcpy(g_wmem + W_OFF_DICT, dict_disc, 256 * 4);
    std::memcpy(g_wmem + W_OFF_RV, r_vals, nruns * 4);
    std::memcpy(g_wmem + W_OFF_RE, r_ends, nruns * 4);

    wasmtime_val_t a1[4] = {{WASMTIME_I32,{static_cast<int32_t>(W_OFF_IN1)}},{WASMTIME_I32,{static_cast<int32_t>(o1)}},{WASMTIME_I32,{static_cast<int32_t>(n)}},{WASMTIME_I32,{base_qty}}};
    wasmtime_val_t a2[4] = {{WASMTIME_I32,{static_cast<int32_t>(W_OFF_IN2)}},{WASMTIME_I32,{static_cast<int32_t>(W_OFF_DICT)}},{WASMTIME_I32,{static_cast<int32_t>(o2)}},{WASMTIME_I32,{static_cast<int32_t>(n)}}};
    wasmtime_val_t a3[4] = {{WASMTIME_I32,{static_cast<int32_t>(W_OFF_RV)}},{WASMTIME_I32,{static_cast<int32_t>(W_OFF_RE)}},{WASMTIME_I32,{static_cast<int32_t>(nruns)}},{WASMTIME_I32,{static_cast<int32_t>(o3)}}};
    wasmtime_func_call(g_wctx, &g_wbp8, a1, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wdict, a2, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wree, a3, 4, nullptr, 0, nullptr);

    if (copy_out) {
        std::memcpy(o_qty,  g_wmem + o1, n * 4);
        std::memcpy(o_disc, g_wmem + o2, n * 4);
        std::memcpy(o_date, g_wmem + o3, n * 4);
    } else if (out_ptrs_3) {
        out_ptrs_3[0] = reinterpret_cast<uint64_t>(g_wmem + o1);
        out_ptrs_3[1] = reinterpret_cast<uint64_t>(g_wmem + o2);
        out_ptrs_3[2] = reinterpret_cast<uint64_t>(g_wmem + o3);
    }
#else
    (void)c_qty; (void)base_qty; (void)c_disc; (void)dict_disc; (void)r_vals; (void)r_ends;
    (void)nruns; (void)n; (void)slot; (void)copy_out; (void)o_qty; (void)o_disc; (void)o_date; (void)out_ptrs_3;
#endif
}

void wasm_decode_unsorted(const uint8_t* c_qty, int32_t base_qty,
                          const uint8_t* c_disc, const int32_t* dict_disc,
                          const uint16_t* c_day, int32_t base_day,
                          size_t n, uint32_t slot, int copy_out,
                          int32_t* o_qty, int32_t* o_disc, int32_t* o_day,
                          uint64_t* out_ptrs_3) {
#ifdef HAS_WASMTIME
    uint32_t o1 = W_OFF_O1 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o2 = W_OFF_O2 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o3 = W_OFF_O3 + (slot & 3u) * SLOT_STRIDE;
    std::memcpy(g_wmem + W_OFF_IN1, c_qty, n);
    std::memcpy(g_wmem + W_OFF_IN2, c_disc, n);
    std::memcpy(g_wmem + W_OFF_IN3, c_day, n * 2);
    std::memcpy(g_wmem + W_OFF_DICT, dict_disc, 256 * 4);

    wasmtime_val_t a1[4] = {{WASMTIME_I32,{static_cast<int32_t>(W_OFF_IN1)}},{WASMTIME_I32,{static_cast<int32_t>(o1)}},{WASMTIME_I32,{static_cast<int32_t>(n)}},{WASMTIME_I32,{base_qty}}};
    wasmtime_val_t a2[4] = {{WASMTIME_I32,{static_cast<int32_t>(W_OFF_IN2)}},{WASMTIME_I32,{static_cast<int32_t>(W_OFF_DICT)}},{WASMTIME_I32,{static_cast<int32_t>(o2)}},{WASMTIME_I32,{static_cast<int32_t>(n)}}};
    wasmtime_val_t a3[4] = {{WASMTIME_I32,{static_cast<int32_t>(W_OFF_IN3)}},{WASMTIME_I32,{static_cast<int32_t>(o3)}},{WASMTIME_I32,{static_cast<int32_t>(n)}},{WASMTIME_I32,{base_day}}};
    wasmtime_func_call(g_wctx, &g_wbp8, a1, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wdict, a2, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wbp16, a3, 4, nullptr, 0, nullptr);

    if (copy_out) {
        std::memcpy(o_qty,  g_wmem + o1, n * 4);
        std::memcpy(o_disc, g_wmem + o2, n * 4);
        std::memcpy(o_day,  g_wmem + o3, n * 4);
    } else if (out_ptrs_3) {
        out_ptrs_3[0] = reinterpret_cast<uint64_t>(g_wmem + o1);
        out_ptrs_3[1] = reinterpret_cast<uint64_t>(g_wmem + o2);
        out_ptrs_3[2] = reinterpret_cast<uint64_t>(g_wmem + o3);
    }
#else
    (void)c_qty; (void)base_qty; (void)c_disc; (void)dict_disc; (void)c_day; (void)base_day;
    (void)n; (void)slot; (void)copy_out; (void)o_qty; (void)o_disc; (void)o_day; (void)out_ptrs_3;
#endif
}

}
