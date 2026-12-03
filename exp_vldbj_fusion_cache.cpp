#include <iostream>
#include <vector>
#include <thread>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <cstdint>
#include <cassert>
#include <numeric>
#include <sys/mman.h>
#include <pthread.h>

static void* emit_wx_page(const std::vector<uint8_t>& code) {
    void* mem = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    std::memcpy(mem, code.data(), code.size());
    mprotect(mem, 4096, PROT_READ | PROT_EXEC);
    return mem;
}

static const std::vector<uint8_t> CODE_DICT_SWG = {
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
};

static const std::vector<uint8_t> CODE_FUSED_BP_DICT = {
    0x53,0x4d,0x31,0xc9,0x49,0x89,0xca,0x49,0x83,0xe2,0xf8,0xc4,0xc1,0x79,0x6e,0xd0,
    0xc5,0xf9,0x70,0xd2,0x00,0x4d,0x39,0xd1,0x0f,0x83,0x82,0x00,0x00,0x00,
    0x42,0x0f,0xb6,0x04,0x0f,0x46,0x0f,0xb6,0x5c,0x0f,0x01,0x42,0x0f,0xb6,0x5c,0x0f,0x02,
    0xc5,0xf9,0x6e,0x04,0x86,0x42,0x0f,0xb6,0x44,0x0f,0x03,
    0xc4,0xa3,0x79,0x22,0x04,0x9e,0x01,0x46,0x0f,0xb6,0x5c,0x0f,0x04,
    0xc4,0xe3,0x79,0x22,0x04,0x9e,0x02,0x42,0x0f,0xb6,0x5c,0x0f,0x05,
    0xc4,0xe3,0x79,0x22,0x04,0x86,0x03,0x42,0x0f,0xb6,0x44,0x0f,0x06,
    0xc4,0xa1,0x79,0x6e,0x0c,0x9e,0x46,0x0f,0xb6,0x5c,0x0f,0x07,
    0xc4,0xe3,0x71,0x22,0x0c,0x9e,0x01,0xc4,0xe3,0x71,0x22,0x0c,0x86,0x02,
    0xc4,0xa3,0x71,0x22,0x0c,0x9e,0x03,0xc5,0xf9,0xfe,0xc2,0xc5,0xf1,0xfe,0xca,
    0xc4,0xa1,0x7a,0x7f,0x04,0x8a,0xc4,0xa1,0x7a,0x7f,0x4c,0x8a,0x10,
    0x49,0x83,0xc1,0x08,0xe9,0x75,0xff,0xff,0xff,
    0x49,0x39,0xc9,0x73,0x14,0x42,0x0f,0xb6,0x04,0x0f,0x8b,0x04,0x86,
    0x44,0x01,0xc0,0x42,0x89,0x04,0x8a,0x49,0xff,0xc1,0xeb,0xe7,0x5b,0xc3
};

static void pin_thread(int id) {
    cpu_set_t cs; CPU_ZERO(&cs);
    unsigned int hw = std::thread::hardware_concurrency();
    CPU_SET(id % (hw ? hw : 64), &cs);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
}

int main() {
    std::cout << "=== VLDBJ Round 2A: Cascading Loop Fusion Ablation (10M Tuples, 5 Trials) ===\n";
    const size_t N = 10000000;
    const int TRIALS = 5;
    std::vector<uint8_t> in(N);
    for (size_t i = 0; i < N; ++i) in[i] = (uint8_t)((i * 2654435761u) >> 24);
    std::vector<int32_t> dict(256), tmp(N), out_unfused(N), out_fused(N);
    for (int i = 0; i < 256; ++i) dict[i] = (i * 7919) ^ 0x5A5A;

    void* p_dict  = emit_wx_page(CODE_DICT_SWG);
    void* p_fused = emit_wx_page(CODE_FUSED_BP_DICT);
    auto fn_dict  = (void(*)(const uint8_t*, const int32_t*, int32_t*, size_t))p_dict;
    auto fn_fused = (void(*)(const uint8_t*, const int32_t*, int32_t*, size_t, int32_t))p_fused;

    auto run_unfused = [&]() {
        fn_dict(in.data(), dict.data(), tmp.data(), N);
        for (size_t i = 0; i < N; ++i) out_unfused[i] = tmp[i] + 1000;
    };
    auto run_fused = [&]() {
        fn_fused(in.data(), dict.data(), out_fused.data(), N, 1000);
    };

    run_unfused(); run_fused();
    assert(out_unfused == out_fused);

    auto measure_mts = [&](auto fn) {
        fn();
        double sum = 0.0;
        for (int r = 0; r < TRIALS; ++r) {
            auto s = std::chrono::high_resolution_clock::now();
            fn();
            asm volatile("" ::: "memory");
            double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
            sum += N / ms / 1000.0;
        }
        return sum / TRIALS;
    };

    double mt_unfused = measure_mts(run_unfused);
    double mt_fused   = measure_mts(run_fused);
    std::cout << "  Unfused Two-Stage (Materialized 40MB Buffer): " << std::fixed << std::setprecision(1) << mt_unfused << " MT/s\n";
    std::cout << "  Fused Single-Pass IR (Zero Intermediate):     " << mt_fused << " MT/s  ("
              << std::setprecision(2) << (mt_fused / mt_unfused) << "x speedup)\n\n";

    std::cout << "=== VLDBJ Round 2B: Concurrent Code-Cache vs. Per-Batch W^X TLB Shootdown (4096-Tuple Morsels) ===\n";
    std::cout << std::left << std::setw(10) << "Threads"
              << std::setw(24) << "Cached Hit (us/morsel)"
              << std::setw(26) << "Uncached mprotect (us)"
              << "Speedup\n";
    std::cout << "------------------------------------------------------------------------\n";

    std::vector<int> tlist = {1, 4, 8, 16, 20, 40};
    const size_t MORSEL = 4096;
    for (int nt : tlist) {
        const int M_PER_T = 200;
        auto s1 = std::chrono::high_resolution_clock::now();
        {
            std::vector<std::thread> ws;
            for (int t = 0; t < nt; ++t) {
                ws.emplace_back([=]() {
                    pin_thread(t);
                    std::vector<uint8_t> li(MORSEL, 7);
                    std::vector<int32_t> lo(MORSEL);
                    for (int m = 0; m < M_PER_T; ++m) {
                        fn_fused(li.data(), dict.data(), lo.data(), MORSEL, 1000);
                        asm volatile("" ::: "memory");
                    }
                });
            }
            for (auto& th : ws) th.join();
        }
        double cached_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - s1).count() / M_PER_T;

        auto s2 = std::chrono::high_resolution_clock::now();
        {
            std::vector<std::thread> ws;
            for (int t = 0; t < nt; ++t) {
                ws.emplace_back([=]() {
                    pin_thread(t);
                    std::vector<uint8_t> li(MORSEL, 7);
                    std::vector<int32_t> lo(MORSEL);
                    for (int m = 0; m < M_PER_T; ++m) {
                        void* pg = emit_wx_page(CODE_FUSED_BP_DICT);
                        auto f = (void(*)(const uint8_t*, const int32_t*, int32_t*, size_t, int32_t))pg;
                        f(li.data(), dict.data(), lo.data(), MORSEL, 1000);
                        munmap(pg, 4096);
                    }
                });
            }
            for (auto& th : ws) th.join();
        }
        double uncached_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - s2).count() / M_PER_T;

        std::cout << std::left << std::setw(10) << nt
                  << std::fixed << std::setprecision(2) << std::setw(24) << cached_us
                  << std::setw(26) << uncached_us
                  << std::setprecision(1) << (uncached_us / cached_us) << "x\n";
    }
    munmap(p_dict, 4096);
    munmap(p_fused, 4096);
    return 0;
}
