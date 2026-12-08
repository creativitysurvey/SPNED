#pragma once
#include <chrono>
#include <cstdint>
#include <fstream>
#include <string>
#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace spned {

enum class GatherPolicy : uint8_t {
    AUTO = 0,
    FORCE_SW_GATHER = 1,
    FORCE_HW_GATHER = 2
};

enum class SimdPolicy : uint8_t {
    AUTO_AVX2 = 0,
    FORCE_SCALAR = 1
};

struct CpuFeatures {
    bool has_avx2 = false;
    bool has_bmi2 = false;
    bool gds_mitigated = false;
    bool slow_hw_gather = false;
    std::string gds_status = "Unknown";

    static CpuFeatures detect() {
        CpuFeatures f;
#if defined(__x86_64__) || defined(_M_X64)
        __builtin_cpu_init();
        f.has_avx2 = (__builtin_cpu_supports("avx2") != 0);
        f.has_bmi2 = (__builtin_cpu_supports("bmi2") != 0);
#endif
        std::ifstream ifs("/sys/devices/system/cpu/vulnerabilities/gather_data_sampling");
        if (ifs) {
            std::string line;
            if (std::getline(ifs, line)) {
                f.gds_status = line;
                if (line.find("Mitigation") != std::string::npos ||
                    line.find("Vulnerable") != std::string::npos) {
                    f.gds_mitigated = (line.find("Mitigation") != std::string::npos);
                }
            }
        }
#if defined(__AVX2__)
        if (f.has_avx2 && !f.gds_mitigated) {
            alignas(32) int32_t tbl[256];
            alignas(32) int32_t idx[8] = {0, 31, 62, 93, 124, 155, 186, 217};
            for (int i = 0; i < 256; ++i) tbl[i] = i * 3 + 1;
            __m256i vidx = _mm256_load_si256(reinterpret_cast<const __m256i*>(idx));
            __m256i acc_hw = _mm256_setzero_si256();
            int64_t acc_sw = 0;
            // Warmup L1d/icache
            for (int r = 0; r < 256; ++r) {
                asm volatile("" : "+x"(vidx) : : "memory");
                acc_hw = _mm256_add_epi32(acc_hw, _mm256_i32gather_epi32(tbl, vidx, 4));
            }
            auto t0 = std::chrono::high_resolution_clock::now();
            for (int r = 0; r < 4096; ++r) {
                asm volatile("" : "+x"(vidx) : : "memory");
                acc_hw = _mm256_add_epi32(acc_hw, _mm256_i32gather_epi32(tbl, vidx, 4));
            }
            double hw_ns = std::chrono::duration<double, std::nano>(
                std::chrono::high_resolution_clock::now() - t0).count();
            asm volatile("" : : "x"(acc_hw) : "memory");

            auto t1 = std::chrono::high_resolution_clock::now();
            for (int r = 0; r < 4096; ++r) {
                asm volatile("" : "+x"(vidx) : : "memory");
                int32_t s = tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 0))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 1))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 2))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 3))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 4))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 5))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 6))]
                          + tbl[static_cast<uint32_t>(_mm256_extract_epi32(vidx, 7))];
                acc_sw += s;
            }
            double sw_ns = std::chrono::duration<double, std::nano>(
                std::chrono::high_resolution_clock::now() - t1).count();
            asm volatile("" : : "r"(acc_sw) : "memory");
            f.slow_hw_gather = (hw_ns > sw_ns * 1.15);
        }
#endif
        return f;
    }

    bool use_sw_gather(GatherPolicy gp) const {
        if (gp == GatherPolicy::FORCE_SW_GATHER) return true;
        if (gp == GatherPolicy::FORCE_HW_GATHER) return false;
        return gds_mitigated || slow_hw_gather;
    }

    bool use_avx2(SimdPolicy sp) const {
        return has_avx2 && (sp == SimdPolicy::AUTO_AVX2);
    }
};

} // namespace spned
