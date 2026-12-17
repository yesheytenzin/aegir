fn main() {
    let mut sum: u64 = 0;
    let mut i: u32 = 0;
    let n: u32 = 5_000_000;
    while i < n {
        sum = sum + (i as u64);
        i += 1;
    }
    println!("{}", sum);
}
