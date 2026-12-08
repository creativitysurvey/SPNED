// 256-Entry Dictionary Decoder (8-bit indices -> 32-bit values)
decoder dict_u8(buf in: u8, buf dict: i32, buf out: i32, param n: i64) {
  for i in [0, n) do {
    s <- in[i] & 0xFF;
    v <- dict[s];
    out[i] <- v;
  }
}
