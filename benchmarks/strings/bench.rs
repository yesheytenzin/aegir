fn main() {
    let mut s = String::new();
    for _ in 0..100 {
        s.push_str("abcdefgh");
    }
    let mut checksum: i64 = 0;
    for _ in 0..100 {
        for b in s.as_bytes() {
            checksum += *b as i64;
        }
    }
    println!("{}", s.len());
    println!("{}", checksum);
}
