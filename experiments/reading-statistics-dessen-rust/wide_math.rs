// Exact unsigned division for the RV32IM guest. Keep the common path on
// hardware 32-bit division; rare wide values use shift/subtract. All callers
// pass a nonzero divisor. No precision is lost in statistics or sync numbers.
#[inline(never)]
fn wide_div(n: u64, d: u64) -> u64 {
    if n < d { return 0; }
    if n <= u32::MAX as u64 { return ((n as u32) / (d as u32)) as u64; }
    let mut rem = n;
    let mut divisor = d;
    let mut bit = 1u64;
    while divisor <= (n >> 1) {
        divisor <<= 1;
        bit <<= 1;
    }
    let mut q = 0u64;
    while bit != 0 {
        if rem >= divisor { rem -= divisor; q |= bit; }
        divisor >>= 1;
        bit >>= 1;
    }
    q
}
