typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;

void transform_vec(uint32_t ptr_off, uint32_t n) {
    int32_t* __restrict arr = (int32_t*)ptr_off;
    for (uint32_t i = 0; i < n; ++i) {
        arr[i] = (arr[i] + 10) * 2;
    }
}

void for_bp4(uint32_t in_off, uint32_t out_off, uint32_t n, int32_t base) {
    const uint8_t* __restrict in = (const uint8_t*)in_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t b = in[i >> 1];
        out[i] = base + (int32_t)((i & 1) ? (b >> 4) : (b & 0x0F));
    }
}

void for_bp8(uint32_t in_off, uint32_t out_off, uint32_t n, int32_t base) {
    const uint8_t* __restrict in = (const uint8_t*)in_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) out[i] = base + (int32_t)in[i];
}

void for_bp12(uint32_t in_off, uint32_t out_off, uint32_t n, int32_t base) {
    const uint8_t* __restrict in = (const uint8_t*)in_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t bo = (i * 3) >> 1;
        uint32_t v = (uint32_t)in[bo] | ((uint32_t)in[bo + 1] << 8);
        out[i] = base + (int32_t)((i & 1) ? ((v >> 4) & 0xFFF) : (v & 0xFFF));
    }
}

void for_bp16(uint32_t in_off, uint32_t out_off, uint32_t n, int32_t base) {
    const uint16_t* __restrict in = (const uint16_t*)in_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) out[i] = base + (int32_t)in[i];
}

void for_bp24(uint32_t in_off, uint32_t out_off, uint32_t n, int32_t base) {
    const uint8_t* __restrict in = (const uint8_t*)in_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t bo = i * 3;
        uint32_t v = (uint32_t)in[bo] | ((uint32_t)in[bo + 1] << 8) | ((uint32_t)in[bo + 2] << 16);
        out[i] = base + (int32_t)v;
    }
}

void dict32_decode(uint32_t in_off, uint32_t dict_off, uint32_t out_off, uint32_t n) {
    const uint32_t* __restrict in = (const uint32_t*)in_off;
    const int32_t* __restrict dict = (const int32_t*)dict_off;
    int32_t* __restrict out = (int32_t*)out_off;
    for (uint32_t i = 0; i < n; ++i) out[i] = dict[in[i]];
}
