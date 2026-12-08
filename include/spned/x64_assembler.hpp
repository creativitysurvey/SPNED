#pragma once
#include "cpu_features.hpp"
#include "dsl_ir.hpp"
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace spned {

enum class Reg64 : uint8_t {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8  = 8, R9  = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

enum class Xmm : uint8_t {
    XMM0 = 0, XMM1 = 1, XMM2 = 2, XMM3 = 3, XMM4 = 4, XMM5 = 5, XMM6 = 6, XMM7 = 7,
    XMM8 = 8, XMM9 = 9, XMM10 = 10, XMM11 = 11, XMM12 = 12, XMM13 = 13, XMM14 = 14, XMM15 = 15
};

enum class Ymm : uint8_t {
    YMM0 = 0, YMM1 = 1, YMM2 = 2, YMM3 = 3, YMM4 = 4, YMM5 = 5, YMM6 = 6, YMM7 = 7,
    YMM8 = 8, YMM9 = 9, YMM10 = 10, YMM11 = 11, YMM12 = 12, YMM13 = 13, YMM14 = 14, YMM15 = 15
};

struct Label {
    bool bound = false;
    size_t offset = 0;
    std::vector<size_t> fixups;
};

class X64Asm {
    std::vector<uint8_t> code_;

    static uint8_t r3(Reg64 r) { return static_cast<uint8_t>(r) & 7u; }
    static uint8_t rx(Reg64 r) { return (static_cast<uint8_t>(r) >> 3) & 1u; }
    static uint8_t x3(Xmm r) { return static_cast<uint8_t>(r) & 7u; }
    static uint8_t y3(Ymm r) { return static_cast<uint8_t>(r) & 7u; }

    void e8(uint8_t b) { code_.push_back(b); }
    void e32(int32_t v) {
        uint32_t u = static_cast<uint32_t>(v);
        e8(static_cast<uint8_t>(u & 0xFFu));
        e8(static_cast<uint8_t>((u >> 8) & 0xFFu));
        e8(static_cast<uint8_t>((u >> 16) & 0xFFu));
        e8(static_cast<uint8_t>((u >> 24) & 0xFFu));
    }

    void rex(bool w, uint8_t reg_hi, uint8_t idx_hi, uint8_t rm_hi) {
        uint8_t b = 0x40u | (w ? 8u : 0u) | (reg_hi ? 4u : 0u) | (idx_hi ? 2u : 0u) | (rm_hi ? 1u : 0u);
        if (b != 0x40u) e8(b);
    }

    // 3-byte VEX prefix
    void vex3(uint8_t mmmmm, uint8_t W, uint8_t L, uint8_t pp,
              uint8_t reg_full, uint8_t idx_full, uint8_t rm_full, uint8_t vvvv_full) {
        uint8_t R = (~(reg_full >> 3)) & 1u;
        uint8_t X = (~(idx_full >> 3)) & 1u;
        uint8_t B = (~(rm_full >> 3)) & 1u;
        e8(0xC4u);
        e8(static_cast<uint8_t>((R << 7) | (X << 6) | (B << 5) | (mmmmm & 0x1Fu)));
        e8(static_cast<uint8_t>(((W & 1u) << 7) | ((~vvvv_full & 0xFu) << 3) | ((L & 1u) << 2) | (pp & 3u)));
    }

    void modrm(uint8_t mod, uint8_t reg3, uint8_t rm3) {
        e8(static_cast<uint8_t>(((mod & 3u) << 6) | ((reg3 & 7u) << 3) | (rm3 & 7u)));
    }

    void sib(uint8_t scale_pow2, uint8_t idx3, uint8_t base3) {
        e8(static_cast<uint8_t>(((scale_pow2 & 3u) << 6) | ((idx3 & 7u) << 3) | (base3 & 7u)));
    }

    void emit_mem_sib_disp(uint8_t reg3, Reg64 base, Reg64 idx, uint8_t scale_pow2, int32_t disp = 0) {
        uint8_t b3 = r3(base);
        uint8_t i3 = r3(idx);
        if (disp == 0 && b3 != 5) {
            modrm(0, reg3, 4);
            sib(scale_pow2, i3, b3);
        } else if (disp >= -128 && disp <= 127) {
            modrm(1, reg3, 4);
            sib(scale_pow2, i3, b3);
            e8(static_cast<uint8_t>(disp));
        } else {
            modrm(2, reg3, 4);
            sib(scale_pow2, i3, b3);
            e32(disp);
        }
    }

    void emit_rel32_jump(Label& lbl) {
        if (lbl.bound) {
            int32_t rel = static_cast<int32_t>(lbl.offset) - static_cast<int32_t>(code_.size() + 4);
            e32(rel);
        } else {
            lbl.fixups.push_back(code_.size());
            e32(0);
        }
    }

public:
    const std::vector<uint8_t>& bytes() const { return code_; }

    void bind(Label& lbl) {
        lbl.bound = true;
        lbl.offset = code_.size();
        for (size_t pos : lbl.fixups) {
            int32_t rel = static_cast<int32_t>(lbl.offset) - static_cast<int32_t>(pos + 4);
            uint32_t u = static_cast<uint32_t>(rel);
            code_[pos + 0] = static_cast<uint8_t>(u & 0xFFu);
            code_[pos + 1] = static_cast<uint8_t>((u >> 8) & 0xFFu);
            code_[pos + 2] = static_cast<uint8_t>((u >> 16) & 0xFFu);
            code_[pos + 3] = static_cast<uint8_t>((u >> 24) & 0xFFu);
        }
        lbl.fixups.clear();
    }

    // ---- Scalar x86-64 instructions ----
    void ret() { e8(0xC3u); }
    void push(Reg64 r) { rex(false, 0, 0, rx(r)); e8(static_cast<uint8_t>(0x50u + r3(r))); }
    void pop(Reg64 r)  { rex(false, 0, 0, rx(r)); e8(static_cast<uint8_t>(0x58u + r3(r))); }

    void mov_rr64(Reg64 dst, Reg64 src) {
        rex(true, rx(src), 0, rx(dst)); e8(0x89u); modrm(3, r3(src), r3(dst));
    }
    void mov_rr32(Reg64 dst, Reg64 src) {
        rex(false, rx(src), 0, rx(dst)); e8(0x89u); modrm(3, r3(src), r3(dst));
    }
    void mov_ri32(Reg64 dst, int32_t imm) {
        rex(false, 0, 0, rx(dst)); e8(static_cast<uint8_t>(0xB8u + r3(dst))); e32(imm);
    }
    void xor_rr64(Reg64 dst, Reg64 src) {
        rex(true, rx(src), 0, rx(dst)); e8(0x31u); modrm(3, r3(src), r3(dst));
    }
    void xor_rr32(Reg64 dst, Reg64 src) {
        rex(false, rx(src), 0, rx(dst)); e8(0x31u); modrm(3, r3(src), r3(dst));
    }
    void add_rr64(Reg64 dst, Reg64 src) {
        rex(true, rx(src), 0, rx(dst)); e8(0x01u); modrm(3, r3(src), r3(dst));
    }
    void add_rr32(Reg64 dst, Reg64 src) {
        rex(false, rx(src), 0, rx(dst)); e8(0x01u); modrm(3, r3(src), r3(dst));
    }
    void sub_rr32(Reg64 dst, Reg64 src) {
        rex(false, rx(src), 0, rx(dst)); e8(0x29u); modrm(3, r3(src), r3(dst));
    }
    void add_ri64(Reg64 dst, int32_t imm) {
        rex(true, 0, 0, rx(dst));
        if (imm >= -128 && imm <= 127) { e8(0x83u); modrm(3, 0, r3(dst)); e8(static_cast<uint8_t>(imm)); }
        else { e8(0x81u); modrm(3, 0, r3(dst)); e32(imm); }
    }
    void add_ri32(Reg64 dst, int32_t imm) {
        rex(false, 0, 0, rx(dst));
        if (imm >= -128 && imm <= 127) { e8(0x83u); modrm(3, 0, r3(dst)); e8(static_cast<uint8_t>(imm)); }
        else { e8(0x81u); modrm(3, 0, r3(dst)); e32(imm); }
    }
    void and_ri64(Reg64 dst, int32_t imm) {
        rex(true, 0, 0, rx(dst));
        if (imm >= -128 && imm <= 127) { e8(0x83u); modrm(3, 4, r3(dst)); e8(static_cast<uint8_t>(imm)); }
        else { e8(0x81u); modrm(3, 4, r3(dst)); e32(imm); }
    }
    void and_ri32(Reg64 dst, int32_t imm) {
        rex(false, 0, 0, rx(dst));
        if (imm >= -128 && imm <= 127) { e8(0x83u); modrm(3, 4, r3(dst)); e8(static_cast<uint8_t>(imm)); }
        else { e8(0x81u); modrm(3, 4, r3(dst)); e32(imm); }
    }
    void shl_ri32(Reg64 dst, uint8_t imm) {
        rex(false, 0, 0, rx(dst)); e8(0xC1u); modrm(3, 4, r3(dst)); e8(imm);
    }
    void shr_ri64(Reg64 dst, uint8_t imm) {
        rex(true, 0, 0, rx(dst)); e8(0xC1u); modrm(3, 5, r3(dst)); e8(imm);
    }
    void shr_ri32(Reg64 dst, uint8_t imm) {
        rex(false, 0, 0, rx(dst)); e8(0xC1u); modrm(3, 5, r3(dst)); e8(imm);
    }
    void or_rr32(Reg64 dst, Reg64 src) {
        rex(false, rx(src), 0, rx(dst)); e8(0x09u); modrm(3, r3(src), r3(dst));
    }
    void imul_rri32(Reg64 dst, Reg64 src, int32_t imm) {
        rex(false, rx(dst), 0, rx(src)); e8(0x69u); modrm(3, r3(dst), r3(src)); e32(imm);
    }
    void cmp_rr64(Reg64 lhs, Reg64 rhs) {
        rex(true, rx(rhs), 0, rx(lhs)); e8(0x39u); modrm(3, r3(rhs), r3(lhs));
    }
    void cmp_rr32(Reg64 lhs, Reg64 rhs) {
        rex(false, rx(rhs), 0, rx(lhs)); e8(0x39u); modrm(3, r3(rhs), r3(lhs));
    }
    void cmp_ri32(Reg64 lhs, int32_t imm) {
        rex(false, 0, 0, rx(lhs)); e8(0x81u); modrm(3, 7, r3(lhs)); e32(imm);
    }
    void test_ri64(Reg64 r, int32_t imm) {
        rex(true, 0, 0, rx(r)); e8(0xF7u); modrm(3, 0, r3(r)); e32(imm);
    }
    void lea_sib64(Reg64 dst, Reg64 base, Reg64 idx, uint8_t scale_pow2, int32_t disp = 0) {
        rex(true, rx(dst), rx(idx), rx(base)); e8(0x8Du);
        emit_mem_sib_disp(r3(dst), base, idx, scale_pow2, disp);
    }

    // Memory loads/stores
    void movzx8_rm(Reg64 dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 0, int32_t disp = 0) {
        rex(false, rx(dst), rx(idx), rx(base)); e8(0x0Fu); e8(0xB6u);
        emit_mem_sib_disp(r3(dst), base, idx, scale_pow2, disp);
    }
    void movzx16_rm(Reg64 dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 0, int32_t disp = 0) {
        rex(false, rx(dst), rx(idx), rx(base)); e8(0x0Fu); e8(0xB7u);
        emit_mem_sib_disp(r3(dst), base, idx, scale_pow2, disp);
    }
    void mov32_rm(Reg64 dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 0, int32_t disp = 0) {
        rex(false, rx(dst), rx(idx), rx(base)); e8(0x8Bu);
        emit_mem_sib_disp(r3(dst), base, idx, scale_pow2, disp);
    }
    void movsxd_rm(Reg64 dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 2, int32_t disp = 0) {
        rex(true, rx(dst), rx(idx), rx(base)); e8(0x63u);
        emit_mem_sib_disp(r3(dst), base, idx, scale_pow2, disp);
    }
    void mov64_rm(Reg64 dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 3, int32_t disp = 0) {
        rex(true, rx(dst), rx(idx), rx(base)); e8(0x8Bu);
        emit_mem_sib_disp(r3(dst), base, idx, scale_pow2, disp);
    }
    void mov8_mr(Reg64 base, Reg64 idx, uint8_t scale_pow2, Reg64 src, int32_t disp = 0) {
        uint8_t s_num = static_cast<uint8_t>(src);
        bool need_rex = (s_num >= 4) || rx(idx) || rx(base);
        if (need_rex) e8(static_cast<uint8_t>(0x40u | (rx(src) << 2) | (rx(idx) << 1) | rx(base)));
        e8(0x88u);
        emit_mem_sib_disp(r3(src), base, idx, scale_pow2, disp);
    }
    void mov32_mr(Reg64 base, Reg64 idx, uint8_t scale_pow2, Reg64 src, int32_t disp = 0) {
        rex(false, rx(src), rx(idx), rx(base)); e8(0x89u);
        emit_mem_sib_disp(r3(src), base, idx, scale_pow2, disp);
    }
    void mov64_mr(Reg64 base, Reg64 idx, uint8_t scale_pow2, Reg64 src, int32_t disp = 0) {
        rex(true, rx(src), rx(idx), rx(base)); e8(0x89u);
        emit_mem_sib_disp(r3(src), base, idx, scale_pow2, disp);
    }

    // Jumps (rel32)
    void jmp(Label& l) { e8(0xE9u); emit_rel32_jump(l); }
    void je(Label& l)  { e8(0x0Fu); e8(0x84u); emit_rel32_jump(l); }
    void jb(Label& l)  { e8(0x0Fu); e8(0x82u); emit_rel32_jump(l); }
    void jae(Label& l) { e8(0x0Fu); e8(0x83u); emit_rel32_jump(l); }
    void ja(Label& l)  { e8(0x0Fu); e8(0x87u); emit_rel32_jump(l); }
    void jge(Label& l) { e8(0x0Fu); e8(0x8Du); emit_rel32_jump(l); }
    void jl(Label& l)  { e8(0x0Fu); e8(0x8Cu); emit_rel32_jump(l); }
    void jle(Label& l) { e8(0x0Fu); e8(0x8Eu); emit_rel32_jump(l); }
    void jg(Label& l)  { e8(0x0Fu); e8(0x8Fu); emit_rel32_jump(l); }

    // ---- AVX / AVX2 (VEX) instructions ----
    void vzeroupper() { e8(0xC5u); e8(0xF8u); e8(0x77u); }

    void vmovd_xr(Xmm dst, Reg64 src32) {
        vex3(1, 0, 0, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(src32), 0);
        e8(0x6Eu); modrm(3, x3(dst), r3(src32));
    }
    void vmovd_xm(Xmm dst, Reg64 base, Reg64 idx, uint8_t scale_pow2, int32_t disp = 0) {
        vex3(1, 0, 0, 1, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x6Eu); emit_mem_sib_disp(x3(dst), base, idx, scale_pow2, disp);
    }
    void vmovq_rx(Reg64 dst64, Xmm src) {
        vex3(1, 1, 0, 1, static_cast<uint8_t>(src), 0, static_cast<uint8_t>(dst64), 0);
        e8(0x7Eu); modrm(3, x3(src), r3(dst64));
    }
    void vpinsrd_m(Xmm dst, Xmm src, Reg64 base, Reg64 idx, uint8_t scale_pow2, uint8_t lane, int32_t disp = 0) {
        vex3(3, 0, 0, 1, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx),
             static_cast<uint8_t>(base), static_cast<uint8_t>(src));
        e8(0x22u); emit_mem_sib_disp(x3(dst), base, idx, scale_pow2, disp); e8(lane);
    }
    void vpbroadcastd_yx(Ymm dst, Xmm src) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(src), 0);
        e8(0x58u); modrm(3, y3(dst), x3(src));
    }
    void vpbroadcastd_ym(Ymm dst, Reg64 base, Reg64 idx, uint8_t scale_pow2, int32_t disp = 0) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x58u); emit_mem_sib_disp(y3(dst), base, idx, scale_pow2, disp);
    }
    void vpmovzxbd_ym(Ymm dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 0, int32_t disp = 0) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x31u); emit_mem_sib_disp(y3(dst), base, idx, scale_pow2, disp);
    }
    void vpmovzxwd_ym(Ymm dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 1, int32_t disp = 0) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x33u); emit_mem_sib_disp(y3(dst), base, idx, scale_pow2, disp);
    }
    void vmovdqu_ym(Ymm dst, Reg64 base, Reg64 idx, uint8_t scale_pow2 = 2, int32_t disp = 0) {
        vex3(1, 0, 1, 2, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x6Fu); emit_mem_sib_disp(y3(dst), base, idx, scale_pow2, disp);
    }
    void vmovdqu_my(Reg64 base, Reg64 idx, uint8_t scale_pow2, Ymm src, int32_t disp = 0) {
        vex3(1, 0, 1, 2, static_cast<uint8_t>(src), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x7Fu); emit_mem_sib_disp(y3(src), base, idx, scale_pow2, disp);
    }
    void vmovdqu_mx(Reg64 base, Reg64 idx, uint8_t scale_pow2, Xmm src, int32_t disp = 0) {
        vex3(1, 0, 0, 2, static_cast<uint8_t>(src), static_cast<uint8_t>(idx), static_cast<uint8_t>(base), 0);
        e8(0x7Fu); emit_mem_sib_disp(x3(src), base, idx, scale_pow2, disp);
    }
    void vpxor_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xEFu); modrm(3, y3(dst), y3(s2));
    }
    void vpand_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xDBu); modrm(3, y3(dst), y3(s2));
    }
    void vpaddd_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xFEu); modrm(3, y3(dst), y3(s2));
    }
    void vpaddd_xxx(Xmm dst, Xmm s1, Xmm s2) {
        vex3(1, 0, 0, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xFEu); modrm(3, x3(dst), x3(s2));
    }
    void vpsubd_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xFAu); modrm(3, y3(dst), y3(s2));
    }
    void vpmulld_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0x40u); modrm(3, y3(dst), y3(s2));
    }
    void vpslld_yyi(Ymm dst, Ymm src, uint8_t imm) {
        vex3(1, 0, 1, 1, 0, 0, static_cast<uint8_t>(src), static_cast<uint8_t>(dst));
        e8(0x72u); modrm(3, 6, y3(src)); e8(imm);
    }
    void vpsrld_yyi(Ymm dst, Ymm src, uint8_t imm) {
        vex3(1, 0, 1, 1, 0, 0, static_cast<uint8_t>(src), static_cast<uint8_t>(dst));
        e8(0x72u); modrm(3, 2, y3(src)); e8(imm);
    }
    void vpunpckldq_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0x62u); modrm(3, y3(dst), y3(s2));
    }
    void vpunpckhdq_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0x6Au); modrm(3, y3(dst), y3(s2));
    }
    void vperm2i128(Ymm dst, Ymm s1, Ymm s2, uint8_t imm) {
        vex3(3, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0x46u); modrm(3, y3(dst), y3(s2)); e8(imm);
    }
    void vpcmpeqd_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0x76u); modrm(3, y3(dst), y3(s2));
    }
    void vpcmpgtd_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0x66u); modrm(3, y3(dst), y3(s2));
    }
    void vpgatherdd(Ymm dst, Reg64 base, Ymm idx, Ymm mask) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), static_cast<uint8_t>(idx),
             static_cast<uint8_t>(base), static_cast<uint8_t>(mask));
        e8(0x90u); modrm(0, y3(dst), 4); sib(2, y3(idx), r3(base));
    }
    void vextracti128(Xmm dst, Ymm src, uint8_t imm) {
        vex3(3, 0, 1, 1, static_cast<uint8_t>(src), 0, static_cast<uint8_t>(dst), 0);
        e8(0x39u); modrm(3, y3(src), x3(dst)); e8(imm);
    }
    void vpmovsxdq_yx(Ymm dst, Xmm src) {
        vex3(2, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(src), 0);
        e8(0x25u); modrm(3, y3(dst), x3(src));
    }
    void vpaddq_yyy(Ymm dst, Ymm s1, Ymm s2) {
        vex3(1, 0, 1, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xD4u); modrm(3, y3(dst), y3(s2));
    }
    void vpaddq_xxx(Xmm dst, Xmm s1, Xmm s2) {
        vex3(1, 0, 0, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(s2), static_cast<uint8_t>(s1));
        e8(0xD4u); modrm(3, x3(dst), x3(s2));
    }
    void vpshufd_xxi(Xmm dst, Xmm src, uint8_t imm) {
        vex3(1, 0, 0, 1, static_cast<uint8_t>(dst), 0, static_cast<uint8_t>(src), 0);
        e8(0x70u); modrm(3, x3(dst), x3(src)); e8(imm);
    }
};

// ---------------- IR-Driven Native Code Generator ----------------

class CodeGenerator {
    static Reg64 abi_arg_reg(int idx) {
        switch (idx) {
            case 0: return Reg64::RDI;
            case 1: return Reg64::RSI;
            case 2: return Reg64::RDX;
            case 3: return Reg64::RCX;
            case 4: return Reg64::R8;
            case 5: return Reg64::R9;
            default: throw std::runtime_error("Too many ABI arguments (>6)");
        }
    }

    static ExprPtr subst_var_expr(const ExprPtr& e, const std::unordered_map<std::string, ExprPtr>& locals) {
        if (!e) return nullptr;
        if (e->kind == ExprKind::VAR) {
            auto it = locals.find(e->name);
            if (it != locals.end()) return it->second;
            return e;
        }
        auto c = std::make_shared<Expr>(*e);
        c->lhs = subst_var_expr(e->lhs, locals);
        c->rhs = subst_var_expr(e->rhs, locals);
        c->cond = subst_var_expr(e->cond, locals);
        return c;
    }

    static void find_loads(const ExprPtr& e, std::vector<const Expr*>& out) {
        if (!e) return;
        if (e->kind == ExprKind::LOAD) out.push_back(e.get());
        find_loads(e->lhs, out);
        find_loads(e->rhs, out);
        find_loads(e->cond, out);
    }

    static bool has_select(const ExprPtr& e) {
        if (!e) return false;
        if (e->kind == ExprKind::SELECT) return true;
        return has_select(e->lhs) || has_select(e->rhs) || has_select(e->cond);
    }

    static void collect_consts(const ExprPtr& e, const std::unordered_map<std::string, Reg64>& param_regs,
                               std::vector<std::pair<std::string, int64_t>>& slots) {
        if (!e) return;
        if (e->kind == ExprKind::CONST) {
            for (const auto& s : slots) if (s.first.empty() && s.second == e->const_val) return;
            slots.push_back({"", e->const_val});
            return;
        }
        if (e->kind == ExprKind::VAR && param_regs.count(e->name)) {
            for (const auto& s : slots) if (s.first == e->name) return;
            slots.push_back({e->name, 0});
            return;
        }
        collect_consts(e->lhs, param_regs, slots);
        collect_consts(e->rhs, param_regs, slots);
    }

    static Ymm const_ymm(const ExprPtr& e, const std::vector<std::pair<std::string, int64_t>>& slots) {
        for (size_t i = 0; i < slots.size(); ++i) {
            if (e->kind == ExprKind::CONST && slots[i].first.empty() && slots[i].second == e->const_val)
                return static_cast<Ymm>(2 + i);
            if (e->kind == ExprKind::VAR && slots[i].first == e->name)
                return static_cast<Ymm>(2 + i);
        }
        throw std::runtime_error("Unbound constant in AVX2 emitter");
    }

    // Emit scalar x86-64 arithmetic over RAX (input LOAD already in RAX)
    static void emit_scalar_ast(X64Asm& a, const ExprPtr& e, const std::unordered_map<std::string, Reg64>& param_regs) {
        if (!e || e->kind == ExprKind::LOAD) return;
        if (e->kind == ExprKind::BINOP) {
            bool lhs_param = (e->lhs->kind == ExprKind::VAR && param_regs.count(e->lhs->name));
            bool lhs_const = (e->lhs->kind == ExprKind::CONST);
            if ((lhs_param || lhs_const) && e->bop == BinOp::ADD) {
                emit_scalar_ast(a, e->rhs, param_regs);
                if (lhs_param) a.add_rr32(Reg64::RAX, param_regs.at(e->lhs->name));
                else a.add_ri32(Reg64::RAX, static_cast<int32_t>(e->lhs->const_val));
                return;
            }
            emit_scalar_ast(a, e->lhs, param_regs);
            if (e->rhs->kind == ExprKind::CONST) {
                int64_t c64 = e->rhs->const_val;
                int32_t c = static_cast<int32_t>(c64);
                if (e->bop == BinOp::ADD) a.add_ri32(Reg64::RAX, c);
                else if (e->bop == BinOp::SUB) a.add_ri32(Reg64::RAX, static_cast<int32_t>(0u - static_cast<uint32_t>(c)));
                else if (e->bop == BinOp::MUL) a.imul_rri32(Reg64::RAX, Reg64::RAX, c);
                else if (e->bop == BinOp::BAND) a.and_ri32(Reg64::RAX, c);
                else if (e->bop == BinOp::SHL && c64 >= 0 && c64 <= 31) a.shl_ri32(Reg64::RAX, static_cast<uint8_t>(c64));
                else if (e->bop == BinOp::LSHR && c64 >= 0 && c64 <= 31) a.shr_ri32(Reg64::RAX, static_cast<uint8_t>(c64));
                else throw std::runtime_error("Unsupported scalar AST operation in CodeGenerator");
            } else if (e->rhs->kind == ExprKind::VAR && param_regs.count(e->rhs->name)) {
                if (e->bop == BinOp::ADD) a.add_rr32(Reg64::RAX, param_regs.at(e->rhs->name));
                else if (e->bop == BinOp::SUB) a.sub_rr32(Reg64::RAX, param_regs.at(e->rhs->name));
                else throw std::runtime_error("Unsupported scalar AST operation in CodeGenerator");
            } else {
                throw std::runtime_error("Unsupported scalar AST operation in CodeGenerator");
            }
            return;
        }
        throw std::runtime_error("Unsupported scalar AST operation in CodeGenerator");
    }

    // Emit AVX2 arithmetic over YMM0 (input LOAD already in YMM0)
    static void emit_avx_ast(X64Asm& a, const ExprPtr& e,
                             const std::vector<std::pair<std::string, int64_t>>& slots,
                             ValType src_type) {
        if (!e || e->kind == ExprKind::LOAD) return;
        if (e->kind == ExprKind::BINOP) {
            if (e->bop == BinOp::BAND && e->lhs->kind == ExprKind::LOAD) {
                emit_avx_ast(a, e->lhs, slots, src_type);
                if (!(src_type == ValType::U8 && e->rhs->kind == ExprKind::CONST && e->rhs->const_val == 255)) {
                    a.vpand_yyy(Ymm::YMM0, Ymm::YMM0, const_ymm(e->rhs, slots));
                }
                return;
            }
            bool lhs_imm = (e->lhs->kind == ExprKind::CONST) ||
                           (e->lhs->kind == ExprKind::VAR &&
                            std::any_of(slots.begin(), slots.end(), [&](auto& s){ return s.first == e->lhs->name; }));
            if (lhs_imm && e->bop == BinOp::ADD) {
                emit_avx_ast(a, e->rhs, slots, src_type);
                a.vpaddd_yyy(Ymm::YMM0, Ymm::YMM0, const_ymm(e->lhs, slots));
                return;
            }
            emit_avx_ast(a, e->lhs, slots, src_type);
            if (e->bop == BinOp::SHL && e->rhs->kind == ExprKind::CONST &&
                e->rhs->const_val >= 0 && e->rhs->const_val <= 31) {
                a.vpslld_yyi(Ymm::YMM0, Ymm::YMM0, static_cast<uint8_t>(e->rhs->const_val));
                return;
            }
            if (e->bop == BinOp::LSHR && e->rhs->kind == ExprKind::CONST &&
                e->rhs->const_val >= 0 && e->rhs->const_val <= 31) {
                a.vpsrld_yyi(Ymm::YMM0, Ymm::YMM0, static_cast<uint8_t>(e->rhs->const_val));
                return;
            }
            Ymm cy = const_ymm(e->rhs, slots);
            if (e->bop == BinOp::ADD) a.vpaddd_yyy(Ymm::YMM0, Ymm::YMM0, cy);
            else if (e->bop == BinOp::SUB) a.vpsubd_yyy(Ymm::YMM0, Ymm::YMM0, cy);
            else if (e->bop == BinOp::MUL) {
                if (e->rhs->kind == ExprKind::CONST && e->rhs->const_val == 2) {
                    a.vpslld_yyi(Ymm::YMM0, Ymm::YMM0, 1);
                } else {
                    a.vpmulld_yyy(Ymm::YMM0, Ymm::YMM0, cy);
                }
            } else if (e->bop == BinOp::BAND) {
                a.vpand_yyy(Ymm::YMM0, Ymm::YMM0, cy);
            } else {
                throw std::runtime_error("Unsupported AVX2 AST operation in CodeGenerator");
            }
            return;
        }
        throw std::runtime_error("Unsupported AVX2 AST operation in CodeGenerator");
    }

public:
    static std::vector<uint8_t> emit(const IRProgram& prog, const CpuFeatures& cpu,
                                     SimdPolicy sp = SimdPolicy::AUTO_AVX2,
                                     GatherPolicy gp = GatherPolicy::AUTO) {
        X64Asm a;
        const bool use_avx2 = cpu.use_avx2(sp) && prog.is_vectorizable;
        const bool use_swg  = cpu.use_sw_gather(gp);

        std::unordered_map<std::string, Reg64> buf_regs, param_regs;
        for (const auto& b : prog.buffers) {
            if (b.role == BufRole::ARG) buf_regs[b.name] = abi_arg_reg(b.abi_arg_idx);
        }
        for (const auto& p : prog.params) {
            param_regs[p.name] = abi_arg_reg(p.abi_arg_idx);
        }
        auto check_no_alias = [](std::initializer_list<Reg64> live,
                                 std::initializer_list<Reg64> scratch) {
            for (Reg64 r : live) {
                for (Reg64 s : scratch) {
                    if (r == s) {
                        throw std::runtime_error("ABI register conflict with emitter scratch registers");
                    }
                }
            }
        };
        auto is_32b = [](ValType t) { return t == ValType::I32 || t == ValType::U32; };
        auto is_const = [](const ExprPtr& e, int64_t v) {
            return e && e->kind == ExprKind::CONST && e->const_val == v;
        };
        auto is_var = [](const ExprPtr& e, const std::string& name) {
            return e && e->kind == ExprKind::VAR && e->name == name;
        };
        auto is_load_var = [&](const ExprPtr& e, const std::string& bname, const std::string& vname) {
            return e && e->kind == ExprKind::LOAD && e->name == bname && is_var(e->lhs, vname);
        };

        // ------------------------------------------------------------------
        // 1. Nested REE loop: for r in [0, nruns) { ... for p in [pos, end_pos) ... }
        // ------------------------------------------------------------------
        if (prog.num_loops == 2) {
            if (!buf_regs.count("vals") || !buf_regs.count("ends") ||
                !buf_regs.count("out") || !param_regs.count("nruns")) {
                throw std::runtime_error("Invalid REE IR contract in CodeGenerator");
            }
            if (!is_32b(prog.find_buf("vals")->elem_type) ||
                prog.find_buf("ends")->elem_type != ValType::U32 ||
                !is_32b(prog.find_buf("out")->elem_type)) {
                throw std::runtime_error("Invalid REE buffer element types in CodeGenerator");
            }
            bool ree_ok = (prog.body.size() == 2 &&
                           prog.body[0]->kind == StmtKind::ASSIGN_VAR &&
                           prog.body[0]->var_or_buf == "pos" &&
                           is_const(prog.body[0]->val, 0) &&
                           prog.body[1]->kind == StmtKind::FOR_LOOP);
            if (ree_ok) {
                const Stmt* outer = prog.body[1].get();
                ree_ok = is_const(outer->start_expr, 0) &&
                         is_var(outer->end_expr, "nruns") &&
                         outer->then_body.size() == 4;
                if (ree_ok) {
                    const Stmt* s0 = outer->then_body[0].get();
                    const Stmt* s1 = outer->then_body[1].get();
                    const Stmt* s2 = outer->then_body[2].get();
                    const Stmt* s3 = outer->then_body[3].get();
                    ree_ok = (s0->kind == StmtKind::ASSIGN_VAR && is_load_var(s0->val, "vals", outer->var_or_buf) &&
                              s1->kind == StmtKind::ASSIGN_VAR && is_load_var(s1->val, "ends", outer->var_or_buf) &&
                              s2->kind == StmtKind::FOR_LOOP &&
                              is_var(s2->start_expr, "pos") && is_var(s2->end_expr, s1->var_or_buf) &&
                              s2->then_body.size() == 1 && s2->then_body[0]->kind == StmtKind::STORE_BUF &&
                              s2->then_body[0]->var_or_buf == "out" && s2->then_body[0]->store_span == 1 &&
                              is_var(s2->then_body[0]->idx, s2->var_or_buf) &&
                              is_var(s2->then_body[0]->val, s0->var_or_buf) &&
                              s3->kind == StmtKind::ASSIGN_VAR && s3->var_or_buf == "pos" &&
                              is_var(s3->val, s1->var_or_buf));
                }
            }
            if (!ree_ok) throw std::runtime_error("Unsupported 2-loop IR structure in CodeGenerator");
            Reg64 r_vals = buf_regs.at("vals");
            Reg64 r_ends = buf_regs.at("ends");
            Reg64 r_nruns = param_regs.at("nruns");
            Reg64 r_out = buf_regs.at("out");
            check_no_alias({r_vals, r_ends, r_nruns, r_out}, {Reg64::R8, Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});

            a.xor_rr64(Reg64::R8, Reg64::R8); // r = 0
            a.xor_rr64(Reg64::R9, Reg64::R9); // pos = 0
            Label L_outer, L_outer_done;
            a.bind(L_outer);
            a.cmp_rr64(Reg64::R8, r_nruns);
            a.jge(L_outer_done);

            a.mov32_rm(Reg64::R10, r_ends, Reg64::R8, 2); // r10d = ends[r] (zero-ext 64b)
            a.mov32_rm(Reg64::RAX, r_vals, Reg64::R8, 2); // eax = vals[r]
            if (use_avx2) {
                a.vpbroadcastd_ym(Ymm::YMM0, r_vals, Reg64::R8, 2);
                Label L_vec8, L_vec4, L_tail, L_inner_done;
                a.bind(L_vec8);
                a.mov_rr64(Reg64::R11, Reg64::R9);
                a.add_ri64(Reg64::R11, 8);
                a.cmp_rr64(Reg64::R11, Reg64::R10);
                a.ja(L_vec4);
                a.vmovdqu_my(r_out, Reg64::R9, 2, Ymm::YMM0);
                a.add_ri64(Reg64::R9, 8);
                a.jmp(L_vec8);

                a.bind(L_vec4);
                a.mov_rr64(Reg64::R11, Reg64::R9);
                a.add_ri64(Reg64::R11, 4);
                a.cmp_rr64(Reg64::R11, Reg64::R10);
                a.ja(L_tail);
                a.vmovdqu_mx(r_out, Reg64::R9, 2, Xmm::XMM0);
                a.add_ri64(Reg64::R9, 4);

                a.bind(L_tail);
                a.cmp_rr64(Reg64::R9, Reg64::R10);
                a.jae(L_inner_done);
                a.mov32_mr(r_out, Reg64::R9, 2, Reg64::RAX);
                a.add_ri64(Reg64::R9, 1);
                a.jmp(L_tail);
                a.bind(L_inner_done);
            } else {
                Label L_sca, L_sca_done;
                a.bind(L_sca);
                a.cmp_rr64(Reg64::R9, Reg64::R10);
                a.jae(L_sca_done);
                a.mov32_mr(r_out, Reg64::R9, 2, Reg64::RAX);
                a.add_ri64(Reg64::R9, 1);
                a.jmp(L_sca);
                a.bind(L_sca_done);
            }
            a.add_ri64(Reg64::R8, 1);
            a.jmp(L_outer);
            a.bind(L_outer_done);
            if (use_avx2) a.vzeroupper();
            a.ret();
            return a.bytes();
        }

        // ------------------------------------------------------------------
        // 2. Variable-Step Scalar Kernel (FSST String Decompression)
        // ------------------------------------------------------------------
        if (!prog.is_vectorizable && prog.has_return) {
            if (!buf_regs.count("in") || !param_regs.count("in_len") ||
                !buf_regs.count("sym_tab") || !buf_regs.count("sym_len") || !buf_regs.count("out")) {
                throw std::runtime_error("Invalid FSST IR contract in CodeGenerator");
            }
            if (prog.find_buf("in")->elem_type != ValType::U8 ||
                prog.find_buf("sym_tab")->elem_type != ValType::U64 ||
                prog.find_buf("sym_len")->elem_type != ValType::U8 ||
                prog.find_buf("out")->elem_type != ValType::U8) {
                throw std::runtime_error("Invalid FSST buffer element types in CodeGenerator");
            }
            bool fsst_ok = (prog.body.size() == 3 &&
                            prog.body[0]->kind == StmtKind::ASSIGN_VAR &&
                            prog.body[0]->var_or_buf == "o" &&
                            is_const(prog.body[0]->val, 0) &&
                            prog.body[1]->kind == StmtKind::FOR_LOOP &&
                            prog.body[2]->kind == StmtKind::RETURN &&
                            is_var(prog.body[2]->val, "o"));
            if (fsst_ok) {
                const Stmt* lp = prog.body[1].get();
                fsst_ok = is_const(lp->start_expr, 0) && is_var(lp->end_expr, "in_len") && lp->then_body.size() == 2;
                if (fsst_ok) {
                    const Stmt* s0 = lp->then_body[0].get();
                    const Stmt* s1 = lp->then_body[1].get();
                    bool load_code_ok = (s0->kind == StmtKind::ASSIGN_VAR && s0->val &&
                                         (is_load_var(s0->val, "in", lp->var_or_buf) ||
                                          (s0->val->kind == ExprKind::BINOP && s0->val->bop == BinOp::BAND &&
                                           ((is_load_var(s0->val->lhs, "in", lp->var_or_buf) && is_const(s0->val->rhs, 255)) ||
                                            (is_const(s0->val->lhs, 255) && is_load_var(s0->val->rhs, "in", lp->var_or_buf))))));
                    bool br_ok = (s1->kind == StmtKind::IF_ELSE && s1->cond && s1->cond->kind == ExprKind::CMP &&
                                  s1->cond->cop == CmpOp::EQ && is_var(s1->cond->lhs, s0->var_or_buf) &&
                                  is_const(s1->cond->rhs, 255) &&
                                  s1->then_body.size() == 1 && s1->else_body.size() == 4);
                    bool then_ok = false, else_ok = false;
                    if (br_ok) {
                        const Stmt* inner_if = s1->then_body[0].get();
                        bool guard_ok = (inner_if->kind == StmtKind::IF_ELSE && inner_if->else_body.empty() &&
                                         inner_if->cond && inner_if->cond->kind == ExprKind::CMP &&
                                         inner_if->cond->cop == CmpOp::LT &&
                                         inner_if->cond->lhs && inner_if->cond->lhs->kind == ExprKind::BINOP &&
                                         inner_if->cond->lhs->bop == BinOp::ADD &&
                                         is_var(inner_if->cond->lhs->lhs, lp->var_or_buf) &&
                                         is_const(inner_if->cond->lhs->rhs, 1) &&
                                         is_var(inner_if->cond->rhs, "in_len") &&
                                         inner_if->then_body.size() == 4);
                        if (guard_ok) {
                            const Stmt* t0 = inner_if->then_body[0].get();
                            const Stmt* t1 = inner_if->then_body[1].get();
                            const Stmt* t2 = inner_if->then_body[2].get();
                            const Stmt* t3 = inner_if->then_body[3].get();
                            then_ok = (t0->kind == StmtKind::ASSIGN_VAR && t0->val && t0->val->kind == ExprKind::LOAD &&
                                       t0->val->name == "in" && t0->val->lhs && t0->val->lhs->kind == ExprKind::BINOP &&
                                       t0->val->lhs->bop == BinOp::ADD && is_var(t0->val->lhs->lhs, lp->var_or_buf) &&
                                       is_const(t0->val->lhs->rhs, 1) &&
                                       t1->kind == StmtKind::STORE_BUF && t1->var_or_buf == "out" && t1->store_span == 1 &&
                                       is_var(t1->idx, "o") && is_var(t1->val, t0->var_or_buf) &&
                                       t2->kind == StmtKind::ASSIGN_VAR && t2->var_or_buf == "o" &&
                                       t2->val && t2->val->kind == ExprKind::BINOP && t2->val->bop == BinOp::ADD &&
                                       is_var(t2->val->lhs, "o") && is_const(t2->val->rhs, 1) &&
                                       t3->kind == StmtKind::ASSIGN_VAR && t3->var_or_buf == lp->var_or_buf &&
                                       t3->val && t3->val->kind == ExprKind::BINOP && t3->val->bop == BinOp::ADD &&
                                       is_var(t3->val->lhs, lp->var_or_buf) && is_const(t3->val->rhs, 1));
                        }
                        const Stmt* e0 = s1->else_body[0].get();
                        const Stmt* e1 = s1->else_body[1].get();
                        const Stmt* e2 = s1->else_body[2].get();
                        const Stmt* e3 = s1->else_body[3].get();
                        else_ok = (e0->kind == StmtKind::ASSIGN_VAR && is_load_var(e0->val, "sym_tab", s0->var_or_buf) &&
                                   e1->kind == StmtKind::STORE_BUF && e1->var_or_buf == "out" && e1->store_span == 8 &&
                                   is_var(e1->idx, "o") && is_var(e1->val, e0->var_or_buf) &&
                                   e2->kind == StmtKind::ASSIGN_VAR && is_load_var(e2->val, "sym_len", s0->var_or_buf) &&
                                   e3->kind == StmtKind::ASSIGN_VAR && e3->var_or_buf == "o" &&
                                   e3->val && e3->val->kind == ExprKind::BINOP && e3->val->bop == BinOp::ADD &&
                                   is_var(e3->val->lhs, "o") && is_var(e3->val->rhs, e2->var_or_buf));
                    }
                    fsst_ok = load_code_ok && br_ok && then_ok && else_ok;
                }
            }
            if (!fsst_ok) throw std::runtime_error("Unsupported scalar-return IR structure in CodeGenerator");
            Reg64 r_in      = buf_regs.at("in");      // rdi
            Reg64 r_in_len  = param_regs.at("in_len");// rsi
            Reg64 r_sym_tab = buf_regs.at("sym_tab"); // rdx
            Reg64 r_sym_len = buf_regs.at("sym_len"); // rcx
            Reg64 r_out     = buf_regs.at("out");     // r8
            check_no_alias({r_in, r_in_len, r_sym_tab, r_sym_len, r_out}, {Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});

            a.xor_rr64(Reg64::R9, Reg64::R9);   // i = 0
            a.xor_rr64(Reg64::RAX, Reg64::RAX); // o = 0
            Label L_loop, L_escape, L_done;
            a.bind(L_loop);
            a.cmp_rr64(Reg64::R9, r_in_len);
            a.jge(L_done);
            a.movzx8_rm(Reg64::R10, r_in, Reg64::R9, 0);
            a.cmp_ri32(Reg64::R10, 255);
            a.je(L_escape);

            a.mov64_rm(Reg64::R11, r_sym_tab, Reg64::R10, 3);
            a.mov64_mr(r_out, Reg64::RAX, 0, Reg64::R11); // store8(out, o, sym)
            a.movzx8_rm(Reg64::R10, r_sym_len, Reg64::R10, 0);
            a.add_rr64(Reg64::RAX, Reg64::R10);
            a.add_ri64(Reg64::R9, 1);
            a.jmp(L_loop);

            a.bind(L_escape);
            a.add_ri64(Reg64::R9, 1);
            a.cmp_rr64(Reg64::R9, r_in_len);
            a.jge(L_done);
            a.movzx8_rm(Reg64::R10, r_in, Reg64::R9, 0);
            a.mov8_mr(r_out, Reg64::RAX, 0, Reg64::R10);
            a.add_ri64(Reg64::RAX, 1);
            a.add_ri64(Reg64::R9, 1);
            a.jmp(L_loop);

            a.bind(L_done);
            a.ret();
            return a.bytes();
        }

        // ------------------------------------------------------------------
        // 3. Single-Loop Vectorizable Kernels
        // ------------------------------------------------------------------
        const Stmt* loop = nullptr;
        size_t loop_count = 0;
        std::unordered_set<std::string> zero_init_vars;
        std::vector<const Stmt*> post_returns;
        bool seen_assign_or_ret_bad = false;
        for (const auto& s : prog.body) {
            if (s->kind == StmtKind::FOR_LOOP) {
                loop = s.get();
                loop_count++;
            } else if (!loop && s->kind == StmtKind::ASSIGN_VAR && is_const(s->val, 0)) {
                zero_init_vars.insert(s->var_or_buf);
            } else if (loop && s->kind == StmtKind::RETURN) {
                post_returns.push_back(s.get());
            } else {
                seen_assign_or_ret_bad = true;
            }
        }
        if (!loop || loop_count != 1 || seen_assign_or_ret_bad) {
            throw std::runtime_error("Unsupported IR structure in CodeGenerator");
        }
        if (!is_const(loop->start_expr, 0) || !loop->end_expr ||
            loop->end_expr->kind != ExprKind::VAR || !param_regs.count(loop->end_expr->name)) {
            throw std::runtime_error("Unsupported loop bounds in CodeGenerator");
        }

        std::string n_param_name = loop->end_expr->name;
        Reg64 r_n = param_regs.at(n_param_name);

        // Inline local SSA variables in loop body
        std::unordered_map<std::string, ExprPtr> locals;
        const Stmt* store_stmt = nullptr;
        const Stmt* red_stmt = nullptr;
        size_t store_count = 0, red_count = 0;
        for (const auto& st : loop->then_body) {
            if (st->kind == StmtKind::ASSIGN_VAR) {
                if (st->var_or_buf == loop->var_or_buf) {
                    throw std::runtime_error("Induction variable mutation unsupported in CodeGenerator");
                }
                if (st->val && st->val->kind == ExprKind::BINOP && st->val->bop == BinOp::ADD &&
                    st->val->lhs && st->val->lhs->kind == ExprKind::VAR && st->val->lhs->name == st->var_or_buf) {
                    red_stmt = st.get();
                    red_count++;
                } else {
                    locals[st->var_or_buf] = subst_var_expr(st->val, locals);
                }
            } else if (st->kind == StmtKind::STORE_BUF) {
                store_stmt = st.get();
                store_count++;
            } else {
                throw std::runtime_error("Unsupported statement inside vectorizable loop in CodeGenerator");
            }
        }
        if (red_count > 1 || store_count > 1 || (red_stmt && store_stmt)) {
            throw std::runtime_error("Unsupported multi-sink loop body in CodeGenerator");
        }

        // ---- 3a. Selective Predicate Sum Reduction ----
        if (red_stmt) {
            if (!prog.has_return || !zero_init_vars.count(red_stmt->var_or_buf) ||
                post_returns.size() != 1 || !is_var(post_returns[0]->val, red_stmt->var_or_buf)) {
                throw std::runtime_error("Unsupported reduction pattern in CodeGenerator");
            }
            ExprPtr delta_e = subst_var_expr(red_stmt->val->rhs, locals);
            std::vector<const Expr*> loads;
            find_loads(delta_e, loads);
            if (!delta_e || delta_e->kind != ExprKind::SELECT || !delta_e->cond ||
                delta_e->cond->kind != ExprKind::CMP || delta_e->cond->cop != CmpOp::LT ||
                !is_const(delta_e->rhs, 0) || loads.empty() || !buf_regs.count(loads[0]->name)) {
                throw std::runtime_error("Unsupported reduction pattern in CodeGenerator");
            }
            for (const Expr* ld : loads) {
                if (ld->name != loads[0]->name || !is_var(ld->lhs, loop->var_or_buf)) {
                    throw std::runtime_error("Unsupported reduction pattern in CodeGenerator");
                }
            }
            if (!delta_e->cond->lhs || delta_e->cond->lhs->kind != ExprKind::LOAD ||
                !delta_e->lhs || delta_e->lhs->kind != ExprKind::LOAD) {
                throw std::runtime_error("Unsupported reduction pattern in CodeGenerator");
            }
            if (prog.find_buf(loads[0]->name)->elem_type != ValType::I32) {
                throw std::runtime_error("Reduction input must be i32 in CodeGenerator");
            }
            Reg64 r_in = buf_regs.at(loads[0]->name);
            // Extract comparison threshold from select(v < thr, v, 0)
            ExprPtr cmp = delta_e->cond;
            bool thr_is_param = (cmp->rhs && cmp->rhs->kind == ExprKind::VAR && param_regs.count(cmp->rhs->name));
            bool thr_is_const = (cmp->rhs && cmp->rhs->kind == ExprKind::CONST);
            if (!thr_is_param && !thr_is_const) {
                throw std::runtime_error("Unsupported reduction pattern in CodeGenerator");
            }
            Reg64 r_thr = thr_is_param ? param_regs.at(cmp->rhs->name) : Reg64::R10;
            int32_t thr_imm = thr_is_const ? static_cast<int32_t>(cmp->rhs->const_val) : 50;
            check_no_alias({r_in, r_n}, {Reg64::RCX, Reg64::R8, Reg64::R9, Reg64::RAX});
            if (thr_is_param) check_no_alias({r_thr}, {Reg64::RCX, Reg64::R8, Reg64::R9, Reg64::RAX});
            if (!thr_is_param) check_no_alias({r_in, r_n}, {Reg64::R10});

            if (!thr_is_param) a.mov_ri32(Reg64::R10, thr_imm);
            a.xor_rr64(Reg64::RCX, Reg64::RCX); // i = 0
            a.xor_rr64(Reg64::RAX, Reg64::RAX); // sum = 0

            if (use_avx2) {
                a.mov_rr64(Reg64::R8, r_n);
                a.and_ri64(Reg64::R8, -8);
                a.vmovd_xr(Xmm::XMM2, r_thr);
                a.vpbroadcastd_yx(Ymm::YMM2, Xmm::XMM2);
                a.vpxor_yyy(Ymm::YMM4, Ymm::YMM4, Ymm::YMM4);

                Label L_vec, L_red;
                a.bind(L_vec);
                a.cmp_rr64(Reg64::RCX, Reg64::R8);
                a.jge(L_red);
                a.vmovdqu_ym(Ymm::YMM0, r_in, Reg64::RCX, 2);
                a.vpcmpgtd_yyy(Ymm::YMM1, Ymm::YMM2, Ymm::YMM0); // thr > v
                a.vpand_yyy(Ymm::YMM0, Ymm::YMM0, Ymm::YMM1);
                a.vextracti128(Xmm::XMM1, Ymm::YMM0, 1);
                a.vpmovsxdq_yx(Ymm::YMM3, Xmm::XMM0);
                a.vpmovsxdq_yx(Ymm::YMM1, Xmm::XMM1);
                a.vpaddq_yyy(Ymm::YMM4, Ymm::YMM4, Ymm::YMM3);
                a.vpaddq_yyy(Ymm::YMM4, Ymm::YMM4, Ymm::YMM1);
                a.add_ri64(Reg64::RCX, 8);
                a.jmp(L_vec);

                a.bind(L_red);
                a.vextracti128(Xmm::XMM1, Ymm::YMM4, 1);
                a.vpaddq_xxx(Xmm::XMM4, Xmm::XMM4, Xmm::XMM1);
                a.vpshufd_xxi(Xmm::XMM1, Xmm::XMM4, 0x4E);
                a.vpaddq_xxx(Xmm::XMM4, Xmm::XMM4, Xmm::XMM1);
                a.vmovq_rx(Reg64::RAX, Xmm::XMM4);
            }

            Label L_tail, L_skip, L_done;
            a.bind(L_tail);
            a.cmp_rr64(Reg64::RCX, r_n);
            a.jge(L_done);
            a.movsxd_rm(Reg64::R9, r_in, Reg64::RCX, 2);
            a.cmp_rr32(Reg64::R9, r_thr);
            a.jge(L_skip);
            a.add_rr64(Reg64::RAX, Reg64::R9);
            a.bind(L_skip);
            a.add_ri64(Reg64::RCX, 1);
            a.jmp(L_tail);

            a.bind(L_done);
            if (use_avx2) a.vzeroupper();
            a.ret();
            return a.bytes();
        }

        if (!store_stmt || prog.has_return || store_stmt->store_span != 1 ||
            !is_var(store_stmt->idx, loop->var_or_buf) ||
            !zero_init_vars.empty() || !post_returns.empty()) {
            throw std::runtime_error("Unsupported store pattern in CodeGenerator");
        }
        ExprPtr store_val = subst_var_expr(store_stmt->val, locals);
        const BufferDesc* out_desc = prog.find_buf(store_stmt->var_or_buf);
        if (!out_desc || !buf_regs.count(out_desc->name) || !is_32b(out_desc->elem_type)) {
            throw std::runtime_error("Vectorized store output must be 32-bit in CodeGenerator");
        }
        Reg64 r_out = buf_regs.at(store_stmt->var_or_buf);
        std::vector<const Expr*> loads;
        find_loads(store_val, loads);

        // ---- 3b. Sub-byte / Non-power-of-two FOR Bit-Packing (4-bit, 12-bit, 24-bit) ----
        bool has_nested_load = false;
        for (const Expr* ld : loads) {
            std::vector<const Expr*> sub;
            find_loads(ld->lhs, sub);
            if (!sub.empty()) { has_nested_load = true; break; }
        }
        if (!has_nested_load && (has_select(store_val) || loads.size() >= 2)) {
            std::vector<const Expr*> unique_loads;
            for (const Expr* ld : loads) {
                bool dup = false;
                for (const Expr* u : unique_loads) {
                    if (u->name == ld->name && exprs_structurally_equal(u->lhs, ld->lhs)) {
                        dup = true; break;
                    }
                }
                if (!dup) unique_loads.push_back(ld);
            }
            const std::string& ind = loop->var_or_buf;
            auto is_bo_add_k = [&](const ExprPtr& e, const ExprPtr& bo, int64_t k) {
                return e && e->kind == ExprKind::BINOP && e->bop == BinOp::ADD &&
                       exprs_structurally_equal(e->lhs, bo) && is_const(e->rhs, k);
            };
            std::string in_name = unique_loads.empty() ? std::string("") : unique_loads[0]->name;
            bool all_same_buf = !unique_loads.empty();
            for (const Expr* ul : unique_loads) {
                if (ul->name != in_name) { all_same_buf = false; break; }
            }
            bool is_bp4 = (all_same_buf && unique_loads.size() == 1 && has_select(store_val) &&
                           unique_loads[0]->lhs && unique_loads[0]->lhs->kind == ExprKind::BINOP &&
                           unique_loads[0]->lhs->bop == BinOp::LSHR &&
                           is_var(unique_loads[0]->lhs->lhs, ind) &&
                           is_const(unique_loads[0]->lhs->rhs, 1));
            bool is_bp12 = false;
            if (all_same_buf && unique_loads.size() == 2 && has_select(store_val)) {
                const ExprPtr& bo = unique_loads[0]->lhs;
                if (bo && bo->kind == ExprKind::BINOP && bo->bop == BinOp::LSHR &&
                    bo->lhs && bo->lhs->kind == ExprKind::BINOP && bo->lhs->bop == BinOp::MUL &&
                    is_var(bo->lhs->lhs, ind) && is_const(bo->lhs->rhs, 3) &&
                    is_const(bo->rhs, 1) && is_bo_add_k(unique_loads[1]->lhs, bo, 1)) {
                    is_bp12 = true;
                }
            }
            bool is_bp24 = false;
            if (all_same_buf && unique_loads.size() == 3) {
                const ExprPtr& bo = unique_loads[0]->lhs;
                if (bo && bo->kind == ExprKind::BINOP && bo->bop == BinOp::MUL &&
                    is_var(bo->lhs, ind) && is_const(bo->rhs, 3) &&
                    is_bo_add_k(unique_loads[1]->lhs, bo, 1) &&
                    is_bo_add_k(unique_loads[2]->lhs, bo, 2)) {
                    is_bp24 = true;
                }
            }
            bool has_base_add = (store_val && store_val->kind == ExprKind::BINOP && store_val->bop == BinOp::ADD &&
                                 (is_var(store_val->lhs, "base") || is_var(store_val->rhs, "base")));
            if ((!is_bp4 && !is_bp12 && !is_bp24) || !has_base_add ||
                !buf_regs.count(in_name) || !param_regs.count("base")) {
                throw std::runtime_error("Unsupported bitpack pattern in CodeGenerator");
            }
            if (prog.find_buf(in_name)->elem_type != ValType::U8) {
                throw std::runtime_error("Bitpack input buffer must be u8 in CodeGenerator");
            }
            Reg64 r_in = buf_regs.at(in_name);
            Reg64 r_base = param_regs.at("base");
            check_no_alias({r_in, r_out, r_n, r_base}, {Reg64::R8, Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});

            if (is_bp4) {
                if (use_avx2) {
                    a.vmovd_xr(Xmm::XMM2, r_base);
                    a.vpbroadcastd_yx(Ymm::YMM2, Xmm::XMM2);
                    a.mov_ri32(Reg64::RAX, 0x0F);
                    a.vmovd_xr(Xmm::XMM3, Reg64::RAX);
                    a.vpbroadcastd_yx(Ymm::YMM3, Xmm::XMM3);

                    a.xor_rr64(Reg64::R8, Reg64::R8);
                    a.mov_rr64(Reg64::R9, r_n);
                    a.and_ri64(Reg64::R9, -16);
                    Label L_vec16, L_tail4;
                    a.bind(L_vec16);
                    a.cmp_rr64(Reg64::R8, Reg64::R9);
                    a.jge(L_tail4);
                    a.mov_rr64(Reg64::R10, Reg64::R8);
                    a.shr_ri64(Reg64::R10, 1);
                    a.vpmovzxbd_ym(Ymm::YMM0, r_in, Reg64::R10, 0);
                    a.vpand_yyy(Ymm::YMM1, Ymm::YMM0, Ymm::YMM3);
                    a.vpsrld_yyi(Ymm::YMM0, Ymm::YMM0, 4);
                    a.vpunpckldq_yyy(Ymm::YMM4, Ymm::YMM1, Ymm::YMM0);
                    a.vpunpckhdq_yyy(Ymm::YMM5, Ymm::YMM1, Ymm::YMM0);
                    a.vperm2i128(Ymm::YMM6, Ymm::YMM4, Ymm::YMM5, 0x20);
                    a.vperm2i128(Ymm::YMM7, Ymm::YMM4, Ymm::YMM5, 0x31);
                    a.vpaddd_yyy(Ymm::YMM6, Ymm::YMM6, Ymm::YMM2);
                    a.vpaddd_yyy(Ymm::YMM7, Ymm::YMM7, Ymm::YMM2);
                    a.vmovdqu_my(r_out, Reg64::R8, 2, Ymm::YMM6, 0);
                    a.vmovdqu_my(r_out, Reg64::R8, 2, Ymm::YMM7, 32);
                    a.add_ri64(Reg64::R8, 16);
                    a.jmp(L_vec16);

                    a.bind(L_tail4);
                    Label L_even, L_store, L_done;
                    a.cmp_rr64(Reg64::R8, r_n);
                    a.jge(L_done);
                    a.mov_rr64(Reg64::R10, Reg64::R8);
                    a.shr_ri64(Reg64::R10, 1);
                    a.movzx8_rm(Reg64::RAX, r_in, Reg64::R10, 0);
                    a.test_ri64(Reg64::R8, 1);
                    a.je(L_even);
                    a.shr_ri32(Reg64::RAX, 4);
                    a.jmp(L_store);
                    a.bind(L_even);
                    a.and_ri32(Reg64::RAX, 0x0F);
                    a.bind(L_store);
                    a.add_rr32(Reg64::RAX, r_base);
                    a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX);
                    a.add_ri64(Reg64::R8, 1);
                    a.jmp(L_tail4);
                    a.bind(L_done);
                    a.vzeroupper();
                    a.ret();
                    return a.bytes();
                } else {
                    a.xor_rr64(Reg64::R8, Reg64::R8);
                    Label L_sca, L_even, L_store, L_done;
                    a.bind(L_sca);
                    a.cmp_rr64(Reg64::R8, r_n);
                    a.jge(L_done);
                    a.mov_rr64(Reg64::R10, Reg64::R8);
                    a.shr_ri64(Reg64::R10, 1);
                    a.movzx8_rm(Reg64::RAX, r_in, Reg64::R10, 0);
                    a.test_ri64(Reg64::R8, 1);
                    a.je(L_even);
                    a.shr_ri32(Reg64::RAX, 4);
                    a.jmp(L_store);
                    a.bind(L_even);
                    a.and_ri32(Reg64::RAX, 0x0F);
                    a.bind(L_store);
                    a.add_rr32(Reg64::RAX, r_base);
                    a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX);
                    a.add_ri64(Reg64::R8, 1);
                    a.jmp(L_sca);
                    a.bind(L_done);
                    a.ret();
                    return a.bytes();
                }
            }

            if (is_bp12) {
                // Safe 4-wide unrolled loop leaving >= 2 elements for tight 2-byte+1-byte scalar tail
                a.xor_rr64(Reg64::R8, Reg64::R8);
                Label L_no4, L_loop4, L_tail12, L_even12, L_store12, L_done12;
                a.mov_ri32(Reg64::R9, 6);
                a.cmp_rr64(r_n, Reg64::R9);
                a.jl(L_no4);
                a.mov_rr64(Reg64::R9, r_n);
                a.add_ri64(Reg64::R9, -2);
                a.and_ri64(Reg64::R9, -4);
                a.jmp(L_loop4);
                a.bind(L_no4);
                a.xor_rr64(Reg64::R9, Reg64::R9);

                a.bind(L_loop4);
                a.cmp_rr64(Reg64::R8, Reg64::R9);
                a.jge(L_tail12);
                a.lea_sib64(Reg64::R10, Reg64::R8, Reg64::R8, 1); // r10 = 3 * r8
                a.shr_ri64(Reg64::R10, 1);                        // r10 = (3*r8)>>1
                a.mov32_rm(Reg64::RAX, r_in, Reg64::R10, 0, 0);
                a.mov_rr32(Reg64::R11, Reg64::RAX);
                a.and_ri32(Reg64::R11, 0xFFF);
                a.add_rr32(Reg64::R11, r_base);
                a.mov32_mr(r_out, Reg64::R8, 2, Reg64::R11, 0);
                a.shr_ri32(Reg64::RAX, 12);
                a.and_ri32(Reg64::RAX, 0xFFF);
                a.add_rr32(Reg64::RAX, r_base);
                a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX, 4);

                a.mov32_rm(Reg64::RAX, r_in, Reg64::R10, 0, 3);
                a.mov_rr32(Reg64::R11, Reg64::RAX);
                a.and_ri32(Reg64::R11, 0xFFF);
                a.add_rr32(Reg64::R11, r_base);
                a.mov32_mr(r_out, Reg64::R8, 2, Reg64::R11, 8);
                a.shr_ri32(Reg64::RAX, 12);
                a.and_ri32(Reg64::RAX, 0xFFF);
                a.add_rr32(Reg64::RAX, r_base);
                a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX, 12);
                a.add_ri64(Reg64::R8, 4);
                a.jmp(L_loop4);

                a.bind(L_tail12);
                a.cmp_rr64(Reg64::R8, r_n);
                a.jge(L_done12);
                a.lea_sib64(Reg64::R10, Reg64::R8, Reg64::R8, 1);
                a.shr_ri64(Reg64::R10, 1);
                a.movzx16_rm(Reg64::RAX, r_in, Reg64::R10, 0, 0);
                a.test_ri64(Reg64::R8, 1);
                a.je(L_even12);
                a.shr_ri32(Reg64::RAX, 4);
                a.bind(L_even12);
                a.and_ri32(Reg64::RAX, 0xFFF);
                a.bind(L_store12);
                a.add_rr32(Reg64::RAX, r_base);
                a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX, 0);
                a.add_ri64(Reg64::R8, 1);
                a.jmp(L_tail12);
                a.bind(L_done12);
                a.ret();
                return a.bytes();
            }

            if (is_bp24) {
                // Safe 4-wide unrolled loop leaving >= 1 element so 32-bit loads never touch past 3*n - 1
                a.xor_rr64(Reg64::R8, Reg64::R8);
                Label L_no4, L_loop4, L_tail24, L_done24;
                a.mov_ri32(Reg64::R9, 5);
                a.cmp_rr64(r_n, Reg64::R9);
                a.jl(L_no4);
                a.mov_rr64(Reg64::R9, r_n);
                a.add_ri64(Reg64::R9, -1);
                a.and_ri64(Reg64::R9, -4);
                a.jmp(L_loop4);
                a.bind(L_no4);
                a.xor_rr64(Reg64::R9, Reg64::R9);

                a.bind(L_loop4);
                a.cmp_rr64(Reg64::R8, Reg64::R9);
                a.jge(L_tail24);
                a.lea_sib64(Reg64::R10, Reg64::R8, Reg64::R8, 1); // r10 = 3 * r8
                for (int k = 0; k < 4; ++k) {
                    a.mov32_rm(Reg64::RAX, r_in, Reg64::R10, 0, k * 3);
                    a.and_ri32(Reg64::RAX, 0xFFFFFF);
                    a.add_rr32(Reg64::RAX, r_base);
                    a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX, k * 4);
                }
                a.add_ri64(Reg64::R8, 4);
                a.jmp(L_loop4);

                a.bind(L_tail24);
                a.cmp_rr64(Reg64::R8, r_n);
                a.jge(L_done24);
                a.lea_sib64(Reg64::R10, Reg64::R8, Reg64::R8, 1);
                a.movzx16_rm(Reg64::RAX, r_in, Reg64::R10, 0, 0);
                a.movzx8_rm(Reg64::R11, r_in, Reg64::R10, 0, 2);
                a.shl_ri32(Reg64::R11, 16);
                a.or_rr32(Reg64::RAX, Reg64::R11);
                a.add_rr32(Reg64::RAX, r_base);
                a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX, 0);
                a.add_ri64(Reg64::R8, 1);
                a.jmp(L_tail24);
                a.bind(L_done24);
                a.ret();
                return a.bytes();
            }
        }

        // ---- 3c. Dictionary Gather (+ optional post-lookup arithmetic AST, e.g. fused_dict_for) ----
        // Check if any LOAD's index expression itself contains a LOAD
        const Expr* outer_dict_load = nullptr;
        const Expr* inner_idx_load = nullptr;
        int64_t dict_mask = -1;
        for (const Expr* ld : loads) {
            std::vector<const Expr*> sub;
            find_loads(ld->lhs, sub);
            if (!sub.empty()) {
                outer_dict_load = ld;
                inner_idx_load = sub[0];
                if (ld->lhs->kind == ExprKind::BINOP && ld->lhs->bop == BinOp::BAND &&
                    ld->lhs->rhs->kind == ExprKind::CONST) {
                    dict_mask = ld->lhs->rhs->const_val;
                }
                break;
            }
        }

        if (outer_dict_load && inner_idx_load) {
            if (loads.size() != 2 || !is_var(inner_idx_load->lhs, loop->var_or_buf)) {
                throw std::runtime_error("Unsupported dictionary index expression in CodeGenerator");
            }
            const BufferDesc* src_desc_d = prog.find_buf(inner_idx_load->name);
            const BufferDesc* dict_desc_d = prog.find_buf(outer_dict_load->name);
            if (!src_desc_d || !dict_desc_d ||
                !buf_regs.count(src_desc_d->name) || !buf_regs.count(dict_desc_d->name) ||
                !(src_desc_d->elem_type == ValType::U8 || is_32b(src_desc_d->elem_type)) ||
                !is_32b(dict_desc_d->elem_type)) {
                throw std::runtime_error("Invalid dictionary buffer element types in CodeGenerator");
            }
            Reg64 r_src = buf_regs.at(inner_idx_load->name);
            Reg64 r_dict = buf_regs.at(outer_dict_load->name);
            ValType src_t = src_desc_d->elem_type;
            uint8_t src_scale = (src_t == ValType::U32 || src_t == ValType::I32) ? 2 : 0;

            dict_mask = -1;
            const ExprPtr& dlhs = outer_dict_load->lhs;
            bool idx_expr_ok = false;
            if (dlhs.get() == inner_idx_load && src_t == ValType::U8) {
                idx_expr_ok = true;
            } else if (dlhs && dlhs->kind == ExprKind::BINOP && dlhs->bop == BinOp::BAND) {
                if (dlhs->lhs.get() == inner_idx_load && dlhs->rhs && dlhs->rhs->kind == ExprKind::CONST &&
                    dlhs->rhs->const_val >= 0 && dlhs->rhs->const_val <= 0x7FFFFFFFLL) {
                    dict_mask = dlhs->rhs->const_val;
                    idx_expr_ok = true;
                } else if (dlhs->rhs.get() == inner_idx_load && dlhs->lhs && dlhs->lhs->kind == ExprKind::CONST &&
                           dlhs->lhs->const_val >= 0 && dlhs->lhs->const_val <= 0x7FFFFFFFLL) {
                    dict_mask = dlhs->lhs->const_val;
                    idx_expr_ok = true;
                }
            }
            if (!idx_expr_ok) {
                throw std::runtime_error("Unsupported dictionary index expression in CodeGenerator");
            }

            // Require store_val == dict[...] or dict[...] + param
            bool has_post_add_param = false;
            bool store_expr_ok = (store_val.get() == outer_dict_load);
            Reg64 r_post_param = Reg64::RAX;
            if (!store_expr_ok && store_val && store_val->kind == ExprKind::BINOP && store_val->bop == BinOp::ADD) {
                if (store_val->lhs.get() == outer_dict_load && store_val->rhs &&
                    store_val->rhs->kind == ExprKind::VAR && param_regs.count(store_val->rhs->name)) {
                    has_post_add_param = true;
                    store_expr_ok = true;
                    r_post_param = param_regs.at(store_val->rhs->name);
                } else if (store_val->rhs.get() == outer_dict_load && store_val->lhs &&
                           store_val->lhs->kind == ExprKind::VAR && param_regs.count(store_val->lhs->name)) {
                    has_post_add_param = true;
                    store_expr_ok = true;
                    r_post_param = param_regs.at(store_val->lhs->name);
                }
            }
            if (!store_expr_ok) {
                throw std::runtime_error("Unsupported dictionary store expression in CodeGenerator");
            }

            // Use R9 = i, R10 = lim, RAX / R11 = scratch (all untouched by RDI..R8!)
            check_no_alias({r_src, r_dict, r_out, r_n}, {Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});
            if (has_post_add_param) check_no_alias({r_post_param}, {Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});
            const bool need_mask = (dict_mask >= 0) && !(src_t == ValType::U8 && (dict_mask & 0xFF) == 0xFF);
            a.xor_rr64(Reg64::R9, Reg64::R9);
            if (use_avx2 && use_swg) {
                a.mov_rr64(Reg64::R10, r_n);
                a.and_ri64(Reg64::R10, -8);
                if (has_post_add_param) {
                    a.vmovd_xr(Xmm::XMM2, r_post_param);
                    a.vpshufd_xxi(Xmm::XMM2, Xmm::XMM2, 0x00);
                }
                Label L_swg8, L_tail_d;
                a.bind(L_swg8);
                a.cmp_rr64(Reg64::R9, Reg64::R10);
                a.jge(L_tail_d);

                auto load_idx = [&](Reg64 dst, int elem_off) {
                    if (src_t == ValType::U8) {
                        a.movzx8_rm(dst, r_src, Reg64::R9, 0, elem_off);
                    } else {
                        a.mov32_rm(dst, r_src, Reg64::R9, 2, elem_off * 4);
                    }
                    if (need_mask) a.and_ri32(dst, static_cast<int32_t>(dict_mask));
                };

                // Lanes 0..3 -> XMM0
                load_idx(Reg64::RAX, 0);
                load_idx(Reg64::R11, 1);
                a.vmovd_xm(Xmm::XMM0, r_dict, Reg64::RAX, 2);
                a.vpinsrd_m(Xmm::XMM0, Xmm::XMM0, r_dict, Reg64::R11, 2, 1);
                load_idx(Reg64::RAX, 2);
                load_idx(Reg64::R11, 3);
                a.vpinsrd_m(Xmm::XMM0, Xmm::XMM0, r_dict, Reg64::RAX, 2, 2);
                a.vpinsrd_m(Xmm::XMM0, Xmm::XMM0, r_dict, Reg64::R11, 2, 3);

                // Lanes 4..7 -> XMM1
                load_idx(Reg64::RAX, 4);
                load_idx(Reg64::R11, 5);
                a.vmovd_xm(Xmm::XMM1, r_dict, Reg64::RAX, 2);
                a.vpinsrd_m(Xmm::XMM1, Xmm::XMM1, r_dict, Reg64::R11, 2, 1);
                load_idx(Reg64::RAX, 6);
                load_idx(Reg64::R11, 7);
                a.vpinsrd_m(Xmm::XMM1, Xmm::XMM1, r_dict, Reg64::RAX, 2, 2);
                a.vpinsrd_m(Xmm::XMM1, Xmm::XMM1, r_dict, Reg64::R11, 2, 3);

                if (has_post_add_param) {
                    a.vpaddd_xxx(Xmm::XMM0, Xmm::XMM0, Xmm::XMM2);
                    a.vpaddd_xxx(Xmm::XMM1, Xmm::XMM1, Xmm::XMM2);
                }
                a.vmovdqu_mx(r_out, Reg64::R9, 2, Xmm::XMM0, 0);
                a.vmovdqu_mx(r_out, Reg64::R9, 2, Xmm::XMM1, 16);
                a.add_ri64(Reg64::R9, 8);
                a.jmp(L_swg8);

                a.bind(L_tail_d);
            } else if (use_avx2 && !use_swg) {
                // Hardware vpgatherdd path
                a.mov_rr64(Reg64::R10, r_n);
                a.and_ri64(Reg64::R10, -8);
                if (need_mask) {
                    a.mov_ri32(Reg64::RAX, static_cast<int32_t>(dict_mask));
                    a.vmovd_xr(Xmm::XMM3, Reg64::RAX);
                    a.vpbroadcastd_yx(Ymm::YMM3, Xmm::XMM3);
                }
                if (has_post_add_param) {
                    a.vmovd_xr(Xmm::XMM4, r_post_param);
                    a.vpbroadcastd_yx(Ymm::YMM4, Xmm::XMM4);
                }
                Label L_hwg8, L_tail_d;
                a.bind(L_hwg8);
                a.cmp_rr64(Reg64::R9, Reg64::R10);
                a.jge(L_tail_d);
                if (src_t == ValType::U8) {
                    a.vpmovzxbd_ym(Ymm::YMM0, r_src, Reg64::R9, 0);
                } else {
                    a.vmovdqu_ym(Ymm::YMM0, r_src, Reg64::R9, 2);
                }
                if (need_mask) a.vpand_yyy(Ymm::YMM0, Ymm::YMM0, Ymm::YMM3);
                a.vpcmpeqd_yyy(Ymm::YMM2, Ymm::YMM2, Ymm::YMM2);
                a.vpgatherdd(Ymm::YMM1, r_dict, Ymm::YMM0, Ymm::YMM2);
                if (has_post_add_param) a.vpaddd_yyy(Ymm::YMM1, Ymm::YMM1, Ymm::YMM4);
                a.vmovdqu_my(r_out, Reg64::R9, 2, Ymm::YMM1, 0);
                a.add_ri64(Reg64::R9, 8);
                a.jmp(L_hwg8);

                a.bind(L_tail_d);
            }

            // Scalar loop / epilogue
            Label L_sca_d, L_done_d;
            a.bind(L_sca_d);
            a.cmp_rr64(Reg64::R9, r_n);
            a.jge(L_done_d);
            if (src_t == ValType::U8) {
                a.movzx8_rm(Reg64::RAX, r_src, Reg64::R9, 0);
            } else {
                a.mov32_rm(Reg64::RAX, r_src, Reg64::R9, src_scale);
            }
            if (need_mask) a.and_ri32(Reg64::RAX, static_cast<int32_t>(dict_mask));
            a.mov32_rm(Reg64::RAX, r_dict, Reg64::RAX, 2);
            if (has_post_add_param) a.add_rr32(Reg64::RAX, r_post_param);
            a.mov32_mr(r_out, Reg64::R9, 2, Reg64::RAX);
            a.add_ri64(Reg64::R9, 1);
            a.jmp(L_sca_d);

            a.bind(L_done_d);
            if (use_avx2 && !use_swg) a.vzeroupper();
            a.ret();
            return a.bytes();
        }

        // ---- 3d. Direct Unit-Stride Stream + Arbitrary Arithmetic AST (for_bp8, for_bp16, transform_vec) ----
        if (loads.size() == 1) {
            if (!is_var(loads[0]->lhs, loop->var_or_buf)) {
                throw std::runtime_error("Non-unit-stride load unsupported in CodeGenerator");
            }
            const BufferDesc* src_desc = prog.find_buf(loads[0]->name);
            if (!src_desc || !buf_regs.count(src_desc->name) ||
                !(src_desc->elem_type == ValType::U8 || src_desc->elem_type == ValType::U16 || is_32b(src_desc->elem_type))) {
                throw std::runtime_error("Unsupported direct-stride input buffer type in CodeGenerator");
            }
            Reg64 r_src = buf_regs.at(src_desc->name);
            check_no_alias({r_src, r_out, r_n}, {Reg64::R8, Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});
            for (const auto& kv : param_regs) {
                check_no_alias({kv.second}, {Reg64::R8, Reg64::R9, Reg64::R10, Reg64::R11, Reg64::RAX});
            }

            // R8 = i, R9 = lim (for <= 4 ABI args, R8..R11 & RAX are free)
            a.xor_rr64(Reg64::R8, Reg64::R8);
            std::vector<std::pair<std::string, int64_t>> slots;
            if (use_avx2) collect_consts(store_val, param_regs, slots);
            const bool vec_ok = use_avx2 && (slots.size() <= 13);
            if (vec_ok) {
                for (size_t s = 0; s < slots.size(); ++s) {
                    Ymm dst_y = static_cast<Ymm>(2 + s);
                    Xmm dst_x = static_cast<Xmm>(2 + s);
                    if (slots[s].first.empty()) {
                        a.mov_ri32(Reg64::RAX, static_cast<int32_t>(slots[s].second));
                        a.vmovd_xr(dst_x, Reg64::RAX);
                    } else {
                        a.vmovd_xr(dst_x, param_regs.at(slots[s].first));
                    }
                    a.vpbroadcastd_yx(dst_y, dst_x);
                }

                a.mov_rr64(Reg64::R9, r_n);
                a.and_ri64(Reg64::R9, -8);
                Label L_vec, L_tail;
                a.bind(L_vec);
                a.cmp_rr64(Reg64::R8, Reg64::R9);
                a.jge(L_tail);
                if (src_desc->elem_type == ValType::U8) {
                    a.vpmovzxbd_ym(Ymm::YMM0, r_src, Reg64::R8, 0);
                } else if (src_desc->elem_type == ValType::U16) {
                    a.vpmovzxwd_ym(Ymm::YMM0, r_src, Reg64::R8, 1);
                } else {
                    a.vmovdqu_ym(Ymm::YMM0, r_src, Reg64::R8, 2);
                }
                emit_avx_ast(a, store_val, slots, src_desc->elem_type);
                a.vmovdqu_my(r_out, Reg64::R8, 2, Ymm::YMM0, 0);
                a.add_ri64(Reg64::R8, 8);
                a.jmp(L_vec);
                a.bind(L_tail);
            }

            Label L_sca, L_done;
            a.bind(L_sca);
            a.cmp_rr64(Reg64::R8, r_n);
            a.jge(L_done);
            if (src_desc->elem_type == ValType::U8) {
                a.movzx8_rm(Reg64::RAX, r_src, Reg64::R8, 0);
            } else if (src_desc->elem_type == ValType::U16) {
                a.movzx16_rm(Reg64::RAX, r_src, Reg64::R8, 1);
            } else {
                a.mov32_rm(Reg64::RAX, r_src, Reg64::R8, 2);
            }
            emit_scalar_ast(a, store_val, param_regs);
            a.mov32_mr(r_out, Reg64::R8, 2, Reg64::RAX);
            a.add_ri64(Reg64::R8, 1);
            a.jmp(L_sca);

            a.bind(L_done);
            if (vec_ok) a.vzeroupper();
            a.ret();
            return a.bytes();
        }

        throw std::runtime_error("Unsupported IR pattern in CodeGenerator");
    }
};

} // namespace spned
