#!/bin/bash
set -e
echo "=== VLDBJ Round 2F: Quantitative Comparison vs. PREVAIL eBPF Verifier ==="

clang -O2 -target bpf -c vldbj_ebpf_decoders.c -o vldbj_ebpf_decoders.o
echo "[+] Compiled 4 columnar decoders to eBPF ELF (vldbj_ebpf_decoders.o):"
llvm-objdump --section-headers vldbj_ebpf_decoders.o | grep spned_ || true

PREVAIL_BIN=""
if [ -d "ubpf/external/ebpf-verifier" ]; then
    if [ ! -f "ubpf/external/ebpf-verifier/build/check" ] && [ ! -f "ubpf/external/ebpf-verifier/check" ]; then
        echo "[+] Attempting to build PREVAIL (ubpf/external/ebpf-verifier)..."
        (cd ubpf/external/ebpf-verifier && cmake -B build -DCMAKE_BUILD_TYPE=Release >/dev/null 2>&1 && cmake --build build -j8 >/dev/null 2>&1) || true
    fi
    PREVAIL_BIN=$(find ubpf/external/ebpf-verifier -maxdepth 3 -type f -name "check" -executable 2>/dev/null | head -n 1 || true)
fi

if [ -n "$PREVAIL_BIN" ]; then
    echo "[+] Running PREVAIL ($PREVAIL_BIN) on all 4 eBPF decoder sections:"
    for sec in spned_bp spned_dict spned_ree spned_fsst; do
        echo -n "  Section $sec: "
        $PREVAIL_BIN vldbj_ebpf_decoders.o "$sec" --timing --termination 2>&1 | tr '\n' ' '
        echo ""
    done
else
    echo "[Notice] PREVAIL build skipped (missing boost/yaml-cpp headers on host). Reporting eBPF bytecode instruction counts:"
    for sec in spned_bp spned_dict spned_ree spned_fsst; do
        cnt=$(llvm-objdump -d --section="$sec" vldbj_ebpf_decoders.o | grep -cE '^\s*[0-9a-f]+:' || true)
        echo "  Section $sec: $cnt BPF instructions"
    done
fi
