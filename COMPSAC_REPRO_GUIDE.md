# SPNED — IEEE COMPSAC 2027 Reproducibility & Submission Guide

## 1. Bare-Metal Server End-to-End Refresh (Dual-Socket Xeon Silver 4316)

When executing on the bare-metal target server with internet access (`curl` + `git`), `clang` + `lld` (`wasm-ld`), `llvm-objcopy`, `g++`, and Python `duckdb` + `pyarrow` installed, run the complete build, baseline compilation (Wasmtime + uBPF + PREVAIL), benchmark suite, log parser, and LaTeX build in one flow:

```bash
./run_compsac_all.sh
python3 scripts/parse_compsac_log.py results/compsac_final_metrics.log
make -C paper_compsac clean && make -C paper_compsac
```

### What `run_compsac_all.sh` Executes
(`run_compsac_all.sh [log_path]` writes to `results/compsac_final_metrics.log` by default; `scripts/parse_compsac_log.py [log_path] [out_tex]` accepts optional custom input/output paths.)
1. Bootstraps `wasmtime-c-api` v14.0.4 and builds `ubpf` (+ PREVAIL verifier if available) if missing.
2. Compiles WebAssembly baselines (`q6_decoders_simd128.wasm` from `vldbj_wasm_q6.c`, `decoders_scalar.wasm`, `decoders_simd128.wasm`, `wasm_round23_simd128.wasm`) via `clang --target=wasm32`.
3. Compiles eBPF baselines (`vldbj_ebpf_decoders.c`) and extracts raw binary sections (`ebpf_bp.bin`, `ebpf_dict.bin`, `ebpf_ree.bin`, `ebpf_fsst.bin`).
4. Builds all C++17 SPNED compiler binaries (`tests/test_spned_compiler_bin`, `measure_exp2_bin`, `exp_vldbj_decoders_bin`, `exp_vldbj_e2e_query_bin`, `exp_vldbj_fusion_cache_bin`, `exp_vldbj_sensitivity_bin`, `exp3_vldbj_simd_bin`, `exp4_vldbj_simd_bin`, and `libspned_duckdb.so`).
5. Runs all compiler tests, non-vacuous 50% fault-injection audits, C++ microbenchmarks, eBPF PREVAIL checks, and DuckDB TPC-H SF=2 integration (`exp_vldbj_duckdb.py`, including Uncompressed / Snappy / ZSTD Parquet codecs and footprint ratios), capturing `results/compsac_final_metrics.log`.

---

## 2. Full-Stack KVM Artifact Verification vs. Bare-Metal Xeon Silver 4316 Data

To uphold strict empirical integrity while validating the complete Wasmtime/uBPF/DuckDB stack on the 2-vCPU KVM environment:
- **Verified Directly End-to-End on KVM (`results/vm_full_e2e.log`, `-DHAS_WASMTIME -DHAS_UBPF`)**:
  - Full-stack end-to-end execution of all 12 `.dsl` kernels (`dsl/*.dsl`), 4 Wasmtime `.wasm` modules (`q6_decoders_simd128.wasm`, etc.), 4 uBPF `.bin` programs (`ebpf_{bp,dict,ree,fsst}.bin`), `libspned_duckdb.so`, `tests/test_spned_compiler_bin` (`12/12` decoders bit-exact at `N=10003`, `16/16` red-team cases `A1`–`A16` + fusion-safety regression, 8-thread 64-shard SHA-256 cache sharing, 5 parser hardening checks, `[3b]` negative-bound canary `n=-1, 0` across all 8 kernel types, and 10,000-program differential soundness fuzzer with 15,942 concrete executions and 0 OOB escapes), and all micro/macro benchmarks captured directly in `results/vm_full_e2e.log`.
  - Subsequent TCB hardening on the current `3,676`-LoC header snapshot (`include/spned/*.hpp`; `1,728` LoC verification core) additionally passed `-std=c++17 -O3 -mavx2 -Wall -Wextra -Werror` compilation across all test/benchmark translation units (plus full execution of `exp_vldbj_fusion_cache`), `ASan+UBSan` (`ASAN_OPTIONS=detect_leaks=1`) execution of `tests/test_spned_compiler_bin` with new regression checks (dead-branch two's-complement overflow bypass, wrap-around `EQ` & non-finite RHS `LT` dead-branch bypasses, inverted literal/dynamic `precond` range rejection, `store8` non-`u8` buffer rejection, ABI scratch-register clobber refusal, empty hex literal rejection, `u8`-output element-width mismatch refusal, unsupported AST op refusal, `u32 & 255` AVX2+Scalar parity, sub-256 `u8` dictionary mask15 emission & ASan safety across SWG/HWG/Scalar, and verifier-to-codegen semantic-equivalence rejections for non-unit load index, non-`[0, n)` literal bounds, fake 2-load bitpack spoofing, and fake dict inner load / outer `*2` op), and `measure_exp2_bin` (`0 / 30,000` FAR, `FRR = 0.00%..1.56%`).
  - Non-vacuous 60,000-trial verifier soundness audit (`measure_exp2_bin`: `50%` valid / `50%` fault-injected across 6 encodings, `0 / 30,000` False Acceptances, `FRR = 0.00%..1.56%`, `1.94–11.82 us`) reported cleanly in Table XI (`tab:verifier`).
  - Live industrial **PREVAIL `v0.2.6`** (`--termination -f`) verification across all four eBPF ELF sections (`7.45–13.73 ms/kernel`, all four rejected with `Invalid type` on user-space multi-buffer host pointers).
  - Live Wasmtime v14.0.4 (SIMD128 + Scalar) + 4-decoder uBPF JIT (`FOR+BP`, `Dict-SWG`, chunked bit-exact `REE`, `FSST`) + Native-O3 `_mm256_i32gather_epi32` HWGather baseline (`534.4` vs. `569.8 MT/s`), dedicated 3-function Q6 cold-start (`86.08 us` full parse+verify+codegen vs. `2,811.8 us` `q6_decoders_simd128.wasm`), virtualized GDS L1 micro-calibration (`CpuFeatures::detect` `slow_hw_gather`), cascading loop fusion (`1,683.4 MT/s`: `2.27x` over 40 MB unfused, `1.62x` over 16 KB L1 morsel), and all 14 DuckDB v2.0.1 SF=2 Sorted/Unsorted Uncompressed/Snappy/ZSTD Parquet runs (`exp_vldbj_duckdb.py`, checksum `2460935814185`).
- **Preserved Faithfully from Verified Xeon Silver 4316 Logs (`results/vldbj_*.log`, `results/ae_final_metrics.log`)**:
  - Tables V–IX, XII and Figures 2–8 retain verbatim dual-socket Xeon Silver 4316 hardware measurements without overwriting `paper_compsac/metrics.tex` with VM throughput numbers. `scripts/parse_compsac_log.py` automatically refreshes all `paper_compsac/metrics.tex` macros from `results/compsac_final_metrics.log` once re-run on the server.

---

## 3. IEEE COMPSAC 2027 Submission Checklist
- [x] **Format**: `\documentclass[conference]{IEEEtran}`, US Letter (`612 x 792 pts`).
- [x] **Page Limit**: Exactly **10 pages** including references (`pdfinfo paper_compsac/main.pdf`).
- [x] **Double-Blind Compliance**: Anonymous author block, empty `pdfauthor`/`pdftitle` PDF metadata, zero repository URLs or legacy venue mentions in `paper_compsac/`.
- [x] **IEEE AI Disclosure**: Included in `Acknowledgment & AI Use Disclosure` before References.
- [ ] **Camera-Ready Only (Post-Acceptance)**: Restore real author names/affiliations/emails, uncomment or re-add artifact repository URL if desired, re-run `parse_compsac_log.py` after bare-metal Xeon re-run (`./run_compsac_all.sh`), and re-verify balanced Page 10 layout.
