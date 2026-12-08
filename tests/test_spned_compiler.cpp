#include "spned/spned_compiler.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include <random>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace spned;

static void test_all_12_decoders() {
    std::cout << "=== [1/5] Testing All 12 .dsl Decoders End-to-End (Bit-Exact Parity, N=10003) ===\n";
    SpnedEngine eng;
    std::cout << "  Host CPU: AVX2=" << eng.cpu().has_avx2
              << ", BMI2=" << eng.cpu().has_bmi2
              << ", GDS=" << eng.cpu().gds_status << "\n";

    const size_t N = 10003; // Prime-like non-multiple of 8/16 to stress scalar epilogues!
    std::vector<uint8_t> buf_u8(N * 3 + 16);
    for (size_t i = 0; i < buf_u8.size(); ++i) buf_u8[i] = static_cast<uint8_t>((i * 131 + 17) & 0xFF);
    std::vector<uint16_t> buf_u16(N);
    for (size_t i = 0; i < N; ++i) buf_u16[i] = static_cast<uint16_t>((i * 7919) & 0xFFFF);

    std::vector<int32_t> dict(4096);
    for (size_t i = 0; i < dict.size(); ++i) dict[i] = static_cast<int32_t>((i * 7919) ^ 0x5A5A);

    std::vector<int32_t> ref_out(N), jit_out(N);
    const int32_t BASE = 1000000;

    // 1. for_bp4
    {
        for (size_t i = 0; i < N; ++i) {
            uint8_t b = buf_u8[i >> 1];
            ref_out[i] = BASE + static_cast<int32_t>((i & 1) ? (b >> 4) : (b & 0xF));
        }
        std::string src = load_dsl_file("dsl/for_bp4.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>((N + 1) / 2);
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["base"] = SoundInterval::exact(BASE, BASE);
        for (auto sp : {SimdPolicy::AUTO_AVX2, SimdPolicy::FORCE_SCALAR}) {
            auto r = eng.compile_or_get(src, c, sp);
            assert(r.verified && r.fn_ptr);
            std::fill(jit_out.begin(), jit_out.end(), 0);
            reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r.fn_ptr)(
                buf_u8.data(), jit_out.data(), N, BASE);
            assert(jit_out == ref_out);
        }
        std::cout << "  [PASS] for_bp4.dsl (AVX2 + Scalar, N=" << N << ")\n";
    }

    // 2. for_bp8
    {
        for (size_t i = 0; i < N; ++i) ref_out[i] = BASE + static_cast<int32_t>(buf_u8[i]);
        std::string src = load_dsl_file("dsl/for_bp8.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N);
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["base"] = SoundInterval::exact(BASE, BASE);
        for (auto sp : {SimdPolicy::AUTO_AVX2, SimdPolicy::FORCE_SCALAR}) {
            auto r = eng.compile_or_get(src, c, sp);
            assert(r.verified && r.fn_ptr);
            std::fill(jit_out.begin(), jit_out.end(), 0);
            reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r.fn_ptr)(
                buf_u8.data(), jit_out.data(), N, BASE);
            assert(jit_out == ref_out);
        }
        std::cout << "  [PASS] for_bp8.dsl (AVX2 + Scalar, N=" << N << ")\n";
    }

    // 3. for_bp12
    {
        for (size_t i = 0; i < N; ++i) {
            size_t bo = (i * 3) >> 1;
            uint32_t v = static_cast<uint32_t>(buf_u8[bo]) | (static_cast<uint32_t>(buf_u8[bo + 1]) << 8);
            ref_out[i] = BASE + static_cast<int32_t>((i & 1) ? ((v >> 4) & 0xFFF) : (v & 0xFFF));
        }
        std::string src = load_dsl_file("dsl/for_bp12.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>((N * 3) / 2 + 4);
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["base"] = SoundInterval::exact(BASE, BASE);
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && r.fn_ptr);
        std::fill(jit_out.begin(), jit_out.end(), 0);
        reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r.fn_ptr)(
            buf_u8.data(), jit_out.data(), N, BASE);
        assert(jit_out == ref_out);
        std::cout << "  [PASS] for_bp12.dsl (exact tight-tail, N=" << N << ")\n";
    }

    // 4. for_bp16
    {
        for (size_t i = 0; i < N; ++i) ref_out[i] = BASE + static_cast<int32_t>(buf_u16[i]);
        std::string src = load_dsl_file("dsl/for_bp16.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N);
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["base"] = SoundInterval::exact(BASE, BASE);
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && r.fn_ptr);
        std::fill(jit_out.begin(), jit_out.end(), 0);
        reinterpret_cast<void(*)(const uint16_t*, int32_t*, size_t, int32_t)>(r.fn_ptr)(
            buf_u16.data(), jit_out.data(), N, BASE);
        assert(jit_out == ref_out);
        std::cout << "  [PASS] for_bp16.dsl (AVX2, N=" << N << ")\n";
    }

    // 5. for_bp24
    {
        for (size_t i = 0; i < N; ++i) {
            size_t bo = i * 3;
            uint32_t v = static_cast<uint32_t>(buf_u8[bo]) |
                         (static_cast<uint32_t>(buf_u8[bo + 1]) << 8) |
                         (static_cast<uint32_t>(buf_u8[bo + 2]) << 16);
            ref_out[i] = BASE + static_cast<int32_t>(v);
        }
        std::string src = load_dsl_file("dsl/for_bp24.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N * 3);
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["base"] = SoundInterval::exact(BASE, BASE);
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && r.fn_ptr);
        std::fill(jit_out.begin(), jit_out.end(), 0);
        reinterpret_cast<void(*)(const uint8_t*, int32_t*, size_t, int32_t)>(r.fn_ptr)(
            buf_u8.data(), jit_out.data(), N, BASE);
        assert(jit_out == ref_out);
        std::cout << "  [PASS] for_bp24.dsl (exact 3B-per-elt tail, N=" << N << ")\n";
    }

    // 6. dict_u8 (SWGather, HWGather, Scalar)
    {
        for (size_t i = 0; i < N; ++i) ref_out[i] = dict[buf_u8[i] & 0xFF];
        std::string src = load_dsl_file("dsl/dict_u8.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N);
        c.buf_capacities["dict"] = 256;
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        for (auto gp : {GatherPolicy::FORCE_SW_GATHER, GatherPolicy::FORCE_HW_GATHER}) {
            auto r = eng.compile_or_get(src, c, SimdPolicy::AUTO_AVX2, gp);
            assert(r.verified && r.fn_ptr);
            std::fill(jit_out.begin(), jit_out.end(), 0);
            reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(r.fn_ptr)(
                buf_u8.data(), dict.data(), jit_out.data(), N);
            assert(jit_out == ref_out);
        }
        auto rs = eng.compile_or_get(src, c, SimdPolicy::FORCE_SCALAR);
        assert(rs.verified && rs.fn_ptr);
        std::fill(jit_out.begin(), jit_out.end(), 0);
        reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t)>(rs.fn_ptr)(
            buf_u8.data(), dict.data(), jit_out.data(), N);
        assert(jit_out == ref_out);
        std::cout << "  [PASS] dict_u8.dsl (SWGather + HWGather + Scalar, N=" << N << ")\n";
    }

    // 7. dict_u32 (dynamic const DICT_MASK = 4095)
    {
        std::vector<uint32_t> idx32(N);
        for (size_t i = 0; i < N; ++i) idx32[i] = static_cast<uint32_t>((i * 2654435761u)); // unmasked!
        for (size_t i = 0; i < N; ++i) ref_out[i] = dict[idx32[i] & 4095u];

        std::string src = load_dsl_file("dsl/dict_u32.dsl");
        auto pos = src.find("255");
        src.replace(pos, 3, "4095");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N);
        c.buf_capacities["dict"] = 4096;
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        for (auto gp : {GatherPolicy::FORCE_SW_GATHER, GatherPolicy::FORCE_HW_GATHER}) {
            auto r = eng.compile_or_get(src, c, SimdPolicy::AUTO_AVX2, gp);
            assert(r.verified && r.fn_ptr);
            std::fill(jit_out.begin(), jit_out.end(), 0);
            reinterpret_cast<void(*)(const uint32_t*, const int32_t*, int32_t*, size_t)>(r.fn_ptr)(
                idx32.data(), dict.data(), jit_out.data(), N);
            assert(jit_out == ref_out);
        }
        std::cout << "  [PASS] dict_u32.dsl (DICT_MASK=4095, SWGather + HWGather, N=" << N << ")\n";
    }

    // 8. ree.dsl
    {
        std::vector<int32_t> rvals;
        std::vector<uint32_t> rends;
        for (uint32_t cur = 0; cur < N; ) {
            uint32_t len = 1 + (cur % 31);
            cur = std::min(static_cast<uint32_t>(N), cur + len);
            rvals.push_back(static_cast<int32_t>(cur * 17));
            rends.push_back(cur);
        }
        assert(validate_ree_header(rends.data(), rends.size(), N));
        size_t pos = 0;
        for (size_t r = 0; r < rvals.size(); ++r) {
            while (pos < rends[r]) ref_out[pos++] = rvals[r];
        }
        std::string src = load_dsl_file("dsl/ree.dsl");
        BufferContract c;
        c.buf_capacities["vals"] = static_cast<int64_t>(rvals.size());
        c.buf_capacities["ends"] = static_cast<int64_t>(rends.size());
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["nruns"] = SoundInterval::exact(0, static_cast<int64_t>(rvals.size()));
        c.chunk_headers_validated = true;
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && r.fn_ptr);
        std::fill(jit_out.begin(), jit_out.end(), 0);
        reinterpret_cast<void(*)(const int32_t*, const uint32_t*, size_t, int32_t*)>(r.fn_ptr)(
            rvals.data(), rends.data(), rvals.size(), jit_out.data());
        assert(jit_out == ref_out);
        std::cout << "  [PASS] ree.dsl (AVX2 8/4-wide + scalar, N=" << N << ")\n";
    }

    // 9. fsst.dsl (include escape byte 0xFF at end AND mid-stream)
    {
        const size_t IN_LEN = 5001;
        std::vector<uint8_t> fsst_in(IN_LEN);
        for (size_t i = 0; i < IN_LEN; ++i) fsst_in[i] = static_cast<uint8_t>((i * 29) & 0xFF);
        fsst_in[10] = 0xFF; fsst_in[11] = 'Z';
        fsst_in[IN_LEN - 1] = 0xFF; // trailing escape byte edge case!

        std::vector<uint64_t> sym_tab(256);
        std::vector<uint8_t> sym_len(256);
        for (int i = 0; i < 255; ++i) {
            sym_tab[i] = 0x4142434445464748ULL ^ static_cast<uint64_t>(i);
            sym_len[i] = static_cast<uint8_t>(1 + (i % 8));
        }
        sym_len[255] = 1;
        assert(validate_fsst_header(sym_len.data(), 255));

        std::vector<uint8_t> fsst_ref(IN_LEN * 8 + 16, 0), fsst_jit(IN_LEN * 8 + 16, 0);
        size_t o = 0;
        for (size_t i = 0; i < IN_LEN; ) {
            uint8_t code = fsst_in[i++];
            if (code == 0xFF) {
                if (i < IN_LEN) fsst_ref[o++] = fsst_in[i++];
            } else {
                uint64_t w = sym_tab[code];
                std::memcpy(fsst_ref.data() + o, &w, 8);
                o += sym_len[code];
            }
        }
        std::string src = load_dsl_file("dsl/fsst.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(IN_LEN);
        c.buf_capacities["sym_tab"] = 256;
        c.buf_capacities["sym_len"] = 256;
        c.buf_capacities["out"] = static_cast<int64_t>(IN_LEN * 8 + 8);
        c.param_intervals["in_len"] = SoundInterval::exact(0, static_cast<int64_t>(IN_LEN));
        c.chunk_headers_validated = true;
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && !r.vectorizable && r.fn_ptr);
        size_t jo = reinterpret_cast<size_t(*)(const uint8_t*, size_t, const uint64_t*, const uint8_t*, uint8_t*)>(
            r.fn_ptr)(fsst_in.data(), IN_LEN, sym_tab.data(), sym_len.data(), fsst_jit.data());
        assert(jo == o && std::memcmp(fsst_ref.data(), fsst_jit.data(), o) == 0);
        std::cout << "  [PASS] fsst.dsl (dependence=scalar, exact +8B tail slack, out_bytes=" << o << ")\n";
    }

    // 10. fused_dict_for.dsl
    {
        for (size_t i = 0; i < N; ++i) ref_out[i] = dict[buf_u8[i] & 0xFF] + BASE;
        std::string src = load_dsl_file("dsl/fused_dict_for.dsl");
        IRProgram ir = parse_dsl(src, true);
        assert(ir.fusion_applied && ir.num_loops == 1 && ir.find_buf("tmp") == nullptr);

        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N);
        c.buf_capacities["dict"] = 256;
        c.buf_capacities["out"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["base"] = SoundInterval::exact(BASE, BASE);
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && r.fusion_applied && r.fn_ptr);
        std::fill(jit_out.begin(), jit_out.end(), 0);
        reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, size_t, int32_t)>(r.fn_ptr)(
            buf_u8.data(), dict.data(), jit_out.data(), N, BASE);
        assert(jit_out == ref_out);
        std::cout << "  [PASS] fused_dict_for.dsl (IR fusion 2->1 loops, 0B tmp, N=" << N << ")\n";
    }

    // 11. filter_sel.dsl
    {
        std::vector<int32_t> sdata(N);
        int64_t ref_sum = 0;
        const int32_t THR = 50;
        for (size_t i = 0; i < N; ++i) {
            sdata[i] = static_cast<int32_t>((i * 2654435761u) % 500);
            if (sdata[i] < THR) ref_sum += sdata[i];
        }
        std::string src = load_dsl_file("dsl/filter_sel.dsl");
        BufferContract c;
        c.buf_capacities["in"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        c.param_intervals["thr"] = SoundInterval::exact(THR, THR);
        for (auto sp : {SimdPolicy::AUTO_AVX2, SimdPolicy::FORCE_SCALAR}) {
            auto r = eng.compile_or_get(src, c, sp);
            assert(r.verified && r.fn_ptr);
            int64_t jsum = reinterpret_cast<int64_t(*)(const int32_t*, size_t, int32_t)>(r.fn_ptr)(
                sdata.data(), N, THR);
            assert(jsum == ref_sum);
        }
        std::cout << "  [PASS] filter_sel.dsl (AVX2 + Scalar reduction, sum=" << ref_sum << ")\n";
    }

    // 12. transform_vec.dsl (+ dynamic AST mutation check!)
    {
        std::vector<int32_t> t_ref(N), t_jit(N);
        for (size_t i = 0; i < N; ++i) t_ref[i] = t_jit[i] = static_cast<int32_t>(i % 500);
        for (size_t i = 0; i < N; ++i) t_ref[i] = (t_ref[i] + 10) * 2;
        std::string src = load_dsl_file("dsl/transform_vec.dsl");
        BufferContract c;
        c.buf_capacities["arr"] = static_cast<int64_t>(N);
        c.param_intervals["n"] = SoundInterval::exact(0, static_cast<int64_t>(N));
        auto r = eng.compile_or_get(src, c);
        assert(r.verified && r.fn_ptr);
        reinterpret_cast<void(*)(int32_t*, size_t)>(r.fn_ptr)(t_jit.data(), N);
        assert(t_jit == t_ref);

        // Mutate AST dynamically: (v + 25) * 3
        std::string src2 = src;
        src2.replace(src2.rfind("+ 10"), 4, "+ 25");
        src2.replace(src2.rfind("* 2;"), 4, "* 3;");
        for (size_t i = 0; i < N; ++i) t_ref[i] = t_jit[i] = static_cast<int32_t>(i % 500);
        for (size_t i = 0; i < N; ++i) t_ref[i] = (t_ref[i] + 25) * 3;
        auto r2 = eng.compile_or_get(src2, c);
        assert(r2.verified && r2.fn_ptr && r2.fn_ptr != r.fn_ptr);
        reinterpret_cast<void(*)(int32_t*, size_t)>(r2.fn_ptr)(t_jit.data(), N);
        assert(t_jit == t_ref);
        std::cout << "  [PASS] transform_vec.dsl + dynamic AST mutation (v+25)*3 (N=" << N << ")\n";
    }
}

static void test_16_redteam_cases() {
    std::cout << "\n=== [2/5] Running 16-Case Adversarial Red-Team Suite ===\n";
    SpnedEngine eng;

    auto run_case = [&](const char* id, const char* desc, bool passed, bool expected) {
        assert(passed == expected);
        std::cout << "  [PASS] " << id << ": " << desc << " -> " << (passed ? "ACCEPT" : "REJECT") << "\n";
    };

    // A1: Signed bitmask bypass ([-1, 5] & 0xFF, dict cap=16) -> REJECT
    {
        std::string src = "decoder a1(buf dict: i32, buf out: i32, param idx: i32) { "
                          "s <- idx & 0xFF; out[0] <- dict[s]; }";
        BufferContract c;
        c.buf_capacities = {{"dict", 16}, {"out", 16}};
        c.param_intervals["idx"] = SoundInterval::exact(-1, 5);
        run_case("A1", "Signed bitmask bypass ([-1,5] & 0xFF vs cap=16)", eng.compile_or_get(src, c).verified, false);
    }
    // A2: Safe positive bitmask ([0, 5] & 0xFF, dict cap=16) -> ACCEPT
    {
        std::string src = "decoder a2(buf dict: i32, buf out: i32, param idx: i32) { "
                          "s <- idx & 0xFF; out[0] <- dict[s]; }";
        BufferContract c;
        c.buf_capacities = {{"dict", 16}, {"out", 16}};
        c.param_intervals["idx"] = SoundInterval::exact(0, 5);
        run_case("A2", "Safe positive bitmask ([0,5] & 0xFF vs cap=16)", eng.compile_or_get(src, c).verified, true);
    }
    // A3: Absorbing +INF mul + sub wrap-around attempt -> REJECT
    {
        std::string src = "decoder a3(buf out: i32, param x: i64) { "
                          "y <- (x * 40000000000) - 1000; out[y] <- 1; }";
        BufferContract c;
        c.buf_capacities = {{"out", 1000000}};
        c.param_intervals["x"] = SoundInterval::exact(40000000000LL, 40000000000LL);
        run_case("A3", "Absorbing +INF mul+sub wrap-around", eng.compile_or_get(src, c).verified, false);
    }
    // A4: Negative index underflow ([-4, 100], cap=1024) -> REJECT
    {
        std::string src = "decoder a4(buf out: i32, param idx: i32) { out[idx] <- 1; }";
        BufferContract c;
        c.buf_capacities = {{"out", 1024}};
        c.param_intervals["idx"] = SoundInterval::exact(-4, 100);
        run_case("A4", "Negative index underflow ([-4,100] vs cap=1024)", eng.compile_or_get(src, c).verified, false);
    }
    // A5 & A6: FSST 8B store missing vs exact +8B tail slack
    {
        std::string src = load_dsl_file("dsl/fsst.dsl");
        BufferContract c;
        c.buf_capacities = {{"in", 100000}, {"sym_tab", 256}, {"sym_len", 256}, {"out", 800000}};
        c.param_intervals["in_len"] = SoundInterval::exact(0, 100000);
        c.chunk_headers_validated = true;
        run_case("A5", "FSST 8B store missing tail slack (cap=800000)", eng.compile_or_get(src, c).verified, false);
        c.buf_capacities["out"] = 800008;
        run_case("A6", "FSST 8B store with exact +8B slack (cap=800008)", eng.compile_or_get(src, c).verified, true);
    }
    // A7: Shift count >= 64 -> REJECT
    {
        std::string src = "decoder a7(buf out: i32, param s: i32) { idx <- 1 << s; out[idx] <- 1; }";
        BufferContract c;
        c.buf_capacities = {{"out", 1024}};
        c.param_intervals["s"] = SoundInterval::exact(0, 64);
        run_case("A7", "Shift count >= 64 ([0,64]) promotes to top", eng.compile_or_get(src, c).verified, false);
    }
    // A8: Negative logical right shift ([-1, 5] >>> 1) -> REJECT
    {
        std::string src = "decoder a8(buf out: i32, param x: i32) { idx <- x >>> 1; out[idx] <- 1; }";
        BufferContract c;
        c.buf_capacities = {{"out", 1024}};
        c.param_intervals["x"] = SoundInterval::exact(-1, 5);
        run_case("A8", "Negative logical right shift ([-1,5] >>> 1)", eng.compile_or_get(src, c).verified, false);
    }
    // A9: Non-affine loop recurrence (x <- x * 2) -> REJECT
    {
        std::string src = "decoder a9(buf out: i32, param n: i64) { "
                          "x <- 1; for i in [0, n) do { out[x] <- 1; x <- x * 2; } }";
        BufferContract c;
        c.buf_capacities = {{"out", 1024}};
        c.param_intervals["n"] = SoundInterval::exact(0, 10);
        run_case("A9", "Non-affine multiplicative loop recurrence (x <- x*2)", eng.compile_or_get(src, c).verified, false);
    }
    // A10: Unguarded FSST escape read in[i+1] -> REJECT
    {
        std::string src = "decoder a10(buf in: u8, param in_len: i64, buf out: u8) { "
                          "o <- 0; for i in [0, in_len) do { esc <- in[i + 1]; out[o] <- esc; o <- o + 1; } }";
        BufferContract c;
        c.buf_capacities = {{"in", 1000}, {"out", 2000}};
        c.param_intervals["in_len"] = SoundInterval::exact(0, 1000);
        run_case("A10", "Unguarded escape read in[i+1] without branch refinement", eng.compile_or_get(src, c).verified, false);
    }
    // A11: REE missing chunk-header precondition -> REJECT
    {
        std::string src = load_dsl_file("dsl/ree.dsl");
        BufferContract c;
        c.buf_capacities = {{"vals", 100}, {"ends", 100}, {"out", 4096}};
        c.param_intervals["nruns"] = SoundInterval::exact(0, 100);
        c.chunk_headers_validated = false;
        run_case("A11", "REE without validated chunk-header precondition", eng.compile_or_get(src, c).verified, false);
    }
    // A12: Left-shift overflow past 2^62 followed by subtraction -> REJECT
    {
        std::string src = "decoder a12(buf out: i32, param x: i64) { y <- (x << 40) - x; out[y] <- 1; }";
        BufferContract c;
        c.buf_capacities = {{"out", 1024}};
        c.param_intervals["x"] = SoundInterval::exact(1LL << 30, 1LL << 30);
        run_case("A12", "Left-shift absorbing overflow + sub back-fold attempt", eng.compile_or_get(src, c).verified, false);
    }
    // A13: Coupled quadratic loop recurrence (y <- y + x; x <- x + 1) -> REJECT
    {
        std::string src = "decoder a13(buf out: i32, param n: i64) { "
                          "x <- 0; y <- 0; for i in [0, n) do { y <- y + x; x <- x + 1; out[y] <- 1; } }";
        BufferContract c;
        c.buf_capacities = {{"out", 200}};
        c.param_intervals["n"] = SoundInterval::exact(0, 100);
        run_case("A13", "Coupled quadratic loop recurrence (y <- y+x; x <- x+1)", eng.compile_or_get(src, c).verified, false);
    }
    // A14: Aliased reset loop recurrence (t <- x; x <- t + 5) -> REJECT
    {
        std::string src = "decoder a14(buf out: i32, param n: i64) { "
                          "x <- 0; for i in [0, n) do { t <- x; x <- t + 5; out[x] <- 1; } }";
        BufferContract c;
        c.buf_capacities = {{"out", 20}};
        c.param_intervals["n"] = SoundInterval::exact(0, 100);
        run_case("A14", "Aliased reset loop recurrence (t <- x; x <- t+5)", eng.compile_or_get(src, c).verified, false);
    }
    // A15: One-sided branch-local assignment used after if -> REJECT
    {
        std::string src = "decoder a15(buf out: i32, param c: i64) { "
                          "if c < 10 then { x <- 0; } out[x] <- 42; }";
        BufferContract c;
        c.buf_capacities = {{"out", 16}};
        c.param_intervals["c"] = SoundInterval::exact(0, 20);
        run_case("A15", "One-sided branch-local variable escape (if c then x<-0)", eng.compile_or_get(src, c).verified, false);
    }
    // A16: Nested loop mutating outer induction variable -> REJECT
    {
        std::string src = "decoder a16(buf in: u8, buf out: i32, param n: i64) { "
                          "for i in [0, n) do { for j in [0, 2) do { i <- i - 1; } out[i] <- in[i]; } }";
        BufferContract c;
        c.buf_capacities = {{"in", 16}, {"out", 16}};
        c.param_intervals["n"] = SoundInterval::exact(0, 16);
        run_case("A16", "Nested loop mutating outer induction var (i <- i - 1)", eng.compile_or_get(src, c).verified, false);
    }
    // Regression: unconsumed role tmp producer loop with OOB load must NOT be dropped by fusion
    {
        std::string src = "decoder dead_tmp_oob(buf in: i32, buf out: i32, param n: i64) { "
                          "buf tmp: i32 role tmp; "
                          "for i in [0, n) do { tmp[i] <- in[i + 5]; } "
                          "for i in [0, n) do { out[i] <- in[i]; } }";
        BufferContract c;
        c.buf_capacities = {{"in", 16}, {"tmp", 16}, {"out", 16}};
        c.param_intervals["n"] = SoundInterval::exact(0, 16);
        IRProgram prog = parse_dsl(src, true);
        assert(!prog.fusion_applied);
        assert(!verify_ir(prog, c).safe);
        std::cout << "  [PASS] Fusion safety: unconsumed role tmp producer OOB load preserved & rejected\n";
    }
}

static void test_concurrent_sha256_cache() {
    std::cout << "\n=== [3/5] Testing Concurrent SHA-256 Code Cache (8 Threads x 200 Lookups) ===\n";
    SpnedEngine eng;
    std::string src = load_dsl_file("dsl/for_bp8.dsl");
    BufferContract c;
    c.buf_capacities = {{"in", 4096}, {"out", 4096}};
    c.param_intervals["n"] = SoundInterval::exact(0, 4096);
    c.param_intervals["base"] = SoundInterval::exact(10, 10);

    std::vector<void*> ptrs(8, nullptr);
    std::vector<std::thread> ts;
    for (int t = 0; t < 8; ++t) {
        ts.emplace_back([&, t]() {
            for (int k = 0; k < 200; ++k) {
                auto r = eng.compile_or_get(src, c);
                assert(r.verified && r.fn_ptr);
                ptrs[t] = r.fn_ptr;
            }
        });
    }
    for (auto& th : ts) th.join();
    for (int t = 1; t < 8; ++t) assert(ptrs[t] == ptrs[0]);
    std::cout << "  [PASS] Cache size=" << eng.cache().size()
              << ", misses=" << eng.cache().misses()
              << ", hits=" << eng.cache().hits() << " (all threads share 1 W^X page)\n";
}

static void test_negative_bound_runtime_canary() {
    std::cout << "\n=== [3b] Testing Signed Negative Loop Bound Safety (n = -1, 0) ===\n";
    SpnedEngine eng;
    auto check_i32_sentinel = [](const std::vector<int32_t>& v, int32_t sentinel) {
        for (int32_t x : v) assert(x == sentinel);
    };

    const int32_t SENT32 = 0x5A5A5A5A;
    std::vector<uint8_t> in_u8(64, 1);
    std::vector<int32_t> dict(256, 77);
    std::vector<int32_t> rvals(64, 11);
    std::vector<uint32_t> rends(64, 1);
    std::vector<uint64_t> sym_tab(256, 0x4141414141414141ULL);
    std::vector<uint8_t> sym_len(256, 1);
    std::vector<int32_t> sdata(64, 5);
    std::vector<int32_t> out32(64, SENT32);
    std::vector<uint8_t> out8(520, 0x5A);

    for (const char* bp : {"dsl/for_bp4.dsl", "dsl/for_bp8.dsl", "dsl/for_bp12.dsl", "dsl/for_bp24.dsl"}) {
        BufferContract c;
        c.buf_capacities = {{"in", 256}, {"out", 64}};
        c.param_intervals["n"] = SoundInterval::exact(-5, 64);
        c.param_intervals["base"] = SoundInterval::exact(0, 100);
        auto r = eng.compile_or_get(load_dsl_file(bp), c);
        assert(r.verified && r.fn_ptr);
        for (int64_t nv : {-1LL, 0LL}) {
            std::fill(out32.begin(), out32.end(), SENT32);
            reinterpret_cast<void(*)(const uint8_t*, int32_t*, int64_t, int32_t)>(r.fn_ptr)(
                in_u8.data(), out32.data(), nv, 10);
            check_i32_sentinel(out32, SENT32);
        }
    }
    {
        BufferContract c;
        c.buf_capacities = {{"in", 64}, {"dict", 256}, {"out", 64}};
        c.param_intervals["n"] = SoundInterval::exact(-5, 64);
        for (auto gp : {GatherPolicy::FORCE_SW_GATHER, GatherPolicy::FORCE_HW_GATHER}) {
            auto r = eng.compile_or_get(load_dsl_file("dsl/dict_u8.dsl"), c, SimdPolicy::AUTO_AVX2, gp);
            assert(r.verified && r.fn_ptr);
            for (int64_t nv : {-1LL, 0LL}) {
                std::fill(out32.begin(), out32.end(), SENT32);
                reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, int64_t)>(r.fn_ptr)(
                    in_u8.data(), dict.data(), out32.data(), nv);
                check_i32_sentinel(out32, SENT32);
            }
        }
    }
    {
        BufferContract c;
        c.buf_capacities = {{"vals", 64}, {"ends", 64}, {"out", 64}};
        c.param_intervals["nruns"] = SoundInterval::exact(-5, 64);
        c.chunk_headers_validated = true;
        auto r = eng.compile_or_get(load_dsl_file("dsl/ree.dsl"), c);
        assert(r.verified && r.fn_ptr);
        for (int64_t nv : {-1LL, 0LL}) {
            std::fill(out32.begin(), out32.end(), SENT32);
            reinterpret_cast<void(*)(const int32_t*, const uint32_t*, int64_t, int32_t*)>(r.fn_ptr)(
                rvals.data(), rends.data(), nv, out32.data());
            check_i32_sentinel(out32, SENT32);
        }
    }
    {
        BufferContract c;
        c.buf_capacities = {{"in", 64}, {"sym_tab", 256}, {"sym_len", 256}, {"out", 520}};
        c.param_intervals["in_len"] = SoundInterval::exact(-5, 64);
        c.chunk_headers_validated = true;
        auto r = eng.compile_or_get(load_dsl_file("dsl/fsst.dsl"), c);
        assert(r.verified && r.fn_ptr);
        for (int64_t nv : {-1LL, 0LL}) {
            std::fill(out8.begin(), out8.end(), 0x5A);
            int64_t ret = reinterpret_cast<int64_t(*)(const uint8_t*, int64_t, const uint64_t*, const uint8_t*, uint8_t*)>(
                r.fn_ptr)(in_u8.data(), nv, sym_tab.data(), sym_len.data(), out8.data());
            assert(ret == 0);
            for (uint8_t b : out8) assert(b == 0x5A);
        }
    }
    {
        BufferContract c;
        c.buf_capacities = {{"in", 64}};
        c.param_intervals["n"] = SoundInterval::exact(-5, 64);
        c.param_intervals["thr"] = SoundInterval::exact(50, 50);
        for (auto sp : {SimdPolicy::AUTO_AVX2, SimdPolicy::FORCE_SCALAR}) {
            auto r = eng.compile_or_get(load_dsl_file("dsl/filter_sel.dsl"), c, sp);
            assert(r.verified && r.fn_ptr);
            for (int64_t nv : {-1LL, 0LL}) {
                int64_t ret = reinterpret_cast<int64_t(*)(const int32_t*, int64_t, int32_t)>(
                    r.fn_ptr)(sdata.data(), nv, 50);
                assert(ret == 0);
            }
        }
    }
    std::cout << "  [PASS] All 8 signed i64 kernel types (for_bp{4,8,12,24}, dict_u8, ree, fsst, filter_sel) return 0-trip on n=-1 and n=0\n";
}

static void test_unstructured_while_rejected() {
    std::cout << "\n=== [4/5] Testing Turing-Incomplete Syntax & Parser Hardening ===\n";
    SpnedEngine eng;
    BufferContract c;
    {
        std::string bad = "decoder bad(buf out: i32) { i <- 0; while i < 10 do { out[i] <- 0; } }";
        auto r = eng.compile_or_get(bad, c);
        assert(!r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected Turing-complete while loop cleanly: " << r.error << "\n";
    }
    {
        std::string deep = "decoder deep(buf out: i32, param n: i64) { x <- ";
        for (int i = 0; i < 100; ++i) deep += "(";
        deep += "n";
        for (int i = 0; i < 100; ++i) deep += " + 1)";
        deep += "; out[0] <- x; }";
        auto r = eng.compile_or_get(deep, c);
        assert(!r.parsed && !r.verified && !r.fn_ptr);
        std::string deep_if = "decoder deep_if(buf out: i32, param n: i64) { ";
        for (int i = 0; i < 100; ++i) deep_if += "if n < 10 then { ";
        deep_if += "out[0] <- 1;";
        for (int i = 0; i < 100; ++i) deep_if += " }";
        deep_if += " }";
        auto r2 = eng.compile_or_get(deep_if, c);
        assert(!r2.parsed && !r2.verified && !r2.fn_ptr);
        std::cout << "  [PASS] Rejected 100-level deep expr/stmt nesting DoS: " << r2.error << "\n";
    }
    {
        std::string dup = "decoder dup(buf in: u8, buf in: i32) { in[0] <- 1; }";
        auto r = eng.compile_or_get(dup, c);
        assert(!r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected duplicate buffer declaration: " << r.error << "\n";
    }
    {
        std::string eof = "decoder trunc(buf in: u8";
        auto r = eng.compile_or_get(eof, c);
        assert(!r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected truncated EOF input cleanly: " << r.error << "\n";
    }
    {
        std::string args7 = "decoder a7(buf b0: u8, buf b1: u8, buf b2: u8, buf b3: u8, buf b4: u8, buf b5: u8, param p6: i64) { b0[0] <- 0; }";
        auto r = eng.compile_or_get(args7, c);
        assert(!r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected >6 ABI arguments at parse time: " << r.error << "\n";
    }
    {
        std::string wrap_branch = "decoder wrap_br(buf in: u8, param n: i64) { "
                                  "for i in [0, n) do { if i + 9223372036854775800 < 0 then { v <- in[99999999]; } } }";
        BufferContract wc;
        wc.buf_capacities = {{"in", 128}};
        wc.param_intervals["n"] = SoundInterval::exact(0, 100);
        auto r = eng.compile_or_get(wrap_branch, wc);
        assert(r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected dead-branch two's-complement overflow bypass: " << r.error << "\n";
    }
    {
        std::string bad_s8 = "decoder bad_s8(buf out: i32) { store8(out, 0, 12345); }";
        BufferContract sc;
        sc.buf_capacities = {{"out", 64}};
        auto r = eng.compile_or_get(bad_s8, sc);
        assert(r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected store8 on non-u8 buffer cleanly: " << r.error << "\n";
    }
    {
        std::string clobber = "decoder clobber(param p0: i64, param p1: i64, param p2: i64, param p3: i64, "
                              "buf out: i32, param n: i64) { for i in [0, n) do { out[i] <- out[i] + 1; } }";
        BufferContract cc;
        cc.buf_capacities = {{"out", 64}};
        cc.param_intervals["n"] = SoundInterval::exact(0, 64);
        auto r = eng.compile_or_get(clobber, cc);
        assert(r.parsed && r.verified && !r.fn_ptr && !r.error.empty());
        std::cout << "  [PASS] Refused ABI scratch-register clobber in codegen: " << r.error << "\n";
    }
    {
        std::string bad_hex = "decoder bad_hex(buf out: i32) { x <- 0x; out[0] <- x; }";
        auto r = eng.compile_or_get(bad_hex, c);
        assert(!r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected empty hex literal cleanly: " << r.error << "\n";
    }
    {
        std::string bad_u8out = "decoder bad_u8out(buf in: u8, buf out: u8, param n: i64) { "
                                "for i in [0, n) do { out[i] <- in[i]; } }";
        BufferContract uc;
        uc.buf_capacities = {{"in", 64}, {"out", 64}};
        uc.param_intervals["n"] = SoundInterval::exact(0, 64);
        auto r = eng.compile_or_get(bad_u8out, uc);
        assert(r.parsed && r.verified && !r.fn_ptr && !r.error.empty());
        std::cout << "  [PASS] Refused element-width mismatch (u8 output) in codegen: " << r.error << "\n";
    }
    {
        std::string bad_xor = "decoder bad_xor(buf in: u32, buf out: i32, param n: i64) { "
                              "for i in [0, n) do { out[i] <- in[i] ^ 0x55; } }";
        BufferContract xc;
        xc.buf_capacities = {{"in", 64}, {"out", 64}};
        xc.param_intervals["n"] = SoundInterval::exact(0, 64);
        auto r = eng.compile_or_get(bad_xor, xc);
        assert(r.parsed && r.verified && !r.fn_ptr && !r.error.empty());
        std::cout << "  [PASS] Refused unsupported AST op in codegen cleanly: " << r.error << "\n";
    }
    {
        std::string mask_u32 = "decoder mask_u32(buf in: u32, buf out: i32, param n: i64) { "
                               "for i in [0, n) do { out[i] <- in[i] & 255; } }";
        const int64_t MN = 25;
        BufferContract mc;
        mc.buf_capacities = {{"in", MN}, {"out", MN}};
        mc.param_intervals["n"] = SoundInterval::exact(0, MN);
        std::vector<uint32_t> min_buf(MN);
        for (int64_t idx = 0; idx < MN; ++idx) min_buf[idx] = 0x12345600u + static_cast<uint32_t>(idx);
        for (auto sp : {SimdPolicy::AUTO_AVX2, SimdPolicy::FORCE_SCALAR}) {
            auto r = eng.compile_or_get(mask_u32, mc, sp);
            assert(r.verified && r.fn_ptr);
            std::vector<int32_t> mout(MN, -1);
            reinterpret_cast<void(*)(const uint32_t*, int32_t*, int64_t)>(r.fn_ptr)(min_buf.data(), mout.data(), MN);
            for (int64_t idx = 0; idx < MN; ++idx) {
                assert(mout[idx] == static_cast<int32_t>(min_buf[idx] & 255u));
            }
        }
        std::cout << "  [PASS] Verified u32 & 255 bitmask parity (AVX2 + Scalar, N=" << MN << ")\n";
    }
    {
        std::string non_unit = "decoder non_unit(buf in: i32, buf out: i32, param n: i64) { "
                               "for i in [0, n) do { out[i] <- in[0]; } }";
        BufferContract c1;
        c1.buf_capacities = {{"in", 1}, {"out", 64}};
        c1.param_intervals["n"] = SoundInterval::exact(0, 64);
        auto r = eng.compile_or_get(non_unit, c1);
        assert(r.parsed && r.verified && !r.fn_ptr && !r.error.empty());
        std::cout << "  [PASS] Refused non-unit load index in[0] in codegen: " << r.error << "\n";
    }
    {
        std::string lit_bounds = "decoder lit_bounds(buf in: i32, buf out: i32, param n: i64) { "
                                 "for i in [1, 10) do { out[i] <- in[i]; } }";
        BufferContract c2;
        c2.buf_capacities = {{"in", 16}, {"out", 16}};
        c2.param_intervals["n"] = SoundInterval::exact(0, 10000);
        auto r = eng.compile_or_get(lit_bounds, c2);
        assert(r.parsed && r.verified && !r.fn_ptr && !r.error.empty());
        std::cout << "  [PASS] Refused non-[0, n) literal loop bounds in codegen: " << r.error << "\n";
    }
    {
        std::string fake_bp = "decoder fake_bp(buf in: u8, buf out: i32, param n: i64, param base: i32) { "
                              "for i in [0, n) do { out[i] <- in[0] + in[1] + base; } }";
        BufferContract c3;
        c3.buf_capacities = {{"in", 2}, {"out", 64}};
        c3.param_intervals["n"] = SoundInterval::exact(0, 64);
        c3.param_intervals["base"] = SoundInterval::exact(0, 100);
        auto r = eng.compile_or_get(fake_bp, c3);
        assert(r.parsed && r.verified && !r.fn_ptr && !r.error.empty());
        std::cout << "  [PASS] Refused fake 2-load bitpack spoofing in codegen: " << r.error << "\n";
    }
    {
        std::string fake_dict1 = "decoder fake_dict1(buf in: u8, buf dict: i32, buf out: i32, param n: i64) { "
                                 "for i in [0, n) do { out[i] <- dict[in[0] & 0xFF]; } }";
        std::string fake_dict2 = "decoder fake_dict2(buf in: u8, buf dict: i32, buf out: i32, param n: i64) { "
                                 "for i in [0, n) do { out[i] <- dict[in[i] & 0xFF] * 2; } }";
        BufferContract c4;
        c4.buf_capacities = {{"in", 64}, {"dict", 256}, {"out", 64}};
        c4.param_intervals["n"] = SoundInterval::exact(0, 64);
        auto r1 = eng.compile_or_get(fake_dict1, c4);
        auto r2 = eng.compile_or_get(fake_dict2, c4);
        assert(r1.parsed && r1.verified && !r1.fn_ptr && !r1.error.empty());
        assert(r2.parsed && r2.verified && !r2.fn_ptr && !r2.error.empty());
        std::cout << "  [PASS] Refused fake dict inner load & outer *2 op in codegen cleanly\n";
    }
    {
        std::string wrap_eq = "decoder wrap_eq(buf out: i32) { "
                              "a <- 4611686018427387903; x <- a + a + a + a + 4; "
                              "if x == 0 then { out[99999999] <- 1; } }";
        BufferContract c5;
        c5.buf_capacities = {{"out", 16}};
        auto r = eng.compile_or_get(wrap_eq, c5);
        assert(r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected wrap-around EQ dead-branch bypass: " << r.error << "\n";
    }
    {
        std::string wrap_lt = "decoder wrap_lt(buf out: i32) { "
                              "a <- -4611686018427387903; rhs <- a + a - 10; x <- 0; "
                              "if x < rhs then { out[99999999] <- 1; } }";
        BufferContract c6;
        c6.buf_capacities = {{"out", 16}};
        auto r = eng.compile_or_get(wrap_lt, c6);
        assert(r.parsed && !r.verified && !r.fn_ptr);
        std::cout << "  [PASS] Rejected wrap-around non-finite RHS LT branch bypass: " << r.error << "\n";
    }
    {
        std::string bad_lit_pc = "decoder bad_pc(buf in: u32, buf out: i32) { precond in in [10, 5]; out[0] <- in[0]; }";
        auto r_lit = eng.compile_or_get(bad_lit_pc, c);
        assert(!r_lit.parsed && !r_lit.verified && !r_lit.fn_ptr);

        std::string bad_dyn_pc = "decoder dyn_pc(buf ends: u32, param nruns: i64, buf out: i32) { "
                                 "precond ends in [100, out_cap]; "
                                 "for r in [0, nruns) do { x <- ends[r]; out[r] <- x; } }";
        BufferContract c7;
        c7.buf_capacities = {{"ends", 4}, {"out", 50}};
        c7.param_intervals["nruns"] = SoundInterval::exact(0, 4);
        auto r_dyn = eng.compile_or_get(bad_dyn_pc, c7);
        assert(r_dyn.parsed && !r_dyn.verified && !r_dyn.fn_ptr);
        std::cout << "  [PASS] Rejected inverted literal & dynamic precond ranges cleanly\n";
    }
    {
        std::string dict_mask15 = "decoder dict_u8_mask15(buf in: u8, buf dict: i32, buf out: i32, param n: i64) { "
                                  "for i in [0, n) do { s <- in[i] & 15; out[i] <- dict[s]; } }";
        const int64_t DN = 25;
        BufferContract c8;
        c8.buf_capacities = {{"in", DN}, {"dict", 16}, {"out", DN}};
        c8.param_intervals["n"] = SoundInterval::exact(0, DN);
        std::vector<uint8_t> d_in(DN);
        std::vector<int32_t> d_tbl(16);
        for (int64_t i = 0; i < DN; ++i) d_in[i] = static_cast<uint8_t>((i * 17 + 200) & 0xFF);
        for (int i = 0; i < 16; ++i) d_tbl[i] = 1000 + i * 7;

        for (auto pol : {std::make_pair(SimdPolicy::AUTO_AVX2, GatherPolicy::FORCE_SW_GATHER),
                         std::make_pair(SimdPolicy::AUTO_AVX2, GatherPolicy::FORCE_HW_GATHER),
                         std::make_pair(SimdPolicy::FORCE_SCALAR, GatherPolicy::AUTO)}) {
            auto r = eng.compile_or_get(dict_mask15, c8, pol.first, pol.second);
            assert(r.verified && r.fn_ptr);
            std::vector<int32_t> d_out(DN, -1);
            reinterpret_cast<void(*)(const uint8_t*, const int32_t*, int32_t*, int64_t)>(r.fn_ptr)(
                d_in.data(), d_tbl.data(), d_out.data(), DN);
            for (int64_t i = 0; i < DN; ++i) {
                assert(d_out[i] == d_tbl[d_in[i] & 15]);
            }
        }
        std::cout << "  [PASS] Verified sub-256 u8 dict mask15 parity & ASan safety (SWG/HWG/Scalar)\n";
    }
    test_negative_bound_runtime_canary();
}

static void test_differential_fuzzer_10k() {
    std::cout << "\n=== [5/5] Differential Soundness Fuzzer (10,000 Random Expressions & Bounded Loops) ===\n";
    std::mt19937_64 rng(20270501ULL);

    const std::vector<std::pair<int64_t, int64_t>> interval_pool = {
        {0, 0}, {0, 5}, {0, 15}, {0, 63}, {0, 64}, {0, 255},
        {-1, 5}, {-8, 8}, {-100, 100}, {1, 31}, {10, 20},
        {1LL << 28, 1LL << 30}, {-(1LL << 30), -(1LL << 28)}, {0, 1LL << 50}
    };
    const std::vector<int64_t> const_pool = {-8, -1, 0, 1, 2, 3, 7, 15, 31, 63, 64, 255, 1LL << 32};
    const char* binops[] = {"+", "-", "*", "&", "|", "^", "<<", ">>", ">>>"};
    const char* cmps[] = {"<", "<=", "=="};

    auto eval_concrete_expr = [&](auto& self, const ExprPtr& e, const std::unordered_map<std::string, int64_t>& env,
                                  const BufferContract& c) -> int64_t {
        switch (e->kind) {
            case ExprKind::CONST: return e->const_val;
            case ExprKind::VAR:   return env.at(e->name);
            case ExprKind::LOAD: {
                int64_t idx = self(self, e->lhs, env, c);
                int64_t cap = c.buf_capacities.at(e->name);
                assert(idx >= 0 && idx < cap);
                return static_cast<int64_t>((static_cast<uint64_t>(idx) * 13ULL + 7ULL) & 0x3FULL);
            }
            case ExprKind::BINOP: {
                int64_t l = self(self, e->lhs, env, c);
                int64_t r = self(self, e->rhs, env, c);
                switch (e->bop) {
                    case BinOp::ADD:  return static_cast<int64_t>(static_cast<uint64_t>(l) + static_cast<uint64_t>(r));
                    case BinOp::SUB:  return static_cast<int64_t>(static_cast<uint64_t>(l) - static_cast<uint64_t>(r));
                    case BinOp::MUL:  return static_cast<int64_t>(static_cast<uint64_t>(l) * static_cast<uint64_t>(r));
                    case BinOp::BAND: return static_cast<int64_t>(static_cast<uint64_t>(l) & static_cast<uint64_t>(r));
                    case BinOp::BOR:  return static_cast<int64_t>(static_cast<uint64_t>(l) | static_cast<uint64_t>(r));
                    case BinOp::BXOR: return static_cast<int64_t>(static_cast<uint64_t>(l) ^ static_cast<uint64_t>(r));
                    case BinOp::SHL: {
                        uint64_t s = (r >= 0 && r < 64) ? static_cast<uint64_t>(r) : 0ULL;
                        return static_cast<int64_t>(static_cast<uint64_t>(l) << s);
                    }
                    case BinOp::ASHR: {
                        uint64_t s = (r >= 0 && r < 64) ? static_cast<uint64_t>(r) : 0ULL;
                        if (s == 0) return l;
                        return (l >= 0) ? static_cast<int64_t>(static_cast<uint64_t>(l) >> s)
                                        : static_cast<int64_t>(~((~static_cast<uint64_t>(l)) >> s));
                    }
                    case BinOp::LSHR: {
                        uint64_t s = (r >= 0 && r < 64) ? static_cast<uint64_t>(r) : 0ULL;
                        return static_cast<int64_t>(static_cast<uint64_t>(l) >> s);
                    }
                }
                return 0;
            }
            case ExprKind::CMP: {
                int64_t l = self(self, e->lhs, env, c);
                int64_t r = self(self, e->rhs, env, c);
                switch (e->cop) {
                    case CmpOp::LT: return l < r;
                    case CmpOp::LE: return l <= r;
                    case CmpOp::GT: return l > r;
                    case CmpOp::GE: return l >= r;
                    case CmpOp::EQ: return l == r;
                    case CmpOp::NE: return l != r;
                }
                return 0;
            }
            case ExprKind::SELECT: {
                return self(self, e->cond, env, c) ? self(self, e->lhs, env, c) : self(self, e->rhs, env, c);
            }
        }
        return 0;
    };

    auto eval_concrete_stmts = [&](auto& self, const std::vector<StmtPtr>& stmts,
                                   std::unordered_map<std::string, int64_t>& env,
                                   const BufferContract& c, size_t& steps) -> void {
        for (const auto& st : stmts) {
            assert(++steps < 200000);
            if (st->kind == StmtKind::ASSIGN_VAR) {
                env[st->var_or_buf] = eval_concrete_expr(eval_concrete_expr, st->val, env, c);
            } else if (st->kind == StmtKind::STORE_BUF) {
                int64_t idx = eval_concrete_expr(eval_concrete_expr, st->idx, env, c);
                (void)eval_concrete_expr(eval_concrete_expr, st->val, env, c);
                int64_t cap = c.buf_capacities.at(st->var_or_buf);
                assert(idx >= 0 && (idx + st->store_span - 1) < cap);
            } else if (st->kind == StmtKind::IF_ELSE) {
                if (eval_concrete_expr(eval_concrete_expr, st->cond, env, c)) {
                    self(self, st->then_body, env, c, steps);
                } else {
                    self(self, st->else_body, env, c, steps);
                }
            } else if (st->kind == StmtKind::FOR_LOOP) {
                int64_t s0 = eval_concrete_expr(eval_concrete_expr, st->start_expr, env, c);
                int64_t e0 = eval_concrete_expr(eval_concrete_expr, st->end_expr, env, c);
                for (int64_t iv = s0; iv < e0; ++iv) {
                    env[st->var_or_buf] = iv;
                    self(self, st->then_body, env, c, steps);
                }
            } else if (st->kind == StmtKind::RETURN) {
                (void)eval_concrete_expr(eval_concrete_expr, st->val, env, c);
            }
        }
    };

    size_t accepted = 0, rejected = 0, concrete_evals = 0;
    for (size_t trial = 0; trial < 10000; ++trial) {
        auto iv0 = interval_pool[rng() % interval_pool.size()];
        auto iv1 = interval_pool[rng() % interval_pool.size()];
        int64_t n_lo = (rng() % 3 == 0) ? -2 : 0;
        int64_t n_hi = static_cast<int64_t>(rng() % 33);
        if (n_lo > n_hi) n_lo = 0;
        int64_t cap_tbl = static_cast<int64_t>(1 + (rng() % 64));
        int64_t cap_out = static_cast<int64_t>(1 + (rng() % 128));

        BufferContract c;
        c.buf_capacities = {{"tbl", cap_tbl}, {"out", cap_out}};
        c.param_intervals["p0"] = SoundInterval::exact(iv0.first, iv0.second);
        c.param_intervals["p1"] = SoundInterval::exact(iv1.first, iv1.second);
        c.param_intervals["n"]  = SoundInterval::exact(n_lo, n_hi);

        const char* op1 = binops[rng() % 9];
        const char* op2 = binops[rng() % 9];
        const char* cmp = cmps[rng() % 3];
        int64_t kc = const_pool[rng() % const_pool.size()];
        int shape = static_cast<int>(rng() % 4);

        std::string src = "decoder fuzz(buf tbl: i64, buf out: i32, param p0: i64, param p1: i64, param n: i64) {\n";
        if (shape == 0) {
            src += "  t0 <- (p0 " + std::string(op1) + " p1);\n";
            src += "  t1 <- (t0 " + std::string(op2) + " " + std::to_string(kc) + ");\n";
            if (rng() % 2 == 0) {
                src += "  t2 <- tbl[p0 & 0xF];\n";
                src += "  out[t1 & 0x1F] <- 1;\n";
                src += "  out[t0] <- 2;\n";
            } else {
                src += "  v <- tbl[t0 & 0x7];\n";
                src += "  out[t1] <- 3;\n";
            }
        } else if (shape == 1) {
            int off = static_cast<int>(rng() % 4) - 1; // -1..2
            std::string lhs = (off == 0) ? "p0" : ((off > 0) ? ("p0 + " + std::to_string(off)) : "p0 - 1");
            src += "  if " + lhs + " " + cmp + " " + std::to_string(cap_out) + " then {\n";
            src += "    out[p0 & 0xF] <- 1;\n";
            src += "    out[" + std::string((off > 0) ? "p0 + " + std::to_string(off) : "p0") + "] <- 2;\n";
            src += "  } else {\n";
            src += "    idx <- select(p1 < 8, p1 & 0x7, p0 & 0x3);\n";
            src += "    out[idx] <- 3;\n";
            src += "  }\n";
        } else if (shape == 2) {
            std::string delta = (rng() % 3 == 0) ? "1" : ((rng() % 2 == 0) ? std::to_string(kc) : "p1");
            src += "  cur <- p0 & 0xF;\n";
            src += "  for i in [0, n) do {\n";
            src += "    v <- tbl[i & 0xF];\n";
            src += "    out[cur] <- 1;\n";
            src += "    cur <- cur + " + delta + ";\n";
            src += "  }\n";
        } else {
            src += "  x <- 0;\n";
            src += "  y <- 0;\n";
            src += "  for i in [0, n) do {\n";
            if (rng() % 2 == 0) {
                src += "    if i + 1 < n then {\n";
                src += "      v <- tbl[i + 1];\n";
                src += "      out[y & 0xF] <- 1;\n";
                src += "    }\n";
            }
            if (rng() % 2 == 0) {
                src += "    y <- y + x;\n";
                src += "    x <- x + 1;\n";
                src += "    out[y] <- 1;\n";
            } else {
                src += "    t <- x;\n";
                src += "    x <- t + 1;\n";
                src += "    out[x] <- 1;\n";
            }
            src += "  }\n";
        }
        src += "}\n";

        IRProgram ir = parse_dsl(src, false);
        VerifyReport rep = verify_ir(ir, c);
        if (!rep.safe) {
            rejected++;
            continue;
        }
        accepted++;

        auto sample_vals = [&](int64_t lo, int64_t hi) {
            std::vector<int64_t> pts{lo, hi};
            if (lo < hi) {
                pts.push_back(lo + 1);
                pts.push_back(hi - 1);
                if (lo <= 0 && 0 <= hi) pts.push_back(0);
                uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
                for (int k = 0; k < 2; ++k) {
                    uint64_t r = rng() % (span + 1ULL);
                    pts.push_back(static_cast<int64_t>(static_cast<uint64_t>(lo) + r));
                }
            }
            return pts;
        };
        auto p0s = sample_vals(iv0.first, iv0.second);
        auto p1s = sample_vals(iv1.first, iv1.second);
        auto ns  = sample_vals(n_lo, n_hi);
        for (size_t s = 0; s < p0s.size(); ++s) {
            std::unordered_map<std::string, int64_t> cenv = {
                {"p0", p0s[s % p0s.size()]},
                {"p1", p1s[(s * 3 + 1) % p1s.size()]},
                {"n",  ns[(s * 5 + 2) % ns.size()]}
            };
            size_t steps = 0;
            eval_concrete_stmts(eval_concrete_stmts, ir.body, cenv, c, steps);
            concrete_evals++;
        }
    }
    assert(accepted > 0 && rejected > 0);
    std::cout << "  [PASS] 10,000/10,000 random programs checked (accepted=" << accepted
              << ", rejected=" << rejected << ", concrete_evals=" << concrete_evals
              << ", OOB escapes=0)\n";
}

int main() {
    test_all_12_decoders();
    test_16_redteam_cases();
    test_concurrent_sha256_cache();
    test_unstructured_while_rejected();
    test_differential_fuzzer_10k();
    std::cout << "\nALL COMPILER, VERIFIER, RED-TEAM, FUZZER & CODEGEN TESTS PASSED!\n";
    return 0;
}
