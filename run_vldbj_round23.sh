#!/bin/bash
set -e

PY_BIN=$(which python3)
export PATH=$(echo $PATH | tr ':' '\n' | grep -v "conda" | paste -sd ':' -)
unset LD_LIBRARY_PATH; unset LIBRARY_PATH

echo "========================================================"
echo " SPNED VLDBJ Round 2 & Round 3 Extended Evaluation Suite"
echo "========================================================"

echo -e "\n>>> [0] Cross-compiling Unified Wasm-SIMD128 Module (wasm_round23_simd128.wasm)..."
clang --target=wasm32 -O3 -msimd128 -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o wasm_round23_simd128.wasm vldbj_wasm_round23.c

echo -e "\n>>> [1] Round 2A & 2B: Cascading Loop Fusion & Concurrent Code-Cache TLB Shootdown..."
g++ -O3 -mavx2 -pthread -std=c++14 exp_vldbj_fusion_cache.cpp -o exp_vldbj_fusion_cache_bin
./exp_vldbj_fusion_cache_bin

echo -e "\n>>> [2] Round 2C, 2D & 2E: Bit-Width, Dictionary Cache-Hierarchy GDS & Selectivity Sweeps..."
g++ -O3 -mavx2 -std=c++14 exp_vldbj_sensitivity.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp_vldbj_sensitivity_bin
./exp_vldbj_sensitivity_bin

echo -e "\n>>> [3] Round 2 Unified Wasm-SIMD128 Exp 3 (Boundary Crossing + Cold-Start + 16KB Breakdown)..."
g++ -O3 -mavx2 -std=c++14 exp3_vldbj_simd.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp3_vldbj_simd_bin
./exp3_vldbj_simd_bin

echo -e "\n>>> [4] Round 2 Unified Wasm-SIMD128 + AnyBlox View Exp 4 (Dual-Socket NUMA Scaling)..."
g++ -O3 -mavx2 -pthread -std=c++14 exp4_vldbj_simd.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp4_vldbj_simd_bin
./exp4_vldbj_simd_bin

echo -e "\n>>> [5] Round 2F: PREVAIL & eBPF Bytecode Comparison..."
./run_prevail_cmp.sh

echo -e "\n>>> [6] Round 3A: DuckDB Real TPC-H SF=2 End-to-End Integration..."
g++ -O3 -mavx2 -shared -fPIC -std=c++14 libspned_duckdb.cpp -o libspned_duckdb.so
$PY_BIN exp_vldbj_duckdb.py || true

echo -e "\n>>> [7] Round 3B: Generating Official Springer Nature sn-jnl Manuscript..."
./paper_vldbj/switch_to_snjnl.sh || true

echo -e "\n========================================================"
echo " ALL ROUND 2 & ROUND 3 EVALUATIONS COMPLETED"
echo "========================================================"
