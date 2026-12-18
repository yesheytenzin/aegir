fn main() {
    let mut v: Vec<i64> = Vec::new();
    for i in 0..20000 {
        v.push(i);
    }
    let mut sum: i64 = 0;
    for j in 0..v.len() {
        sum += v[j];
    }
    println!("{}", sum);
}
