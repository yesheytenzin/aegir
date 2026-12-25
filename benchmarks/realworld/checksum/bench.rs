// SHA-256 and CRC-32 over a generated buffer. See bench.agr.

const K: [u32; 64] = [
    1116352408, 1899447441, 3049323471, 3921009573, 961987163, 1508970993, 2453635748, 2870763221,
    3624381080, 310598401, 607225278, 1426881987, 1925078388, 2162078206, 2614888103, 3248222580,
    3835390401, 4022224774, 264347078, 604807628, 770255983, 1249150122, 1555081692, 1996064986,
    2554220882, 2821834349, 2952996808, 3210313671, 3336571891, 3584528711, 113926993, 338241895,
    666307205, 773529912, 1294757372, 1396182291, 1695183700, 1986661051, 2177026350, 2456956037,
    2730485921, 2820302411, 3259730800, 3345764771, 3516065817, 3600352804, 4094571909, 275423344,
    430227734, 506948616, 659060556, 883997877, 958139571, 1322822218, 1537002063, 1747873779,
    1955562222, 2024104815, 2227730452, 2361852424, 2428436474, 2756734187, 3204031479, 3329325298,
];

fn sha_block(st: &mut [u32; 8], w: &mut [u32; 64]) {
    for i in 16..64 {
        let (x, y) = (w[i - 15], w[i - 2]);
        let s0 = x.rotate_right(7) ^ x.rotate_right(18) ^ (x >> 3);
        let s1 = y.rotate_right(17) ^ y.rotate_right(19) ^ (y >> 10);
        w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
    }
    let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = *st;
    for i in 0..64 {
        let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let ch = (e & f) ^ (!e & g);
        let t1 = h.wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
        let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let maj = (a & b) ^ (a & c) ^ (b & c);
        let t2 = s0.wrapping_add(maj);
        h = g;
        g = f;
        f = e;
        e = d.wrapping_add(t1);
        d = c;
        c = b;
        b = a;
        a = t1.wrapping_add(t2);
    }
    for (s, v) in st.iter_mut().zip([a, b, c, d, e, f, g, h]) {
        *s = s.wrapping_add(v);
    }
}

fn padded_byte(data: &[u8], total: usize, i: usize) -> u32 {
    let len = data.len();
    if i < len {
        data[i] as u32
    } else if i == len {
        128
    } else if i < total - 8 {
        0
    } else {
        ((len as u64 * 8) >> ((total - 1 - i) * 8)) as u32 & 255
    }
}

fn sha256(data: &[u8]) -> [u32; 8] {
    let mut st: [u32; 8] = [
        1779033703, 3144134277, 1013904242, 2773480762, 1359893119, 2600822924, 528734635, 1541459225,
    ];
    let mut w = [0u32; 64];
    let len = data.len();
    let whole = len / 64 * 64;
    for block in data[..whole].chunks_exact(64) {
        for (i, p) in block.chunks_exact(4).enumerate() {
            w[i] = u32::from_be_bytes([p[0], p[1], p[2], p[3]]);
        }
        sha_block(&mut st, &mut w);
    }
    let total = ((len + 8) / 64 + 1) * 64;
    for q in (whole..total).step_by(64) {
        for i in 0..16 {
            w[i] = (0..4).fold(0, |word, j| word << 8 | padded_byte(data, total, q + i * 4 + j));
        }
        sha_block(&mut st, &mut w);
    }
    st
}

fn crc32(table: &[u32; 256], data: &[u8]) -> u32 {
    let mut c = 0xffff_ffffu32;
    for &b in data {
        c = table[((c ^ b as u32) & 255) as usize] ^ (c >> 8);
    }
    !c
}

fn main() {
    let records: usize = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(4);
    let n = records * 4096;
    let mut rng = 2024u64;
    let mut data: Vec<u8> = Vec::new();
    for _ in 0..n {
        rng = rng.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        data.push((rng >> 33) as u8);
    }
    let mut table = [0u32; 256];
    for i in 0..256u32 {
        let mut c = i;
        for _ in 0..8 {
            c = if c & 1 == 1 { (c >> 1) ^ 0xedb88320 } else { c >> 1 };
        }
        table[i as usize] = c;
    }
    let digest = sha256(&data);
    for d in digest {
        print!("{d:08x}");
    }
    println!("\n{:08x}", crc32(&table, &data));
    let mut mix = 0u32;
    for rec in data.chunks(4096) {
        mix = mix.wrapping_mul(31) ^ sha256(rec)[0] ^ crc32(&table, rec);
    }
    println!("{mix}");
}
