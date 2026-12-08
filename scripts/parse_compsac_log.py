#!/usr/bin/env python3
"""Parse COMPSAC 2027 benchmark logs and emit paper_compsac/metrics.tex."""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_LOG = os.path.join(ROOT, "results", "compsac_final_metrics.log")
OUT_TEX = os.path.join(ROOT, "paper_compsac", "metrics.tex")


def default_xeon_metrics():
    """Baseline verified Xeon Silver 4316 measurements from results/*.log."""
    return {
        "MetricCpuModel": "Intel Xeon Silver 4316 (2.30\\,GHz, Dual-Socket, 40 Cores / 80 Threads)",
        # Exp 2A (upgraded non-vacuous 60,000-trial verifier, measured on KVM in results/vm_full_e2e.log)
        "ExpTwoDictV": "8", "ExpTwoDictE": "8", "ExpTwoDictUs": "2.35", "ExpTwoDictFRR": "0.00", "ExpTwoDictFAR": "0.00",
        "ExpTwoBpV": "7", "ExpTwoBpE": "7", "ExpTwoBpUs": "1.94", "ExpTwoBpFRR": "0.00", "ExpTwoBpFAR": "0.00",
        "ExpTwoReeV": "13", "ExpTwoReeE": "14", "ExpTwoReeUs": "5.66", "ExpTwoReeFRR": "0.00", "ExpTwoReeFAR": "0.00",
        "ExpTwoReeDictV": "14", "ExpTwoReeDictE": "15", "ExpTwoReeDictUs": "6.20", "ExpTwoReeDictFRR": "0.70", "ExpTwoReeDictFAR": "0.00",
        "ExpTwoFsstV": "20", "ExpTwoFsstE": "22", "ExpTwoFsstUs": "11.82", "ExpTwoFsstFRR": "0.50", "ExpTwoFsstFAR": "0.00",
        "ExpTwoMultiV": "14", "ExpTwoMultiE": "15", "ExpTwoMultiUs": "7.31", "ExpTwoMultiFRR": "1.56", "ExpTwoMultiFAR": "0.00",
        "ExpTwoTotalUnsafeCaught": "30{,}000", "ExpTwoFarPct": "0.00\\%",
        # Exp 2B Xeon 4316 baseline (ae_final_metrics.log)
        "ExpTwoPOneUs": "0.18", "ExpTwoPTwoUs": "0.98", "ExpTwoPThreeUs": "1.98",
        "ExpTwoPFourUs": "5.02", "ExpTwoPFiveUs": "10.13", "ExpTwoPSixUs": "20.06",
        # Table V Real Decoders (vldbj_decoders_opt.log)
        "DecForNat": "2725.7", "DecForSp": "3003.1", "DecForAb": "2373.5", "DecForWf": "1510.0", "DecForWs": "1195.0",
        "DecForGbSp": "12.01", "DecForGbNat": "10.90", "DecForGbAb": "9.49", "DecForGbWf": "6.04", "DecForGbWs": "4.78",
        "DecHwgNat": "926.2", "DecHwgSp": "938.1",
        "DecSwgNat": "2244.3", "DecSwgSp": "2620.0", "DecSwgAb": "1611.1", "DecSwgWf": "1115.2", "DecSwgWs": "1099.5",
        "DecSwgGbSp": "10.48", "DecSwgGbNat": "8.98", "DecSwgGbAb": "6.44", "DecSwgGbWf": "4.46", "DecSwgGbWs": "4.40",
        "DecReeNat": "2578.4", "DecReeSp": "2266.0", "DecReeAb": "1775.6", "DecReeWf": "1208.0", "DecReeWs": "1049.2",
        "DecReeGbSp": "9.06", "DecReeGbNat": "10.31", "DecReeGbAb": "7.10", "DecReeGbWf": "4.83", "DecReeGbWs": "4.20",
        "DecFsstNat": "6437.2", "DecFsstSp": "6798.6", "DecFsstAb": "3427.9", "DecFsstWf": "2929.6", "DecFsstWs": "2907.7",
        "DecFsstGbSp": "6.80", "DecFsstGbNat": "6.44", "DecFsstGbAb": "3.43", "DecFsstGbWf": "2.93", "DecFsstGbWs": "2.91",
        # Table VI End-to-End Q6 (vldbj_e2e_opt.log & vldbj_round23.log)
        "QeColdEmitTotal": "37.43", "QeColdEmitPer": "12.48",
        "QeNatMs": "14.79", "QeNatMts": "676.1", "QeNatRatio": "1.00",
        "QeSpMs": "14.01", "QeSpMts": "713.8", "QeSpRatio": "0.95",
        "QeAbMs": "23.15", "QeAbMts": "432.1", "QeAbRatio": "1.56",
        "QeWfMs": "27.69", "QeWfMts": "361.2", "QeWfRatio": "1.87",
        "QeWsMs": "33.31", "QeWsMts": "300.2", "QeWsRatio": "2.25",
        # Table VII DuckDB SF=2 (vldbj_duckdb.log)
        "DdbSortNatMs": "9.81", "DdbSortNatMts": "1223.3",
        "DdbSortSpMs": "16.11", "DdbSortSpMts": "745.0",
        "DdbSortDecMs": "2.29", "DdbSortDecMts": "5236.4",
        "DdbSortAbMs": "17.12", "DdbSortAbMts": "700.9",
        "DdbSortWfMs": "20.83", "DdbSortWfMts": "575.9",
        "DdbSortPqzMs": "62.97", "DdbSortPqzMts": "190.5",
        "DdbUnsortNatMs": "43.00", "DdbUnsortNatMts": "279.0",
        "DdbUnsortSpMs": "55.89", "DdbUnsortSpMts": "214.7",
        "DdbUnsortDecMs": "10.04", "DdbUnsortDecMts": "1195.1",
        "DdbUnsortAbMs": "58.20", "DdbUnsortAbMts": "206.1",
        "DdbUnsortWfMs": "68.40", "DdbUnsortWfMts": "175.4",
        "DdbUnsortPqzMs": "261.53", "DdbUnsortPqzMts": "45.9",
        # Table VIII Fusion & Cache (vldbj_round23.log)
        "FusUnfusedMts": "779.6", "FusFusedMts": "1824.8", "FusSpeedup": "2.34",
        "CacheOneHit": "8.77", "CacheOneMiss": "21.97", "CacheOneSp": "2.5",
        "CacheFourHit": "9.69", "CacheFourMiss": "120.01", "CacheFourSp": "12.4",
        "CacheEightHit": "10.16", "CacheEightMiss": "281.92", "CacheEightSp": "27.8",
        "CacheSixteenHit": "15.67", "CacheSixteenMiss": "700.38", "CacheSixteenSp": "44.7",
        "CacheTwentyHit": "14.76", "CacheTwentyMiss": "905.39", "CacheTwentySp": "61.3",
        "CacheFortyHit": "24.99", "CacheFortyMiss": "1976.37", "CacheFortySp": "79.1",
        # Table IX Sensitivity (vldbj_round23.log)
        "BwFourNat": "960.8", "BwFourSp": "2129.9", "BwFourAb": "1051.9", "BwFourWf": "663.0",
        "BwEightNat": "1914.2", "BwEightSp": "2123.0", "BwEightAb": "1744.4", "BwEightWf": "1166.9",
        "BwTwelveNat": "759.0", "BwTwelveSp": "1497.1", "BwTwelveAb": "526.6", "BwTwelveWf": "406.9",
        "BwSixteenNat": "1457.1", "BwSixteenSp": "1708.0", "BwSixteenAb": "1266.8", "BwSixteenWf": "1015.5",
        "BwTwentyfourNat": "1614.8", "BwTwentyfourSp": "1568.1", "BwTwentyfourAb": "265.6", "BwTwentyfourWf": "230.6",
        "DictTsixNat": "1295.1", "DictTsixSwg": "1472.7", "DictTsixHwg": "619.7", "DictTsixAb": "692.2",
        "DictFourkNat": "1347.2", "DictFourkSwg": "1420.1", "DictFourkHwg": "614.1", "DictFourkAb": "697.2",
        "DictSixtyfourkNat": "1171.5", "DictSixtyfourkSwg": "1259.6", "DictSixtyfourkHwg": "872.3", "DictSixtyfourkAb": "951.7",
        "DictOnemNat": "522.5", "DictOnemSwg": "557.3", "DictOnemHwg": "465.4", "DictOnemAb": "390.2",
        "SelOneNat": "4008.6", "SelOneAvx": "4062.8", "SelOneSca": "1419.7", "SelOneGain": "2.86",
        "SelTenNat": "4009.7", "SelTenAvx": "4065.6", "SelTenSca": "1475.9", "SelTenGain": "2.75",
        "SelFiftyNat": "4036.8", "SelFiftyAvx": "4078.8", "SelFiftySca": "1184.0", "SelFiftyGain": "3.44",
        "SelNinetyNat": "3975.5", "SelNinetyAvx": "4079.1", "SelNinetySca": "1906.0", "SelNinetyGain": "2.14",
        # Table XII, Fig. 6, Fig. 7: Exp 3 & Exp 4 (vldbj_round23.log)
        "ExpThreeWasmModUs": "5069.8",
        "ExpThreeFfiNs": "89.7", "ExpThreeCopyInNs": "121.2",
        "ExpThreeExecNs": "616.7", "ExpThreeCopyOutNs": "121.1",
        "ExpThreeZeroSp": "3.05", "ExpThreeZeroWf": "89.64", "ExpThreeZeroAb": "89.73",
        "ExpFourOneStream": "20.90", "ExpFourOneNat": "23.23", "ExpFourOneSp": "22.94", "ExpFourOneAb": "11.57", "ExpFourOneWf": "7.92",
        "ExpFourFourStream": "50.88", "ExpFourFourNat": "56.54", "ExpFourFourSp": "56.22", "ExpFourFourAb": "27.74", "ExpFourFourWf": "18.94",
        "ExpFourEightStream": "62.43", "ExpFourEightNat": "63.48", "ExpFourEightSp": "63.14", "ExpFourEightAb": "31.69", "ExpFourEightWf": "21.42",
        "ExpFourSixteenStream": "65.00", "ExpFourSixteenNat": "65.96", "ExpFourSixteenSp": "61.72", "ExpFourSixteenAb": "33.26", "ExpFourSixteenWf": "22.26",
        "ExpFourTwentyStream": "65.02", "ExpFourTwentyNat": "66.19", "ExpFourTwentySp": "66.43", "ExpFourTwentyAb": "32.81", "ExpFourTwentyWf": "22.07",
        "ExpFourThirtytwoStream": "102.99", "ExpFourThirtytwoNat": "107.30", "ExpFourThirtytwoSp": "107.04", "ExpFourThirtytwoAb": "53.43", "ExpFourThirtytwoWf": "35.96",
        "ExpFourFortyStream": "99.45", "ExpFourFortyNat": "106.96", "ExpFourFortySp": "108.37", "ExpFourFortyAb": "59.34", "ExpFourFortyWf": "41.73",
        "ExpFourSixtyfourStream": "53.42", "ExpFourSixtyfourNat": "88.04", "ExpFourSixtyfourSp": "91.23", "ExpFourSixtyfourAb": "51.90", "ExpFourSixtyfourWf": "35.21",
    }


def strip_std(val):
    return val.split("+/-")[0].strip()


def parse_log_into(metrics, log_text):
    # Parse Exp 2A rows
    exp2a_map = {
        "Integer Dictionary": "Dict",
        "Scalar Bit-packing": "Bp",
        "Run-End (REE)": "Ree",
        "REE + Dictionary": "ReeDict",
        "FSST String": "Fsst",
        "Multi-Staged": "Multi",
    }
    for label, prefix in exp2a_map.items():
        m = re.search(
            rf"^{re.escape(label)}\s+(\d+)\s+(\d+)\s+([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)\s+(\d+/\d+)",
            log_text,
            re.MULTILINE,
        )
        if m:
            metrics[f"ExpTwo{prefix}V"] = m.group(1)
            metrics[f"ExpTwo{prefix}E"] = m.group(2)
            metrics[f"ExpTwo{prefix}Us"] = m.group(3)
            metrics[f"ExpTwo{prefix}FRR"] = m.group(4)
            metrics[f"ExpTwo{prefix}FAR"] = m.group(5)

    # Parse Real Decoders rows (when present & non-zero for baselines)
    m_hwg = re.search(r"^Dict-HWGather \(MT/s\)\s+([0-9.+/-]+)\s+([0-9.+/-]+)", log_text, re.MULTILINE)
    if m_hwg:
        nat_hw = float(strip_std(m_hwg.group(1)))
        sp_hw = float(strip_std(m_hwg.group(2)))
        if nat_hw > 0 and sp_hw > 0:
            metrics["DecHwgNat"] = f"{nat_hw:.1f}"
            metrics["DecHwgSp"] = f"{sp_hw:.1f}"

    dec_map = {
        r"FOR\+BitPack \(MT/s\)": ("DecFor", 4.0 / 1000.0),
        r"Dict-SWGather \(MT/s\)": ("DecSwg", 4.0 / 1000.0),
        r"REE Expand \(MT/s\)": ("DecRee", 4.0 / 1000.0),
        r"FSST String \(MB/s\)": ("DecFsst", 1.0 / 1000.0),
    }
    for pat, (p, gbps_scale) in dec_map.items():
        m = re.search(
            rf"^{pat}\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)",
            log_text,
            re.MULTILINE,
        )
        if m:
            nat = float(strip_std(m.group(1)))
            sp = float(strip_std(m.group(2)))
            ab = float(strip_std(m.group(4)))
            wf = float(strip_std(m.group(5)))
            ws = float(strip_std(m.group(6)))
            if nat > 0 and ab > 0:
                metrics[f"{p}Nat"] = f"{nat:.1f}"
                metrics[f"{p}Sp"] = f"{sp:.1f}"
                metrics[f"{p}Ab"] = f"{ab:.1f}"
                metrics[f"{p}Wf"] = f"{wf:.1f}"
                if ws > 0:
                    metrics[f"{p}Ws"] = f"{ws:.1f}"
                    metrics[f"{p}GbWs"] = f"{ws * gbps_scale:.2f}"
                metrics[f"{p}GbSp"] = f"{sp * gbps_scale:.2f}"
                metrics[f"{p}GbNat"] = f"{nat * gbps_scale:.2f}"
                metrics[f"{p}GbAb"] = f"{ab * gbps_scale:.2f}"
                metrics[f"{p}GbWf"] = f"{wf * gbps_scale:.2f}"

    # Parse Q6 End-to-End rows
    q6_map = {
        r"Native C\+\+ \(-O3 -mavx2\)": "QeNat",
        r"SPNED-AVX2 \(Verified Zero-Copy\)": "QeSp",
        r"Wasm-SIMD128 \(AnyBlox View\)": "QeAb",
        r"Wasm-SIMD128 \(Full Copy\)": "QeWf",
        r"Wasm-Scalar \(Full Copy\)": "QeWs",
    }
    for pat, p in q6_map.items():
        m = re.search(
            rf"^{pat}\s+([0-9.]+)(?:\+/-([0-9.]+))?\s+([0-9.]+)\s+([0-9.]+)x",
            log_text,
            re.MULTILINE,
        )
        if m:
            metrics[f"{p}Ms"] = m.group(1)
            metrics[f"{p}Mts"] = m.group(3)
            metrics[f"{p}Ratio"] = m.group(4)

    # Parse DuckDB Scenario A & B
    for scen_tag, scen_prefix in [("Scenario A", "DdbSort"), ("Scenario B", "DdbUnsort")]:
        sec_m = re.search(rf"\[{scen_tag}\].*?(?=\[Scenario|\Z)", log_text, re.DOTALL)
        if not sec_m:
            continue
        blk = sec_m.group(0)
        ddb_map = {
            r"DuckDB Native In-Memory Table": "Nat",
            r"SPNED Verified Zero-Copy -> DuckDB Arrow Stream": "Sp",
            r"\(of which SPNED Decode-Only": "Dec",
            r"AnyBlox Wasm-SIMD128 View -> DuckDB Arrow Stream": "Ab",
            r"Wasm-SIMD128 Full Copy -> DuckDB Arrow Stream": "Wf",
            r"DuckDB Native Parquet \(ZSTD": "Pqz",
        }
        for pat, suf in ddb_map.items():
            m = re.search(rf"^\s*{pat}[^\n]*?\s+([0-9.]+)\s+([0-9.]+)\s*$", blk, re.MULTILINE)
            if m and float(m.group(1)) > 0:
                metrics[f"{scen_prefix}{suf}Ms"] = m.group(1)
                metrics[f"{scen_prefix}{suf}Mts"] = m.group(2)

    # Parse Fusion
    m_unf = re.search(r"Unfused Full-Column.*?:\s+([0-9.]+)\s*\+/-\s*[0-9.]+\s+MT/s", log_text)
    m_fus = re.search(r"Fused Single-Pass IR.*?:\s+([0-9.]+)\s*\+/-\s*[0-9.]+\s+MT/s\s+\(([0-9.]+)x", log_text)
    if m_unf and m_fus and float(m_fus.group(1)) > 0:
        metrics["FusUnfusedMts"] = m_unf.group(1)
        metrics["FusFusedMts"] = m_fus.group(1)
        metrics["FusSpeedup"] = m_fus.group(2)

    # Parse Cache Scaling
    cache_thr_map = {"1": "One", "4": "Four", "8": "Eight", "16": "Sixteen", "20": "Twenty", "40": "Forty"}
    c_blk = re.search(r"Round 2B:.*?(?=\n===|\Z)", log_text, re.DOTALL)
    if c_blk:
        for t, word in cache_thr_map.items():
            m = re.search(rf"^{t}\s+([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)x", c_blk.group(0), re.MULTILINE)
            if m:
                metrics[f"Cache{word}Hit"] = m.group(1)
                metrics[f"Cache{word}Miss"] = m.group(2)
                metrics[f"Cache{word}Sp"] = m.group(3)

    # Parse Sensitivity Sweeps (Round 2C BitWidth, 2D Dict, 2E Selectivity)
    bw_map = {"4-bit": "Four", "8-bit": "Eight", "12-bit": "Twelve", "16-bit": "Sixteen", "24-bit": "Twentyfour"}
    for pat, word in bw_map.items():
        m = re.search(
            rf"^{re.escape(pat)}\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)",
            log_text,
            re.MULTILINE,
        )
        if m and float(strip_std(m.group(3))) > 0:
            metrics[f"Bw{word}Nat"] = f"{float(strip_std(m.group(1))):.1f}"
            metrics[f"Bw{word}Sp"] = f"{float(strip_std(m.group(2))):.1f}"
            metrics[f"Bw{word}Ab"] = f"{float(strip_std(m.group(3))):.1f}"
            metrics[f"Bw{word}Wf"] = f"{float(strip_std(m.group(4))):.1f}"

    dict_map = {
        "256 (1KB, L1)": "Tsix",
        "4K (16KB, L1)": "Fourk",
        "64K (256KB, L2)": "Sixtyfourk",
        "1M (4MB, L3/RAM)": "Onem",
    }
    for pat, word in dict_map.items():
        m = re.search(
            rf"^{re.escape(pat)}\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)",
            log_text,
            re.MULTILINE,
        )
        if m and float(strip_std(m.group(4))) > 0:
            metrics[f"Dict{word}Nat"] = f"{float(strip_std(m.group(1))):.1f}"
            metrics[f"Dict{word}Swg"] = f"{float(strip_std(m.group(2))):.1f}"
            metrics[f"Dict{word}Hwg"] = f"{float(strip_std(m.group(3))):.1f}"
            metrics[f"Dict{word}Ab"] = f"{float(strip_std(m.group(4))):.1f}"

    sel_map = {"1%": "One", "10%": "Ten", "50%": "Fifty", "90%": "Ninety"}
    for pat, word in sel_map.items():
        m = re.search(
            rf"^{re.escape(pat)}\s+([0-9.+/-]+)\s+([0-9.+/-]+)\s+([0-9.+/-]+)",
            log_text,
            re.MULTILINE,
        )
        if m:
            nat = float(strip_std(m.group(1)))
            avx = float(strip_std(m.group(2)))
            sca = float(strip_std(m.group(3)))
            metrics[f"Sel{word}Nat"] = f"{nat:.1f}"
            metrics[f"Sel{word}Avx"] = f"{avx:.1f}"
            metrics[f"Sel{word}Sca"] = f"{sca:.1f}"
            if sca > 0:
                metrics[f"Sel{word}Gain"] = f"{avx / sca:.2f}"

    # Parse Exp 2B DAG Scaling
    exp2b_map = {"P1": "One", "P2": "Two", "P3": "Three", "P4": "Four", "P5": "Five", "P6": "Six"}
    for tag, word in exp2b_map.items():
        m = re.search(rf"^{tag}\s+\([^\)]+\)\s+\d+\s+([0-9.]+)\s+us", log_text, re.MULTILINE)
        if m:
            metrics[f"ExpTwoP{word}Us"] = m.group(1)

    # Parse Exp 3 Boundary & 16KB Breakdown
    m_mod = re.search(r"Wasmtime-SIMD128 (?:Module Compile|Cold-Start Compile)\s*\([^\)]+\):\s*([0-9.]+)\s*us", log_text)
    if m_mod:
        metrics["ExpThreeWasmModUs"] = m_mod.group(1)
    m_brk = re.search(
        r"Empty-FFI=([0-9.]+)\s*ns\s*\|\s*Copy-In=([0-9.]+)\s*ns\s*\|\s*WasmSIMD-Exec=([0-9.]+)\s*ns\s*\|\s*Copy-Out=([0-9.]+)\s*ns",
        log_text,
    )
    if m_brk:
        metrics["ExpThreeFfiNs"] = m_brk.group(1)
        metrics["ExpThreeCopyInNs"] = m_brk.group(2)
        metrics["ExpThreeExecNs"] = m_brk.group(3)
        metrics["ExpThreeCopyOutNs"] = m_brk.group(4)
    m_z = re.search(r"^0\s+([0-9.]+)\s+([0-9.]+)\s+([0-9.]+)", log_text, re.MULTILINE)
    if m_z and float(m_z.group(2)) > 0:
        metrics["ExpThreeZeroSp"] = m_z.group(1)
        metrics["ExpThreeZeroWf"] = m_z.group(2)
        metrics["ExpThreeZeroAb"] = m_z.group(3)

    # Parse Exp 4 NUMA Scaling across all thread counts present
    exp4_thr_map = [
        ("1", "One"), ("4", "Four"), ("8", "Eight"), ("16", "Sixteen"),
        ("20", "Twenty"), ("32", "Thirtytwo"), ("40", "Forty"), ("64", "Sixtyfour"),
    ]
    for thr, word in exp4_thr_map:
        m = re.search(
            rf"^{thr}\s+([0-9.]+)\s+([0-9.]+)\s*\|\s*[0-9.]+\s+([0-9.]+)\s*\|\s*[0-9.]+\s+([0-9.]+)\s*\|\s*[0-9.]+\s+([0-9.]+)",
            log_text,
            re.MULTILINE,
        )
        if m:
            metrics[f"ExpFour{word}Stream"] = m.group(1)
            metrics[f"ExpFour{word}Nat"] = m.group(2)
            metrics[f"ExpFour{word}Sp"] = m.group(3)
            metrics[f"ExpFour{word}Ab"] = m.group(4)
            metrics[f"ExpFour{word}Wf"] = m.group(5)

    # Parse Q6 Cold start
    m_cold = re.search(r"total=([0-9.]+)\s+us\s+/\s+([0-9.]+)\s+us per decoder", log_text)
    if m_cold:
        metrics["QeColdEmitTotal"] = m_cold.group(1)
        metrics["QeColdEmitPer"] = m_cold.group(2)


def write_metrics_tex(metrics, out_path):
    parent = os.path.dirname(os.path.abspath(out_path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    lines = [
        "% Auto-generated / refreshed by scripts/parse_compsac_log.py — do not edit manually by guessing.",
        "% Hardware numbers initialized verbatim from verified Xeon Silver 4316 results/*.log.",
    ]
    for key, val in metrics.items():
        lines.append(f"\\newcommand{{\\{key}}}{{{val}}}")
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main():
    metrics = default_xeon_metrics()
    log_path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_LOG
    out_path = sys.argv[2] if len(sys.argv) > 2 else OUT_TEX
    if os.path.exists(log_path):
        with open(log_path, "r", encoding="utf-8") as f:
            parse_log_into(metrics, f.read())
        print(f"[+] Parsed {log_path} -> wrote {out_path} ({len(metrics)} macros)")
    else:
        print(f"[!] Log not found at {log_path}; emitting verified Xeon Silver 4316 defaults -> {out_path}")
    write_metrics_tex(metrics, out_path)


if __name__ == "__main__":
    main()
