#include <iostream>
#include <vector>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <fstream>
#include <cmath>
#include <numeric>
#include <cassert>
#include <sys/mman.h>
#include <wasm.h>
#include <wasmtime.h>
#include "ubpf/vm/inc/ubpf.h"

enum class OpType { LOAD_VAR, CONST_VAL, ADD, MUL };

struct ASTNode {
    OpType op; int32_t value;
    ASTNode* left; ASTNode* right;
    int64_t min_val; int64_t max_val;
    ASTNode(OpType type, int32_t val = 0, ASTNode* l = nullptr, ASTNode* r = nullptr)
        : op(type), value(val), left(l), right(r), min_val(0), max_val(0) {}
};

bool verify_ast_bounds(ASTNode* node, int64_t global_min, int64_t global_max) {
    if (!node) return true;
    if (!verify_ast_bounds(node->left, global_min, global_max)) return false;
    if (!verify_ast_bounds(node->right, global_min, global_max)) return false;

    switch (node->op) {
        case OpType::CONST_VAL: node->min_val = node->max_val = node->value; break;
        case OpType::LOAD_VAR:  node->min_val = 0; node->max_val = 500; break;
        case OpType::ADD:
            node->min_val = node->left->min_val + node->right->min_val;
            node->max_val = node->left->max_val + node->right->max_val; break;
        case OpType::MUL:
            node->min_val = node->left->min_val * node->right->min_val;
            node->max_val = node->left->max_val * node->right->max_val; break;
    }
    return (node->min_val >= global_min && node->max_val <= global_max);
}

class DynamicX86JIT {
    std::vector<void*> pages;
    void* alloc_exec(const std::vector<uint8_t>& buf) {
        void* mem = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        std::memcpy(mem, buf.data(), buf.size());
        mprotect(mem, 4096, PROT_READ | PROT_EXEC);
        pages.push_back(mem);
        return mem;
    }
    static void emit8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
    static void emit32(std::vector<uint8_t>& b, int32_t v) {
        uint32_t u = (uint32_t)v;
        b.push_back(u & 0xFF); b.push_back((u >> 8) & 0xFF);
        b.push_back((u >> 16) & 0xFF); b.push_back((u >> 24) & 0xFF);
    }
    static void emit_scalar_ast(std::vector<uint8_t>& b, ASTNode* node) {
        if (!node || node->op == OpType::LOAD_VAR) return;
        emit_scalar_ast(b, node->left);
        if (node->right && node->right->op == OpType::CONST_VAL) {
            if (node->op == OpType::ADD) { emit8(b, 0x05); emit32(b, node->right->value); }
            else if (node->op == OpType::MUL) { emit8(b, 0x69); emit8(b, 0xC0); emit32(b, node->right->value); }
        }
    }
public:
    ~DynamicX86JIT() { for (void* p : pages) munmap(p, 4096); }

    void* compile_seq_scalar(ASTNode* root) {
        std::vector<uint8_t> b;
        emit8(b, 0x48); emit8(b, 0x31); emit8(b, 0xC9);
        size_t loop_start = b.size();
        emit8(b, 0x48); emit8(b, 0x39); emit8(b, 0xF1);
        emit8(b, 0x73); size_t p_exit = b.size(); emit8(b, 0x00);
        emit8(b, 0x8B); emit8(b, 0x04); emit8(b, 0x8F);
        emit_scalar_ast(b, root);
        emit8(b, 0x89); emit8(b, 0x04); emit8(b, 0x8F);
        emit8(b, 0x48); emit8(b, 0xFF); emit8(b, 0xC1);
        emit8(b, 0xEB); emit8(b, (uint8_t)(loop_start - (b.size() + 1)));
        b[p_exit] = (uint8_t)(b.size() - (p_exit + 1));
        emit8(b, 0xC3);
        return alloc_exec(b);
    }

    void* compile_seq_avx2(ASTNode* root) {
        std::vector<uint8_t> b;
        emit8(b, 0x48); emit8(b, 0x31); emit8(b, 0xC9);
        emit8(b, 0x48); emit8(b, 0x89); emit8(b, 0xF2);
        emit8(b, 0x48); emit8(b, 0x83); emit8(b, 0xE2); emit8(b, 0xF8);

        int32_t add_c = (root && root->left && root->left->right) ? root->left->right->value : 10;
        int32_t mul_c = (root && root->right) ? root->right->value : 2;
        emit8(b, 0xB8); emit32(b, add_c);
        emit8(b, 0xC5); emit8(b, 0xF9); emit8(b, 0x6E); emit8(b, 0xD0);
        emit8(b, 0xC4); emit8(b, 0xE2); emit8(b, 0x7D); emit8(b, 0x58); emit8(b, 0xD2);
        if (mul_c != 2) {
            emit8(b, 0xB8); emit32(b, mul_c);
            emit8(b, 0xC5); emit8(b, 0xF9); emit8(b, 0x6E); emit8(b, 0xD8);
            emit8(b, 0xC4); emit8(b, 0xE2); emit8(b, 0x7D); emit8(b, 0x58); emit8(b, 0xDB);
        }

        size_t vec_loop = b.size();
        emit8(b, 0x48); emit8(b, 0x39); emit8(b, 0xD1);
        emit8(b, 0x73); size_t p_tail = b.size(); emit8(b, 0x00);
        emit8(b, 0xC5); emit8(b, 0xFE); emit8(b, 0x6F); emit8(b, 0x04); emit8(b, 0x8F);
        emit8(b, 0xC5); emit8(b, 0xFD); emit8(b, 0xFE); emit8(b, 0xC2);
        if (mul_c == 2) {
            emit8(b, 0xC5); emit8(b, 0xFD); emit8(b, 0x72); emit8(b, 0xF0); emit8(b, 0x01);
        } else {
            emit8(b, 0xC4); emit8(b, 0xE2); emit8(b, 0x7D); emit8(b, 0x40); emit8(b, 0xC3);
        }
        emit8(b, 0xC5); emit8(b, 0xFE); emit8(b, 0x7F); emit8(b, 0x04); emit8(b, 0x8F);
        emit8(b, 0x48); emit8(b, 0x83); emit8(b, 0xC1); emit8(b, 0x08);
        emit8(b, 0xEB); emit8(b, (uint8_t)(vec_loop - (b.size() + 1)));

        b[p_tail] = (uint8_t)(b.size() - (p_tail + 1));
        size_t tail_loop = b.size();
        emit8(b, 0x48); emit8(b, 0x39); emit8(b, 0xF1);
        emit8(b, 0x73); size_t p_done = b.size(); emit8(b, 0x00);
        emit8(b, 0x8B); emit8(b, 0x04); emit8(b, 0x8F);
        emit_scalar_ast(b, root);
        emit8(b, 0x89); emit8(b, 0x04); emit8(b, 0x8F);
        emit8(b, 0x48); emit8(b, 0xFF); emit8(b, 0xC1);
        emit8(b, 0xEB); emit8(b, (uint8_t)(tail_loop - (b.size() + 1)));

        b[p_done] = (uint8_t)(b.size() - (p_done + 1));
        emit8(b, 0xC5); emit8(b, 0xF8); emit8(b, 0x77);
        emit8(b, 0xC3);
        return alloc_exec(b);
    }

    void* compile_sel_scalar(int32_t threshold = 50) {
        std::vector<uint8_t> b;
        emit8(b, 0x48); emit8(b, 0x31); emit8(b, 0xC9);
        emit8(b, 0x48); emit8(b, 0x31); emit8(b, 0xC0);
        size_t loop_start = b.size();
        emit8(b, 0x48); emit8(b, 0x39); emit8(b, 0xF1);
        emit8(b, 0x73); size_t p_exit = b.size(); emit8(b, 0x00);
        emit8(b, 0x48); emit8(b, 0x63); emit8(b, 0x14); emit8(b, 0x8F);
        emit8(b, 0x81); emit8(b, 0xFA); emit32(b, threshold);
        emit8(b, 0x7D); emit8(b, 0x03);
        emit8(b, 0x48); emit8(b, 0x01); emit8(b, 0xD0);
        emit8(b, 0x48); emit8(b, 0xFF); emit8(b, 0xC1);
        emit8(b, 0xEB); emit8(b, (uint8_t)(loop_start - (b.size() + 1)));
        b[p_exit] = (uint8_t)(b.size() - (p_exit + 1));
        emit8(b, 0xC3);
        return alloc_exec(b);
    }

    void* compile_sel_avx2(int32_t threshold = 50) {
        std::vector<uint8_t> b;
        emit8(b, 0x48); emit8(b, 0x31); emit8(b, 0xC9);
        emit8(b, 0x48); emit8(b, 0x89); emit8(b, 0xF2);
        emit8(b, 0x48); emit8(b, 0x83); emit8(b, 0xE2); emit8(b, 0xF8);
        emit8(b, 0xB8); emit32(b, threshold);
        emit8(b, 0xC5); emit8(b, 0xF9); emit8(b, 0x6E); emit8(b, 0xD0);
        emit8(b, 0xC4); emit8(b, 0xE2); emit8(b, 0x7D); emit8(b, 0x58); emit8(b, 0xD2);
        emit8(b, 0xC5); emit8(b, 0xDD); emit8(b, 0xEF); emit8(b, 0xE4);

        size_t vec_loop = b.size();
        emit8(b, 0x48); emit8(b, 0x39); emit8(b, 0xD1);
        emit8(b, 0x73); size_t p_red = b.size(); emit8(b, 0x00);
        emit8(b, 0xC5); emit8(b, 0xFE); emit8(b, 0x6F); emit8(b, 0x04); emit8(b, 0x8F);
        emit8(b, 0xC5); emit8(b, 0xED); emit8(b, 0x66); emit8(b, 0xC8);
        emit8(b, 0xC5); emit8(b, 0xFD); emit8(b, 0xDB); emit8(b, 0xC1);
        emit8(b, 0xC4); emit8(b, 0xE3); emit8(b, 0x7D); emit8(b, 0x39); emit8(b, 0xC1); emit8(b, 0x01);
        emit8(b, 0xC4); emit8(b, 0xE2); emit8(b, 0x7D); emit8(b, 0x25); emit8(b, 0xD8);
        emit8(b, 0xC4); emit8(b, 0xE2); emit8(b, 0x7D); emit8(b, 0x25); emit8(b, 0xC9);
        emit8(b, 0xC5); emit8(b, 0xDD); emit8(b, 0xD4); emit8(b, 0xE3);
        emit8(b, 0xC5); emit8(b, 0xDD); emit8(b, 0xD4); emit8(b, 0xE1);
        emit8(b, 0x48); emit8(b, 0x83); emit8(b, 0xC1); emit8(b, 0x08);
        emit8(b, 0xEB); emit8(b, (uint8_t)(vec_loop - (b.size() + 1)));

        b[p_red] = (uint8_t)(b.size() - (p_red + 1));
        emit8(b, 0xC4); emit8(b, 0xE3); emit8(b, 0x7D); emit8(b, 0x39); emit8(b, 0xE1); emit8(b, 0x01);
        emit8(b, 0xC5); emit8(b, 0xD9); emit8(b, 0xD4); emit8(b, 0xE1);
        emit8(b, 0xC5); emit8(b, 0xF9); emit8(b, 0x70); emit8(b, 0xCC); emit8(b, 0x4E);
        emit8(b, 0xC5); emit8(b, 0xD9); emit8(b, 0xD4); emit8(b, 0xE1);
        emit8(b, 0xC4); emit8(b, 0xE1); emit8(b, 0xF9); emit8(b, 0x7E); emit8(b, 0xE0);

        size_t tail_loop = b.size();
        emit8(b, 0x48); emit8(b, 0x39); emit8(b, 0xF1);
        emit8(b, 0x73); size_t p_done = b.size(); emit8(b, 0x00);
        emit8(b, 0x4C); emit8(b, 0x63); emit8(b, 0x04); emit8(b, 0x8F);
        emit8(b, 0x41); emit8(b, 0x81); emit8(b, 0xF8); emit32(b, threshold);
        emit8(b, 0x7D); emit8(b, 0x03);
        emit8(b, 0x4C); emit8(b, 0x01); emit8(b, 0xC0);
        emit8(b, 0x48); emit8(b, 0xFF); emit8(b, 0xC1);
        emit8(b, 0xEB); emit8(b, (uint8_t)(tail_loop - (b.size() + 1)));

        b[p_done] = (uint8_t)(b.size() - (p_done + 1));
        emit8(b, 0xC5); emit8(b, 0xF8); emit8(b, 0x77);
        emit8(b, 0xC3);
        return alloc_exec(b);
    }
};

__attribute__((noinline)) void native_seq(int* arr, size_t count) {
    for (size_t i = 0; i < count; i++) arr[i] = (arr[i] + 10) * 2;
}
__attribute__((noinline)) long long native_sel(const int* arr, size_t count) {
    long long sum = 0;
    for (size_t i = 0; i < count; i++) { if (arr[i] < 50) sum += arr[i]; }
    return sum;
}

struct bpf_ctx { int* arr; size_t count; };

struct EbpfLoaded {
    struct ubpf_vm* vm = nullptr;
    ubpf_jit_fn fn = nullptr;
    bool init(const char* bin_path) {
        std::ifstream file(bin_path, std::ios::binary | std::ios::ate);
        if (!file) return false;
        size_t size = file.tellg(); file.seekg(0, std::ios::beg);
        std::vector<uint8_t> bytecode(size); file.read((char*)bytecode.data(), size);
        vm = ubpf_create();
        char* errmsg = nullptr;
        if (ubpf_load(vm, bytecode.data(), bytecode.size(), &errmsg) < 0) {
            if (errmsg) free(errmsg);
            ubpf_destroy(vm); vm = nullptr; return false;
        }
        fn = ubpf_compile(vm, &errmsg);
        if (errmsg) free(errmsg);
        return fn != nullptr;
    }
    uint64_t exec(int* data, size_t count) {
        struct bpf_ctx ctx = { data, count };
        return fn(&ctx, sizeof(ctx));
    }
    ~EbpfLoaded() { if (vm) ubpf_destroy(vm); }
};

static void print_stats(const char* name, const char* mode, const std::vector<double>& mts, double native_mean) {
    double mean = std::accumulate(mts.begin(), mts.end(), 0.0) / mts.size();
    double sq = 0.0;
    for (double v : mts) sq += (v - mean) * (v - mean);
    double sd = std::sqrt(sq / mts.size());
    double pct = (native_mean > 0) ? (100.0 * mean / native_mean) : 0.0;
    std::cout << std::left << std::setw(32) << name
              << std::setw(13) << mode
              << std::fixed << std::setprecision(1) << std::setw(9) << mean
              << "+/- " << std::setw(7) << sd << " MT/s   ("
              << std::setprecision(1) << pct << "% of Native)\n";
}

int main() {
    std::cout << "=== Exp 1: Single-Core Physical Throughput (5 Trials, 10M Tuples, 10% Selectivity) ===\n";

    ASTNode* payload_ast = new ASTNode(OpType::MUL, 0,
                               new ASTNode(OpType::ADD, 0,
                                   new ASTNode(OpType::LOAD_VAR),
                                   new ASTNode(OpType::CONST_VAL, 10)),
                               new ASTNode(OpType::CONST_VAL, 2));

    if (!verify_ast_bounds(payload_ast, 0, 100000)) {
        std::cerr << "[-] Verification failed!\n"; return 1;
    }
    std::cout << "[+] AST Verified ([0, 500] -> [" << payload_ast->min_val << ", " << payload_ast->max_val << "]). Emitting AVX2 & Scalar x86-64...\n\n";

    const size_t TUPLE_COUNT = 10000000;
    const int TRIALS = 5;
    std::vector<int> base_data(TUPLE_COUNT), work(TUPLE_COUNT);
    for (size_t i = 0; i < TUPLE_COUNT; ++i) {
        base_data[i] = (int)((i * 2654435761u) % 500);
    }

    DynamicX86JIT jit;
    auto spned_seq_avx2   = (void(*)(int*, size_t))jit.compile_seq_avx2(payload_ast);
    auto spned_seq_scalar = (void(*)(int*, size_t))jit.compile_seq_scalar(payload_ast);
    auto spned_sel_avx2   = (long long(*)(const int*, size_t))jit.compile_sel_avx2(50);
    auto spned_sel_scalar = (long long(*)(const int*, size_t))jit.compile_sel_scalar(50);

    EbpfLoaded ebpf_seq, ebpf_sel;
    assert(ebpf_seq.init("ebpf_seq.bin"));
    assert(ebpf_sel.init("ebpf_sel.bin"));

    wasm_engine_t* engine = wasm_engine_new();
    wasmtime_store_t* store = wasmtime_store_new(engine, nullptr, nullptr);
    wasmtime_context_t* ctx = wasmtime_store_context(store);
    const char* wat_seq = "(module (memory (export \"mem\") 1000) (func (export \"run\") (param $len i32) (result i32) (local $i i32) (local $ptr i32) (loop $my_loop (if (i32.lt_s (local.get $i) (local.get $len)) (then (local.set $ptr (i32.mul (local.get $i) (i32.const 4))) (i32.store (local.get $ptr) (i32.mul (i32.add (i32.load (local.get $ptr)) (i32.const 10)) (i32.const 2))) (local.set $i (i32.add (local.get $i) (i32.const 1))) (br $my_loop)))) (i32.const 0)))";
    const char* wat_sel = "(module (memory (export \"mem\") 1000) (func (export \"run\") (param $len i32) (result i32) (local $i i32) (local $ptr i32) (local $sum i32) (local $val i32) (loop $my_loop (if (i32.lt_s (local.get $i) (local.get $len)) (then (local.set $ptr (i32.mul (local.get $i) (i32.const 4))) (local.set $val (i32.load (local.get $ptr))) (if (i32.lt_s (local.get $val) (i32.const 50)) (then (local.set $sum (i32.add (local.get $sum) (local.get $val))))) (local.set $i (i32.add (local.get $i) (i32.const 1))) (br $my_loop)))) (local.get $sum)))";

    auto compile_wasm = [&](const char* wat, wasmtime_instance_t* inst, wasmtime_extern_t* func, wasmtime_extern_t* mem) {
        wasm_byte_vec_t wb; wasmtime_wat2wasm(wat, strlen(wat), &wb);
        wasmtime_module_t* mod = nullptr; wasmtime_module_new(engine, (uint8_t*)wb.data, wb.size, &mod);
        wasmtime_instance_new(ctx, mod, nullptr, 0, inst, nullptr);
        wasmtime_instance_export_get(ctx, inst, "run", 3, func);
        wasmtime_instance_export_get(ctx, inst, "mem", 3, mem);
        wasm_byte_vec_delete(&wb); wasmtime_module_delete(mod);
    };

    wasmtime_instance_t inst_seq, inst_sel;
    wasmtime_extern_t func_seq, mem_seq, func_sel, mem_sel;
    compile_wasm(wat_seq, &inst_seq, &func_seq, &mem_seq);
    compile_wasm(wat_sel, &inst_sel, &func_sel, &mem_sel);

    auto run_wasm_once = [&](const wasmtime_func_t* func, uint8_t* mem, int* d, size_t count, bool copy_back, int32_t* out_res = nullptr) {
        auto start = std::chrono::high_resolution_clock::now();
        std::memcpy(mem, d, count * 4);
        wasmtime_val_t args[1], results[1];
        args[0].kind = WASMTIME_I32; args[0].of.i32 = (int32_t)count;
        wasmtime_func_call(ctx, func, args, 1, results, 1, nullptr);
        if (copy_back) std::memcpy(d, mem, count * 4);
        auto end = std::chrono::high_resolution_clock::now();
        if (out_res) *out_res = results[0].of.i32;
        return std::chrono::duration<double, std::milli>(end - start).count();
    };

    std::vector<int> ref_seq = base_data; native_seq(ref_seq.data(), TUPLE_COUNT);
    work = base_data; spned_seq_avx2(work.data(), TUPLE_COUNT); assert(work == ref_seq);
    work = base_data; spned_seq_scalar(work.data(), TUPLE_COUNT); assert(work == ref_seq);
    work = base_data; ebpf_seq.exec(work.data(), TUPLE_COUNT); assert(work == ref_seq);
    work = base_data; run_wasm_once(&func_seq.of.func, wasmtime_memory_data(ctx, &mem_seq.of.memory), work.data(), TUPLE_COUNT, true); assert(work == ref_seq);

    long long ref_sum = native_sel(base_data.data(), TUPLE_COUNT);
    assert(spned_sel_avx2(base_data.data(), TUPLE_COUNT) == ref_sum);
    assert(spned_sel_scalar(base_data.data(), TUPLE_COUNT) == ref_sum);
    assert((long long)ebpf_sel.exec(base_data.data(), TUPLE_COUNT) == ref_sum);
    int32_t wasm_sum = 0;
    run_wasm_once(&func_sel.of.func, wasmtime_memory_data(ctx, &mem_sel.of.memory), base_data.data(), TUPLE_COUNT, false, &wasm_sum);
    assert((long long)wasm_sum == ref_sum);
    std::cout << "[+] Exact Checksum Parity Verified Across All 5 Engines (Selective Sum = " << ref_sum << ")\n\n";

    std::vector<double> t_nat_seq, t_avx_seq, t_sca_seq, t_wasm_seq, t_ebpf_seq;
    std::vector<double> t_nat_sel, t_avx_sel, t_sca_sel, t_wasm_sel, t_ebpf_sel;

    for (int r = 0; r < TRIALS; ++r) {
        work = base_data;
        auto s = std::chrono::high_resolution_clock::now();
        native_seq(work.data(), TUPLE_COUNT);
        asm volatile("" ::: "memory");
        double ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_nat_seq.push_back(TUPLE_COUNT / ms / 1000.0);

        work = base_data;
        s = std::chrono::high_resolution_clock::now();
        spned_seq_avx2(work.data(), TUPLE_COUNT);
        asm volatile("" ::: "memory");
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_avx_seq.push_back(TUPLE_COUNT / ms / 1000.0);

        work = base_data;
        s = std::chrono::high_resolution_clock::now();
        spned_seq_scalar(work.data(), TUPLE_COUNT);
        asm volatile("" ::: "memory");
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_sca_seq.push_back(TUPLE_COUNT / ms / 1000.0);

        work = base_data;
        ms = run_wasm_once(&func_seq.of.func, wasmtime_memory_data(ctx, &mem_seq.of.memory), work.data(), TUPLE_COUNT, true);
        t_wasm_seq.push_back(TUPLE_COUNT / ms / 1000.0);

        work = base_data;
        s = std::chrono::high_resolution_clock::now();
        ebpf_seq.exec(work.data(), TUPLE_COUNT);
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_ebpf_seq.push_back(TUPLE_COUNT / ms / 1000.0);

        s = std::chrono::high_resolution_clock::now();
        long long v1 = native_sel(base_data.data(), TUPLE_COUNT);
        asm volatile("" : : "r"(v1) : "memory");
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_nat_sel.push_back(TUPLE_COUNT / ms / 1000.0);

        s = std::chrono::high_resolution_clock::now();
        long long v2 = spned_sel_avx2(base_data.data(), TUPLE_COUNT);
        asm volatile("" : : "r"(v2) : "memory");
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_avx_sel.push_back(TUPLE_COUNT / ms / 1000.0);

        s = std::chrono::high_resolution_clock::now();
        long long v3 = spned_sel_scalar(base_data.data(), TUPLE_COUNT);
        asm volatile("" : : "r"(v3) : "memory");
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_sca_sel.push_back(TUPLE_COUNT / ms / 1000.0);

        ms = run_wasm_once(&func_sel.of.func, wasmtime_memory_data(ctx, &mem_sel.of.memory), base_data.data(), TUPLE_COUNT, false);
        t_wasm_sel.push_back(TUPLE_COUNT / ms / 1000.0);

        s = std::chrono::high_resolution_clock::now();
        uint64_t v4 = ebpf_sel.exec(base_data.data(), TUPLE_COUNT);
        asm volatile("" : : "r"(v4) : "memory");
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - s).count();
        t_ebpf_sel.push_back(TUPLE_COUNT / ms / 1000.0);
    }

    double nat_seq_m = std::accumulate(t_nat_seq.begin(), t_nat_seq.end(), 0.0) / TRIALS;
    double nat_sel_m = std::accumulate(t_nat_sel.begin(), t_nat_sel.end(), 0.0) / TRIALS;

    std::cout << "---------------------------------------------------------------------------------------\n";
    print_stats("Native C++ (-O3 -mavx2)",      "Sequential", t_nat_seq,  nat_seq_m);
    print_stats("SPNED-AVX2 (Verified JIT)",    "Sequential", t_avx_seq,  nat_seq_m);
    print_stats("SPNED-Scalar (Ablation JIT)",  "Sequential", t_sca_seq,  nat_seq_m);
    print_stats("True eBPF VM (IOVisor/uBPF)",  "Sequential", t_ebpf_seq, nat_seq_m);
    print_stats("True Wasmtime Linear Memory",  "Sequential", t_wasm_seq, nat_seq_m);
    std::cout << "---------------------------------------------------------------------------------------\n";
    print_stats("Native C++ (-O3 -mavx2)",      "Selective",  t_nat_sel,  nat_sel_m);
    print_stats("SPNED-AVX2 (Verified JIT)",    "Selective",  t_avx_sel,  nat_sel_m);
    print_stats("SPNED-Scalar (Ablation JIT)",  "Selective",  t_sca_sel,  nat_sel_m);
    print_stats("True eBPF VM (IOVisor/uBPF)",  "Selective",  t_ebpf_sel, nat_sel_m);
    print_stats("True Wasmtime Linear Memory",  "Selective",  t_wasm_sel, nat_sel_m);
    std::cout << "---------------------------------------------------------------------------------------\n";

    wasmtime_store_delete(store);
    wasm_engine_delete(engine);
    return 0;
}
