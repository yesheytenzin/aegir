fn main() {
    let n = std::hint::black_box(100_000_000u32);
    let mut sum: u64 = 0;
    let mut i: u32 = 0;
    while i < n {
        sum = sum.wrapping_mul(3).wrapping_add(i as u64);
        i += 1;
    }
    println!("{}", sum);
}
