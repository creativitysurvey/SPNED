// Frame-of-Reference (FOR) + 24-bit Bit-Packing Decoder
decoder for_bp24(buf in: u8, buf out: i32, param n: i64, param base: i32) {
  for i in [0, n) do {
    bo <- i * 3;
    b0 <- in[bo];
    b1 <- in[bo + 1];
    b2 <- in[bo + 2];
    v <- b0 | (b1 << 8) | (b2 << 16);
    out[i] <- base + v;
  }
}
