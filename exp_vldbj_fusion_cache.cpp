#include "spned/spned_compiler.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numeric>
#include <pthread.h>
#include <sched.h>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace spned;

// Reusable C++17 barrier to exclude thread spawn, pinning, and allocation from timed region
class SimpleBarrier {
    std::mutex mu_;
    std::condition_variable cv_;
    int count_;
    int total_;
    int generation_ = 0;
public:
    explicit SimpleBarrier(int n) : count_(n), total_(n) {}
    void arrive_and_wait() {
        std::unique_lock<std::mutex> lk(mu_);
        int gen = generation_;
        if (--count_ == 0) {
            generation_++;
            count_ = total_;
            cv_.notify_all();
        } else {
            cv_.wait(lk, [&]() { return gen != generation_; });
        }
    }
};

static std::vector<int> build_balanced_cpu_order() {
    std::vector<std::vector<int>> node_cpus;
    for (int node = 0; node < 8; ++node) {
        std::ifstream ifs("/sys/devices/system/node/node" + std::to_string(node) + "/cpulist");
        if (!ifs) break;
        std::string line;
        std::getline(ifs, line);
        std::vector<int> cpus;
        std::stringstream ss(line);
        std::string item;
        while (std::getline(ss, item, ',')) {
            auto dash = item.find('-');
            if (dash == std::string::npos) {
                if (!item.empty()) cpus.push_back(std::stoi(item));
            } else {
                int lo = std::stoi(item.substr(0, dash));
                int hi = std::stoi(item.substr(dash + 1));
                for (int c = lo; c <= hi; ++c) cpus.push_back(c);
            }
        }
        // Keep physical core primary sibling first (first ID in thread_siblings_list)
        std::vector<int> prim, smt;
        for (int c : cpus) {
            std::ifstream sib("/sys/devices/system/cpu/cpu" + std::to_string(c) + "/topology/thread_siblings_list");
            int first_sib = c;
            if (sib) {
                std::string sline;
                std::getline(sib, sline);
                if (!sline.empty()) first_sib = std::stoi(sline);
            }
            if (c == first_sib) prim.push_back(c);
            else smt.push_back(c);
        }
        std::vector<int> ordered = prim;
        ordered.insert(ordered.end(), smt.begin(), smt.end());
        if (!ordered.empty()) node_cpus.push_back(std::move(ordered));
    }
    std::vector<int> result;
    if (!node_cpus.empty()) {
        size_t max_len = 0;
        for (const auto& v : node_cpus) max_len = std::max(max_len, v.size());
        for (size_t i = 0; i < max_len; ++i) {
            for (const auto& v : node_cpus) {
                if (i < v.size()) result.push_back(v[i]);
            }
        }
    }
    if (result.empty()) {
        unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        for (unsigned i = 0; i < hw; ++i) result.push_back(static_cast<int>(i));
    }
    return result;
}

static void pin_to_cpu(int cpu_id) {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(cpu_id, &cs);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cs);
}

int main() {
    auto cpu_order = build_balanced_cpu_order();
    pin_to_cpu(cpu_order[0]);

    std::cout << "=== Round 2A: Cascading Loop Fusion Ablation (10M Tuples, 5 Trials, CPU-0 Pinned) ===\n";
    const size_t N = 10000000;
    const size_t MORSEL = 4096;
    const int TRIALS = 5;

    std::vector<uint8_t> in(N);
    for (size_t i = 0; i < N; ++i) in[i] = static_cast<uint8_t>((i * 2654435761u) >> 24);
    std::vector<int32_t> dict(256), tmp_full(N), out_full(N), out_morsel(N), out_fused(N);
    for (int i = 0; i < 256; ++i) dict[i] = (i * 7919) ^ 0x5A5A;

    SpnedEngine eng;
    std::string d_dict  = load_dsl_file("dsl/dict_u8.dsl");
    std::string d_fused = load_dsl_file("dsl/fused_dict_for.dsl");

    BufferContract c_dict; c_dict.buf_capacities = {{"in", N}, {"dict", 256}, {"out", N}};
    c_dict.param_intervals = {{"n", SoundInterval::exact(0, N)}};
    auto r_dict = eng.compile_or_get(d_dict, c_dict);
    assert(r_dict.verified && r_dict.fn_ptr);

    BufferContract c_fused; c_fused.buf_capacities = {{"in", N}, {"dict", 256}, {"out", N}};
    c_fused.param_intervals = {{"n", SoundInterval::exact(0, N)}, {"base", SoundInterval::exact(1000, 1000)}};
    auto r_fused = eng.compile_or_get(d_fused, c_fused, SimdPolicy::AUTO_AVX2, GatherPolicy::AUTO, true);
    assert(r_fused.verified && r_fused.fusion_applied && r_fused.fn_ptr);

    // Stage 2 unfused kernel (adding base)
    std::string d_add_base = "decoder add_base(buf in: i32, buf out: i32, param n: i64, param base: i32) { "
                             "for i in [0, n) do { v <- in[i]; out[i] <- v + base; } }";
    auto r_add = eng.compile_or_get(d_add_base, c_dict);
    assert(r_add.verified && r_add.fn_ptr);

    auto fn_dict  = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(r_dict.fn_ptr);
    auto fn_add   = reinterpret_cast<void(*)(const int32_t*, int32_t*, size_t, int32_t)>(r_add.fn_ptr);
    auto fn_fused = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t, int32_t)>(r_fused.fn_ptr);

    std::vector<int32_t> tmp_tile(MORSEL);

    auto run_unfused_full = [&]() {
        fn_dict(in.data(), dict.data(), tmp_full.data(), N);
        fn_add(tmp_full.data(), out_full.data(), N, 1000);
    };
    auto run_unfused_morsel = [&]() {
        for (size_t off = 0; off < N; off += MORSEL) {
            size_t len = std::min(MORSEL, N - off);
            fn_dict(in.data() + off, dict.data(), tmp_tile.data(), len);
            fn_add(tmp_tile.data(), out_morsel.data() + off, len, 1000);
        }
    };
    auto run_fused = [&]() {
        fn_fused(in.data(), dict.data(), out_fused.data(), N, 1000);
    };

    run_unfused_full();
    run_unfused_morsel();
    run_fused();
    assert(out_full == out_morsel && out_full == out_fused);

    auto measure_mts = [&](auto fn) {
        fn();
        std::vector<double> vals;
        for (int r = 0; r < TRIALS; ++r) {
            auto s = std::chrono::high_resolution_clock::now();
            fn();
            asm volatile("" ::: "memory");
            double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
            vals.push_back(static_cast<double>(N) / ms / 1000.0);
        }
        double m = std::accumulate(vals.begin(), vals.end(), 0.0) / TRIALS;
        double sq = 0.0;
        for (double v : vals) sq += (v - m) * (v - m);
        return std::make_pair(m, std::sqrt(sq / TRIALS));
    };

    auto st_full   = measure_mts(run_unfused_full);
    auto st_morsel = measure_mts(run_unfused_morsel);
    auto st_fused  = measure_mts(run_fused);

    std::cout << std::fixed << std::setprecision(1)
              << "  Unfused Full-Column (40 MB Buffer):     " << st_full.first   << " +/- " << st_full.second   << " MT/s (1.00x)\n"
              << "  Unfused Morsel-Staged (16 KB L1 Tile):  " << st_morsel.first << " +/- " << st_morsel.second << " MT/s ("
              << std::setprecision(2) << (st_morsel.first / st_full.first) << "x)\n"
              << std::setprecision(1)
              << "  Fused Single-Pass IR (0 B Register):    " << st_fused.first  << " +/- " << st_fused.second  << " MT/s ("
              << std::setprecision(2) << (st_fused.first / st_full.first) << "x vs Full, "
              << (st_fused.first / st_morsel.first) << "x vs L1-Morsel)\n\n";

    std::cout << "=== Round 2B: Concurrent SHA-256 Code-Cache vs. Uncached W^X TLB Shootdowns (Barrier-Isolated) ===\n";
    std::cout << std::left << std::setw(10) << "Threads"
              << std::setw(26) << "SHA256 Cache Hit (us/morsel)"
              << std::setw(26) << "Uncached W^X (us/morsel)"
              << "Speedup\n";
    std::cout << "------------------------------------------------------------------------\n";

    int max_hw = static_cast<int>(cpu_order.size());
    std::vector<int> cand = {1, 2, 4, 8, 16, 20, 40};
    std::vector<int> tlist;
    for (int t : cand) {
        if (t <= max_hw && !(max_hw >= 8 && t == 2)) tlist.push_back(t);
    }
    if (tlist.empty()) tlist.push_back(1);

    BufferContract c_morsel; c_morsel.buf_capacities = {{"in", MORSEL}, {"dict", 256}, {"out", MORSEL}};
    c_morsel.param_intervals = {{"n", SoundInterval::exact(0, MORSEL)}, {"base", SoundInterval::exact(1000, 1000)}};

    // Warm cache once with 1 miss before concurrent read-mostly lookup measurement
    auto warm_r = eng.compile_or_get(d_fused, c_morsel);
    assert(warm_r.verified && warm_r.fn_ptr);

    const int M_PER_T = 200;
    for (int nt : tlist) {
        SimpleBarrier bar(nt + 1);
        std::atomic<bool> stop{false};
        std::atomic<int> mode{0}; // 0 = cached, 1 = uncached

        std::vector<std::thread> ws;
        for (int t = 0; t < nt; ++t) {
            ws.emplace_back([&, t]() {
                pin_to_cpu(cpu_order[static_cast<size_t>(t) % cpu_order.size()]);
                std::vector<uint8_t> li(MORSEL, 7);
                std::vector<int32_t> lo(MORSEL);

                // Phase 1: Cached SHA-256 lookup + execute
                bar.arrive_and_wait();
                for (int m = 0; m < M_PER_T; ++m) {
                    auto r = eng.compile_or_get(d_fused, c_morsel);
                    auto f = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t, int32_t)>(r.fn_ptr);
                    f(li.data(), dict.data(), lo.data(), MORSEL, 1000);
                    asm volatile("" ::: "memory");
                }
                bar.arrive_and_wait();

                // Phase 2: Uncached full compile + mprotect + execute + munmap
                bar.arrive_and_wait();
                for (int m = 0; m < M_PER_T; ++m) {
                    auto r = eng.compile_or_get(d_fused, c_morsel, SimdPolicy::AUTO_AVX2, GatherPolicy::AUTO, true, true);
                    auto f = reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t, int32_t)>(r.fn_ptr);
                    f(li.data(), dict.data(), lo.data(), MORSEL, 1000);
                    SpnedEngine::free_uncached_page(r);
                }
                bar.arrive_and_wait();
            });
        }

        // Timed Phase 1 (threads already spawned, pinned, buffers allocated!)
        bar.arrive_and_wait();
        auto s1 = std::chrono::high_resolution_clock::now();
        bar.arrive_and_wait();
        double cached_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - s1).count() / M_PER_T;

        // Timed Phase 2
        bar.arrive_and_wait();
        auto s2 = std::chrono::high_resolution_clock::now();
        bar.arrive_and_wait();
        double uncached_us = std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - s2).count() / M_PER_T;

        for (auto& th : ws) th.join();

        std::cout << std::left << std::setw(10) << nt
                  << std::fixed << std::setprecision(2) << std::setw(26) << cached_us
                  << std::setw(26) << uncached_us
                  << std::setprecision(1) << (uncached_us / cached_us) << "x\n";
    }
    return 0;
}
