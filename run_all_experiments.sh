#!/bin/bash
set -e

export PATH=$(echo $PATH | tr ':' '\n' | grep -v "conda" | paste -sd ':' -)
unset LD_LIBRARY_PATH; unset LIBRARY_PATH

echo "========================================================"
echo " SPNED Hardware Profile & Final AE Verification Suite"
echo "========================================================"
echo "[+] System Hardware & Toolchain Summary:"
lscpu | grep -E "Model name|Socket\(s\)|Core\(s\) per socket|CPU\(s\)|NUMA node\(s\)|L1d|L2|L3" || true
free -h | head -n 2 || true
uname -sr
g++ --version | head -n 1

if [ ! -d "wasmtime-c-api" ]; then
    echo ">>> Downloading Wasmtime C API v14.0.4..."
    wget -q https://github.com/bytecodealliance/wasmtime/releases/download/v14.0.4/wasmtime-v14.0.4-x86_64-linux-c-api.tar.xz
    tar xf wasmtime-v14.0.4-x86_64-linux-c-api.tar.xz && mv wasmtime-v14.0.4-x86_64-linux-c-api wasmtime-c-api
    rm wasmtime-v14.0.4-x86_64-linux-c-api.tar.xz
fi

if [ ! -f "$(pwd)/ubpf/lib/libubpf.a" ] && [ ! -f "$(pwd)/ubpf/build/lib/libubpf.a" ]; then
    echo "[+] Bootstrapping IOVisor uBPF virtual machine..."
    git clone https://github.com/iovisor/ubpf.git || true
    cd ubpf
    git submodule update --init --recursive || true
    mkdir -p vm/inc
    echo -e "#ifndef UBPF_CONFIG_H\n#define UBPF_CONFIG_H\n#define UBPF_HAS_JIT 1\n#endif" > vm/inc/ubpf_config.h
    sed -i 's/<ubpf_config.h>/"ubpf_config.h"/g' vm/inc/ubpf.h
    cmake -S . -B build
    make -C build -j8
    cd ..
fi

echo "[+] Compiling zero-dependency bare-metal eBPF bytecodes..."
clang -O2 -target bpf -c ebpf_seq.c -o ebpf_seq.elf
clang -O2 -target bpf -c ebpf_sel.c -o ebpf_sel.elf
llvm-objcopy -O binary -j .text ebpf_seq.elf ebpf_seq.bin
llvm-objcopy -O binary -j .text ebpf_sel.elf ebpf_sel.bin
rm -f ebpf_seq.elf ebpf_sel.elf

REAL_UBPF_LIB=$(find $(pwd)/ubpf -name "libubpf.a" | head -n 1)

echo -e "\n>>> 1. Compiling & Executing Exp 1: Single-Core Throughput & Vectorization Ablation..."
g++ -O3 -mavx2 -std=c++14 measure_exp1_ultimate.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -I./ubpf/vm/inc ${REAL_UBPF_LIB} -o measure_exp1_bin -lm -lpthread -ldl -lrt
./measure_exp1_bin

echo -e "\n>>> 2. Compiling & Executing Exp 2: Region-Summarized Verifier Latency & FRR..."
g++ -O3 -mavx2 -std=c++14 measure_exp2_verifier.cpp -o measure_exp2_bin
./measure_exp2_bin

echo -e "\n>>> 3. Compiling & Executing Exp 3: Boundary Crossing & Batch Amortization..."
g++ -O3 -mavx2 -std=c++14 exp3_real_wasm_ffi.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp3_real_wasm_ffi_bin
./exp3_real_wasm_ffi_bin

echo -e "\n>>> 4. Compiling & Executing Exp 4: Parallel NUMA First-Touch Scalability..."
g++ -O3 -mavx2 -pthread -std=c++14 exp4_numa_scaling.cpp -I./wasmtime-c-api/include -L./wasmtime-c-api/lib -lwasmtime -Wl,-rpath,$(pwd)/wasmtime-c-api/lib -o exp4_numa_scaling_bin
./exp4_numa_scaling_bin

echo -e "\n>>> 5. Executing Authentic Baselines (Linux eBPF Verifier & Wasmtime SFI)..."
chmod +x run_real_baselines.sh
./run_real_baselines.sh

echo -e "\n========================================================"
echo " ALL EXPERIMENTS COMPLETED WITH TRUE HARDWARE METRICS"
echo "========================================================"
