#include <cstdint>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <vector>
#include <sys/mman.h>
#include <wasm.h>
#include <wasmtime.h>

static void* mk_wx(const std::vector<uint8_t>& c) {
    void* m = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    std::memcpy(m, c.data(), c.size());
    mprotect(m, 4096, PROT_READ | PROT_EXEC);
    return m;
}

typedef void (*Bp8Fn)(const uint8_t*, int32_t*, size_t, int32_t);
typedef void (*Bp16Fn)(const uint16_t*, int32_t*, size_t, int32_t);
typedef void (*DictFn)(const uint8_t*, const int32_t*, int32_t*, size_t);
typedef void (*ReeFn)(const int32_t*, const uint32_t*, size_t, int32_t*);

static Bp8Fn  g_bp8  = nullptr;
static Bp16Fn g_bp16 = nullptr;
static DictFn g_dict = nullptr;
static ReeFn  g_ree  = nullptr;

static wasm_engine_t* g_weng = nullptr;
static wasmtime_store_t* g_wstore = nullptr;
static wasmtime_context_t* g_wctx = nullptr;
static wasmtime_module_t* g_wmod = nullptr;
static wasmtime_instance_t g_winst;
static uint8_t* g_wmem = nullptr;
static wasmtime_func_t g_wbp8, g_wbp16, g_wdict, g_wree;

static const uint32_t W_OFF_IN1  = 1u << 20;
static const uint32_t W_OFF_IN2  = 16u << 20;
static const uint32_t W_OFF_IN3  = 32u << 20;
static const uint32_t W_OFF_DICT = 48u << 20;
static const uint32_t W_OFF_RV   = 49u << 20;
static const uint32_t W_OFF_RE   = 52u << 20;
static const uint32_t W_OFF_O1   = 56u << 20;
static const uint32_t W_OFF_O2   = 80u << 20;
static const uint32_t W_OFF_O3   = 104u << 20;
static const uint32_t SLOT_STRIDE = 4u << 20; // 4MB per ring slot (fits 1M int32)

extern "C" {

int spned_init(const char* wasm_path) {
    if (!g_bp8) {
        g_bp8 = (Bp8Fn)mk_wx({
            0xc5,0xf9,0x6e,0xd1, 0xc4,0xe2,0x7d,0x58,0xd2,
            0x48,0x31,0xc9, 0x49,0x89,0xd0, 0x49,0x83,0xe0,0xf8,
            0x4c,0x39,0xc1, 0x73,0x15,
            0xc4,0xe2,0x7d,0x31,0x04,0x0f, 0xc5,0xfd,0xfe,0xc2,
            0xc5,0xfe,0x7f,0x04,0x8e, 0x48,0x83,0xc1,0x08, 0xeb,0xe6,
            0x48,0x39,0xd1, 0x73,0x14, 0x0f,0xb6,0x04,0x0f,
            0xc4,0xc1,0x79,0x7e,0xd1, 0x44,0x01,0xc8,
            0x89,0x04,0x8e, 0x48,0xff,0xc1, 0xeb,0xe7, 0xc5,0xf8,0x77, 0xc3
        });
        g_bp16 = (Bp16Fn)mk_wx({
            0xc5,0xf9,0x6e,0xd1,0xc4,0xe2,0x7d,0x58,0xd2,0x4d,0x31,0xc0,0x49,0x89,0xd1,
            0x49,0x83,0xe1,0xf8,0x4d,0x39,0xc8,0x73,0x16,0xc4,0xa2,0x7d,0x33,0x04,0x47,
            0xc5,0xfd,0xfe,0xc2,0xc4,0xa1,0x7e,0x7f,0x04,0x86,0x49,0x83,0xc0,0x08,0xeb,0xe5,
            0x49,0x39,0xd0,0x73,0x10,0x42,0x0f,0xb7,0x04,0x47,0x01,0xc8,0x42,0x89,0x04,0x86,
            0x49,0xff,0xc0,0xeb,0xeb,0xc5,0xf8,0x77,0xc3
        });
        g_dict = (DictFn)mk_wx({
            0x4d,0x31,0xc0,0x49,0x89,0xc9,0x49,0x83,0xe1,0xf8,0x4d,0x39,0xc8,0x73,0x77,
            0x42,0x0f,0xb6,0x04,0x07,0x46,0x0f,0xb6,0x54,0x07,0x01,0x46,0x0f,0xb6,0x5c,0x07,0x02,
            0xc5,0xf9,0x6e,0x04,0x86,0x42,0x0f,0xb6,0x44,0x07,0x03,
            0xc4,0xa3,0x79,0x22,0x04,0x96,0x01,0x46,0x0f,0xb6,0x54,0x07,0x04,
            0xc4,0xa3,0x79,0x22,0x04,0x9e,0x02,0x46,0x0f,0xb6,0x5c,0x07,0x05,
            0xc4,0xe3,0x79,0x22,0x04,0x86,0x03,0x42,0x0f,0xb6,0x44,0x07,0x06,
            0xc4,0xa1,0x79,0x6e,0x0c,0x96,0x46,0x0f,0xb6,0x54,0x07,0x07,
            0xc4,0xa3,0x71,0x22,0x0c,0x9e,0x01,0xc4,0xe3,0x71,0x22,0x0c,0x86,0x02,
            0xc4,0xa3,0x71,0x22,0x0c,0x96,0x03,0xc4,0xa1,0x7a,0x7f,0x04,0x82,
            0xc4,0xa1,0x7a,0x7f,0x4c,0x82,0x10,0x49,0x83,0xc0,0x08,0xeb,0x84,
            0x49,0x39,0xc8,0x73,0x11,0x42,0x0f,0xb6,0x04,0x07,0x8b,0x04,0x86,
            0x42,0x89,0x04,0x82,0x49,0xff,0xc0,0xeb,0xea,0xc3
        });
        g_ree = (ReeFn)mk_wx({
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
    if (!g_weng && wasm_path && wasm_path[0]) {
        std::ifstream f(wasm_path, std::ios::binary | std::ios::ate);
        if (!f) return 0;
        size_t sz = (size_t)f.tellg(); f.seekg(0);
        std::vector<uint8_t> bytes(sz); f.read((char*)bytes.data(), (std::streamsize)sz);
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
    uint32_t o1 = W_OFF_O1 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o2 = W_OFF_O2 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o3 = W_OFF_O3 + (slot & 3u) * SLOT_STRIDE;
    std::memcpy(g_wmem + W_OFF_IN1, c_qty, n);
    std::memcpy(g_wmem + W_OFF_IN2, c_disc, n);
    std::memcpy(g_wmem + W_OFF_DICT, dict_disc, 256 * 4);
    std::memcpy(g_wmem + W_OFF_RV, r_vals, nruns * 4);
    std::memcpy(g_wmem + W_OFF_RE, r_ends, nruns * 4);

    wasmtime_val_t a1[4] = {{WASMTIME_I32,{(int32_t)W_OFF_IN1}},{WASMTIME_I32,{(int32_t)o1}},{WASMTIME_I32,{(int32_t)n}},{WASMTIME_I32,{base_qty}}};
    wasmtime_val_t a2[4] = {{WASMTIME_I32,{(int32_t)W_OFF_IN2}},{WASMTIME_I32,{(int32_t)W_OFF_DICT}},{WASMTIME_I32,{(int32_t)o2}},{WASMTIME_I32,{(int32_t)n}}};
    wasmtime_val_t a3[4] = {{WASMTIME_I32,{(int32_t)W_OFF_RV}},{WASMTIME_I32,{(int32_t)W_OFF_RE}},{WASMTIME_I32,{(int32_t)nruns}},{WASMTIME_I32,{(int32_t)o3}}};
    wasmtime_func_call(g_wctx, &g_wbp8, a1, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wdict, a2, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wree, a3, 4, nullptr, 0, nullptr);

    if (copy_out) {
        std::memcpy(o_qty,  g_wmem + o1, n * 4);
        std::memcpy(o_disc, g_wmem + o2, n * 4);
        std::memcpy(o_date, g_wmem + o3, n * 4);
    } else if (out_ptrs_3) {
        out_ptrs_3[0] = (uint64_t)(uintptr_t)(g_wmem + o1);
        out_ptrs_3[1] = (uint64_t)(uintptr_t)(g_wmem + o2);
        out_ptrs_3[2] = (uint64_t)(uintptr_t)(g_wmem + o3);
    }
}

void wasm_decode_unsorted(const uint8_t* c_qty, int32_t base_qty,
                          const uint8_t* c_disc, const int32_t* dict_disc,
                          const uint16_t* c_day, int32_t base_day,
                          size_t n, uint32_t slot, int copy_out,
                          int32_t* o_qty, int32_t* o_disc, int32_t* o_day,
                          uint64_t* out_ptrs_3) {
    uint32_t o1 = W_OFF_O1 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o2 = W_OFF_O2 + (slot & 3u) * SLOT_STRIDE;
    uint32_t o3 = W_OFF_O3 + (slot & 3u) * SLOT_STRIDE;
    std::memcpy(g_wmem + W_OFF_IN1, c_qty, n);
    std::memcpy(g_wmem + W_OFF_IN2, c_disc, n);
    std::memcpy(g_wmem + W_OFF_IN3, c_day, n * 2);
    std::memcpy(g_wmem + W_OFF_DICT, dict_disc, 256 * 4);

    wasmtime_val_t a1[4] = {{WASMTIME_I32,{(int32_t)W_OFF_IN1}},{WASMTIME_I32,{(int32_t)o1}},{WASMTIME_I32,{(int32_t)n}},{WASMTIME_I32,{base_qty}}};
    wasmtime_val_t a2[4] = {{WASMTIME_I32,{(int32_t)W_OFF_IN2}},{WASMTIME_I32,{(int32_t)W_OFF_DICT}},{WASMTIME_I32,{(int32_t)o2}},{WASMTIME_I32,{(int32_t)n}}};
    wasmtime_val_t a3[4] = {{WASMTIME_I32,{(int32_t)W_OFF_IN3}},{WASMTIME_I32,{(int32_t)o3}},{WASMTIME_I32,{(int32_t)n}},{WASMTIME_I32,{base_day}}};
    wasmtime_func_call(g_wctx, &g_wbp8, a1, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wdict, a2, 4, nullptr, 0, nullptr);
    wasmtime_func_call(g_wctx, &g_wbp16, a3, 4, nullptr, 0, nullptr);

    if (copy_out) {
        std::memcpy(o_qty,  g_wmem + o1, n * 4);
        std::memcpy(o_disc, g_wmem + o2, n * 4);
        std::memcpy(o_day,  g_wmem + o3, n * 4);
    } else if (out_ptrs_3) {
        out_ptrs_3[0] = (uint64_t)(uintptr_t)(g_wmem + o1);
        out_ptrs_3[1] = (uint64_t)(uintptr_t)(g_wmem + o2);
        out_ptrs_3[2] = (uint64_t)(uintptr_t)(g_wmem + o3);
    }
}

}
