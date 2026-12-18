fn main() {
    let n = std::hint::black_box(5_000_000u64);
    let s = String::from("abcdefgh");
    let bytes = std::hint::black_box(s.as_bytes());
    let mut checksum: u64 = 0;
    for _ in 0..n {
        for b in bytes {
            checksum = checksum.wrapping_mul(3).wrapping_add(*b as u64);
        }
    }
    println!("{}", s.len());
    println!("{}", checksum);
}
