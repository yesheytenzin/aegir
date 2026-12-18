use std::ops::Add;

struct BoxT<T> {
    value: T,
}

fn bump<T: Add<Output = T> + Copy>(b: BoxT<T>, addend: T) -> T {
    b.value + addend
}

fn main() {
    let mut acc: i64 = 0;
    for i in 0..20000 {
        let b = BoxT { value: i };
        acc += bump(b, 1);
    }
    println!("{}", acc);
}
