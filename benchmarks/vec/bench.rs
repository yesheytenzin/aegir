fn main() {
    let n = std::hint::black_box(8_000_000usize);
    let mut v: Vec<i64> = Vec::with_capacity(n);
    for i in 0..n {
        v.push(i as i64);
    }
    let mut sum: u64 = 0;
    for j in 0..v.len() {
        sum += v[j] as u64;
    }
    println!("{}", sum);
}
