fn map_find(keys: &[i64], key: i64) -> Option<usize> {
    for (i, &k) in keys.iter().enumerate() {
        if k == key { return Some(i); }
    }
    None
}
fn main() {
    let n = std::hint::black_box(80_000u64);
    let mut keys: Vec<i64> = Vec::new();
    let mut vals: Vec<i64> = Vec::new();
    for i in 0..16u64 {
        keys.push(i as i64);
        vals.push((i * i) as i64);
    }
    let mut acc: u64 = 0;
    for r in 0..n {
        let key = (r & 15) as i64;
        let got = match map_find(&keys, key) { Some(idx) => vals[idx], None => 0 };
        let v = got as u64;
        let mut mix = v.wrapping_mul(2654435761).wrapping_add(r & 255);
        for k in 0..256u64 {
            mix = mix.wrapping_mul(131).wrapping_add(key as u64).wrapping_add(k);
            mix ^= mix >> 7;
        }
        acc = acc.wrapping_add(mix);
        match map_find(&keys, key) {
            Some(idx) => vals[idx] = (r & 255) as i64,
            None => {
                keys.push(key);
                vals.push((r & 255) as i64);
                acc = acc.wrapping_add(1_000_000);
            }
        }
    }
    println!("{}", acc);
    println!("{}", keys.len());
}
