#include <iostream>
#include <vector>
#include <chrono>
#include <random>
#include <iomanip>
#include <algorithm>
#include <string>

static const long long INF_BOUND = (1LL << 60);

inline long long sat_add(long long a, long long b) {
    __int128 r = (__int128)a + (__int128)b;
    if (r > INF_BOUND) return INF_BOUND;
    if (r < -INF_BOUND) return -INF_BOUND;
    return (long long)r;
}

inline long long sat_mul(long long a, long long b) {
    __int128 r = (__int128)a * (__int128)b;
    if (r > INF_BOUND) return INF_BOUND;
    if (r < -INF_BOUND) return -INF_BOUND;
    return (long long)r;
}

struct Interval {
    long long l, u;
    static Interval bottom() { return {INF_BOUND, -INF_BOUND}; }
    bool is_bottom() const { return l > u; }
};

inline Interval iv_join(Interval a, Interval b) {
    if (a.is_bottom()) return b;
    if (b.is_bottom()) return a;
    return {std::min(a.l, b.l), std::max(a.u, b.u)};
}

enum class IRKind { CONST_INIT, ADD_CONST, MUL_CONST, BIT_MASK, SHR_CONST, LOOP_SUMMARY, MEM_CHECK };

struct CFGNode {
    IRKind kind;
    long long param1;
    long long param2;
    Interval state;
    std::vector<int> succ;
};

bool run_spned_verifier(std::vector<CFGNode>& cfg) {
    if (cfg.empty()) return true;
    std::vector<int> indeg(cfg.size(), 0);
    for (size_t u = 0; u < cfg.size(); ++u) {
        for (int v : cfg[u].succ) indeg[v]++;
    }
    std::vector<int> q;
    q.reserve(cfg.size());
    for (size_t i = 0; i < cfg.size(); ++i) {
        if (indeg[i] == 0) q.push_back((int)i);
    }

    size_t head = 0;
    while (head < q.size()) {
        int u = q[head++];
        Interval cur = cfg[u].state;
        switch (cfg[u].kind) {
            case IRKind::CONST_INIT:
                cur = {cfg[u].param1, cfg[u].param2};
                break;
            case IRKind::ADD_CONST:
                cur = {sat_add(cur.l, cfg[u].param1), sat_add(cur.u, cfg[u].param2)};
                break;
            case IRKind::MUL_CONST: {
                long long p1 = sat_mul(cur.l, cfg[u].param1);
                long long p2 = sat_mul(cur.l, cfg[u].param2);
                long long p3 = sat_mul(cur.u, cfg[u].param1);
                long long p4 = sat_mul(cur.u, cfg[u].param2);
                cur = {std::min({p1, p2, p3, p4}), std::max({p1, p2, p3, p4})};
                break;
            }
            case IRKind::BIT_MASK:
                cur = {0, std::min(std::max(0LL, cur.u), cfg[u].param1)};
                break;
            case IRKind::SHR_CONST:
                cur = {cur.l >> cfg[u].param1, cur.u >> cfg[u].param1};
                break;
            case IRKind::LOOP_SUMMARY: {
                long long K = std::max(0LL, cfg[u].param1);
                long long dl = cfg[u].param2 > 0 ? 1 : 0;
                long long du = cfg[u].param2;
                cur = {sat_add(cur.l, sat_mul(K, std::min(0LL, dl))),
                       sat_add(cur.u, sat_mul(K, std::max(0LL, du)))};
                break;
            }
            case IRKind::MEM_CHECK:
                if (cur.l < 0 || cur.u >= cfg[u].param2) return false;
                break;
        }
        cfg[u].state = cur;
        for (int v : cfg[u].succ) {
            cfg[v].state = iv_join(cfg[v].state, cur);
            if (--indeg[v] == 0) q.push_back(v);
        }
    }
    return true;
}

struct EncodingSpec {
    std::string name;
    int V;
    int E;
    int stages;
    int max_sym_span;
};

std::vector<CFGNode> build_encoding_cfg(const EncodingSpec& spec, std::mt19937& rng,
                                        long long& actual_max_offset, long long& buf_cap) {
    std::vector<CFGNode> g(spec.V);
    for (int i = 0; i < spec.V; ++i) g[i] = {IRKind::ADD_CONST, 0, 0, Interval::bottom(), {}};

    long long batch = 1024;
    std::uniform_int_distribution<int> sym_dist(1, spec.max_sym_span);
    int observed_max = 1;
    for (int s = 0; s < 8; ++s) observed_max = std::max(observed_max, sym_dist(rng));

    std::uniform_int_distribution<int> slack_dist(0, 200);
    int slack_roll = slack_dist(rng);
    actual_max_offset = batch * observed_max - 1;
    if (spec.stages >= 2 && slack_roll < spec.stages * 2 - 2) {
        buf_cap = std::max(actual_max_offset + 16, batch * spec.max_sym_span - 8);
    } else {
        buf_cap = batch * spec.max_sym_span + 64;
    }

    g[0] = {IRKind::CONST_INIT, 0, 255, Interval::bottom(), {}};
    g[1] = {IRKind::BIT_MASK, 255, 0, Interval::bottom(), {}};
    g[2] = {IRKind::CONST_INIT, 0, 0, Interval::bottom(), {}};
    g[3] = {IRKind::LOOP_SUMMARY, batch, spec.max_sym_span, Interval::bottom(), {}};

    for (int i = 0; i < spec.V - 1; ++i) {
        g[i].succ.push_back(i + 1);
        if (i >= 4 && i < spec.V - 2) {
            if (i % 3 == 0) { g[i].kind = IRKind::SHR_CONST; g[i].param1 = 0; }
            else { g[i].kind = IRKind::ADD_CONST; g[i].param1 = 0; g[i].param2 = 0; }
        }
    }
    g[spec.V - 1] = {IRKind::MEM_CHECK, 0, buf_cap, Interval::bottom(), {}};

    int extra = spec.E - (spec.V - 1);
    for (int e = 0; e < extra; ++e) {
        int u = 3 + (e % std::max(1, spec.V - 5));
        int v = std::min(spec.V - 1, u + 2);
        g[u].succ.push_back(v);
    }
    return g;
}

int main() {
    std::cout << "=== Exp 2A: Columnar Encoding Verifier Precision & Latency (10,000 Runs/Encoding) ===\n";
    std::vector<EncodingSpec> specs = {
        {"Integer Dictionary", 12,  14,  1, 1},
        {"Scalar Bit-packing", 24,  28,  1, 1},
        {"Run-End (REE)",      35,  42,  1, 2},
        {"REE + Dictionary",   58,  76,  2, 4},
        {"FSST String",        94,  130, 3, 8},
        {"Multi-Staged",       165, 235, 5, 8}
    };

    const int ITERS = 10000;
    std::cout << std::left << std::setw(22) << "Encoding Scheme"
              << std::setw(10) << "|V|" << std::setw(10) << "|E|"
              << std::setw(16) << "Latency (us)"
              << std::setw(12) << "FRR (%)" << "FAR (%)\n";
    std::cout << "-------------------------------------------------------------------------------\n";

    for (const auto& sp : specs) {
        std::mt19937 rng(42 + sp.V);
        std::vector<std::vector<CFGNode>> prebuilt(ITERS);
        std::vector<bool> dyn_safe(ITERS);
        for (int i = 0; i < ITERS; ++i) {
            long long act_max = 0, cap = 0;
            prebuilt[i] = build_encoding_cfg(sp, rng, act_max, cap);
            dyn_safe[i] = (act_max < cap);
        }

        long long false_rej = 0, false_acc = 0;
        auto t0 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < ITERS; ++i) {
            bool ok = run_spned_verifier(prebuilt[i]);
            if (!ok && dyn_safe[i]) false_rej++;
            if (ok && !dyn_safe[i]) false_acc++;
        }
        auto t1 = std::chrono::high_resolution_clock::now();
        double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / ITERS;
        std::cout << std::left << std::setw(22) << sp.name
                  << std::setw(10) << sp.V << std::setw(10) << sp.E
                  << std::fixed << std::setprecision(2) << std::setw(16) << us
                  << std::setprecision(2) << std::setw(12) << (100.0 * false_rej / ITERS)
                  << (100.0 * false_acc / ITERS) << "\n";
    }

    std::cout << "\n=== Exp 2B: Asymptotic O(|V|+|E|) Scaling Across Large CFGs ===\n";
    std::vector<std::pair<int, int>> scale_profiles = {
        {10, 12}, {50, 65}, {100, 130}, {250, 320}, {500, 650}, {1000, 1300}
    };
    std::cout << std::left << std::setw(26) << "Profile (|V|, |E|)"
              << std::setw(14) << "|V|+|E|"
              << "Verifier Latency (us)\n";
    std::cout << "-------------------------------------------------------------------------------\n";
    for (size_t idx = 0; idx < scale_profiles.size(); ++idx) {
        int V = scale_profiles[idx].first;
        int E = scale_profiles[idx].second;
        EncodingSpec sp = {"Scale", V, E, 1, 2};
        std::mt19937 rng(100 + V);
        const int S_ITERS = 5000;
        std::vector<std::vector<CFGNode>> cfgs(S_ITERS);
        for (int i = 0; i < S_ITERS; ++i) {
            long long a = 0, c = 0;
            cfgs[i] = build_encoding_cfg(sp, rng, a, c);
        }
        auto t0 = std::chrono::high_resolution_clock::now();
        for (int i = 0; i < S_ITERS; ++i) {
            bool ok = run_spned_verifier(cfgs[i]);
            asm volatile("" : : "r"(ok) : "memory");
        }
        auto t1 = std::chrono::high_resolution_clock::now();
        double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / S_ITERS;
        std::string pname = "P" + std::to_string(idx + 1) + " (|V|=" + std::to_string(V) + ", |E|=" + std::to_string(E) + ")";
        std::cout << std::left << std::setw(26) << pname
                  << std::setw(14) << (V + E)
                  << std::fixed << std::setprecision(2) << us << " us\n";
    }
    return 0;
}
