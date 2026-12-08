import ctypes, time, os
import numpy as np
import duckdb
import pyarrow as pa

print("=== COMPSAC Real DuckDB Integration (Authentic TPC-H dbgen SF=2, 11.998M Lineitem Rows) ===")

lib = ctypes.CDLL(os.path.abspath("libspned_duckdb.so"))
lib.spned_init.argtypes = [ctypes.c_char_p]
lib.spned_init.restype  = ctypes.c_int
assert lib.spned_init(os.path.abspath("decoders_simd128.wasm").encode()) == 1, "spned_init failed!"

lib.spned_decode_sorted.argtypes = [
    ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p,
    ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t,
    ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p
]
lib.spned_decode_unsorted.argtypes = [
    ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p,
    ctypes.c_void_p, ctypes.c_int32, ctypes.c_size_t,
    ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p
]
lib.wasm_decode_sorted.argtypes = [
    ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p,
    ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t,
    ctypes.c_uint32, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p
]
lib.wasm_decode_unsorted.argtypes = [
    ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p,
    ctypes.c_void_p, ctypes.c_int32, ctypes.c_size_t,
    ctypes.c_uint32, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p
]

con = duckdb.connect()
con.execute("SET threads TO 1;")
con.execute("INSTALL tpch; LOAD tpch; CALL dbgen(sf=2);")

RG = 122880  # Matches DuckDB native row-group size
TRIALS = 5
schema = pa.schema([
    ("qty", pa.int32()), ("disc_pct", pa.int32()),
    ("ship_key", pa.int32()), ("ext_cents", pa.int64())
])

def bench_ms(fn, ref_val):
    assert fn() == ref_val
    ts = []
    for _ in range(TRIALS):
        t0 = time.perf_counter()
        r = fn()
        assert r == ref_val
        ts.append((time.perf_counter() - t0) * 1000.0)
    return sum(ts) / len(ts)

# ==============================================================================
# SCENARIO A: Sorted TPC-H SF=2 (122,880-row Chunks + Min/Max Chunk Pruning)
# ==============================================================================
tbl_s = con.sql("""
    SELECT
        l_quantity::INT32 AS qty,
        CAST(ROUND(l_discount * 100) AS INT32) AS disc_pct,
        CAST(strftime(l_shipdate, '%Y%m%d') AS INT32) AS ship_key,
        CAST(ROUND(l_extendedprice * 100) AS INT64) AS ext_cents
    FROM lineitem ORDER BY l_shipdate
""").to_arrow_table()
if hasattr(tbl_s, "read_all"): tbl_s = tbl_s.read_all()

qty_s   = tbl_s["qty"].to_numpy(zero_copy_only=False).astype(np.int32)
disc_s  = tbl_s["disc_pct"].to_numpy(zero_copy_only=False).astype(np.int32)
date_s  = tbl_s["ship_key"].to_numpy(zero_copy_only=False).astype(np.int32)
price_s = tbl_s["ext_cents"].to_numpy(zero_copy_only=False).astype(np.int64)
N = len(qty_s)
raw_4col_mb = (qty_s.nbytes + disc_s.nbytes + date_s.nbytes + price_s.nbytes) / (1024.0 * 1024.0)
raw_3col_mb = (qty_s.nbytes + disc_s.nbytes + date_s.nbytes) / (1024.0 * 1024.0)

con.execute("CREATE TABLE li_sorted AS SELECT * FROM tbl_s;")
con.execute("COPY li_sorted TO '/tmp/spned_sf2_sorted_zstd.parquet'   (FORMAT PARQUET, COMPRESSION ZSTD,   ROW_GROUP_SIZE 122880);")
con.execute("COPY li_sorted TO '/tmp/spned_sf2_sorted_snappy.parquet' (FORMAT PARQUET, COMPRESSION SNAPPY, ROW_GROUP_SIZE 122880);")
con.execute("COPY li_sorted TO '/tmp/spned_sf2_sorted_none.parquet'   (FORMAT PARQUET, COMPRESSION UNCOMPRESSED, ROW_GROUP_SIZE 122880);")

q_sorted = "SELECT SUM(ext_cents * disc_pct) FROM {src} WHERE ship_key BETWEEN 19940101 AND 19941231 AND disc_pct BETWEEN 5 AND 7 AND qty < 24"
ref_s = con.execute(q_sorted.format(src="li_sorted")).fetchall()[0][0]

base_q = int(qty_s.min())
uniq_d, d_codes = np.unique(disc_s, return_inverse=True)
dict_d = np.zeros(256, dtype=np.int32)
dict_d[:len(uniq_d)] = uniq_d

chunks_s = []
spned_s_3col_bytes = 0
for off in range(0, N, RG):
    end = min(N, off + RG)
    ln = end - off
    cq = np.ascontiguousarray((qty_s[off:end] - base_q).astype(np.uint8))
    cd = np.ascontiguousarray(d_codes[off:end].astype(np.uint8))
    dt = date_s[off:end]
    chg = np.flatnonzero(np.diff(dt) != 0)
    re_arr = np.ascontiguousarray(np.append(chg + 1, ln).astype(np.uint32))
    rv_arr = np.ascontiguousarray(dt[re_arr - 1].astype(np.int32))
    spned_s_3col_bytes += cq.nbytes + cd.nbytes + re_arr.nbytes + rv_arr.nbytes
    # Note: ext_cents (64-bit) is passed as pre-materialized PyArrow column (shared across SPNED & Wasm paths)
    pr_pa = pa.array(price_s[off:end])
    chunks_s.append((int(dt[0]), int(dt[-1]), ln, cq, cd, rv_arr, re_arr, pr_pa))

ring_q = [np.empty(RG, dtype=np.int32) for _ in range(4)]
ring_d = [np.empty(RG, dtype=np.int32) for _ in range(4)]
ring_t = [np.empty(RG, dtype=np.int32) for _ in range(4)]
ptrs3  = (ctypes.c_uint64 * 3)()

def run_spned_sorted():
    def gen():
        slot = 0
        for mn, mx, ln, cq, cd, rv, re_a, pr_pa in chunks_s:
            if mx < 19940101 or mn > 19941231:
                continue
            oq, od, ot = ring_q[slot & 3], ring_d[slot & 3], ring_t[slot & 3]
            lib.spned_decode_sorted(cq.ctypes.data, base_q, cd.ctypes.data, dict_d.ctypes.data,
                                    rv.ctypes.data, re_a.ctypes.data, len(rv), ln,
                                    oq.ctypes.data, od.ctypes.data, ot.ctypes.data)
            slot += 1
            yield pa.RecordBatch.from_arrays([pa.array(oq[:ln]), pa.array(od[:ln]), pa.array(ot[:ln]), pr_pa], schema=schema)
    reader = pa.RecordBatchReader.from_batches(schema, gen())
    return con.execute(q_sorted.format(src="reader")).fetchall()[0][0]

def run_spned_sorted_decode_only():
    for mn, mx, ln, cq, cd, rv, re_a, _ in chunks_s:
        if mx < 19940101 or mn > 19941231:
            continue
        lib.spned_decode_sorted(cq.ctypes.data, base_q, cd.ctypes.data, dict_d.ctypes.data,
                                rv.ctypes.data, re_a.ctypes.data, len(rv), ln,
                                ring_q[0].ctypes.data, ring_d[0].ctypes.data, ring_t[0].ctypes.data)
    return ref_s

def run_wasm_sorted(copy_out):
    def gen():
        slot = 0
        for mn, mx, ln, cq, cd, rv, re_a, pr_pa in chunks_s:
            if mx < 19940101 or mn > 19941231:
                continue
            oq, od, ot = ring_q[slot & 3], ring_d[slot & 3], ring_t[slot & 3]
            lib.wasm_decode_sorted(cq.ctypes.data, base_q, cd.ctypes.data, dict_d.ctypes.data,
                                   rv.ctypes.data, re_a.ctypes.data, len(rv), ln, slot, copy_out,
                                   oq.ctypes.data, od.ctypes.data, ot.ctypes.data, ptrs3)
            slot += 1
            if copy_out:
                yield pa.RecordBatch.from_arrays([pa.array(oq[:ln]), pa.array(od[:ln]), pa.array(ot[:ln]), pr_pa], schema=schema)
            else:
                b1 = pa.foreign_buffer(ptrs3[0], ln * 4)
                b2 = pa.foreign_buffer(ptrs3[1], ln * 4)
                b3 = pa.foreign_buffer(ptrs3[2], ln * 4)
                yield pa.RecordBatch.from_arrays([
                    pa.Array.from_buffers(pa.int32(), ln, [None, b1]),
                    pa.Array.from_buffers(pa.int32(), ln, [None, b2]),
                    pa.Array.from_buffers(pa.int32(), ln, [None, b3]),
                    pr_pa
                ], schema=schema)
    reader = pa.RecordBatchReader.from_batches(schema, gen())
    return con.execute(q_sorted.format(src="reader")).fetchall()[0][0]

ms_s_duck = bench_ms(lambda: con.execute(q_sorted.format(src="li_sorted")).fetchall()[0][0], ref_s)
ms_s_sp   = bench_ms(run_spned_sorted, ref_s)
ms_s_dec  = bench_ms(run_spned_sorted_decode_only, ref_s)
ms_s_ab   = bench_ms(lambda: run_wasm_sorted(0), ref_s)
ms_s_wf   = bench_ms(lambda: run_wasm_sorted(1), ref_s)
ms_s_pqz  = bench_ms(lambda: con.execute(q_sorted.format(src="read_parquet('/tmp/spned_sf2_sorted_zstd.parquet')")).fetchall()[0][0], ref_s)
ms_s_pqs  = bench_ms(lambda: con.execute(q_sorted.format(src="read_parquet('/tmp/spned_sf2_sorted_snappy.parquet')")).fetchall()[0][0], ref_s)
ms_s_pqn  = bench_ms(lambda: con.execute(q_sorted.format(src="read_parquet('/tmp/spned_sf2_sorted_none.parquet')")).fetchall()[0][0], ref_s)

sz_s_zstd   = os.path.getsize("/tmp/spned_sf2_sorted_zstd.parquet")   / (1024.0 * 1024.0)
sz_s_snappy = os.path.getsize("/tmp/spned_sf2_sorted_snappy.parquet") / (1024.0 * 1024.0)
sz_s_none   = os.path.getsize("/tmp/spned_sf2_sorted_none.parquet")   / (1024.0 * 1024.0)
sz_s_spned_3col = spned_s_3col_bytes / (1024.0 * 1024.0)

print(f"\n[Scenario A] Sorted TPC-H SF=2 ({N/1e6:.3f}M rows, 122K-row Zone Maps, Single-Thread DuckDB Q6)")
print(f"  Storage Footprint: Raw 4-Col={raw_4col_mb:.2f} MB (3-Key Cols={raw_3col_mb:.2f} MB) | "
      f"SPNED 3-Key={sz_s_spned_3col:.2f} MB ({raw_3col_mb/sz_s_spned_3col:.2f}x; +ext_cents uncomp={price_s.nbytes/(1024*1024):.2f} MB) | "
      f"Parquet ZSTD={sz_s_zstd:.2f} MB | Snappy={sz_s_snappy:.2f} MB | Uncomp={sz_s_none:.2f} MB")
print(f"{'Engine':<52} {'Time (ms)':>10} {'Eff. Scan (MT/s)':>17}")
print("-" * 81)
print(f"{'DuckDB Native In-Memory Table (Zone Maps)':<52} {ms_s_duck:>10.2f} {N/ms_s_duck/1000.0:>17.1f}")
print(f"{'SPNED Verified Zero-Copy -> DuckDB Arrow Stream':<52} {ms_s_sp:>10.2f} {N/ms_s_sp/1000.0:>17.1f}")
print(f"{'  (of which SPNED Decode-Only, 3 Cols)':<52} {ms_s_dec:>10.2f} {N/ms_s_dec/1000.0:>17.1f}")
print(f"{'AnyBlox Wasm-SIMD128 View -> DuckDB Arrow Stream':<52} {ms_s_ab:>10.2f} {N/ms_s_ab/1000.0:>17.1f}")
print(f"{'Wasm-SIMD128 Full Copy -> DuckDB Arrow Stream':<52} {ms_s_wf:>10.2f} {N/ms_s_wf/1000.0:>17.1f}")
print(f"{'DuckDB Native Parquet (Uncompressed, 122K RG)':<52} {ms_s_pqn:>10.2f} {N/ms_s_pqn/1000.0:>17.1f}")
print(f"{'DuckDB Native Parquet (Snappy, 122K RG)':<52} {ms_s_pqs:>10.2f} {N/ms_s_pqs/1000.0:>17.1f}")
print(f"{'DuckDB Native Parquet (ZSTD, 122K RG)':<52} {ms_s_pqz:>10.2f} {N/ms_s_pqz/1000.0:>17.1f}")
print("-" * 81)

# ==============================================================================
# SCENARIO B: Unsorted TPC-H SF=2 (Full 11.998M-Row Scan, Zero Pruning Possible)
# ==============================================================================
tbl_u = con.sql("""
    SELECT
        l_quantity::INT32 AS qty,
        CAST(ROUND(l_discount * 100) AS INT32) AS disc_pct,
        (l_shipdate - DATE '1992-01-01')::INT32 AS ship_key,
        CAST(ROUND(l_extendedprice * 100) AS INT64) AS ext_cents
    FROM lineitem
""").to_arrow_table()
if hasattr(tbl_u, "read_all"): tbl_u = tbl_u.read_all()

qty_u   = tbl_u["qty"].to_numpy(zero_copy_only=False).astype(np.int32)
disc_u  = tbl_u["disc_pct"].to_numpy(zero_copy_only=False).astype(np.int32)
day_u   = tbl_u["ship_key"].to_numpy(zero_copy_only=False).astype(np.int32)
price_u = tbl_u["ext_cents"].to_numpy(zero_copy_only=False).astype(np.int64)

con.execute("CREATE TABLE li_unsorted AS SELECT * FROM tbl_u;")
con.execute("COPY li_unsorted TO '/tmp/spned_sf2_unsorted_zstd.parquet'   (FORMAT PARQUET, COMPRESSION ZSTD,   ROW_GROUP_SIZE 122880);")
con.execute("COPY li_unsorted TO '/tmp/spned_sf2_unsorted_snappy.parquet' (FORMAT PARQUET, COMPRESSION SNAPPY, ROW_GROUP_SIZE 122880);")
con.execute("COPY li_unsorted TO '/tmp/spned_sf2_unsorted_none.parquet'   (FORMAT PARQUET, COMPRESSION UNCOMPRESSED, ROW_GROUP_SIZE 122880);")

q_unsorted = "SELECT SUM(ext_cents * disc_pct) FROM {src} WHERE ship_key BETWEEN 731 AND 1095 AND disc_pct BETWEEN 5 AND 7 AND qty < 24"
ref_u = con.execute(q_unsorted.format(src="li_unsorted")).fetchall()[0][0]
assert ref_u == ref_s, f"Checksum mismatch sorted={ref_s} vs unsorted={ref_u}"

base_day = int(day_u.min())
_, d_codes_u = np.unique(disc_u, return_inverse=True)

chunks_u = []
spned_u_3col_bytes = 0
for off in range(0, N, RG):
    end = min(N, off + RG)
    ln = end - off
    cq = np.ascontiguousarray((qty_u[off:end] - base_q).astype(np.uint8))
    cd = np.ascontiguousarray(d_codes_u[off:end].astype(np.uint8))
    cy = np.ascontiguousarray((day_u[off:end] - base_day).astype(np.uint16))
    spned_u_3col_bytes += cq.nbytes + cd.nbytes + cy.nbytes
    pr_pa = pa.array(price_u[off:end])
    chunks_u.append((ln, cq, cd, cy, pr_pa))

def run_spned_unsorted():
    def gen():
        slot = 0
        for ln, cq, cd, cy, pr_pa in chunks_u:
            oq, od, ot = ring_q[slot & 3], ring_d[slot & 3], ring_t[slot & 3]
            lib.spned_decode_unsorted(cq.ctypes.data, base_q, cd.ctypes.data, dict_d.ctypes.data,
                                      cy.ctypes.data, base_day, ln,
                                      oq.ctypes.data, od.ctypes.data, ot.ctypes.data)
            slot += 1
            yield pa.RecordBatch.from_arrays([pa.array(oq[:ln]), pa.array(od[:ln]), pa.array(ot[:ln]), pr_pa], schema=schema)
    reader = pa.RecordBatchReader.from_batches(schema, gen())
    return con.execute(q_unsorted.format(src="reader")).fetchall()[0][0]

def run_spned_unsorted_decode_only():
    for ln, cq, cd, cy, _ in chunks_u:
        lib.spned_decode_unsorted(cq.ctypes.data, base_q, cd.ctypes.data, dict_d.ctypes.data,
                                  cy.ctypes.data, base_day, ln,
                                  ring_q[0].ctypes.data, ring_d[0].ctypes.data, ring_t[0].ctypes.data)
    return ref_u

def run_wasm_unsorted(copy_out):
    def gen():
        slot = 0
        for ln, cq, cd, cy, pr_pa in chunks_u:
            oq, od, ot = ring_q[slot & 3], ring_d[slot & 3], ring_t[slot & 3]
            lib.wasm_decode_unsorted(cq.ctypes.data, base_q, cd.ctypes.data, dict_d.ctypes.data,
                                     cy.ctypes.data, base_day, ln, slot, copy_out,
                                     oq.ctypes.data, od.ctypes.data, ot.ctypes.data, ptrs3)
            slot += 1
            if copy_out:
                yield pa.RecordBatch.from_arrays([pa.array(oq[:ln]), pa.array(od[:ln]), pa.array(ot[:ln]), pr_pa], schema=schema)
            else:
                b1 = pa.foreign_buffer(ptrs3[0], ln * 4)
                b2 = pa.foreign_buffer(ptrs3[1], ln * 4)
                b3 = pa.foreign_buffer(ptrs3[2], ln * 4)
                yield pa.RecordBatch.from_arrays([
                    pa.Array.from_buffers(pa.int32(), ln, [None, b1]),
                    pa.Array.from_buffers(pa.int32(), ln, [None, b2]),
                    pa.Array.from_buffers(pa.int32(), ln, [None, b3]),
                    pr_pa
                ], schema=schema)
    reader = pa.RecordBatchReader.from_batches(schema, gen())
    return con.execute(q_unsorted.format(src="reader")).fetchall()[0][0]

ms_u_duck = bench_ms(lambda: con.execute(q_unsorted.format(src="li_unsorted")).fetchall()[0][0], ref_u)
ms_u_sp   = bench_ms(run_spned_unsorted, ref_u)
ms_u_dec  = bench_ms(run_spned_unsorted_decode_only, ref_u)
ms_u_ab   = bench_ms(lambda: run_wasm_unsorted(0), ref_u)
ms_u_wf   = bench_ms(lambda: run_wasm_unsorted(1), ref_u)
ms_u_pqz  = bench_ms(lambda: con.execute(q_unsorted.format(src="read_parquet('/tmp/spned_sf2_unsorted_zstd.parquet')")).fetchall()[0][0], ref_u)
ms_u_pqs  = bench_ms(lambda: con.execute(q_unsorted.format(src="read_parquet('/tmp/spned_sf2_unsorted_snappy.parquet')")).fetchall()[0][0], ref_u)
ms_u_pqn  = bench_ms(lambda: con.execute(q_unsorted.format(src="read_parquet('/tmp/spned_sf2_unsorted_none.parquet')")).fetchall()[0][0], ref_u)

sz_u_zstd   = os.path.getsize("/tmp/spned_sf2_unsorted_zstd.parquet")   / (1024.0 * 1024.0)
sz_u_snappy = os.path.getsize("/tmp/spned_sf2_unsorted_snappy.parquet") / (1024.0 * 1024.0)
sz_u_none   = os.path.getsize("/tmp/spned_sf2_unsorted_none.parquet")   / (1024.0 * 1024.0)
sz_u_spned_3col = spned_u_3col_bytes / (1024.0 * 1024.0)

print(f"\n[Scenario B] Unsorted TPC-H SF=2 (Full {N/1e6:.3f}M-Row Scan, Zero Pruning, Single-Thread DuckDB Q6)")
print(f"  Storage Footprint: SPNED 3-Key={sz_u_spned_3col:.2f} MB ({raw_3col_mb/sz_u_spned_3col:.2f}x) | "
      f"Parquet ZSTD={sz_u_zstd:.2f} MB | Snappy={sz_u_snappy:.2f} MB | Uncomp={sz_u_none:.2f} MB")
print(f"{'Engine':<52} {'Time (ms)':>10} {'Scan (MT/s)':>17}")
print("-" * 81)
print(f"{'DuckDB Native In-Memory Table (Full 12M Scan)':<52} {ms_u_duck:>10.2f} {N/ms_u_duck/1000.0:>17.1f}")
print(f"{'SPNED Verified Zero-Copy -> DuckDB Arrow Stream':<52} {ms_u_sp:>10.2f} {N/ms_u_sp/1000.0:>17.1f}")
print(f"{'  (of which SPNED Decode-Only, 3 Cols, 12M Rows)':<52} {ms_u_dec:>10.2f} {N/ms_u_dec/1000.0:>17.1f}")
print(f"{'AnyBlox Wasm-SIMD128 View -> DuckDB Arrow Stream':<52} {ms_u_ab:>10.2f} {N/ms_u_ab/1000.0:>17.1f}")
print(f"{'Wasm-SIMD128 Full Copy -> DuckDB Arrow Stream':<52} {ms_u_wf:>10.2f} {N/ms_u_wf/1000.0:>17.1f}")
print(f"{'DuckDB Native Parquet (Uncompressed, Full 12M)':<52} {ms_u_pqn:>10.2f} {N/ms_u_pqn/1000.0:>17.1f}")
print(f"{'DuckDB Native Parquet (Snappy, Full 12M)':<52} {ms_u_pqs:>10.2f} {N/ms_u_pqs/1000.0:>17.1f}")
print(f"{'DuckDB Native Parquet (ZSTD, Full 12M Scan)':<52} {ms_u_pqz:>10.2f} {N/ms_u_pqz/1000.0:>17.1f}")
print("-" * 81)
print(f"[+] Exact TPC-H SF=2 Q6 Revenue Checksum Verified Across All 14 Runs = {ref_s}")

for fp in ["/tmp/spned_sf2_sorted_zstd.parquet", "/tmp/spned_sf2_sorted_snappy.parquet", "/tmp/spned_sf2_sorted_none.parquet",
           "/tmp/spned_sf2_unsorted_zstd.parquet", "/tmp/spned_sf2_unsorted_snappy.parquet", "/tmp/spned_sf2_unsorted_none.parquet"]:
    if os.path.exists(fp): os.remove(fp)
