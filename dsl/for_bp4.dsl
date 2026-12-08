// Frame-of-Reference (FOR) + 4-bit Nibble Bit-Packing Decoder
decoder for_bp4(buf in: u8, buf out: i32, param n: i64, param base: i32) {
  for i in [0, n) do {
    bo <- i >>> 1;
    b <- in[bo];
    nib <- select((i & 1) == 1, (b >>> 4) & 0xF, b & 0xF);
    out[i] <- base + nib;
  }
}
