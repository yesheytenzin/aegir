const JSON_INPUT: [i32; 144] = [123, 34, 105, 100, 34, 58, 49, 50, 51, 52, 53, 44, 34, 110, 97, 109, 101, 34, 58, 34, 97, 101, 103, 105, 114, 34, 44, 34, 116, 97, 103, 115, 34, 58, 91, 34, 115, 121, 115, 116, 101, 109, 115, 34, 44, 34, 99, 111, 109, 112, 105, 108, 101, 114, 34, 44, 34, 114, 117, 110, 116, 105, 109, 101, 34, 93, 44, 34, 110, 101, 115, 116, 101, 100, 34, 58, 123, 34, 111, 107, 34, 58, 116, 114, 117, 101, 44, 34, 102, 97, 105, 108, 34, 58, 102, 97, 108, 115, 101, 44, 34, 110, 111, 110, 101, 34, 58, 110, 117, 108, 108, 44, 34, 118, 97, 108, 117, 101, 115, 34, 58, 91, 49, 44, 50, 50, 44, 51, 51, 51, 44, 52, 52, 52, 52, 44, 53, 53, 53, 53, 53, 93, 125, 125];

fn parse_json(input: &[i32; 144]) -> u64 {
    let n: i64 = 144;
    let mut i: i64 = 0;
    let mut tokens: u64 = 0;
    let mut sum: u64 = 0;
    let mut depth: i64 = 0;
    while i < n {
        let c = input[i as usize];
        if c == 123 || c == 91 {
            depth += 1;
            tokens += 1;
            i += 1;
        } else if c == 125 || c == 93 {
            depth -= 1;
            tokens += 1;
            i += 1;
        } else if c == 34 {
            i += 1;
            while i < n {
                if input[i as usize] == 34 { break; }
                sum = sum.wrapping_mul(31).wrapping_add(input[i as usize] as u64);
                i += 1;
            }
            if i < n { i += 1; }
            tokens += 1;
        } else if c >= 48 && c <= 57 {
            let mut value: u64 = 0;
            while i < n {
                let d = input[i as usize];
                if d < 48 || d > 57 { break; }
                value = value.wrapping_mul(10).wrapping_add((d - 48) as u64);
                i += 1;
            }
            sum = sum.wrapping_mul(17).wrapping_add(value);
            tokens += 1;
        } else if c == 116 || c == 102 || c == 110 {
            while i < n {
                let d = input[i as usize];
                if d < 97 || d > 122 { break; }
                sum = sum.wrapping_add(d as u64);
                i += 1;
            }
            tokens += 1;
        } else {
            i += 1;
        }
    }
    tokens.wrapping_mul(1000).wrapping_add(sum).wrapping_add((depth as u64).wrapping_mul(100000))
}

fn main() {
    let n = std::hint::black_box(120_000u64);
    let input = std::hint::black_box(&JSON_INPUT);
    let mut acc: u64 = 0;
    for _ in 0..n {
        acc = acc.wrapping_add(parse_json(input));
    }
    println!("{}", acc);
}
