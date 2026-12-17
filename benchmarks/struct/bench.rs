struct Point { x: i32, y: i32 }
fn step(p: &mut Point) {
    p.x += 1;
    p.y += 2;
}
fn main() {
    let mut p = Point { x: 0, y: 0 };
    let mut i: i32 = 0;
    while i < 2_000_000 {
        step(&mut p);
        i += 1;
    }
    println!("{}", p.x);
    println!("{}", p.y);
}
