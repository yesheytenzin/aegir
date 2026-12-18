fn fib(n: u32) -> u32 {
    if n < 2 { n } else { fib(n - 1) + fib(n - 2) }
}
fn main() {
    let n = std::hint::black_box(36u32);
    println!("{}", fib(n));
}
