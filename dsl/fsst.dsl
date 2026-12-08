// FSST String Decompression Decoder (with Chunk-Header sym_len Precondition & +8B Tail Slack)
decoder fsst(buf in: u8, param in_len: i64, buf sym_tab: u64, buf sym_len: u8, buf out: u8) -> i64 {
  precond sym_len in [1, 8];
  o <- 0;
  for i in [0, in_len) do {
    code <- in[i] & 0xFF;
    if code == 255 then {
      if i + 1 < in_len then {
        esc <- in[i + 1];
        out[o] <- esc;
        o <- o + 1;
        i <- i + 1;
      }
    } else {
      sym <- sym_tab[code];
      store8(out, o, sym);
      slen <- sym_len[code];
      o <- o + slen;
    }
  }
  return o;
}
