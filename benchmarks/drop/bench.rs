use std::sync::atomic::{AtomicI64, Ordering};

static DROP_SUM: AtomicI64 = AtomicI64::new(0);

struct Res {
    id: i64,
}

impl Drop for Res {
    fn drop(&mut self) {
        let current = DROP_SUM.load(Ordering::SeqCst);
        DROP_SUM.store(current.wrapping_add(self.id), Ordering::SeqCst);
    }
}

#[inline(never)]
fn consume(r: Res) -> i64 {
    let value = r.id.wrapping_mul(3).wrapping_add(1);
    value
}

fn main() {
    let n = std::hint::black_box(1_500_000i64);
    let mut total: i64 = 0;
    let mut i: i64 = 0;
    while i < n {
        let r = Res { id: i };
        total = total.wrapping_add(consume(r));
        i = i.wrapping_add(1);
    }
    println!("{}", total);
    println!("{}", DROP_SUM.load(Ordering::SeqCst));
}
