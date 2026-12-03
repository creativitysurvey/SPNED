typedef unsigned char uint8_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;

struct bp_ctx { const uint8_t* in; int32_t* out; uint32_t n; int32_t base; };
struct dict_ctx { const uint8_t* in; const int32_t* dict; int32_t* out; uint32_t n; };
struct ree_ctx { const int32_t* vals; const uint32_t* ends; uint32_t nruns; int32_t* out; };
struct fsst_ctx { const uint8_t* in; uint32_t in_len; const uint64_t* tab; const uint8_t* len; uint8_t* out; };

__attribute__((section("spned_bp"), used))
uint64_t ebpf_for_bp(struct bp_ctx* c) {
    for (uint32_t i = 0; i < 4096; ++i) {
        if (i >= c->n) break;
        c->out[i] = c->base + (int32_t)c->in[i];
    }
    return 0;
}

__attribute__((section("spned_dict"), used))
uint64_t ebpf_dict(struct dict_ctx* c) {
    for (uint32_t i = 0; i < 4096; ++i) {
        if (i >= c->n) break;
        uint32_t s = c->in[i] & 0xFF;
        c->out[i] = c->dict[s];
    }
    return 0;
}

__attribute__((section("spned_ree"), used))
uint64_t ebpf_ree(struct ree_ctx* c) {
    uint32_t pos = 0;
    for (uint32_t r = 0; r < 256; ++r) {
        if (r >= c->nruns) break;
        uint32_t end = c->ends[r];
        if (end > 4096) break;
        int32_t v = c->vals[r];
        for (uint32_t k = 0; k < 64; ++k) {
            if (pos >= end) break;
            c->out[pos++] = v;
        }
    }
    return pos;
}

__attribute__((section("spned_fsst"), used))
uint64_t ebpf_fsst(struct fsst_ctx* c) {
    uint32_t o = 0;
    for (uint32_t i = 0; i < 4096; ++i) {
        if (i >= c->in_len) break;
        uint8_t code = c->in[i];
        if (code == 0xFF) {
            if (i + 1 < c->in_len) c->out[o++] = c->in[++i];
        } else {
            uint64_t w = c->tab[code];
            __builtin_memcpy(c->out + o, &w, 8);
            o += c->len[code] & 7;
        }
    }
    return o;
}
