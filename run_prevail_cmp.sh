#!/bin/bash
set -e
echo "=== COMPSAC Quantitative Comparison vs. PREVAIL eBPF Verifier ==="

clang -O2 -target bpf -c vldbj_ebpf_decoders.c -o vldbj_ebpf_decoders.o
echo "[+] Compiled 4 columnar decoders to eBPF ELF (vldbj_ebpf_decoders.o):"
llvm-objdump --section-headers vldbj_ebpf_decoders.o | grep spned_ || true

PREVAIL_BIN=""
if [ -d "ubpf/external/ebpf-verifier" ]; then
    PREVAIL_BIN=$(find ubpf/external/ebpf-verifier -maxdepth 3 -type f \( -name "prevail" -o -name "check" \) -executable 2>/dev/null | head -n 1 || true)
    if [ -z "$PREVAIL_BIN" ]; then
        echo "[+] Building PREVAIL (ubpf/external/ebpf-verifier, prevail_ENABLE_TESTS=OFF)..."
        (cd ubpf/external/ebpf-verifier && cmake -B build -DCMAKE_BUILD_TYPE=Release -Dprevail_ENABLE_TESTS=OFF && cmake --build build --target prevail-cli -j"$(nproc)") || true
        PREVAIL_BIN=$(find ubpf/external/ebpf-verifier -maxdepth 3 -type f \( -name "prevail" -o -name "check" \) -executable 2>/dev/null | head -n 1 || true)
    fi
fi

if [ -n "$PREVAIL_BIN" ]; then
    VER_STR="$("$PREVAIL_BIN" --version 2>/dev/null || echo "prevail")"
    echo "[+] Running live PREVAIL ($VER_STR at $PREVAIL_BIN) on all 4 eBPF decoder sections:"
    for sec in spned_bp spned_dict spned_ree spned_fsst; do
        cnt=$(llvm-objdump -d --section="$sec" vldbj_ebpf_decoders.o | grep -cE '^\s*[0-9a-f]+:' || true)
        echo -n "  Section $sec ($cnt BPF insns): "
        python3 - "$PREVAIL_BIN" "$sec" <<'PY'
import subprocess, sys, time
bin_path, sec = sys.argv[1], sys.argv[2]
t0 = time.perf_counter()
proc = subprocess.run([bin_path, "vldbj_ebpf_decoders.o", "--section", sec, "--termination", "-f"],
                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
ms = (time.perf_counter() - t0) * 1000.0
lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
verdict = next((ln for ln in lines if ln.startswith("PASS:") or ln.startswith("FAIL:")), f"EXIT={proc.returncode}")
diag = next((ln for ln in lines if not ln.startswith("PASS:") and not ln.startswith("FAIL:")), "")
out = f"{verdict} ({ms:.2f} ms)"
if diag:
    out += f" | first_diag: {diag}"
print(out)
PY
    done
else
    echo "[Notice] PREVAIL build unavailable. Reporting eBPF bytecode instruction counts:"
    for sec in spned_bp spned_dict spned_ree spned_fsst; do
        cnt=$(llvm-objdump -d --section="$sec" vldbj_ebpf_decoders.o | grep -cE '^\s*[0-9a-f]+:' || true)
        echo "  Section $sec: $cnt BPF instructions"
    done
fi
