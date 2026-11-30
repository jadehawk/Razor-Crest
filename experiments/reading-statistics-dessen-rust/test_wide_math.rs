include!("wide_math.rs");

#[test]
fn exact_division_boundaries() {
    let values = [0, 1, 2, 9, 10, 100, u32::MAX as u64 - 1,
        u32::MAX as u64, 1u64 << 32, (1u64 << 32) + 1,
        4 * u32::MAX as u64, 31 * u32::MAX as u64,
        9_007_199_254_740_991, 1u64 << 63, u64::MAX];
    for n in values {
        for d in values.into_iter().filter(|&d| d != 0) {
            assert_eq!(wide_div(n, d), n / d, "{n}/{d}");
        }
    }
}

#[test]
fn exact_division_sampled() {
    let mut seed = 0x4b1d_352b_6c98_f03au64;
    let mut next = || {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        seed
    };
    for _ in 0..100_000 {
        let n = next();
        let d = next().max(1);
        for divisor in [d, (d as u32).max(1) as u64, 10, 86400] {
            assert_eq!(wide_div(n, divisor), n / divisor);
        }
    }
}

#[test]
fn local_epoch_fits_u32() {
    for epoch in [946684800i64, 4102444799] {
        for tz in [-720i64, 840] {
            let local = epoch + tz * 60;
            assert_eq!(local as u32 as i64, local);
            assert_eq!((local as u32 / 86400) as i64, local / 86400);
            assert_eq!((local as u32 % 86400 / 3600) as i64, local % 86400 / 3600);
        }
    }
}
