typedef unsigned char uint8_t;
typedef int int32_t;
typedef unsigned int uint32_t;

void for_bp(uint32_t in_off, uint32_t out_off, uint32_t n, int32_t base) {
    const uint8_t* __restrict in = (const uint8_t*)in_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = base + (int32_t)in[i];
    }
}

void dict_decode(uint32_t in_off, uint32_t dict_off, uint32_t out_off, uint32_t n) {
    const uint8_t* __restrict in = (const uint8_t*)in_off;
    const int32_t* __restrict dict = (const int32_t*)dict_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = dict[in[i]];
    }
}

void ree_decode(uint32_t vals_off, uint32_t ends_off, uint32_t nruns, uint32_t out_off) {
    const int32_t* __restrict vals = (const int32_t*)vals_off;
    const uint32_t* __restrict ends = (const uint32_t*)ends_off;
    int32_t* __restrict out = (int32_t*)out_off;
    uint32_t pos = 0;
    for (uint32_t r = 0; r < nruns; ++r) {
        uint32_t end = ends[r];
        int32_t v = vals[r];
        while (pos < end) out[pos++] = v;
    }
}
