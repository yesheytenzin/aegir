// Web server log analyser. See bench.agr.
use std::collections::HashMap;

struct Rng(u64);

impl Rng {
    fn below(&mut self, n: u64) -> u64 {
        self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (self.0 >> 33) % n
    }
}

struct Entry<'a> {
    client: &'a str,
    method: &'a str,
    path: &'a str,
    hour: i64,
    status: i64,
    bytes: i64,
    micros: i64,
}

fn make_path(rng: &mut Rng) -> String {
    match rng.below(10) {
        0..=3 => format!("/api/v1/users/{}", rng.below(20)),
        4..=6 => format!("/static/img/banner-{}.png", rng.below(25)),
        7..=8 => format!("/docs/chapter{}/index.html", rng.below(12)),
        _ => "/healthz".to_string(),
    }
}

fn make_line(rng: &mut Rng) -> String {
    let c = rng.below(20);
    let client = c * c + rng.below(40);
    let hour = rng.below(24);
    let minute = rng.below(60);
    let method = if rng.below(5) == 0 { "POST" } else { "GET" };
    let path = make_path(rng);
    let status = match rng.below(100) {
        0..=2 => 500,
        3..=9 => 404,
        10..=19 => 304,
        _ => 200,
    };
    let bytes = rng.below(50000);
    let micros = 100 + rng.below(90000);
    let (hi, lo) = (client / 256, client % 256);
    if rng.below(500) == 0 {
        return format!("10.0.{hi}.{lo} corrupt line");
    }
    format!("10.0.{hi}.{lo} [2026-05-14T{hour:02}:{minute:02}:00Z] \"{method} {path} HTTP/1.1\" {status} {bytes} {micros}")
}

struct Cursor<'a> {
    line: &'a str,
    pos: usize,
}

impl<'a> Cursor<'a> {
    fn take_until(&mut self, stop: u8, field: &'static str) -> Result<&'a str, &'static str> {
        let begin = self.pos;
        let bytes = self.line.as_bytes();
        while self.pos < bytes.len() {
            if bytes[self.pos] == stop {
                self.pos += 1;
                return Ok(&self.line[begin..self.pos - 1]);
            }
            self.pos += 1;
        }
        Err(field)
    }

    fn number(&mut self, stop: u8, field: &'static str) -> Result<i64, &'static str> {
        self.take_until(stop, field)?.parse().map_err(|_| field)
    }
}

fn parse_line(line: &str) -> Result<Entry<'_>, &'static str> {
    let mut c = Cursor { line, pos: 0 };
    let client = c.take_until(b' ', "client")?;
    c.take_until(b'T', "date")?;
    let hour = c.number(b':', "hour")?;
    c.take_until(b'"', "time")?;
    let method = c.take_until(b' ', "method")?;
    let path = c.take_until(b' ', "path")?;
    c.take_until(b' ', "protocol")?;
    let status = c.number(b' ', "status")?;
    let bytes = c.number(b' ', "bytes")?;
    let micros = line[c.pos..].parse().map_err(|_| "micros")?;
    Ok(Entry { client, method, path, hour, status, bytes, micros })
}

fn print_top(title: &str, m: &HashMap<&str, i64>, limit: usize) {
    let mut order: Vec<_> = m.iter().collect();
    order.sort_unstable_by(|a, b| b.1.cmp(a.1).then(a.0.cmp(b.0)));
    println!("{title} ({})", order.len());
    for (name, value) in order.into_iter().take(limit) {
        println!("  {value:>12} {name}");
    }
}

fn main() {
    let count: usize = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(2000);
    let mut rng = Rng(99);
    let mut lines = Vec::new();
    for _ in 0..count {
        lines.push(make_line(&mut rng));
    }
    let mut hits: HashMap<&str, i64> = HashMap::new();
    let mut volume: HashMap<&str, i64> = HashMap::new();
    let mut clients: HashMap<&str, i64> = HashMap::new();
    let mut errors: HashMap<&str, i64> = HashMap::new();
    let mut statuses: HashMap<i64, i64> = HashMap::new();
    let mut hours = [0i64; 24];
    let (mut posts, mut slowest, mut micros) = (0, 0, 0);
    for line in &lines {
        match parse_line(line) {
            Ok(e) => {
                *hits.entry(e.path).or_insert(0) += 1;
                *volume.entry(e.path).or_insert(0) += e.bytes;
                *clients.entry(e.client).or_insert(0) += 1;
                *statuses.entry(e.status).or_insert(0) += 1;
                hours[e.hour as usize] += 1;
                micros += e.micros;
                slowest = slowest.max(e.micros);
                if e.method == "POST" {
                    posts += 1;
                }
            }
            Err(field) => *errors.entry(field).or_insert(0) += 1,
        }
    }
    print_top("hits", &hits, 8);
    print_top("bytes", &volume, 5);
    print_top("clients", &clients, 8);
    print_top("rejected", &errors, 5);
    for status in 0..600 {
        if let Some(n) = statuses.get(&status) {
            println!("status {status} {n}");
        }
    }
    let mut peak = 0;
    for h in 1..24 {
        if hours[h] > hours[peak] {
            peak = h;
        }
    }
    println!("posts {posts} slowest {slowest} total {micros} peak {peak} {}", hours[peak]);
}
