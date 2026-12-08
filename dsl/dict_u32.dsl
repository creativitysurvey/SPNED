// Parameterized 32-bit Dictionary Decoder (with explicit power-of-2 mask)
decoder dict_u32(buf in: u32, buf dict: i32, buf out: i32, param n: i64) {
  const DICT_MASK = 255;
  for i in [0, n) do {
    s <- in[i] & DICT_MASK;
    v <- dict[s];
    out[i] <- v;
  }
}
