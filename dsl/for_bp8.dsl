// Frame-of-Reference (FOR) + 8-bit Bit-Packing Decoder
decoder for_bp8(buf in: u8, buf out: i32, param n: i64, param base: i32) {
  for i in [0, n) do {
    v <- in[i];
    out[i] <- base + v;
  }
}
