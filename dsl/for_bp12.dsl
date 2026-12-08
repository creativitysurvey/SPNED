// Frame-of-Reference (FOR) + 12-bit Bit-Packing Decoder
decoder for_bp12(buf in: u8, buf out: i32, param n: i64, param base: i32) {
  for i in [0, n) do {
    bo <- (i * 3) >>> 1;
    b0 <- in[bo];
    b1 <- in[bo + 1];
    v <- b0 | (b1 << 8);
    val <- select((i & 1) == 1, (v >>> 4) & 0xFFF, v & 0xFFF);
    out[i] <- base + val;
  }
}
