fn main() {
    let n = std::hint::black_box(4_500_000i64);
    let modv: i64 = 1_000_000_007;
    let mut h: i64 = 0;
    let mut i: i64 = 0;
    while i < n {
        h = (h * 131 + i) % modv;
        i += 1;
    }
    println!("{}", h);
}
