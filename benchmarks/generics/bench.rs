use std::ops::{Add, Mul};

struct BoxT<T> {
    value: T,
}

fn combine<T>(b: BoxT<T>, acc: T) -> T
where
    T: Copy + Add<Output = T> + Mul<Output = T> + From<u8>,
{
    acc * T::from(3u8) + b.value
}

fn main() {
    let n = std::hint::black_box(5_000_000u64);
    let mut acc: u64 = 0;
    for i in 0..n {
        let b = BoxT { value: std::hint::black_box(i) };
        acc = combine(b, acc);
    }
    println!("{}", acc);
}
