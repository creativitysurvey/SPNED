#!/bin/bash
set -e

export PATH=$(echo $PATH | tr ':' '\n' | grep -v "conda" | paste -sd ':' -)
unset LD_LIBRARY_PATH; unset LIBRARY_PATH

echo "========================================================"
echo " SPNED VLDB Journal Extended Evaluation Suite"
echo "========================================================"
lscpu | grep -E "Model name|Socket\(s\)|Core\(s\) per socket|CPU\(s\)|NUMA node\(s\)|L1d|L2|L3" || true
uname -sr
g++ --version | head -n 1

echo -e "\n>>> [0] Cross-compiling Wasm-Scalar and Wasm-SIMD128 Decoder Modules..."
clang --target=wasm32 -O3 -mno-simd128 -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o decoders_scalar.wasm vldbj_wasm_decoders.c
clang --target=wasm32 -O3 -msimd128    -nostdlib -Wl,--no-entry -Wl,--export-all -Wl,--initial-memory=134217728 -o decoders_simd128.wasm vldbj_wasm_decoders.c

echo -e "\n>>> [1] Compiling & Executing Real Columnar Decoders + Red-Team Suite..."
g++ -O3 -mavx2 -std=c++14 exp_vldbj_decoders.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp_vldbj_decoders_bin
./exp_vldbj_decoders_bin

echo -e "\n>>> [2] Compiling & Executing End-to-End Multi-Column Query (TPC-H Q6) + Cold-Start JIT..."
g++ -O3 -mavx2 -std=c++14 exp_vldbj_e2e_query.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp_vldbj_e2e_query_bin
./exp_vldbj_e2e_query_bin

echo -e "\n>>> [3] Compiling & Executing Upgraded Exp 3 (Global Warmup + 16KB Morsel Breakdown)..."
g++ -O3 -mavx2 -std=c++14 exp3_real_wasm_ffi.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp3_real_wasm_ffi_bin
./exp3_real_wasm_ffi_bin

echo -e "\n>>> [4] Compiling & Executing Upgraded Exp 4 (STREAM + Native + 20/40/64-Core NUMA)..."
g++ -O3 -mavx2 -pthread -std=c++14 exp4_numa_scaling.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp4_numa_scaling_bin
./exp4_numa_scaling_bin

echo -e "\n>>> [5] Optional Hardware Micro-Architectural Profiling (perf stat)..."
if command -v perf >/dev/null 2>&1; then
    perf stat -e cycles,instructions,branches,branch-misses,L1-dcache-load-misses,LLC-load-misses ./exp_vldbj_decoders_bin 2>&1 | tail -n 25 || echo "[Notice] perf counters restricted by kernel.perf_event_paranoid."
else
    echo "[Notice] perf not installed on host."
fi

echo -e "\n========================================================"
echo " VLDBJ EXTENDED BENCHMARK SUITE COMPLETE"
echo "========================================================"
