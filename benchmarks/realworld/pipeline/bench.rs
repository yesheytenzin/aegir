// Payment pipeline: threads connected by bounded channels. See bench.agr.
use std::sync::mpsc::{sync_channel, Receiver, SyncSender};
use std::sync::Mutex;
use std::thread;

const ACCOUNTS: usize = 4096;
const SHARDS: usize = 4;
const CHECKERS: usize = 3;
const QUEUE: usize = 256;
const ROUNDS: usize = 24;

struct Record {
    sequence: i64,
    from: usize,
    to: usize,
    cents: i64,
    seal: u64,
}

struct Payment {
    accepted: bool,
    from: usize,
    to: usize,
    cents: i64,
    fee: i64,
}

struct Summary {
    entries: i64,
    total: i64,
    richest: usize,
    hash: u64,
}

fn seal_of(sequence: i64, from: usize, to: usize, cents: i64) -> u64 {
    let mut h = 14695981039346656037 ^ sequence as u64;
    for _ in 0..ROUNDS {
        for v in [from as u64, to as u64, cents as u64] {
            h = (h ^ v).wrapping_mul(1099511628211);
        }
        h ^= h >> 29;
    }
    h
}

fn read_records(payments: i64, raw: SyncSender<Record>) {
    let mut state = 314u64;
    let mut below = |n: u64| {
        state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (state >> 33) % n
    };
    for sequence in 0..payments {
        let from = below(ACCOUNTS as u64) as usize;
        let to = below(ACCOUNTS as u64) as usize;
        let cents = 1 + below(100000) as i64;
        let seal = seal_of(sequence, from, to, cents) ^ (below(50) == 0) as u64;
        raw.send(Record { sequence, from, to, cents, seal }).unwrap();
    }
}

fn check_records(raw: &Mutex<Receiver<Record>>, checked: SyncSender<Payment>) {
    loop {
        let next = raw.lock().unwrap().recv();
        let Ok(r) = next else { return };
        let seal = seal_of(r.sequence, r.from, r.to, r.cents);
        let risky = r.cents > 90000 && seal % 16 == 0;
        let accepted = seal == r.seal && r.from != r.to && !risky;
        let fee = r.cents / 200 + (seal % 5) as i64;
        checked.send(Payment { accepted, from: r.from, to: r.to, cents: r.cents, fee }).unwrap();
    }
}

fn keep_ledger(shard: usize, entries: Receiver<(usize, i64)>) -> Summary {
    let mut balances = vec![0i64; ACCOUNTS / SHARDS];
    let mut count = 0;
    for (account, cents) in entries {
        balances[account / SHARDS] += cents;
        count += 1;
    }
    let best = *balances.iter().max().unwrap();
    Summary {
        entries: count,
        total: balances.iter().sum(),
        richest: balances.iter().position(|&b| b == best).unwrap() * SHARDS + shard,
        hash: balances.iter().fold(14695981039346656037, |h, &b| (h ^ b as u64).wrapping_mul(1099511628211)),
    }
}

fn main() {
    let payments: i64 = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(3000);
    let (raw_sender, raw) = sync_channel(QUEUE);
    let (checked_sender, checked) = sync_channel(QUEUE);
    let raw = Mutex::new(raw);
    let (mut rejected, mut fees) = (0, 0);
    let summaries: Vec<Summary> = thread::scope(|s| {
        s.spawn(move || read_records(payments, raw_sender));
        for _ in 0..CHECKERS {
            let (raw, sender) = (&raw, checked_sender.clone());
            s.spawn(move || check_records(raw, sender));
        }
        drop(checked_sender);
        let (senders, ledgers): (Vec<_>, Vec<_>) = (0..SHARDS)
            .map(|shard| {
                let (sender, entries) = sync_channel(QUEUE);
                (sender, s.spawn(move || keep_ledger(shard, entries)))
            })
            .unzip();
        for p in checked {
            if !p.accepted {
                rejected += 1;
                continue;
            }
            fees += p.fee;
            senders[p.from % SHARDS].send((p.from, -p.cents - p.fee)).unwrap();
            senders[p.to % SHARDS].send((p.to, p.cents)).unwrap();
        }
        drop(senders);
        ledgers.into_iter().map(|l| l.join().unwrap()).collect()
    });
    println!("payments {payments} rejected {rejected} fees {fees}");
    let entries: i64 = summaries.iter().map(|s| s.entries).sum();
    let total: i64 = summaries.iter().map(|s| s.total).sum();
    let mix = summaries.iter().enumerate().fold(0u64, |mix, (i, s)| {
        mix.wrapping_add((s.hash ^ s.richest as u64).wrapping_mul(i as u64 * 2 + 1))
    });
    println!("entries {entries} total {total} balanced {} mix {mix}", total == -fees);
}
