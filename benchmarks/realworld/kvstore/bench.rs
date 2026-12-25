// Ordered key-value store: B-tree index plus write-ahead log. See bench.agr.

const MAX_KEYS: usize = 31;
const FANOUT: usize = 32;
const RECORD: usize = 21;
const OP_PUT: u8 = 1;
const OP_DELETE: u8 = 2;

struct Node {
    count: usize,
    present: [bool; FANOUT],
    keys: [u64; FANOUT],
    values: [i64; FANOUT],
    kids: [i32; FANOUT],
}

impl Node {
    fn new() -> Node {
        Node { count: 0, present: [false; FANOUT], keys: [0; FANOUT], values: [0; FANOUT], kids: [-1; FANOUT] }
    }

    fn lower_bound(&self, key: u64) -> usize {
        let (mut lo, mut hi) = (0, self.count);
        while lo < hi {
            let mid = (lo + hi) / 2;
            if self.keys[mid] < key {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        lo
    }

    /// Open a gap at `i` for one more entry.
    fn shift(&mut self, i: usize) {
        self.keys.copy_within(i..self.count, i + 1);
        self.values.copy_within(i..self.count, i + 1);
        self.present.copy_within(i..self.count, i + 1);
        self.count += 1;
    }

    fn set(&mut self, i: usize, key: u64, value: i64, present: bool) {
        self.keys[i] = key;
        self.values[i] = value;
        self.present[i] = present;
    }
}

struct Scan {
    left: i64,
    seen: i64,
    sum: u64,
}

struct Tree {
    nodes: Vec<Node>,
    root: usize,
    live: i64,
}

impl Tree {
    fn new() -> Tree {
        Tree { nodes: vec![Node::new()], root: 0, live: 0 }
    }

    fn find(&mut self, key: u64) -> Option<(&mut Node, usize)> {
        let mut id = self.root as i32;
        while id >= 0 {
            let n = &self.nodes[id as usize];
            let i = n.lower_bound(key);
            if i < n.count && n.keys[i] == key {
                if n.present[i] {
                    return Some((&mut self.nodes[id as usize], i));
                }
                return None;
            }
            id = n.kids[i];
        }
        None
    }

    fn get(&mut self, key: u64) -> Option<i64> {
        self.find(key).map(|(n, i)| n.values[i])
    }

    fn split_child(&mut self, parent: usize, i: usize) {
        const HALF: usize = MAX_KEYS / 2;
        const MOVED: usize = MAX_KEYS - HALF - 1;
        let right_id = self.nodes.len() as i32;
        let left_id = self.nodes[parent].kids[i] as usize;
        let left = &mut self.nodes[left_id];
        let mut right = Node::new();
        right.keys[..MOVED].copy_from_slice(&left.keys[HALF + 1..MAX_KEYS]);
        right.values[..MOVED].copy_from_slice(&left.values[HALF + 1..MAX_KEYS]);
        right.present[..MOVED].copy_from_slice(&left.present[HALF + 1..MAX_KEYS]);
        right.kids[..=MOVED].copy_from_slice(&left.kids[HALF + 1..=MAX_KEYS]);
        left.count = HALF;
        right.count = MOVED;
        let (key, value, present) = (left.keys[HALF], left.values[HALF], left.present[HALF]);
        self.nodes.push(right);
        let p = &mut self.nodes[parent];
        p.kids.copy_within(i + 1..=p.count, i + 2);
        p.kids[i + 1] = right_id;
        p.shift(i);
        p.set(i, key, value, present);
    }

    fn put(&mut self, key: u64, value: i64) {
        if self.nodes[self.root].count == MAX_KEYS {
            let mut top = Node::new();
            top.kids[0] = self.root as i32;
            self.nodes.push(top);
            self.root = self.nodes.len() - 1;
            self.split_child(self.root, 0);
        }
        let mut id = self.root;
        loop {
            let n = &mut self.nodes[id];
            let i = n.lower_bound(key);
            if i < n.count && n.keys[i] == key {
                self.live += !n.present[i] as i64;
                n.set(i, key, value, true);
                return;
            }
            let kid = n.kids[i];
            if kid < 0 {
                n.shift(i);
                n.set(i, key, value, true);
                self.live += 1;
                return;
            }
            if self.nodes[kid as usize].count == MAX_KEYS {
                self.split_child(id, i);
            } else {
                id = kid as usize;
            }
        }
    }

    fn delete(&mut self, key: u64) -> bool {
        let Some((n, i)) = self.find(key) else { return false };
        n.present[i] = false;
        self.live -= 1;
        true
    }

    fn scan(&self, id: usize, low: u64, s: &mut Scan) {
        let n = &self.nodes[id];
        for i in n.lower_bound(low)..=n.count {
            if s.left <= 0 {
                break;
            }
            if n.kids[i] >= 0 {
                self.scan(n.kids[i] as usize, low, s);
            }
            if i < n.count && s.left > 0 && n.present[i] {
                let pair = n.keys[i].wrapping_mul(31).wrapping_add(n.values[i] as u64);
                s.sum = (s.sum ^ pair).wrapping_mul(1099511628211);
                s.seen += 1;
                s.left -= 1;
            }
        }
    }

    fn height(&self) -> usize {
        let mut height = 0;
        let mut id = self.root as i32;
        while id >= 0 {
            height += 1;
            id = self.nodes[id as usize].kids[0];
        }
        height
    }

    fn report(&self, name: &str) {
        let mut all = Scan { left: 1_000_000_000, seen: 0, sum: 14695981039346656037 };
        self.scan(self.root, 0, &mut all);
        println!(
            "{name}: live {} scanned {} nodes {} height {} sum {}",
            self.live, all.seen, self.nodes.len(), self.height(), all.sum
        );
    }
}

fn crc_table() -> [u32; 256] {
    std::array::from_fn(|i| (0..8).fold(i as u32, |c, _| if c & 1 == 1 { (c >> 1) ^ 0xedb88320 } else { c >> 1 }))
}

fn crc32(table: &[u32; 256], data: &[u8]) -> u32 {
    !data.iter().fold(!0u32, |c, &b| table[((c ^ b as u32) & 255) as usize] ^ (c >> 8))
}

fn log_append(log: &mut Vec<u8>, table: &[u32; 256], op: u8, key: u64, value: i64) {
    let begin = log.len();
    log.push(op);
    log.extend_from_slice(&key.to_le_bytes());
    log.extend_from_slice(&value.to_le_bytes());
    let crc = crc32(table, &log[begin..]);
    log.extend_from_slice(&crc.to_le_bytes());
}

fn recover(log: &[u8], table: &[u32; 256], t: &mut Tree) -> usize {
    let word = |b: &[u8]| u64::from_le_bytes(b.try_into().unwrap());
    let mut applied = 0;
    for r in log.chunks_exact(RECORD) {
        if crc32(table, &r[..RECORD - 4]).to_le_bytes() != r[RECORD - 4..] {
            break;
        }
        let key = word(&r[1..9]);
        if r[0] == OP_PUT {
            t.put(key, word(&r[9..17]) as i64);
        } else {
            t.delete(key);
        }
        applied += 1;
    }
    applied
}

fn workload(operations: i64, t: &mut Tree, log: &mut Vec<u8>, table: &[u32; 256]) {
    let mut state = 1234u64;
    let mut next = || {
        state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        state >> 33
    };
    let range = (operations / 2 + 16) as u64;
    let (mut hits, mut misses, mut deleted, mut sum) = (0, 0, 0, 0u64);
    for i in 0..operations {
        let roll = next() % 100;
        let key = (next() % range).wrapping_mul(11400714819323198485);
        if roll < 50 {
            if let Some(v) = t.get(key) {
                hits += 1;
                sum = sum.wrapping_mul(31).wrapping_add(v as u64);
            } else {
                misses += 1;
            }
        } else if roll < 85 {
            log_append(log, table, OP_PUT, key, i * 7);
            t.put(key, i * 7);
        } else if roll < 95 {
            log_append(log, table, OP_DELETE, key, 0);
            deleted += t.delete(key) as i64;
        } else {
            let mut s = Scan { left: 50, seen: 0, sum };
            t.scan(t.root, key, &mut s);
            sum = s.sum.wrapping_add(s.seen as u64);
        }
    }
    println!("hits {hits} misses {misses} deleted {deleted} sum {sum} log {}", log.len());
}

fn recover_store(name: &str, log: &[u8], table: &[u32; 256]) {
    let mut t = Tree::new();
    print!("applied {} ", recover(log, table, &mut t));
    t.report(name);
}

fn main() {
    let operations: i64 = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(4000);
    let table = crc_table();
    let mut log = Vec::new();
    let mut t = Tree::new();
    workload(operations, &mut t, &mut log, &table);
    t.report("store");
    recover_store("recovered", &log, &table);
    let bad = log.len() / RECORD / 2 * RECORD + 5;
    log[bad] ^= 1;
    recover_store("damaged", &log, &table);
}
