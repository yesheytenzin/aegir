use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::Arc;
use std::thread;
fn main() {
    let n = std::hint::black_box(500_000i32);
    let a = Arc::new(AtomicI64::new(0));
    let mut handles = Vec::new();
    for _ in 0..4 {
        let a = Arc::clone(&a);
        handles.push(thread::spawn(move || {
            let mut i = 0;
            while i < n {
                a.fetch_add(1, Ordering::SeqCst);
                i += 1;
            }
        }));
    }
    for h in handles { h.join().unwrap(); }
    println!("{}", a.load(Ordering::SeqCst));
}
