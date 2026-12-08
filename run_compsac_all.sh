#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT_DIR"
mkdir -p results

echo "=================================================================="
echo "SPNED COMPSAC 2027 End-to-End Artifact Evaluation Suite"
echo "=================================================================="
uname -a
lscpu | head -n 20 || true
g++ --version | head -n 1

# 1. Bootstrap Wasmtime C API v14.0.4 if missing
if [ ! -d "wasmtime-c-api/lib" ]; then
    echo "[+] Bootstrapping wasmtime-c-api v14.0.4..."
    curl -fsSL -L \
        https://github.com/bytecodealliance/wasmtime/releases/download/v14.0.4/wasmtime-v14.0.4-x86_64-linux-c-api.tar.xz \
        -o wasmtime-c-api.tar.xz
    mkdir -p wasmtime-c-api
    tar -xf wasmtime-c-api.tar.xz --strip-components=1 -C wasmtime-c-api
    rm -f wasmtime-c-api.tar.xz
fi

# 2. Bootstrap uBPF (+ PREVAIL submodule if available) if missing
if [ ! -d "ubpf" ]; then
    echo "[+] Bootstrapping uBPF..."
    git clone --depth 1 --recursive https://github.com/iovisor/ubpf.git ubpf || true
fi
if [ -d "ubpf" ] && [ -z "$(find ubpf -name 'libubpf.a' 2>/dev/null | head -n 1)" ]; then
    cmake -S ubpf -B ubpf/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DUBPF_ENABLE_TESTS=OFF >/dev/null
    cmake --build ubpf/build -j"$(nproc)" >/dev/null
fi

UBPF_INC="$(dirname "$(find ubpf -name 'ubpf.h' 2>/dev/null | head -n 1 || echo '')")"
UBPF_CFG_INC="$(dirname "$(find ubpf -name 'ubpf_config.h' 2>/dev/null | head -n 1 || echo '')")"
UBPF_LIB="$(find ubpf -name 'libubpf.a' 2>/dev/null | head -n 1 || true)"

# 3. Compile Wasm32 baseline modules (requires clang + wasm-ld / lld)
echo "[+] Compiling WebAssembly SIMD128 & Scalar baselines..."
clang --target=wasm32 -O3 -msimd128    -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o q6_decoders_simd128.wasm vldbj_wasm_q6.c
clang --target=wasm32 -O3 -mno-simd128 -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o decoders_scalar.wasm      vldbj_wasm_decoders.c
clang --target=wasm32 -O3 -msimd128    -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o decoders_simd128.wasm     vldbj_wasm_decoders.c
clang --target=wasm32 -O3 -msimd128    -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o wasm_round23_simd128.wasm vldbj_wasm_round23.c

# 4. Compile eBPF baselines and extract 4 raw program binaries
echo "[+] Compiling eBPF baselines & extracting raw .bin sections..."
clang -O2 -target bpf -c vldbj_ebpf_decoders.c -o vldbj_ebpf_decoders.o
llvm-objcopy -O binary --only-section=spned_bp   vldbj_ebpf_decoders.o ebpf_bp.bin
llvm-objcopy -O binary --only-section=spned_dict vldbj_ebpf_decoders.o ebpf_dict.bin
llvm-objcopy -O binary --only-section=spned_ree  vldbj_ebpf_decoders.o ebpf_ree.bin
llvm-objcopy -O binary --only-section=spned_fsst vldbj_ebpf_decoders.o ebpf_fsst.bin

# 5. Compile all C++17 SPNED compiler tests & benchmarks
CXX_COMMON=(-std=c++17 -O3 -mavx2 -Wall -Wextra -I./include -pthread)
WASM_FLAGS=()
if [ -d "wasmtime-c-api/lib" ]; then
    WASM_FLAGS=(-DHAS_WASMTIME -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime "-Wl,-rpath,$ROOT_DIR/wasmtime-c-api/lib")
fi
UBPF_FLAGS=()
if [ -n "$UBPF_LIB" ] && [ -f "$UBPF_LIB" ] && [ -d "$UBPF_INC" ]; then
    UBPF_FLAGS=(-DHAS_UBPF "-I$UBPF_INC")
    if [ -n "$UBPF_CFG_INC" ] && [ -d "$UBPF_CFG_INC" ]; then
        UBPF_FLAGS+=("-I$UBPF_CFG_INC")
    fi
    UBPF_FLAGS+=("$UBPF_LIB")
fi

echo "[+] Building test & benchmark binaries..."
g++ "${CXX_COMMON[@]}" tests/test_spned_compiler.cpp -o tests/test_spned_compiler_bin
g++ "${CXX_COMMON[@]}" measure_exp2_verifier.cpp     -o measure_exp2_bin
g++ "${CXX_COMMON[@]}" exp_vldbj_decoders.cpp        "${WASM_FLAGS[@]}" "${UBPF_FLAGS[@]}" -o exp_vldbj_decoders_bin
g++ "${CXX_COMMON[@]}" exp_vldbj_e2e_query.cpp       "${WASM_FLAGS[@]}" -o exp_vldbj_e2e_query_bin
g++ "${CXX_COMMON[@]}" exp_vldbj_fusion_cache.cpp    -o exp_vldbj_fusion_cache_bin
g++ "${CXX_COMMON[@]}" exp_vldbj_sensitivity.cpp     "${WASM_FLAGS[@]}" -o exp_vldbj_sensitivity_bin
g++ "${CXX_COMMON[@]}" exp3_vldbj_simd.cpp           "${WASM_FLAGS[@]}" -o exp3_vldbj_simd_bin
g++ "${CXX_COMMON[@]}" exp4_vldbj_simd.cpp           "${WASM_FLAGS[@]}" -o exp4_vldbj_simd_bin
g++ "${CXX_COMMON[@]}" -shared -fPIC libspned_duckdb.cpp "${WASM_FLAGS[@]}" -o libspned_duckdb.so

# 6. Execute complete evaluation and capture log
LOG_OUT="${1:-results/compsac_final_metrics.log}"
mkdir -p "$(dirname "$LOG_OUT")"
{
    echo "=== COMPSAC 2027 Artifact Run ($(date -u +%Y-%m-%dT%H:%M:%SZ)) ==="
    lscpu | grep -E "Model name|CPU\(s\)|NUMA node|L1d|L2|L3" || true
    cat /sys/devices/system/cpu/vulnerabilities/gather_data_sampling 2>/dev/null || true
    echo ""
    ./tests/test_spned_compiler_bin
    echo ""
    ./measure_exp2_bin
    echo ""
    ./exp_vldbj_decoders_bin
    echo ""
    ./exp_vldbj_e2e_query_bin
    echo ""
    ./exp_vldbj_fusion_cache_bin
    echo ""
    ./exp_vldbj_sensitivity_bin
    echo ""
    ./exp3_vldbj_simd_bin
    echo ""
    ./exp4_vldbj_simd_bin
    echo ""
    bash run_prevail_cmp.sh || true
    echo ""
    python3 exp_vldbj_duckdb.py
} 2>&1 | tee "$LOG_OUT"

echo "[+] Complete log saved to $LOG_OUT"
echo "[+] Next: python3 scripts/parse_compsac_log.py $LOG_OUT && make -C paper_compsac"
