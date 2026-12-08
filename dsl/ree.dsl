// Run-End Encoding (REE) Expansion Decoder
decoder ree(buf vals: i32, buf ends: u32, param nruns: i64, buf out: i32) {
  precond ends in [0, out_cap];
  pos <- 0;
  for r in [0, nruns) do {
    v <- vals[r];
    end_pos <- ends[r];
    for p in [pos, end_pos) do {
      out[p] <- v;
    }
    pos <- end_pos;
  }
}
