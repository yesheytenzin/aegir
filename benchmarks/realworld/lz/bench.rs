// LZ77 compressor with hash chains. See bench.agr.

const HASH_SIZE: usize = 32768;
const WINDOW: usize = 65535;
const MIN_MATCH: usize = 4;
const MAX_CHAIN: usize = 32;

fn generate(size: usize) -> Vec<u8> {
    let mut state = 31u64;
    let mut below = |n: u64| {
        state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        ((state >> 33) % n) as usize
    };
    let mut letters = Vec::new();
    let mut starts = Vec::new();
    for _ in 0..1024 {
        starts.push(letters.len());
        for _ in 0..3 + below(8) {
            letters.push(b'a' + below(26) as u8);
        }
        letters.push(b' ');
    }
    starts.push(letters.len());
    let mut out: Vec<u8> = Vec::new();
    while out.len() < size {
        let kind = below(100);
        if kind < 2 && out.len() > 1000 {
            let from = out.len() - 1 - below(900);
            for i in 0..20 + below(200) {
                out.push(out[from + i]);
            }
        } else if kind < 4 {
            for _ in 0..24 {
                out.push(below(256) as u8);
            }
        } else {
            let a = below(32);
            let word = a * below(32);
            out.extend_from_slice(&letters[starts[word]..starts[word + 1]]);
        }
    }
    out
}

fn hash4(src: &[u8], i: usize) -> usize {
    let word = u32::from_le_bytes([src[i], src[i + 1], src[i + 2], src[i + 3]]);
    (word.wrapping_mul(2654435761) >> 17) as usize
}

fn put_length(out: &mut Vec<u8>, mut extra: usize) {
    while extra >= 255 {
        out.push(255);
        extra -= 255;
    }
    out.push(extra as u8);
}

fn put_sequence(out: &mut Vec<u8>, literals: &[u8], found: Option<(usize, usize)>) {
    let extra = found.map_or(0, |(_, length)| length - MIN_MATCH);
    let (high, low) = (literals.len().min(15), extra.min(15));
    out.push((high * 16 + low) as u8);
    if high == 15 {
        put_length(out, literals.len() - 15);
    }
    out.extend_from_slice(literals);
    if let Some((offset, _)) = found {
        out.extend_from_slice(&(offset as u16).to_le_bytes());
        if low == 15 {
            put_length(out, extra - 15);
        }
    }
}

fn compress(src: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    let mut head = vec![-1i32; HASH_SIZE];
    let mut prev = vec![-1i32; WINDOW + 1];
    let n = src.len();
    let (mut anchor, mut pos) = (0, 0);
    while pos + MIN_MATCH <= n {
        let mut candidate = head[hash4(src, pos)];
        let (mut best, mut best_at) = (0, 0);
        let mut tries = MAX_CHAIN;
        while candidate >= 0 && pos - candidate as usize <= WINDOW && tries > 0 {
            let c = candidate as usize;
            if pos + best < n && src[c + best] == src[pos + best] {
                let mut len = 0;
                while pos + len < n && src[c + len] == src[pos + len] {
                    len += 1;
                }
                if len > best {
                    best = len;
                    best_at = c;
                }
            }
            candidate = prev[c & WINDOW];
            tries -= 1;
        }
        let mut step = 1;
        if best >= MIN_MATCH {
            put_sequence(&mut out, &src[anchor..pos], Some((pos - best_at, best)));
            step = best;
            anchor = pos + best;
        }
        for p in pos..pos + step {
            if p + MIN_MATCH <= n {
                let slot = hash4(src, p);
                prev[p & WINDOW] = head[slot];
                head[slot] = p as i32;
            }
        }
        pos += step;
    }
    put_sequence(&mut out, &src[anchor..], None);
    out
}

struct Reader<'a> {
    src: &'a [u8],
    pos: usize,
}

impl Reader<'_> {
    fn byte(&mut self) -> usize {
        let b = self.src[self.pos];
        self.pos += 1;
        b as usize
    }

    fn length(&mut self, base: usize) -> usize {
        let mut total = base;
        if base == 15 {
            loop {
                let b = self.byte();
                total += b;
                if b != 255 {
                    break;
                }
            }
        }
        total
    }
}

fn decompress(src: &[u8]) -> Vec<u8> {
    let mut out: Vec<u8> = Vec::new();
    let mut r = Reader { src, pos: 0 };
    while r.pos < src.len() {
        let token = r.byte();
        for _ in 0..r.length(token >> 4) {
            out.push(r.byte() as u8);
        }
        if r.pos >= src.len() {
            break;
        }
        let offset = r.byte() + (r.byte() << 8);
        let from = out.len() - offset;
        for i in 0..r.length(token & 15) + MIN_MATCH {
            out.push(out[from + i]);
        }
    }
    out
}

fn fnv(data: &[u8]) -> u64 {
    data.iter().fold(14695981039346656037, |h, &b| (h ^ b as u64).wrapping_mul(1099511628211))
}

fn main() {
    let kib: usize = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(32);
    let src = generate(kib * 1024);
    let packed = compress(&src);
    let back = decompress(&packed);
    println!("input {} packed {} hash {}", src.len(), packed.len(), fnv(&packed));
    println!("round trip {}", src == back);
}
