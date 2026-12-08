#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace spned {

// Absorbing extremum sentinel Omega = 2^62 (< 2^63 - 1 for Lemma 1 Z_64 equivalence)
inline constexpr __int128 ABS_OMEGA = ((__int128)1 << 62);

struct SoundInterval {
    __int128 l;
    __int128 u;
    bool neg_inf;
    bool pos_inf;
    bool is_bot;

    static SoundInterval bottom() { return {0, -1, false, false, true}; }
    static SoundInterval top()    { return {-ABS_OMEGA, ABS_OMEGA, true, true, false}; }

    static SoundInterval from_i128(__int128 lo, __int128 hi) {
        if (lo > hi) return bottom();
        if (lo <= -ABS_OMEGA || hi >= ABS_OMEGA) return top();
        return {lo, hi, false, false, false};
    }

    static SoundInterval exact(int64_t lo, int64_t hi) {
        return from_i128((__int128)lo, (__int128)hi);
    }

    static SoundInterval point(int64_t v) { return exact(v, v); }

    bool is_finite() const { return !is_bot && !neg_inf && !pos_inf; }
};

inline SoundInterval iv_join(SoundInterval a, SoundInterval b) {
    if (a.is_bot) return b;
    if (b.is_bot) return a;
    SoundInterval r;
    r.is_bot = false;
    r.neg_inf = a.neg_inf || b.neg_inf;
    r.pos_inf = a.pos_inf || b.pos_inf;
    r.l = r.neg_inf ? -ABS_OMEGA : std::min(a.l, b.l);
    r.u = r.pos_inf ?  ABS_OMEGA : std::max(a.u, b.u);
    return r;
}

inline SoundInterval iv_meet(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    bool ninf = a.neg_inf && b.neg_inf;
    bool pinf = a.pos_inf && b.pos_inf;
    __int128 lo = ninf ? -ABS_OMEGA : (a.neg_inf ? b.l : (b.neg_inf ? a.l : std::max(a.l, b.l)));
    __int128 hi = pinf ?  ABS_OMEGA : (a.pos_inf ? b.u : (b.pos_inf ? a.u : std::min(a.u, b.u)));
    if (!ninf && !pinf && lo > hi) return SoundInterval::bottom();
    return {lo, hi, ninf, pinf, false};
}

inline SoundInterval iv_neg(SoundInterval a) {
    if (a.is_bot) return SoundInterval::bottom();
    return { -a.u, -a.l, a.pos_inf, a.neg_inf, false };
}

inline SoundInterval iv_add(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !b.is_finite()) return SoundInterval::top();
    return SoundInterval::from_i128(a.l + b.l, a.u + b.u);
}

inline SoundInterval iv_sub(SoundInterval a, SoundInterval b) {
    return iv_add(a, iv_neg(b));
}

inline SoundInterval iv_mul(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !b.is_finite()) return SoundInterval::top();
    __int128 p1 = a.l * b.l;
    __int128 p2 = a.l * b.u;
    __int128 p3 = a.u * b.l;
    __int128 p4 = a.u * b.u;
    __int128 lo = std::min({p1, p2, p3, p4});
    __int128 hi = std::max({p1, p2, p3, p4});
    return SoundInterval::from_i128(lo, hi);
}

// Eq. (5): Sound two's-complement bitmask transfer function for constant mask m >= 0
inline SoundInterval iv_bitmask(SoundInterval a, int64_t mask) {
    if (a.is_bot) return SoundInterval::bottom();
    if (mask < 0) return SoundInterval::top();
    // Ensure m = 2^k - 1 or non-negative mask:
    // For x >= 0 and any mask >= 0: 0 <= (x & mask) <= min(x, mask).
    // For signed/negative/wrapped two's-complement x: 0 <= (x & mask) <= mask.
    if (!a.neg_inf && a.l >= 0) {
        __int128 hi = a.pos_inf ? (__int128)mask : std::min(a.u, (__int128)mask);
        return SoundInterval::from_i128(0, hi);
    }
    return SoundInterval::from_i128(0, (__int128)mask);
}

inline SoundInterval iv_bitand(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    if (b.is_finite() && b.l == b.u && b.l >= 0 && b.l <= (int64_t)0x7FFFFFFFFFFFFFFFLL) {
        return iv_bitmask(a, (int64_t)b.l);
    }
    if (a.is_finite() && a.l == a.u && a.l >= 0 && a.l <= (int64_t)0x7FFFFFFFFFFFFFFFLL) {
        return iv_bitmask(b, (int64_t)a.l);
    }
    if (!a.neg_inf && a.l >= 0 && !b.neg_inf && b.l >= 0) {
        __int128 hi = ABS_OMEGA;
        if (!a.pos_inf && !b.pos_inf) hi = std::min(a.u, b.u);
        else if (!a.pos_inf) hi = a.u;
        else if (!b.pos_inf) hi = b.u;
        else return SoundInterval::from_i128(0, ABS_OMEGA);
        return SoundInterval::from_i128(0, hi);
    }
    return SoundInterval::top();
}

inline SoundInterval iv_bitor_xor(SoundInterval a, SoundInterval b) {
    if (a.is_bot || b.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !b.is_finite() || a.l < 0 || b.l < 0) return SoundInterval::top();
    uint64_t mx = (uint64_t)std::max(a.u, b.u);
    if (mx == 0) return SoundInterval::point(0);
    int bits = 64 - __builtin_clzll(mx);
    __int128 hi = ((__int128)1 << bits) - 1;
    return SoundInterval::from_i128(0, hi);
}

inline SoundInterval iv_shl(SoundInterval a, SoundInterval sh) {
    if (a.is_bot || sh.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !sh.is_finite() || sh.l < 0 || sh.u > 63) return SoundInterval::top();
    int sl = (int)sh.l;
    int su = (int)sh.u;
    __int128 ml = ((__int128)1 << sl);
    __int128 mu = ((__int128)1 << su);
    __int128 p1 = a.l * ml;
    __int128 p2 = a.l * mu;
    __int128 p3 = a.u * ml;
    __int128 p4 = a.u * mu;
    return SoundInterval::from_i128(std::min({p1, p2, p3, p4}), std::max({p1, p2, p3, p4}));
}

inline __int128 ashr_128(__int128 x, int s) {
    if (s == 0) return x;
    if (x >= 0) return x >> s;
    return ~((~x) >> s);
}

// Arithmetic right shift (sign-preserving >>)
inline SoundInterval iv_ashr(SoundInterval a, SoundInterval sh) {
    if (a.is_bot || sh.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !sh.is_finite() || sh.l < 0 || sh.u > 63) return SoundInterval::top();
    int sl = (int)sh.l;
    int su = (int)sh.u;
    __int128 p1 = ashr_128(a.l, sl);
    __int128 p2 = ashr_128(a.l, su);
    __int128 p3 = ashr_128(a.u, sl);
    __int128 p4 = ashr_128(a.u, su);
    return SoundInterval::from_i128(std::min({p1, p2, p3, p4}), std::max({p1, p2, p3, p4}));
}

// Logical unsigned right shift (>>>): requires non-negative LHS
inline SoundInterval iv_lshr(SoundInterval a, SoundInterval sh) {
    if (a.is_bot || sh.is_bot) return SoundInterval::bottom();
    if (!a.is_finite() || !sh.is_finite() || a.l < 0 || sh.l < 0 || sh.u > 63) return SoundInterval::top();
    int sl = (int)sh.l;
    int su = (int)sh.u;
    return SoundInterval::from_i128(a.l >> su, a.u >> sl);
}

// Eq. (6): Affine loop-region summary
inline SoundInterval iv_loop_summary(SoundInterval init, SoundInterval trip_k, SoundInterval step_delta) {
    if (init.is_bot || trip_k.is_bot) return SoundInterval::bottom();
    if (trip_k.is_finite() && trip_k.u <= 0) return init; // 0 trips
    if (step_delta.is_bot) return init;
    if (!init.is_finite() || !trip_k.is_finite() || !step_delta.is_finite() || trip_k.l < 0) {
        return SoundInterval::top();
    }
    __int128 K = trip_k.u;
    __int128 dl = std::min((__int128)0, step_delta.l);
    __int128 du = std::max((__int128)0, step_delta.u);
    SoundInterval span = iv_mul(SoundInterval::from_i128(K, K), SoundInterval::from_i128(dl, du));
    return iv_add(init, span);
}

// Independent non-affine reset summary: x <- e where e does not depend on x
inline SoundInterval iv_reset_summary(SoundInterval init, SoundInterval reset_val) {
    return iv_join(init, reset_val);
}

// Branch narrowing assume(x + off < rhs)
inline SoundInterval iv_assume_lt(SoundInterval x, SoundInterval rhs, __int128 off = 0) {
    if (x.is_bot || rhs.is_bot) return SoundInterval::bottom();
    if (!x.is_finite() || !rhs.is_finite()) return x;
    __int128 upper = rhs.u - off - 1;
    if (upper <= -ABS_OMEGA) return SoundInterval::bottom();
    if (upper >= ABS_OMEGA) return x;
    return iv_meet(x, {-ABS_OMEGA, upper, true, false, false});
}

// Branch narrowing assume(x + off >= rhs)
inline SoundInterval iv_assume_ge(SoundInterval x, SoundInterval rhs, __int128 off = 0) {
    if (x.is_bot || rhs.is_bot) return SoundInterval::bottom();
    if (!x.is_finite() || !rhs.is_finite()) return x;
    __int128 lower = rhs.l - off;
    if (lower >= ABS_OMEGA) return SoundInterval::bottom();
    if (lower <= -ABS_OMEGA) return x;
    return iv_meet(x, {lower, ABS_OMEGA, false, true, false});
}

// Spatial memory safety check for an access spanning [idx, idx + span_elems - 1]
inline bool iv_check_mem(SoundInterval idx, int64_t capacity_elems, int64_t span_elems = 1) {
    if (idx.is_bot) return true;
    if (!idx.is_finite() || capacity_elems <= 0 || span_elems <= 0) return false;
    return idx.l >= 0 && (idx.u + span_elems - 1) < capacity_elems;
}

// O(|Header|) runtime chunk-header metadata precondition validators
inline bool validate_fsst_header(const uint8_t* sym_len, size_t n = 255) {
    for (size_t c = 0; c < n; ++c) {
        if (sym_len[c] < 1 || sym_len[c] > 8) return false;
    }
    return true;
}

inline bool validate_ree_header(const uint32_t* run_ends, size_t nruns, size_t out_capacity) {
    uint64_t prev = 0;
    for (size_t r = 0; r < nruns; ++r) {
        uint64_t e = run_ends[r];
        if (e < prev || e > out_capacity) return false;
        prev = e;
    }
    return true;
}

} // namespace spned
