// Vector In-Place Affine Transform: arr[i] = (arr[i] + 10) * 2
decoder transform_vec(buf arr: i32, param n: i64) {
  for i in [0, n) do {
    v <- arr[i];
    arr[i] <- (v + 10) * 2;
  }
}
