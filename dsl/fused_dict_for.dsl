// Two-Stage Cascaded Decoder: Dictionary Lookup + FOR Offset (IR Loop Fusion Target)
decoder fused_dict_for(buf in: u8, buf dict: i32, buf out: i32, param n: i64, param base: i32) {
  buf tmp: i32 role tmp;
  for i in [0, n) do {
    s <- in[i] & 0xFF;
    tmp[i] <- dict[s];
  }
  for i in [0, n) do {
    out[i] <- tmp[i] + base;
  }
}
