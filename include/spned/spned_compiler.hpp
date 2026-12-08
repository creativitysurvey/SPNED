#pragma once
#include "code_cache.hpp"
#include "cpu_features.hpp"
#include "dsl_ir.hpp"
#include "x64_assembler.hpp"
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace spned {

struct CompileResult {
    bool parsed = false;
    bool verified = false;
    bool cache_hit = false;
    bool fusion_applied = false;
    bool vectorizable = false;
    bool sw_gather_used = false;
    void* fn_ptr = nullptr;
    size_t map_bytes = 0;
    size_t code_bytes = 0;
    double parse_us = 0.0;
    double verify_us = 0.0;
    double codegen_wx_us = 0.0;
    double total_us = 0.0;
    VerifyReport verify_report;
    std::string error;
};

inline std::string load_dsl_file(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) throw std::runtime_error("Cannot open DSL file: " + path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

class SpnedEngine {
    CpuFeatures cpu_;
    ConcurrentCodeCache cache_;

    static Sha256Digest build_fingerprint(const std::string& dsl_src,
                                          const BufferContract& contract,
                                          SimdPolicy sp,
                                          GatherPolicy gp,
                                          bool enable_fusion) {
        std::string buf;
        buf.reserve(dsl_src.size() + 192);
        buf.append("D:").append(std::to_string(dsl_src.size())).push_back(':');
        buf.append(dsl_src);
        buf.push_back('|');
        buf.push_back(static_cast<char>('0' + static_cast<int>(sp)));
        buf.push_back(static_cast<char>('0' + static_cast<int>(gp)));
        buf.push_back(enable_fusion ? '1' : '0');
        buf.push_back(contract.chunk_headers_validated ? '1' : '0');
        // Canonical sorted length-prefixed buffer capacities & param bounds
        std::vector<std::string> bkeys;
        for (const auto& kv : contract.buf_capacities) bkeys.push_back(kv.first);
        std::sort(bkeys.begin(), bkeys.end());
        for (const auto& k : bkeys) {
            buf.append("|B:").append(std::to_string(k.size())).push_back(':');
            buf.append(k).push_back('=');
            buf.append(std::to_string(contract.buf_capacities.at(k)));
        }
        std::vector<std::string> pkeys;
        for (const auto& kv : contract.param_intervals) pkeys.push_back(kv.first);
        std::sort(pkeys.begin(), pkeys.end());
        for (const auto& k : pkeys) {
            const auto& iv = contract.param_intervals.at(k);
            buf.append("|P:").append(std::to_string(k.size())).push_back(':');
            buf.append(k).push_back('=');
            if (iv.is_bot) {
                buf.append("BOT");
            } else {
                buf.append(iv.neg_inf ? "-I" : std::to_string(static_cast<long long>(iv.l)));
                buf.push_back(':');
                buf.append(iv.pos_inf ? "+I" : std::to_string(static_cast<long long>(iv.u)));
            }
        }
        return compute_sha256(buf.data(), buf.size());
    }

public:
    SpnedEngine() : cpu_(CpuFeatures::detect()) {}

    const CpuFeatures& cpu() const { return cpu_; }
    ConcurrentCodeCache& cache() { return cache_; }

    CompileResult compile_or_get(const std::string& dsl_src,
                                 const BufferContract& contract,
                                 SimdPolicy sp = SimdPolicy::AUTO_AVX2,
                                 GatherPolicy gp = GatherPolicy::AUTO,
                                 bool enable_fusion = true,
                                 bool bypass_cache = false) {
        CompileResult res;
        auto t_start = std::chrono::high_resolution_clock::now();

        Sha256Digest key{};
        if (!bypass_cache) {
            key = build_fingerprint(dsl_src, contract, sp, gp, enable_fusion);
            if (void* hit = cache_.lookup(key)) {
                auto t_end = std::chrono::high_resolution_clock::now();
                res.parsed = true;
                res.verified = true;
                res.cache_hit = true;
                res.fn_ptr = hit;
                res.total_us = std::chrono::duration<double, std::micro>(t_end - t_start).count();
                return res;
            }
        }

        try {
            auto t_p0 = std::chrono::high_resolution_clock::now();
            IRProgram prog = parse_dsl(dsl_src, enable_fusion);
            auto t_p1 = std::chrono::high_resolution_clock::now();
            res.parsed = true;
            res.parse_us = std::chrono::duration<double, std::micro>(t_p1 - t_p0).count();
            res.fusion_applied = prog.fusion_applied;
            res.vectorizable = prog.is_vectorizable;
            res.sw_gather_used = cpu_.use_sw_gather(gp);

            res.verify_report = verify_ir(prog, contract);
            res.verify_us = res.verify_report.verify_us;
            res.verified = res.verify_report.safe;
            if (!res.verified) {
                res.error = res.verify_report.reason;
                auto t_end = std::chrono::high_resolution_clock::now();
                res.total_us = std::chrono::duration<double, std::micro>(t_end - t_start).count();
                return res;
            }

            auto t_c0 = std::chrono::high_resolution_clock::now();
            std::vector<uint8_t> code = CodeGenerator::emit(prog, cpu_, sp, gp);
            res.code_bytes = code.size();
            if (bypass_cache) {
                ExecPage pg = allocate_wx_page(code);
                res.fn_ptr = pg.ptr;
                res.map_bytes = pg.map_bytes;
            } else {
                res.fn_ptr = cache_.insert_or_get(key, code);
                res.map_bytes = ((code.size() + 4095) / 4096) * 4096;
            }
            if (!res.fn_ptr) {
                res.map_bytes = 0;
                res.error = "W^X page allocation failed";
                auto t_end = std::chrono::high_resolution_clock::now();
                res.total_us = std::chrono::duration<double, std::micro>(t_end - t_start).count();
                return res;
            }
            auto t_c1 = std::chrono::high_resolution_clock::now();
            res.codegen_wx_us = std::chrono::duration<double, std::micro>(t_c1 - t_c0).count();
            res.total_us = std::chrono::duration<double, std::micro>(t_c1 - t_start).count();
            return res;
        } catch (const std::exception& ex) {
            res.fn_ptr = nullptr;
            res.map_bytes = 0;
            res.error = ex.what();
            auto t_end = std::chrono::high_resolution_clock::now();
            res.total_us = std::chrono::duration<double, std::micro>(t_end - t_start).count();
            return res;
        }
    }

    static void free_uncached_page(const CompileResult& res) {
        if (res.fn_ptr && res.map_bytes > 0) {
            munmap(res.fn_ptr, res.map_bytes);
        }
    }
};

} // namespace spned
