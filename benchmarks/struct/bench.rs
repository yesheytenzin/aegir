struct Point { x: u32, y: u32 }
fn step(p: &mut Point) {
    let mut nx = p.x + p.y;
    if nx > 1000 { nx -= 1000; }
    p.y = p.x;
    p.x = nx;
}
fn main() {
    let limit = std::hint::black_box(20_000_000u32);
    let mut p = Point { x: 0, y: 1 };
    let mut i: u32 = 0;
    while i < limit {
        step(&mut p);
        i += 1;
    }
    println!("{}", p.x);
    println!("{}", p.y);
}
