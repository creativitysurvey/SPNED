// Selective Predicate Sum Reduction
decoder filter_sel(buf in: i32, param n: i64, param thr: i32) -> i64 {
  sum <- 0;
  for i in [0, n) do {
    v <- in[i];
    sum <- sum + select(v < thr, v, 0);
  }
  return sum;
}
