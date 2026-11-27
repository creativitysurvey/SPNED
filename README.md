# SPNED: Statically Verified Native Execution for Zero-Copy Data Decoders

This repository contains the experimental evaluation artifact and manuscript sources for **SPNED (Static-Proof Native Execution of Decoders)**. It benchmarks single-core decoding throughput, compile-time static verification latency and false rejection rates, host-decoder boundary transition costs, and multi-core NUMA memory bandwidth scalability across native C++, SPNED verified JIT, IOVisor uBPF, and Wasmtime WebAssembly sandboxes.

## 1. Evaluated Execution Paradigms

1. **Native C++ (`-O3 -mavx2`)**: Monolithic baseline statically compiled into the host address space without runtime bounds checks.
2. **SPNED (`SPNED-AVX2` & `SPNED-Scalar`)**: Parses decoder ASTs/CFGs, proves spatial memory bounds and bounded termination via 128-bit saturating interval abstract interpretation with region-based loop summaries, and emits naked `x86-64` machine code into `W^X` (`PROT_READ | PROT_EXEC`) pages within the host address space.
3. **eBPF (`IOVisor/uBPF`)**: Zero-dependency bare-metal eBPF `.text` opcodes executed via the user-space uBPF JIT compiler.
4. **WebAssembly (`Wasmtime v14.0.4 C API`)**: Software Fault Isolation (SFI) execution over disjoint linear memory with explicit host-sandbox buffer transfers and FFI transitions.

## 2. Repository Structure

* `measure_exp1_ultimate.cpp` - Single-core decoding throughput and AVX2 vs. scalar ablation (`10M` 32-bit tuples, sequential and `10%` selective scans, 5 trials with exact checksum parity).
* `measure_exp2_verifier.cpp` - Region-summarized 128-bit saturating interval verifier precision (`FAR`, `FRR`) across 6 columnar encoding families (`60,000` runs) and `O(|V| + |E|)` scaling up to `|V|=1000, |E|=1300`.
* `exp3_real_wasm_ffi.cpp` - Boundary-crossing invocation latency and per-tuple batch amortization from `0 B` (`0` tuples) to `256 KB` (`65,536` tuples).
* `exp4_numa_scaling.cpp` - Parallel NUMA first-touch multi-core bandwidth scalability from `1` to `64` pinned threads (`100M` tuples = `400 MB` array / `800 MB` DRAM read-write traffic per pass).
* `ebpf_seq.c`, `ebpf_sel.c`, `ebpf_payload.c` - Zero-dependency C sources cross-compiled to raw eBPF `.text` opcodes.
* `true_ast_jit.cpp`, `spned_dynamic_jit.cpp`, `fsst_decode.dsl` - Standalone AST interval verification and `W^X` native emission demonstrations.
* `run_all_experiments.sh`, `run_real_baselines.sh` - Autonomous, environment-sanitized reproduction scripts.
* `results/ae_final_metrics.log` - Reference hardware log captured on a dual-socket 80-thread Intel Xeon Silver 4316 NUMA server (`503 GiB` DDR4, Linux 5.15, GCC 11.4).
* `paper/` - IEEE two-column LaTeX manuscript (`main.tex`, `references.bib`, `Makefile`, `main.pdf`).

## 3. Reproducing Hardware Benchmarks

Requirements on `x86_64` Linux: `g++` (C++14 with AVX2), `clang`, `llvm-objcopy`, `cmake`, `make`, `git`, and `wget`.

    git clone https://github.com/creativitysurvey/SPNED.git
    cd SPNED
    chmod +x run_all_experiments.sh run_real_baselines.sh
    ./run_all_experiments.sh

The entry script sanitizes conflicting `PATH` entries (such as Conda toolchains), fetches `wasmtime-c-api` v14.0.4 and builds `iovisor/ubpf` if not yet present, cross-compiles the raw eBPF payloads, and runs all five benchmark stages sequentially.

## 4. Reference Hardware Summary (Dual Xeon Silver 4316, 80 Threads)

* **Exp 1 (Single-Core Throughput)**: `SPNED-AVX2` reaches `2905.2 +/- 7.5 MT/s` (`99.3%` of Native C++) on sequential scans and `3067.5 +/- 28.7 MT/s` (`106.3%` of Native C++) on `10%` selective scans, outperforming `uBPF` (`1098.8` / `662.5 MT/s`) and `Wasmtime` (`501.5` / `536.1 MT/s`).
* **Exp 2 (Static Verifier)**: `0.00%` false acceptance rate (`FAR`) across all 6 encoding families, `0.00% - 1.39%` false rejection rate (`FRR`), and `0.18 us` (`|V|+|E|=22`) to `20.06 us` (`|V|+|E|=2300`) verification latency.
* **Exp 3 (Boundary Crossing)**: Single-tuple invocation takes `4.79 ns` in SPNED versus `87.92 ns` in Wasmtime (`18.4x` lower); at `4,096` tuples (`16 KB`), amortized per-tuple cost reaches `0.091 ns` versus `1.475 ns` (`16.2x` lower).
* **Exp 4 (NUMA Multi-Core Scaling)**: With parallel first-touch allocation across both sockets (`32` threads), `SPNED-AVX2` reaches `13463.6 MT/s` (`53.85 GB/s` logical ingestion / `107.71 GB/s` DRAM read-write bandwidth), compared with `4130.1 MT/s` (`16.52 GB/s`) for multi-instance `Wasmtime`.
