#pragma once
#include "interval.hpp"
#include <cctype>
#include <chrono>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace spned {

enum class ValType { U8, U16, U32, U64, I32, I64 };

inline size_t type_byte_width(ValType t) {
    switch (t) {
        case ValType::U8:  return 1;
        case ValType::U16: return 2;
        case ValType::U32:
        case ValType::I32: return 4;
        case ValType::U64:
        case ValType::I64: return 8;
    }
    return 4;
}

inline SoundInterval default_type_interval(ValType t) {
    switch (t) {
        case ValType::U8:  return SoundInterval::exact(0, 255);
        case ValType::U16: return SoundInterval::exact(0, 65535);
        case ValType::U32: return SoundInterval::exact(0, 4294967295LL);
        case ValType::I32: return SoundInterval::exact(-2147483648LL, 2147483647LL);
        case ValType::U64:
        case ValType::I64: return SoundInterval::top();
    }
    return SoundInterval::top();
}

enum class BufRole { ARG, TMP };

struct BufferDesc {
    std::string name;
    ValType elem_type = ValType::I32;
    BufRole role = BufRole::ARG;
    int abi_arg_idx = -1; // Position in decoder(...) parameter list
    bool has_precond = false;
    int64_t precond_lo = 0;
    bool precond_hi_is_cap = false;
    std::string precond_hi_cap_buf;
    int64_t precond_hi_lit = 0;
};

struct ParamDesc {
    std::string name;
    ValType type = ValType::I64;
    int abi_arg_idx = -1;
};

enum class ExprKind { CONST, VAR, LOAD, BINOP, CMP, SELECT };

enum class BinOp { ADD, SUB, MUL, BAND, BOR, BXOR, SHL, ASHR, LSHR };
enum class CmpOp { LT, LE, GT, GE, EQ, NE };

struct Expr {
    ExprKind kind = ExprKind::CONST;
    int64_t const_val = 0;
    std::string name;     // VAR or LOAD buffer name
    BinOp bop = BinOp::ADD;
    CmpOp cop = CmpOp::LT;
    std::shared_ptr<Expr> lhs;
    std::shared_ptr<Expr> rhs;
    std::shared_ptr<Expr> cond; // for SELECT
};

using ExprPtr = std::shared_ptr<Expr>;

inline ExprPtr make_const(int64_t v) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::CONST;
    e->const_val = v;
    return e;
}
inline ExprPtr make_var(const std::string& n) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::VAR;
    e->name = n;
    return e;
}
inline ExprPtr make_load(const std::string& buf, ExprPtr idx) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::LOAD;
    e->name = buf;
    e->lhs = std::move(idx);
    return e;
}
inline ExprPtr make_binop(BinOp op, ExprPtr l, ExprPtr r) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::BINOP;
    e->bop = op;
    e->lhs = std::move(l);
    e->rhs = std::move(r);
    return e;
}
inline ExprPtr make_cmp(CmpOp op, ExprPtr l, ExprPtr r) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::CMP;
    e->cop = op;
    e->lhs = std::move(l);
    e->rhs = std::move(r);
    return e;
}
inline ExprPtr make_select(ExprPtr c, ExprPtr t, ExprPtr f) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::SELECT;
    e->cond = std::move(c);
    e->lhs = std::move(t);
    e->rhs = std::move(f);
    return e;
}

enum class StmtKind { ASSIGN_VAR, STORE_BUF, IF_ELSE, FOR_LOOP, RETURN };

struct Stmt {
    StmtKind kind = StmtKind::ASSIGN_VAR;
    std::string var_or_buf; // ASSIGN_VAR var, STORE_BUF buf, FOR_LOOP ind var
    ExprPtr idx;            // STORE_BUF index
    ExprPtr val;            // ASSIGN_VAR rhs, STORE_BUF val, RETURN val
    int64_t store_span = 1; // 1 element, or 8 bytes for store8
    ExprPtr cond;           // IF_ELSE cond
    ExprPtr start_expr;     // FOR_LOOP start
    ExprPtr end_expr;       // FOR_LOOP end
    std::vector<std::shared_ptr<Stmt>> then_body; // IF_ELSE then, or FOR_LOOP body
    std::vector<std::shared_ptr<Stmt>> else_body; // IF_ELSE else
};

using StmtPtr = std::shared_ptr<Stmt>;

struct IRProgram {
    std::string name;
    ValType ret_type = ValType::I64;
    bool has_return = false;
    std::vector<BufferDesc> buffers;
    std::vector<ParamDesc> params;
    std::unordered_map<std::string, int64_t> consts;
    std::vector<StmtPtr> body;

    // Structured CFG metrics (populated after lowering & optional fusion)
    size_t cfg_blocks = 0;
    size_t cfg_edges = 0;
    size_t cfg_mem_ops = 0;
    size_t num_loops = 0;
    bool fusion_applied = false;
    bool is_vectorizable = false;

    const BufferDesc* find_buf(const std::string& b) const {
        for (const auto& x : buffers) if (x.name == b) return &x;
        return nullptr;
    }
    BufferDesc* find_buf_mut(const std::string& b) {
        for (auto& x : buffers) if (x.name == b) return &x;
        return nullptr;
    }
    const ParamDesc* find_param(const std::string& p) const {
        for (const auto& x : params) if (x.name == p) return &x;
        return nullptr;
    }
};

// ---------------- Lexer & Parser ----------------
namespace detail {

enum class TokKind {
    END, IDENT, INT, LPAREN, RPAREN, LBRACE, RBRACE, LBRACKET, RBRACKET,
    COMMA, COLON, SEMI, ASSIGN, ARROW, EQ_EQ, NEQ, LT, LE, GT, GE,
    PLUS, MINUS, STAR, AMP, PIPE, CARET, SHL, ASHR, LSHR, EQ
};

struct Token {
    TokKind kind = TokKind::END;
    std::string text;
    int64_t num = 0;
    size_t line = 1;
};

inline std::vector<Token> tokenize(const std::string& src) {
    std::vector<Token> toks;
    size_t i = 0, line = 1;
    while (i < src.size()) {
        char c = src[i];
        if (c == '\n') { line++; i++; continue; }
        if (std::isspace((unsigned char)c)) { i++; continue; }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            while (i < src.size() && src[i] != '\n') i++;
            continue;
        }
        if (std::isalpha((unsigned char)c) || c == '_') {
            size_t j = i;
            while (j < src.size() && (std::isalnum((unsigned char)src[j]) || src[j] == '_')) j++;
            toks.push_back({TokKind::IDENT, src.substr(i, j - i), 0, line});
            i = j;
            continue;
        }
        if (std::isdigit((unsigned char)c)) {
            size_t j = i;
            int base = 10;
            if (c == '0' && i + 1 < src.size() && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                base = 16;
                j += 2;
                while (j < src.size() && std::isxdigit((unsigned char)src[j])) j++;
                if (j == i + 2) throw std::runtime_error("Invalid hex literal in DSL");
            } else {
                while (j < src.size() && std::isdigit((unsigned char)src[j])) j++;
            }
            int64_t val = std::stoll(src.substr(i, j - i), nullptr, base);
            toks.push_back({TokKind::INT, src.substr(i, j - i), val, line});
            i = j;
            continue;
        }
        auto two = [&](const char* s) { return i + 1 < src.size() && src[i] == s[0] && src[i + 1] == s[1]; };
        if (i + 2 < src.size() && src[i] == '>' && src[i + 1] == '>' && src[i + 2] == '>') {
            toks.push_back({TokKind::LSHR, ">>>", 0, line}); i += 3; continue;
        }
        if (two("<-")) { toks.push_back({TokKind::ASSIGN, "<-", 0, line}); i += 2; continue; }
        if (two("->")) { toks.push_back({TokKind::ARROW,  "->", 0, line}); i += 2; continue; }
        if (two("==")) { toks.push_back({TokKind::EQ_EQ,  "==", 0, line}); i += 2; continue; }
        if (two("!=")) { toks.push_back({TokKind::NEQ,    "!=", 0, line}); i += 2; continue; }
        if (two("<=")) { toks.push_back({TokKind::LE,     "<=", 0, line}); i += 2; continue; }
        if (two(">=")) { toks.push_back({TokKind::GE,     ">=", 0, line}); i += 2; continue; }
        if (two("<<")) { toks.push_back({TokKind::SHL,    "<<", 0, line}); i += 2; continue; }
        if (two(">>")) { toks.push_back({TokKind::ASHR,   ">>", 0, line}); i += 2; continue; }

        TokKind single = TokKind::END;
        switch (c) {
            case '(': single = TokKind::LPAREN; break;
            case ')': single = TokKind::RPAREN; break;
            case '{': single = TokKind::LBRACE; break;
            case '}': single = TokKind::RBRACE; break;
            case '[': single = TokKind::LBRACKET; break;
            case ']': single = TokKind::RBRACKET; break;
            case ',': single = TokKind::COMMA; break;
            case ':': single = TokKind::COLON; break;
            case ';': single = TokKind::SEMI; break;
            case '+': single = TokKind::PLUS; break;
            case '-': single = TokKind::MINUS; break;
            case '*': single = TokKind::STAR; break;
            case '&': single = TokKind::AMP; break;
            case '|': single = TokKind::PIPE; break;
            case '^': single = TokKind::CARET; break;
            case '<': single = TokKind::LT; break;
            case '>': single = TokKind::GT; break;
            case '=': single = TokKind::EQ; break;
            default:
                throw std::runtime_error(std::string("Unexpected character in DSL: ") + c);
        }
        toks.push_back({single, std::string(1, c), 0, line});
        i++;
    }
    toks.push_back({TokKind::END, "", 0, line});
    return toks;
}

class Parser {
    std::vector<Token> toks_;
    size_t pos_ = 0;
    size_t depth_ = 0;
    static constexpr size_t MAX_PARSE_DEPTH = 64;
    const IRProgram* cur_prog_ = nullptr;

    struct DepthGuard {
        size_t& d;
        explicit DepthGuard(size_t& depth) : d(depth) {
            if (d >= MAX_PARSE_DEPTH) {
                throw std::runtime_error("DSL nesting depth exceeds limit");
            }
            ++d;
        }
        ~DepthGuard() { --d; }
    };

    const Token& peek() const { return toks_[pos_]; }
    const Token& advance() {
        if (pos_ + 1 < toks_.size()) return toks_[pos_++];
        return toks_.back();
    }
    bool match(TokKind k) {
        if (peek().kind == k) { advance(); return true; }
        return false;
    }
    bool match_kw(const std::string& kw) {
        if (peek().kind == TokKind::IDENT && peek().text == kw) { advance(); return true; }
        return false;
    }
    void expect(TokKind k, const char* msg) {
        if (!match(k)) throw std::runtime_error(std::string("DSL parse error: expected ") + msg + " near '" + peek().text + "'");
    }
    void expect_kw(const std::string& kw) {
        if (!match_kw(kw)) throw std::runtime_error("DSL parse error: expected keyword '" + kw + "' near '" + peek().text + "'");
    }
    std::string expect_ident(const char* what) {
        if (peek().kind != TokKind::IDENT) throw std::runtime_error(std::string("DSL parse error: expected ") + what);
        return advance().text;
    }

    static ValType parse_type(const std::string& t) {
        if (t == "u8")  return ValType::U8;
        if (t == "u16") return ValType::U16;
        if (t == "u32") return ValType::U32;
        if (t == "u64") return ValType::U64;
        if (t == "i32") return ValType::I32;
        if (t == "i64") return ValType::I64;
        throw std::runtime_error("Unknown DSL type: " + t);
    }

    int64_t parse_signed_int() {
        bool neg = match(TokKind::MINUS);
        if (peek().kind != TokKind::INT) throw std::runtime_error("Expected integer literal");
        int64_t v = advance().num;
        return neg ? -v : v;
    }

    ExprPtr parse_primary() {
        DepthGuard dg(depth_);
        if (match(TokKind::MINUS)) {
            if (peek().kind == TokKind::INT) {
                return make_const(-advance().num);
            }
            return make_binop(BinOp::SUB, make_const(0), parse_primary());
        }
        if (peek().kind == TokKind::INT) {
            return make_const(advance().num);
        }
        if (match(TokKind::LPAREN)) {
            auto e = parse_expr();
            expect(TokKind::RPAREN, "')'");
            return e;
        }
        if (peek().kind == TokKind::IDENT) {
            std::string id = advance().text;
            if (id == "select") {
                expect(TokKind::LPAREN, "'('");
                auto c = parse_cmp_or_expr();
                expect(TokKind::COMMA, "','");
                auto t = parse_expr();
                expect(TokKind::COMMA, "','");
                auto f = parse_expr();
                expect(TokKind::RPAREN, "')'");
                return make_select(std::move(c), std::move(t), std::move(f));
            }
            if (match(TokKind::LBRACKET)) {
                auto idx = parse_expr();
                expect(TokKind::RBRACKET, "']'");
                return make_load(id, std::move(idx));
            }
            if (cur_prog_) {
                auto it = cur_prog_->consts.find(id);
                if (it != cur_prog_->consts.end()) return make_const(it->second);
            }
            return make_var(id);
        }
        throw std::runtime_error("Unexpected token in expression: '" + peek().text + "'");
    }

    ExprPtr parse_mul() {
        auto e = parse_primary();
        while (match(TokKind::STAR)) {
            e = make_binop(BinOp::MUL, std::move(e), parse_primary());
        }
        return e;
    }
    ExprPtr parse_add() {
        auto e = parse_mul();
        while (true) {
            if (match(TokKind::PLUS)) e = make_binop(BinOp::ADD, std::move(e), parse_mul());
            else if (match(TokKind::MINUS)) e = make_binop(BinOp::SUB, std::move(e), parse_mul());
            else break;
        }
        return e;
    }
    ExprPtr parse_shift() {
        auto e = parse_add();
        while (true) {
            if (match(TokKind::SHL))  e = make_binop(BinOp::SHL,  std::move(e), parse_add());
            else if (match(TokKind::ASHR)) e = make_binop(BinOp::ASHR, std::move(e), parse_add());
            else if (match(TokKind::LSHR)) e = make_binop(BinOp::LSHR, std::move(e), parse_add());
            else break;
        }
        return e;
    }
    ExprPtr parse_bitand() {
        auto e = parse_shift();
        while (match(TokKind::AMP)) {
            e = make_binop(BinOp::BAND, std::move(e), parse_shift());
        }
        return e;
    }
    ExprPtr parse_bitxor() {
        auto e = parse_bitand();
        while (match(TokKind::CARET)) {
            e = make_binop(BinOp::BXOR, std::move(e), parse_bitand());
        }
        return e;
    }
    ExprPtr parse_bitor() {
        auto e = parse_bitxor();
        while (match(TokKind::PIPE)) {
            e = make_binop(BinOp::BOR, std::move(e), parse_bitxor());
        }
        return e;
    }
    ExprPtr parse_expr() { return parse_bitor(); }

    ExprPtr parse_cmp_or_expr() {
        auto l = parse_expr();
        if (match(TokKind::LT))    return make_cmp(CmpOp::LT, std::move(l), parse_expr());
        if (match(TokKind::LE))    return make_cmp(CmpOp::LE, std::move(l), parse_expr());
        if (match(TokKind::GT))    return make_cmp(CmpOp::GT, std::move(l), parse_expr());
        if (match(TokKind::GE))    return make_cmp(CmpOp::GE, std::move(l), parse_expr());
        if (match(TokKind::EQ_EQ)) return make_cmp(CmpOp::EQ, std::move(l), parse_expr());
        if (match(TokKind::NEQ))   return make_cmp(CmpOp::NE, std::move(l), parse_expr());
        return l;
    }

    std::vector<StmtPtr> parse_block() {
        expect(TokKind::LBRACE, "'{'");
        std::vector<StmtPtr> stmts;
        while (peek().kind != TokKind::RBRACE && peek().kind != TokKind::END) {
            stmts.push_back(parse_stmt());
        }
        expect(TokKind::RBRACE, "'}'");
        return stmts;
    }

    StmtPtr parse_stmt() {
        DepthGuard dg(depth_);
        if (match_kw("if")) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::IF_ELSE;
            s->cond = parse_cmp_or_expr();
            expect_kw("then");
            s->then_body = parse_block();
            if (match_kw("else")) {
                s->else_body = parse_block();
            }
            return s;
        }
        if (match_kw("for")) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::FOR_LOOP;
            s->var_or_buf = expect_ident("loop induction variable");
            expect_kw("in");
            expect(TokKind::LBRACKET, "'['");
            s->start_expr = parse_expr();
            expect(TokKind::COMMA, "','");
            s->end_expr = parse_expr();
            expect(TokKind::RPAREN, "')'");
            expect_kw("do");
            s->then_body = parse_block();
            return s;
        }
        if (match_kw("return")) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::RETURN;
            s->val = parse_expr();
            expect(TokKind::SEMI, "';'");
            return s;
        }
        if (match_kw("store8")) {
            expect(TokKind::LPAREN, "'('");
            std::string buf = expect_ident("buffer name");
            expect(TokKind::COMMA, "','");
            auto idx = parse_expr();
            expect(TokKind::COMMA, "','");
            auto val = parse_expr();
            expect(TokKind::RPAREN, "')'");
            expect(TokKind::SEMI, "';'");
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::STORE_BUF;
            s->var_or_buf = buf;
            s->idx = std::move(idx);
            s->val = std::move(val);
            s->store_span = 8;
            return s;
        }
        if (peek().kind == TokKind::IDENT) {
            std::string name = advance().text;
            if (name == "while" || name == "goto") {
                throw std::runtime_error("Turing-complete construct forbidden in L_DSL: " + name);
            }
            if (match(TokKind::LBRACKET)) {
                auto idx = parse_expr();
                expect(TokKind::RBRACKET, "']'");
                expect(TokKind::ASSIGN, "'<-'");
                auto val = parse_expr();
                expect(TokKind::SEMI, "';'");
                auto s = std::make_shared<Stmt>();
                s->kind = StmtKind::STORE_BUF;
                s->var_or_buf = name;
                s->idx = std::move(idx);
                s->val = std::move(val);
                s->store_span = 1;
                return s;
            }
            expect(TokKind::ASSIGN, "'<-'");
            auto val = parse_expr();
            expect(TokKind::SEMI, "';'");
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::ASSIGN_VAR;
            s->var_or_buf = name;
            s->val = std::move(val);
            return s;
        }
        throw std::runtime_error("Unexpected statement near '" + peek().text + "'");
    }

public:
    explicit Parser(std::vector<Token> toks) : toks_(std::move(toks)) {}

    IRProgram parse_program() {
        IRProgram prog;
        cur_prog_ = &prog;
        std::unordered_set<std::string> declared_names;
        expect_kw("decoder");
        prog.name = expect_ident("decoder name");
        expect(TokKind::LPAREN, "'('");
        int abi_idx = 0;
        if (peek().kind != TokKind::RPAREN) {
            while (true) {
                if (match_kw("buf")) {
                    BufferDesc bd;
                    bd.name = expect_ident("buffer name");
                    if (!declared_names.insert(bd.name).second) {
                        throw std::runtime_error("Duplicate DSL declaration: " + bd.name);
                    }
                    expect(TokKind::COLON, "':'");
                    bd.elem_type = parse_type(expect_ident("type"));
                    bd.role = BufRole::ARG;
                    bd.abi_arg_idx = abi_idx++;
                    if (abi_idx > 6) throw std::runtime_error("Too many ABI arguments (>6)");
                    prog.buffers.push_back(bd);
                } else if (match_kw("param")) {
                    ParamDesc pd;
                    pd.name = expect_ident("parameter name");
                    if (!declared_names.insert(pd.name).second) {
                        throw std::runtime_error("Duplicate DSL declaration: " + pd.name);
                    }
                    expect(TokKind::COLON, "':'");
                    pd.type = parse_type(expect_ident("type"));
                    pd.abi_arg_idx = abi_idx++;
                    if (abi_idx > 6) throw std::runtime_error("Too many ABI arguments (>6)");
                    prog.params.push_back(pd);
                } else {
                    throw std::runtime_error("Expected 'buf' or 'param' in decoder signature");
                }
                if (!match(TokKind::COMMA)) break;
            }
        }
        expect(TokKind::RPAREN, "')'");
        if (match(TokKind::ARROW)) {
            prog.has_return = true;
            prog.ret_type = parse_type(expect_ident("return type"));
        }
        expect(TokKind::LBRACE, "'{'");

        while (peek().kind != TokKind::RBRACE && peek().kind != TokKind::END) {
            if (match_kw("buf")) {
                BufferDesc bd;
                bd.name = expect_ident("temp buffer name");
                if (!declared_names.insert(bd.name).second) {
                    throw std::runtime_error("Duplicate DSL declaration: " + bd.name);
                }
                expect(TokKind::COLON, "':'");
                bd.elem_type = parse_type(expect_ident("type"));
                if (match_kw("role")) {
                    std::string r = expect_ident("role");
                    bd.role = (r == "tmp") ? BufRole::TMP : BufRole::ARG;
                } else {
                    bd.role = BufRole::TMP;
                }
                expect(TokKind::SEMI, "';'");
                prog.buffers.push_back(bd);
            } else if (match_kw("const")) {
                std::string cname = expect_ident("const name");
                if (!declared_names.insert(cname).second) {
                    throw std::runtime_error("Duplicate DSL declaration: " + cname);
                }
                expect(TokKind::EQ, "'='");
                int64_t cval = parse_signed_int();
                expect(TokKind::SEMI, "';'");
                prog.consts[cname] = cval;
            } else if (match_kw("precond")) {
                std::string bname = expect_ident("buffer name");
                BufferDesc* bd = prog.find_buf_mut(bname);
                if (!bd) throw std::runtime_error("precond references unknown buffer: " + bname);
                if (bd->role == BufRole::TMP) {
                    throw std::runtime_error("precond forbidden on tmp buffer: " + bname);
                }
                expect_kw("in");
                expect(TokKind::LBRACKET, "'['");
                bd->precond_lo = parse_signed_int();
                expect(TokKind::COMMA, "','");
                if (peek().kind == TokKind::IDENT) {
                    std::string cap_id = advance().text;
                    const std::string suffix = "_cap";
                    if (cap_id.size() > suffix.size() &&
                        cap_id.compare(cap_id.size() - suffix.size(), suffix.size(), suffix) == 0) {
                        bd->precond_hi_is_cap = true;
                        bd->precond_hi_cap_buf = cap_id.substr(0, cap_id.size() - suffix.size());
                    } else {
                        throw std::runtime_error("Unknown precondition bound: " + cap_id);
                    }
                } else {
                    bd->precond_hi_is_cap = false;
                    bd->precond_hi_lit = parse_signed_int();
                    if (bd->precond_lo > bd->precond_hi_lit) {
                        throw std::runtime_error("Invalid empty precondition range on buffer: " + bname);
                    }
                }
                expect(TokKind::RBRACKET, "']'");
                expect(TokKind::SEMI, "';'");
                bd->has_precond = true;
            } else {
                prog.body.push_back(parse_stmt());
            }
        }
        expect(TokKind::RBRACE, "'}'");
        if (peek().kind != TokKind::END) throw std::runtime_error("Trailing tokens after decoder body");
        return prog;
    }
};

} // namespace detail

// ---------------- AST/IR Utility Helpers ----------------

inline void collect_expr_vars(const ExprPtr& e, std::unordered_set<std::string>& out) {
    if (!e) return;
    if (e->kind == ExprKind::VAR) out.insert(e->name);
    collect_expr_vars(e->lhs, out);
    collect_expr_vars(e->rhs, out);
    collect_expr_vars(e->cond, out);
}

inline void collect_expr_buf_reads(const ExprPtr& e, std::unordered_set<std::string>& out) {
    if (!e) return;
    if (e->kind == ExprKind::LOAD) out.insert(e->name);
    collect_expr_buf_reads(e->lhs, out);
    collect_expr_buf_reads(e->rhs, out);
    collect_expr_buf_reads(e->cond, out);
}

inline ExprPtr subst_tmp_load(const ExprPtr& e, const std::string& tmp_buf, const std::string& ind_var, const ExprPtr& repl) {
    if (!e) return nullptr;
    if (e->kind == ExprKind::LOAD && e->name == tmp_buf &&
        e->lhs && e->lhs->kind == ExprKind::VAR && e->lhs->name == ind_var) {
        return repl;
    }
    auto c = std::make_shared<Expr>(*e);
    c->lhs = subst_tmp_load(e->lhs, tmp_buf, ind_var, repl);
    c->rhs = subst_tmp_load(e->rhs, tmp_buf, ind_var, repl);
    c->cond = subst_tmp_load(e->cond, tmp_buf, ind_var, repl);
    return c;
}

inline StmtPtr subst_tmp_in_stmt(const StmtPtr& s, const std::string& tmp_buf, const std::string& ind_var, const ExprPtr& repl) {
    if (!s) return nullptr;
    auto c = std::make_shared<Stmt>(*s);
    c->idx = subst_tmp_load(s->idx, tmp_buf, ind_var, repl);
    c->val = subst_tmp_load(s->val, tmp_buf, ind_var, repl);
    c->cond = subst_tmp_load(s->cond, tmp_buf, ind_var, repl);
    c->start_expr = subst_tmp_load(s->start_expr, tmp_buf, ind_var, repl);
    c->end_expr = subst_tmp_load(s->end_expr, tmp_buf, ind_var, repl);
    c->then_body.clear();
    for (const auto& st : s->then_body) c->then_body.push_back(subst_tmp_in_stmt(st, tmp_buf, ind_var, repl));
    c->else_body.clear();
    for (const auto& st : s->else_body) c->else_body.push_back(subst_tmp_in_stmt(st, tmp_buf, ind_var, repl));
    return c;
}

inline bool exprs_structurally_equal(const ExprPtr& a, const ExprPtr& b) {
    if (!a && !b) return true;
    if (!a || !b) return false;
    if (a->kind != b->kind || a->const_val != b->const_val || a->name != b->name ||
        a->bop != b->bop || a->cop != b->cop) return false;
    return exprs_structurally_equal(a->lhs, b->lhs) &&
           exprs_structurally_equal(a->rhs, b->rhs) &&
           exprs_structurally_equal(a->cond, b->cond);
}

inline void count_cfg_metrics_stmts(const std::vector<StmtPtr>& stmts, size_t& V, size_t& E, size_t& M, size_t& loops) {
    auto count_expr_mem = [&](auto& self, const ExprPtr& e) -> void {
        if (!e) return;
        if (e->kind == ExprKind::LOAD) M++;
        self(self, e->lhs);
        self(self, e->rhs);
        self(self, e->cond);
    };
    for (const auto& s : stmts) {
        V++;
        E++;
        if (s->kind == StmtKind::ASSIGN_VAR || s->kind == StmtKind::RETURN) {
            count_expr_mem(count_expr_mem, s->val);
        } else if (s->kind == StmtKind::STORE_BUF) {
            M++;
            count_expr_mem(count_expr_mem, s->idx);
            count_expr_mem(count_expr_mem, s->val);
        } else if (s->kind == StmtKind::IF_ELSE) {
            count_expr_mem(count_expr_mem, s->cond);
            V += 1; // merge block
            E += 2; // branch + merge edges
            count_cfg_metrics_stmts(s->then_body, V, E, M, loops);
            count_cfg_metrics_stmts(s->else_body, V, E, M, loops);
        } else if (s->kind == StmtKind::FOR_LOOP) {
            loops++;
            V += 2; // summary header + exit
            E += 3; // entry, body, summary edge
            count_expr_mem(count_expr_mem, s->start_expr);
            count_expr_mem(count_expr_mem, s->end_expr);
            count_cfg_metrics_stmts(s->then_body, V, E, M, loops);
        }
    }
}

inline void refresh_ir_metrics(IRProgram& prog) {
    size_t V = 2, E = 1, M = 0, loops = 0; // entry + exit blocks
    count_cfg_metrics_stmts(prog.body, V, E, M, loops);
    prog.cfg_blocks = V;
    prog.cfg_edges = E;
    prog.cfg_mem_ops = M;
    prog.num_loops = loops;

    // Dependence analysis for auto-vectorizability
    bool vec = false;
    if (prog.num_loops == 1 && !prog.body.empty()) {
        // Check if single top-level FOR_LOOP has no non-reduction loop-carried dependency
        for (const auto& s : prog.body) {
            if (s->kind == StmtKind::FOR_LOOP) {
                std::unordered_set<std::string> assigned;
                bool has_non_unit_store = false;
                for (const auto& b : s->then_body) {
                    if (b->kind == StmtKind::IF_ELSE) has_non_unit_store = true;
                    if (b->kind == StmtKind::STORE_BUF) {
                        if (!(b->idx && b->idx->kind == ExprKind::VAR && b->idx->name == s->var_or_buf)) {
                            has_non_unit_store = true;
                        }
                    }
                    if (b->kind == StmtKind::ASSIGN_VAR) assigned.insert(b->var_or_buf);
                }
                // Check if any pre-loop scalar var other than additive reduction `sum` is mutated
                bool bad_carried = false;
                for (const auto& b : prog.body) {
                    if (b->kind == StmtKind::ASSIGN_VAR && assigned.count(b->var_or_buf)) {
                        // Allow sum <- sum + select(...) associative reduction
                        bool is_sum_red = false;
                        for (const auto& lb : s->then_body) {
                            if (lb->kind == StmtKind::ASSIGN_VAR && lb->var_or_buf == b->var_or_buf &&
                                lb->val && lb->val->kind == ExprKind::BINOP && lb->val->bop == BinOp::ADD &&
                                lb->val->lhs && lb->val->lhs->kind == ExprKind::VAR && lb->val->lhs->name == b->var_or_buf) {
                                is_sum_red = true;
                            }
                        }
                        if (!is_sum_red) bad_carried = true;
                    }
                }
                vec = !has_non_unit_store && !bad_carried;
            }
        }
    } else if (prog.num_loops == 2) {
        // Nested REE loop (outer for r, inner for p in [pos, end_pos)): inner fill loop is unit-stride AVX2!
        for (const auto& s : prog.body) {
            if (s->kind == StmtKind::FOR_LOOP) {
                for (const auto& b : s->then_body) {
                    if (b->kind == StmtKind::FOR_LOOP) vec = true;
                }
            }
        }
    }
    prog.is_vectorizable = vec;
}

inline ExprPtr subst_vars_in_expr(const ExprPtr& e, const std::unordered_map<std::string, ExprPtr>& env) {
    if (!e) return nullptr;
    if (e->kind == ExprKind::VAR) {
        auto it = env.find(e->name);
        if (it != env.end()) return it->second;
        return e;
    }
    auto c = std::make_shared<Expr>(*e);
    c->lhs = subst_vars_in_expr(e->lhs, env);
    c->rhs = subst_vars_in_expr(e->rhs, env);
    c->cond = subst_vars_in_expr(e->cond, env);
    return c;
}

inline bool stmt_references_buf(const StmtPtr& s, const std::string& bname) {
    if (!s) return false;
    if (s->kind == StmtKind::STORE_BUF && s->var_or_buf == bname) return true;
    std::unordered_set<std::string> rds;
    collect_expr_buf_reads(s->idx, rds);
    collect_expr_buf_reads(s->val, rds);
    collect_expr_buf_reads(s->cond, rds);
    collect_expr_buf_reads(s->start_expr, rds);
    collect_expr_buf_reads(s->end_expr, rds);
    if (rds.count(bname)) return true;
    for (const auto& st : s->then_body) {
        if (stmt_references_buf(st, bname)) return true;
    }
    for (const auto& st : s->else_body) {
        if (stmt_references_buf(st, bname)) return true;
    }
    return false;
}

inline void stmt_collect_written_bufs(const StmtPtr& s, std::unordered_set<std::string>& out) {
    if (!s) return;
    if (s->kind == StmtKind::STORE_BUF) out.insert(s->var_or_buf);
    for (const auto& st : s->then_body) stmt_collect_written_bufs(st, out);
    for (const auto& st : s->else_body) stmt_collect_written_bufs(st, out);
}

inline bool stmt_writes_var(const StmtPtr& s, const std::string& vname) {
    if (!s) return false;
    if ((s->kind == StmtKind::ASSIGN_VAR || s->kind == StmtKind::FOR_LOOP) && s->var_or_buf == vname) return true;
    for (const auto& st : s->then_body) {
        if (stmt_writes_var(st, vname)) return true;
    }
    for (const auto& st : s->else_body) {
        if (stmt_writes_var(st, vname)) return true;
    }
    return false;
}

inline void check_tmp_loads_in_expr(const ExprPtr& e, const std::string& tmp_buf,
                                    const std::string& ind_var, bool& ok, size_t& count) {
    if (!e || !ok) return;
    if (e->kind == ExprKind::LOAD && e->name == tmp_buf) {
        if (!(e->lhs && e->lhs->kind == ExprKind::VAR && e->lhs->name == ind_var)) {
            ok = false;
            return;
        }
        count++;
    }
    check_tmp_loads_in_expr(e->lhs, tmp_buf, ind_var, ok, count);
    check_tmp_loads_in_expr(e->rhs, tmp_buf, ind_var, ok, count);
    check_tmp_loads_in_expr(e->cond, tmp_buf, ind_var, ok, count);
}

inline void check_tmp_loads_in_stmt(const StmtPtr& s, const std::string& tmp_buf,
                                    const std::string& ind_var, bool& ok, size_t& count) {
    if (!s || !ok) return;
    check_tmp_loads_in_expr(s->idx, tmp_buf, ind_var, ok, count);
    check_tmp_loads_in_expr(s->val, tmp_buf, ind_var, ok, count);
    check_tmp_loads_in_expr(s->cond, tmp_buf, ind_var, ok, count);
    check_tmp_loads_in_expr(s->start_expr, tmp_buf, ind_var, ok, count);
    check_tmp_loads_in_expr(s->end_expr, tmp_buf, ind_var, ok, count);
    for (const auto& st : s->then_body) check_tmp_loads_in_stmt(st, tmp_buf, ind_var, ok, count);
    for (const auto& st : s->else_body) check_tmp_loads_in_stmt(st, tmp_buf, ind_var, ok, count);
}

// Cascading Loop Fusion Pass: fuses consecutive unit-stride producer->consumer loops over TMP_BUF
inline bool fuse_cascaded_loops(IRProgram& prog) {
    bool any_fused = false;
    for (size_t i = 0; i + 1 < prog.body.size(); ) {
        StmtPtr l1 = prog.body[i];
        StmtPtr l2 = prog.body[i + 1];
        if (l1->kind != StmtKind::FOR_LOOP || l2->kind != StmtKind::FOR_LOOP ||
            l1->var_or_buf != l2->var_or_buf ||
            !exprs_structurally_equal(l1->start_expr, l2->start_expr) ||
            !exprs_structurally_equal(l1->end_expr, l2->end_expr)) {
            i++;
            continue;
        }
        // Check if L1 writes to a single TMP buffer at [ind_var]
        std::string tmp_buf;
        ExprPtr prod_expr;
        bool valid_l1 = !l1->then_body.empty();
        std::unordered_map<std::string, ExprPtr> local_ssa;
        for (const auto& st : l1->then_body) {
            if (st->kind == StmtKind::ASSIGN_VAR) {
                if (st->var_or_buf == l1->var_or_buf) {
                    valid_l1 = false;
                    break;
                }
                // Deterministic single-pass SSA substitution without map-iteration order dependence
                local_ssa[st->var_or_buf] = subst_vars_in_expr(st->val, local_ssa);
            } else if (st->kind == StmtKind::STORE_BUF) {
                const BufferDesc* bd = prog.find_buf(st->var_or_buf);
                if (!bd || bd->role != BufRole::TMP || !tmp_buf.empty() || st->store_span != 1 ||
                    !(st->idx && st->idx->kind == ExprKind::VAR && st->idx->name == l1->var_or_buf)) {
                    valid_l1 = false;
                    break;
                }
                tmp_buf = st->var_or_buf;
                prod_expr = subst_vars_in_expr(st->val, local_ssa);
            } else {
                valid_l1 = false;
                break;
            }
        }
        if (!valid_l1 || tmp_buf.empty() || !prod_expr) {
            i++;
            continue;
        }
        // Check tmp_buf is not referenced in any OTHER statement recursively in prog.body
        bool escapes = false;
        for (size_t j = 0; j < prog.body.size(); ++j) {
            if (j == i || j == i + 1) continue;
            if (stmt_references_buf(prog.body[j], tmp_buf)) {
                escapes = true;
                break;
            }
        }
        if (escapes) {
            i++;
            continue;
        }
        // Check L2 neither mutates tmp_buf/producer input buffers nor mutates induction var,
        // loads tmp_buf exclusively at [ind_var], and actually consumes tmp_buf at least once.
        std::unordered_set<std::string> written_in_l2;
        std::unordered_set<std::string> prod_reads;
        collect_expr_buf_reads(prod_expr, prod_reads);
        bool conflict_in_l2 = false;
        bool tmp_loads_ok = true;
        size_t tmp_load_count = 0;
        for (const auto& st : l2->then_body) {
            stmt_collect_written_bufs(st, written_in_l2);
            if (stmt_writes_var(st, l2->var_or_buf)) {
                conflict_in_l2 = true;
                break;
            }
            check_tmp_loads_in_stmt(st, tmp_buf, l2->var_or_buf, tmp_loads_ok, tmp_load_count);
        }
        if (written_in_l2.count(tmp_buf)) conflict_in_l2 = true;
        for (const auto& rb : prod_reads) {
            if (written_in_l2.count(rb)) conflict_in_l2 = true;
        }
        if (conflict_in_l2 || !tmp_loads_ok || tmp_load_count == 0) {
            i++;
            continue;
        }
        // Fuse L1 into L2!
        auto fused_loop = std::make_shared<Stmt>(*l2);
        fused_loop->then_body.clear();
        for (const auto& st : l2->then_body) {
            fused_loop->then_body.push_back(subst_tmp_in_stmt(st, tmp_buf, l2->var_or_buf, prod_expr));
        }
        prog.body[i] = fused_loop;
        prog.body.erase(prog.body.begin() + static_cast<long>(i + 1));
        // Remove TMP buffer
        for (size_t b = 0; b < prog.buffers.size(); ++b) {
            if (prog.buffers[b].name == tmp_buf) {
                prog.buffers.erase(prog.buffers.begin() + static_cast<long>(b));
                break;
            }
        }
        prog.fusion_applied = true;
        any_fused = true;
    }
    refresh_ir_metrics(prog);
    return any_fused;
}

inline IRProgram parse_dsl(const std::string& src, bool apply_fusion = true) {
    auto toks = detail::tokenize(src);
    detail::Parser p(std::move(toks));
    IRProgram prog = p.parse_program();
    if (apply_fusion) fuse_cascaded_loops(prog);
    else refresh_ir_metrics(prog);
    return prog;
}

// ---------------- Region-Summarized Absorbing-Interval Verifier ----------------

struct BufferContract {
    std::unordered_map<std::string, int64_t> buf_capacities; // elements (bytes for u8)
    std::unordered_map<std::string, SoundInterval> param_intervals;
    bool chunk_headers_validated = true;
};

struct VerifyReport {
    bool safe = false;
    size_t num_blocks = 0;
    size_t num_edges = 0;
    size_t num_mem_checks = 0;
    double verify_us = 0.0;
    std::string reason = "unverified";
};

namespace detail {

using Env = std::unordered_map<std::string, SoundInterval>;

inline Env join_envs(const Env& a, const Env& b) {
    Env out;
    for (const auto& kv : a) {
        auto it = b.find(kv.first);
        if (it != b.end()) out[kv.first] = iv_join(kv.second, it->second);
        else out[kv.first] = SoundInterval::top();
    }
    for (const auto& kv : b) {
        if (out.find(kv.first) == out.end()) out[kv.first] = SoundInterval::top();
    }
    return out;
}

inline bool expr_reads_var(const ExprPtr& e, const std::string& var) {
    if (!e) return false;
    if (e->kind == ExprKind::VAR && e->name == var) return true;
    return expr_reads_var(e->lhs, var) || expr_reads_var(e->rhs, var) || expr_reads_var(e->cond, var);
}

inline bool eval_expr(const IRProgram& prog, const BufferContract& contract,
                      const Env& env, const ExprPtr& e, SoundInterval& out,
                      std::string& fail_reason, size_t& mem_checks) {
    if (!e) { out = SoundInterval::bottom(); return true; }
    switch (e->kind) {
        case ExprKind::CONST:
            out = SoundInterval::point(e->const_val);
            return true;
        case ExprKind::VAR: {
            auto it = env.find(e->name);
            out = (it != env.end()) ? it->second : SoundInterval::top();
            return true;
        }
        case ExprKind::LOAD: {
            const BufferDesc* bd = prog.find_buf(e->name);
            if (!bd) { fail_reason = "unknown buffer '" + e->name + "'"; return false; }
            auto cit = contract.buf_capacities.find(e->name);
            int64_t cap = (cit != contract.buf_capacities.end()) ? cit->second : 0;
            SoundInterval idx_iv;
            if (!eval_expr(prog, contract, env, e->lhs, idx_iv, fail_reason, mem_checks)) return false;
            mem_checks++;
            if (!iv_check_mem(idx_iv, cap, 1)) {
                fail_reason = "OOB load on buffer '" + e->name + "' (cap=" + std::to_string(cap) + ")";
                return false;
            }
            if (bd->has_precond && contract.chunk_headers_validated) {
                int64_t hi = bd->precond_hi_lit;
                if (bd->precond_hi_is_cap) {
                    auto cap_it = contract.buf_capacities.find(bd->precond_hi_cap_buf);
                    if (cap_it == contract.buf_capacities.end()) {
                        fail_reason = "missing cap buffer for precond: " + bd->precond_hi_cap_buf;
                        return false;
                    }
                    hi = cap_it->second;
                }
                if (bd->precond_lo > hi) {
                    fail_reason = "invalid empty precondition range on buffer '" + e->name + "'";
                    return false;
                }
                out = SoundInterval::exact(bd->precond_lo, hi);
            } else {
                out = default_type_interval(bd->elem_type);
            }
            return true;
        }
        case ExprKind::BINOP: {
            SoundInterval l, r;
            if (!eval_expr(prog, contract, env, e->lhs, l, fail_reason, mem_checks)) return false;
            if (!eval_expr(prog, contract, env, e->rhs, r, fail_reason, mem_checks)) return false;
            switch (e->bop) {
                case BinOp::ADD:  out = iv_add(l, r); break;
                case BinOp::SUB:  out = iv_sub(l, r); break;
                case BinOp::MUL:  out = iv_mul(l, r); break;
                case BinOp::BAND: out = iv_bitand(l, r); break;
                case BinOp::BOR:
                case BinOp::BXOR: out = iv_bitor_xor(l, r); break;
                case BinOp::SHL:  out = iv_shl(l, r); break;
                case BinOp::ASHR: out = iv_ashr(l, r); break;
                case BinOp::LSHR: out = iv_lshr(l, r); break;
            }
            return true;
        }
        case ExprKind::CMP: {
            SoundInterval l, r;
            if (!eval_expr(prog, contract, env, e->lhs, l, fail_reason, mem_checks)) return false;
            if (!eval_expr(prog, contract, env, e->rhs, r, fail_reason, mem_checks)) return false;
            out = SoundInterval::exact(0, 1);
            return true;
        }
        case ExprKind::SELECT: {
            SoundInterval c, t, f;
            if (!eval_expr(prog, contract, env, e->cond, c, fail_reason, mem_checks)) return false;
            if (!eval_expr(prog, contract, env, e->lhs,  t, fail_reason, mem_checks)) return false;
            if (!eval_expr(prog, contract, env, e->rhs,  f, fail_reason, mem_checks)) return false;
            out = iv_join(t, f);
            return true;
        }
    }
    return false;
}

inline void apply_branch_refinement(const IRProgram& prog, const BufferContract& contract,
                                    const ExprPtr& cond, Env& then_env, Env& else_env,
                                    bool& then_dead, bool& else_dead,
                                    std::string& fail_reason, size_t& mem_checks) {
    then_dead = false;
    else_dead = false;
    if (!cond || cond->kind != ExprKind::CMP) return;

    // Match pattern: VAR < RHS or (VAR + CONST) < RHS
    auto extract_var_off = [](const ExprPtr& e, std::string& vname, __int128& off) -> bool {
        if (e->kind == ExprKind::VAR) { vname = e->name; off = 0; return true; }
        if (e->kind == ExprKind::BINOP && e->bop == BinOp::ADD &&
            e->lhs->kind == ExprKind::VAR && e->rhs->kind == ExprKind::CONST) {
            vname = e->lhs->name; off = e->rhs->const_val; return true;
        }
        if (e->kind == ExprKind::BINOP && e->bop == BinOp::SUB &&
            e->lhs->kind == ExprKind::VAR && e->rhs->kind == ExprKind::CONST) {
            vname = e->lhs->name; off = -e->rhs->const_val; return true;
        }
        return false;
    };

    if (cond->cop == CmpOp::LT || cond->cop == CmpOp::LE) {
        std::string vname;
        __int128 off = 0;
        if (extract_var_off(cond->lhs, vname, off)) {
            SoundInterval rhs_iv;
            if (eval_expr(prog, contract, then_env, cond->rhs, rhs_iv, fail_reason, mem_checks)) {
                __int128 effective_off = (cond->cop == CmpOp::LT) ? off : (off - 1);
                auto it = then_env.find(vname);
                if (it != then_env.end()) {
                    SoundInterval lhs_iv = iv_add(it->second, SoundInterval::from_i128(off, off));
                    if (it->second.is_finite() && rhs_iv.is_finite() && lhs_iv.is_finite()) {
                        then_env[vname] = iv_assume_lt(it->second, rhs_iv, effective_off);
                        if (then_env[vname].is_bot) then_dead = true;
                        else_env[vname] = iv_assume_ge(else_env[vname], rhs_iv, effective_off);
                        if (else_env[vname].is_bot) else_dead = true;
                    }
                }
            }
        }
    } else if (cond->cop == CmpOp::EQ && cond->lhs->kind == ExprKind::VAR && cond->rhs->kind == ExprKind::CONST) {
        auto it = then_env.find(cond->lhs->name);
        SoundInterval rhs_pt = SoundInterval::point(cond->rhs->const_val);
        if (it != then_env.end() && it->second.is_finite() && rhs_pt.is_finite()) {
            then_env[cond->lhs->name] = iv_meet(it->second, rhs_pt);
            if (then_env[cond->lhs->name].is_bot) then_dead = true;
        }
    }
}

struct LoopVarSummary {
    bool is_affine = true;
    bool is_reset = false;
    SoundInterval delta = SoundInterval::bottom();
    SoundInterval reset_val = SoundInterval::bottom();
    std::vector<ExprPtr> raw_rhs_list;
};

enum class LoopUpdateKind { NONE, AFFINE, RESET, NON_AFFINE };

struct LoopSummaryState {
    Env probe_env;
    std::unordered_map<std::string, LoopUpdateKind> kinds;
    std::unordered_map<std::string, SoundInterval> deltas;
    std::unordered_map<std::string, SoundInterval> resets;
};

inline bool verify_stmts(const IRProgram& prog, const BufferContract& contract,
                         const std::vector<StmtPtr>& stmts, Env& env,
                         std::string& fail_reason, size_t& mem_checks, bool check_mem = true);

inline void summarize_loop_body(const IRProgram& prog, const BufferContract& contract,
                                const std::string& ind_var,
                                const std::unordered_set<std::string>& carried_vars,
                                const std::vector<StmtPtr>& stmts,
                                LoopSummaryState& st,
                                std::string& fail_reason, size_t& mem_checks) {
    for (const auto& s : stmts) {
        if (s->kind == StmtKind::ASSIGN_VAR) {
            const std::string& v = s->var_or_buf;
            if (v == ind_var) {
                if (s->val->kind == ExprKind::BINOP && s->val->bop == BinOp::ADD &&
                    s->val->lhs->kind == ExprKind::VAR && s->val->lhs->name == v) {
                    SoundInterval d = SoundInterval::top();
                    std::string tmp_err;
                    size_t tmp_chk = 0;
                    if (eval_expr(prog, contract, st.probe_env, s->val->rhs, d, tmp_err, tmp_chk)) {
                        if (!d.is_finite() || d.l < 0) st.kinds[v] = LoopUpdateKind::NON_AFFINE;
                        else if (st.kinds[v] != LoopUpdateKind::NON_AFFINE) st.kinds[v] = LoopUpdateKind::AFFINE;
                    } else {
                        st.kinds[v] = LoopUpdateKind::NON_AFFINE;
                    }
                } else {
                    st.kinds[v] = LoopUpdateKind::NON_AFFINE;
                }
                continue;
            }
            if (carried_vars.count(v)) {
                auto& k = st.kinds[v];
                if (s->val->kind == ExprKind::BINOP &&
                    (s->val->bop == BinOp::ADD || s->val->bop == BinOp::SUB) &&
                    s->val->lhs->kind == ExprKind::VAR && s->val->lhs->name == v &&
                    !expr_reads_var(s->val->rhs, v)) {
                    SoundInterval d = SoundInterval::top();
                    std::string tmp_err;
                    size_t tmp_chk = 0;
                    if (!eval_expr(prog, contract, st.probe_env, s->val->rhs, d, tmp_err, tmp_chk)) {
                        d = SoundInterval::top();
                    }
                    if (s->val->bop == BinOp::SUB) d = iv_neg(d);
                    if (k == LoopUpdateKind::NONE) {
                        k = LoopUpdateKind::AFFINE;
                        st.deltas[v] = d;
                    } else if (k == LoopUpdateKind::AFFINE) {
                        st.deltas[v] = iv_add(st.deltas[v], d);
                    } else {
                        k = LoopUpdateKind::NON_AFFINE;
                    }
                } else if (!expr_reads_var(s->val, v)) {
                    SoundInterval rv = SoundInterval::top();
                    std::string tmp_err;
                    size_t tmp_chk = 0;
                    if (!eval_expr(prog, contract, st.probe_env, s->val, rv, tmp_err, tmp_chk)) {
                        rv = SoundInterval::top();
                    }
                    if (k == LoopUpdateKind::NONE || k == LoopUpdateKind::RESET) {
                        k = LoopUpdateKind::RESET;
                        st.resets[v] = (st.resets.count(v) ? iv_join(st.resets[v], rv) : rv);
                    } else {
                        k = LoopUpdateKind::NON_AFFINE;
                    }
                } else {
                    k = LoopUpdateKind::NON_AFFINE;
                }
            } else {
                // Local variable inside loop body: evaluate directly into probe_env
                SoundInterval lv = SoundInterval::top();
                std::string tmp_err;
                size_t tmp_chk = 0;
                if (!eval_expr(prog, contract, st.probe_env, s->val, lv, tmp_err, tmp_chk)) {
                    lv = SoundInterval::top();
                }
                st.probe_env[v] = lv;
            }
        } else if (s->kind == StmtKind::IF_ELSE) {
            LoopSummaryState then_st = st;
            LoopSummaryState else_st = st;
            bool then_dead = false, else_dead = false;
            std::string tmp_err;
            size_t tmp_chk = 0;
            apply_branch_refinement(prog, contract, s->cond, then_st.probe_env, else_st.probe_env,
                                    then_dead, else_dead, tmp_err, tmp_chk);
            if (!then_dead) {
                summarize_loop_body(prog, contract, ind_var, carried_vars, s->then_body, then_st, fail_reason, mem_checks);
            }
            if (!else_dead && !s->else_body.empty()) {
                summarize_loop_body(prog, contract, ind_var, carried_vars, s->else_body, else_st, fail_reason, mem_checks);
            }
            if (then_dead && !else_dead) {
                st = std::move(else_st);
            } else if (!then_dead && else_dead) {
                st = std::move(then_st);
            } else if (!then_dead && !else_dead) {
                st.probe_env = join_envs(then_st.probe_env, else_st.probe_env);
                for (const auto& v : carried_vars) {
                    auto tk = then_st.kinds[v];
                    auto ek = else_st.kinds[v];
                    if (tk == LoopUpdateKind::NON_AFFINE || ek == LoopUpdateKind::NON_AFFINE) {
                        st.kinds[v] = LoopUpdateKind::NON_AFFINE;
                    } else if (tk == LoopUpdateKind::NONE && ek == LoopUpdateKind::NONE) {
                        st.kinds[v] = LoopUpdateKind::NONE;
                    } else if ((tk == LoopUpdateKind::AFFINE || tk == LoopUpdateKind::NONE) &&
                               (ek == LoopUpdateKind::AFFINE || ek == LoopUpdateKind::NONE)) {
                        st.kinds[v] = LoopUpdateKind::AFFINE;
                        SoundInterval td = (tk == LoopUpdateKind::AFFINE) ? then_st.deltas[v] : SoundInterval::point(0);
                        SoundInterval ed = (ek == LoopUpdateKind::AFFINE) ? else_st.deltas[v] : SoundInterval::point(0);
                        st.deltas[v] = iv_join(td, ed);
                    } else if ((tk == LoopUpdateKind::RESET || tk == LoopUpdateKind::NONE) &&
                               (ek == LoopUpdateKind::RESET || ek == LoopUpdateKind::NONE)) {
                        st.kinds[v] = LoopUpdateKind::RESET;
                        if (tk == LoopUpdateKind::RESET && ek == LoopUpdateKind::RESET)
                            st.resets[v] = iv_join(then_st.resets[v], else_st.resets[v]);
                        else if (tk == LoopUpdateKind::RESET)
                            st.resets[v] = then_st.resets[v];
                        else
                            st.resets[v] = else_st.resets[v];
                    } else {
                        st.kinds[v] = LoopUpdateKind::NON_AFFINE;
                    }
                }
                if (then_st.kinds[ind_var] == LoopUpdateKind::NON_AFFINE ||
                    else_st.kinds[ind_var] == LoopUpdateKind::NON_AFFINE) {
                    st.kinds[ind_var] = LoopUpdateKind::NON_AFFINE;
                }
            }
        } else if (s->kind == StmtKind::FOR_LOOP) {
            std::unordered_map<std::string, std::vector<ExprPtr>> nested_updates;
            auto collect_nested = [&](auto& self, const std::vector<StmtPtr>& bs) -> void {
                for (const auto& ns : bs) {
                    if (ns->kind == StmtKind::ASSIGN_VAR) nested_updates[ns->var_or_buf].push_back(ns->val);
                    else if (ns->kind == StmtKind::IF_ELSE) { self(self, ns->then_body); self(self, ns->else_body); }
                    else if (ns->kind == StmtKind::FOR_LOOP) { self(self, ns->then_body); }
                }
            };
            collect_nested(collect_nested, s->then_body);
            for (const auto& kv : nested_updates) {
                if (kv.first == ind_var) {
                    st.kinds[ind_var] = LoopUpdateKind::NON_AFFINE;
                }
                if (carried_vars.count(kv.first) && kv.first != s->var_or_buf) {
                    st.kinds[kv.first] = LoopUpdateKind::NON_AFFINE;
                }
            }
        }
    }
}

inline bool verify_stmt(const IRProgram& prog, const BufferContract& contract,
                        const StmtPtr& s, Env& env,
                        std::string& fail_reason, size_t& mem_checks, bool check_mem) {
    switch (s->kind) {
        case StmtKind::ASSIGN_VAR: {
            SoundInterval v;
            if (!eval_expr(prog, contract, env, s->val, v, fail_reason, mem_checks)) return false;
            env[s->var_or_buf] = v;
            return true;
        }
        case StmtKind::STORE_BUF: {
            const BufferDesc* bd = prog.find_buf(s->var_or_buf);
            if (!bd) { fail_reason = "unknown store buffer '" + s->var_or_buf + "'"; return false; }
            if (s->store_span > 1 && bd->elem_type != ValType::U8) {
                fail_reason = "store8 requires u8 buffer '" + s->var_or_buf + "'";
                return false;
            }
            auto cit = contract.buf_capacities.find(s->var_or_buf);
            int64_t cap = (cit != contract.buf_capacities.end()) ? cit->second : 0;
            SoundInterval idx_iv, val_iv;
            if (!eval_expr(prog, contract, env, s->idx, idx_iv, fail_reason, mem_checks)) return false;
            if (!eval_expr(prog, contract, env, s->val, val_iv, fail_reason, mem_checks)) return false;
            if (check_mem) {
                mem_checks++;
                if (!iv_check_mem(idx_iv, cap, s->store_span)) {
                    fail_reason = "OOB store on buffer '" + s->var_or_buf + "' (span=" +
                                  std::to_string(s->store_span) + ", cap=" + std::to_string(cap) + ")";
                    return false;
                }
            }
            return true;
        }
        case StmtKind::RETURN: {
            SoundInterval rv;
            return eval_expr(prog, contract, env, s->val, rv, fail_reason, mem_checks);
        }
        case StmtKind::IF_ELSE: {
            SoundInterval c;
            if (!eval_expr(prog, contract, env, s->cond, c, fail_reason, mem_checks)) return false;
            Env then_env = env, else_env = env;
            bool then_dead = false, else_dead = false;
            apply_branch_refinement(prog, contract, s->cond, then_env, else_env,
                                    then_dead, else_dead, fail_reason, mem_checks);
            if (!then_dead) {
                if (!verify_stmts(prog, contract, s->then_body, then_env, fail_reason, mem_checks, check_mem))
                    return false;
            }
            if (!else_dead && !s->else_body.empty()) {
                if (!verify_stmts(prog, contract, s->else_body, else_env, fail_reason, mem_checks, check_mem))
                    return false;
            }
            if (!then_dead && !else_dead) env = join_envs(then_env, else_env);
            else if (!then_dead) env = std::move(then_env);
            else if (!else_dead) env = std::move(else_env);
            return true;
        }
        case StmtKind::FOR_LOOP: {
            SoundInterval es_iv, ee_iv;
            if (!eval_expr(prog, contract, env, s->start_expr, es_iv, fail_reason, mem_checks)) return false;
            if (!eval_expr(prog, contract, env, s->end_expr,   ee_iv, fail_reason, mem_checks)) return false;
            if (!es_iv.is_finite() || !ee_iv.is_finite()) {
                fail_reason = "non-finite loop bounds for '" + s->var_or_buf + "'";
                return false;
            }
            // Empty loop (K == 0): body unreachable (bottom), state unchanged
            if (ee_iv.u <= es_iv.l) {
                return true;
            }
            __int128 K_max = std::max((__int128)0, ee_iv.u - es_iv.l);
            if (K_max >= ABS_OMEGA) {
                fail_reason = "loop trip bound overflows Omega";
                return false;
            }
            SoundInterval trip_k = SoundInterval::from_i128(0, K_max);

            std::unordered_set<std::string> carried_vars;
            for (const auto& kv : env) {
                if (kv.first != s->var_or_buf) carried_vars.insert(kv.first);
            }

            Env inv_env = env;
            inv_env[s->var_or_buf] = SoundInterval::from_i128(es_iv.l, ee_iv.u - 1);

            std::unordered_set<std::string> mutated_in_loop;
            auto collect_mutated = [&](auto& self, const std::vector<StmtPtr>& bs) -> void {
                for (const auto& st : bs) {
                    if (st->kind == StmtKind::ASSIGN_VAR) {
                        mutated_in_loop.insert(st->var_or_buf);
                    } else if (st->kind == StmtKind::IF_ELSE) {
                        self(self, st->then_body);
                        self(self, st->else_body);
                    } else if (st->kind == StmtKind::FOR_LOOP) {
                        mutated_in_loop.insert(st->var_or_buf);
                        self(self, st->then_body);
                    }
                }
            };
            collect_mutated(collect_mutated, s->then_body);

            LoopSummaryState lstate;
            lstate.probe_env = inv_env;
            lstate.kinds[s->var_or_buf] = LoopUpdateKind::NONE;
            for (const auto& v : carried_vars) {
                lstate.kinds[v] = LoopUpdateKind::NONE;
                if (mutated_in_loop.count(v)) lstate.probe_env[v] = SoundInterval::top();
            }

            summarize_loop_body(prog, contract, s->var_or_buf, carried_vars, s->then_body,
                                lstate, fail_reason, mem_checks);

            if (lstate.kinds[s->var_or_buf] == LoopUpdateKind::NON_AFFINE) {
                fail_reason = "non-monotone/non-affine induction update on '" + s->var_or_buf + "'";
                return false;
            }

            std::vector<std::string> mutated_carried;
            for (const auto& v : carried_vars) {
                auto k = lstate.kinds[v];
                if (k == LoopUpdateKind::NONE) continue;
                mutated_carried.push_back(v);
                if (k == LoopUpdateKind::AFFINE) {
                    inv_env[v] = iv_loop_summary(env[v], trip_k, lstate.deltas[v]);
                } else if (k == LoopUpdateKind::RESET) {
                    inv_env[v] = iv_reset_summary(env[v], lstate.resets[v]);
                } else {
                    inv_env[v] = SoundInterval::top();
                }
            }

            // Strictly verify EVERY statement and memory access inside the loop body under inv_env
            Env body_env = inv_env;
            if (!verify_stmts(prog, contract, s->then_body, body_env, fail_reason, mem_checks, check_mem)) {
                return false;
            }
            for (const auto& v : mutated_carried) {
                env[v] = inv_env[v];
            }
            return true;
        }
    }
    return false;
}

inline bool verify_stmts(const IRProgram& prog, const BufferContract& contract,
                         const std::vector<StmtPtr>& stmts, Env& env,
                         std::string& fail_reason, size_t& mem_checks, bool check_mem) {
    for (const auto& st : stmts) {
        if (!verify_stmt(prog, contract, st, env, fail_reason, mem_checks, check_mem)) {
            return false;
        }
    }
    return true;
}

} // namespace detail

inline VerifyReport verify_ir(const IRProgram& prog, const BufferContract& contract) {
    VerifyReport rep;
    rep.num_blocks = prog.cfg_blocks;
    rep.num_edges = prog.cfg_edges;
    auto t0 = std::chrono::high_resolution_clock::now();

    detail::Env env;
    for (const auto& p : prog.params) {
        auto it = contract.param_intervals.find(p.name);
        if (it != contract.param_intervals.end()) env[p.name] = it->second;
        else env[p.name] = default_type_interval(p.type);
    }

    std::string reason = "verified safe";
    size_t mem_checks = 0;
    bool ok = detail::verify_stmts(prog, contract, prog.body, env, reason, mem_checks, true);
    auto t1 = std::chrono::high_resolution_clock::now();
    rep.safe = ok;
    rep.num_mem_checks = mem_checks;
    rep.verify_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    rep.reason = ok ? "verified safe" : reason;
    return rep;
}

} // namespace spned
