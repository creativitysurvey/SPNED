// Frame-of-Reference (FOR) + 16-bit Bit-Packing Decoder
decoder for_bp16(buf in: u16, buf out: i32, param n: i64, param base: i32) {
  for i in [0, n) do {
    v <- in[i];
    out[i] <- base + v;
  }
}
