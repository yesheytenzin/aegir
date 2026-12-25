// Order matching engine: price-time priority limit order book. See bench.agr.

const LEVELS: usize = 4096;
const NONE: i32 = -1;

struct Order {
    price: i32,
    left: i32,
    next: i32,
    prev: i32,
    buy: bool,
}

#[derive(Clone)]
struct Level {
    head: i32,
    tail: i32,
    depth: i64,
}

struct Book {
    best_bid: i64,
    best_ask: i64,
    open: i64,
    trades: i64,
    volume: i64,
    notional: i64,
    tape: u64,
    orders: Vec<Order>,
    levels: Vec<Level>,
}

#[derive(Default)]
struct Stats {
    limits: i64,
    markets: i64,
    cancels: i64,
    amends: i64,
    stale: i64,
}

struct Rng(u64);

impl Rng {
    fn below(&mut self, n: i64) -> i64 {
        self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (self.0 >> 33) as i64 % n
    }
}

impl Book {
    fn new() -> Book {
        Book {
            best_bid: -1,
            best_ask: LEVELS as i64,
            open: 0,
            trades: 0,
            volume: 0,
            notional: 0,
            tape: 14695981039346656037,
            orders: Vec::new(),
            levels: vec![Level { head: NONE, tail: NONE, depth: 0 }; LEVELS],
        }
    }

    fn rest(&mut self, buy: bool, price: i64, quantity: i32) {
        let id = self.orders.len() as i32;
        let l = &mut self.levels[price as usize];
        self.orders.push(Order { price: price as i32, left: quantity, next: NONE, prev: l.tail, buy });
        if l.tail == NONE {
            l.head = id;
        } else {
            self.orders[l.tail as usize].next = id;
        }
        l.tail = id;
        l.depth += quantity as i64;
        self.open += 1;
        if buy {
            self.best_bid = self.best_bid.max(price);
        } else {
            self.best_ask = self.best_ask.min(price);
        }
    }

    fn remove(&mut self, id: usize) {
        let Order { price, left, next, prev, buy } = self.orders[id];
        let l = &mut self.levels[price as usize];
        if prev == NONE {
            l.head = next;
        } else {
            self.orders[prev as usize].next = next;
        }
        if next == NONE {
            l.tail = prev;
        } else {
            self.orders[next as usize].prev = prev;
        }
        l.depth -= left as i64;
        self.orders[id].left = 0;
        self.open -= 1;
        while buy && self.best_bid >= 0 && self.levels[self.best_bid as usize].head == NONE {
            self.best_bid -= 1;
        }
        while !buy && self.best_ask < LEVELS as i64 && self.levels[self.best_ask as usize].head == NONE {
            self.best_ask += 1;
        }
    }

    fn crosses(&self, buy: bool, limit: i64) -> bool {
        if buy {
            self.best_ask < LEVELS as i64 && self.best_ask <= limit
        } else {
            self.best_bid >= 0 && self.best_bid >= limit
        }
    }

    fn fill(&mut self, buy: bool, limit: i64, mut quantity: i32) -> i32 {
        while quantity > 0 && self.crosses(buy, limit) {
            let price = if buy { self.best_ask } else { self.best_bid };
            let maker = self.levels[price as usize].head as usize;
            let available = self.orders[maker].left;
            let fill = available.min(quantity);
            quantity -= fill;
            self.trades += 1;
            self.volume += fill as i64;
            self.notional += fill as i64 * price;
            let event = (maker as u64) << 24 ^ (price as u64) << 10 ^ fill as u64;
            self.tape = (self.tape ^ event).wrapping_mul(1099511628211);
            if fill == available {
                self.remove(maker);
            } else {
                self.orders[maker].left -= fill;
                self.levels[price as usize].depth -= fill as i64;
            }
        }
        quantity
    }

    fn submit(&mut self, buy: bool, price: i64, quantity: i32) {
        let unfilled = self.fill(buy, price, quantity);
        if unfilled > 0 {
            self.rest(buy, price, unfilled);
        }
    }

    fn replay(&mut self, messages: i64) -> Stats {
        let mut rng = Rng(2024);
        let mut s = Stats::default();
        let last = LEVELS as i64 - 1;
        let mut middle = LEVELS as i64 / 2;
        for _ in 0..messages {
            middle = (middle + rng.below(3) - 1).clamp(200, LEVELS as i64 - 200);
            let roll = rng.below(100);
            let buy = rng.below(2) == 0;
            let quantity = 1 + rng.below(100) as i32;
            let offset = rng.below(12) * rng.below(12);
            let price = if buy { middle - offset + 6 } else { middle + offset - 6 };
            if roll < 50 {
                s.limits += 1;
                self.submit(buy, price, quantity);
            } else if roll < 56 {
                s.markets += 1;
                self.fill(buy, if buy { last } else { 0 }, quantity * 3);
            } else if roll < 60 {
                s.markets += 1;
                self.fill(buy, price, quantity);
            } else {
                let id = self.orders.len() as i64 - 1 - rng.below(2000);
                if id < 0 || self.orders[id as usize].left == 0 {
                    s.stale += 1;
                } else if roll < 90 {
                    s.cancels += 1;
                    self.remove(id as usize);
                } else {
                    s.amends += 1;
                    let side = self.orders[id as usize].buy;
                    let moved = self.orders[id as usize].price as i64 + rng.below(5) - 2;
                    self.remove(id as usize);
                    self.submit(side, moved, quantity);
                }
            }
        }
        s
    }

    fn audit(&self) -> bool {
        let mut seen = 0;
        for (level, l) in self.levels.iter().enumerate() {
            let (mut total, mut before, mut id) = (0, NONE, l.head);
            while id != NONE {
                let o = &self.orders[id as usize];
                if o.prev != before || o.price as usize != level || o.left <= 0 {
                    return false;
                }
                total += o.left as i64;
                seen += 1;
                before = id;
                id = o.next;
            }
            if l.tail != before || l.depth != total {
                return false;
            }
        }
        seen == self.open && self.best_bid < self.best_ask
    }

    fn print_side(&self, name: &str, mut level: i64, step: i64) {
        let mut shown = 0;
        while (0..LEVELS as i64).contains(&level) && shown < 5 {
            let depth = self.levels[level as usize].depth;
            if depth > 0 {
                println!("  {name} {level:>5} {depth:>8}");
                shown += 1;
            }
            level += step;
        }
    }
}

fn main() {
    let messages: i64 = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(5000);
    let mut b = Book::new();
    let s = b.replay(messages);
    println!("limits {} markets {} cancels {} amends {} stale {}", s.limits, s.markets, s.cancels, s.amends, s.stale);
    println!("trades {} volume {} notional {} tape {}", b.trades, b.volume, b.notional, b.tape);
    println!("open {} audit {}", b.open, b.audit());
    b.print_side("ask", b.best_ask, 1);
    b.print_side("bid", b.best_bid, -1);
}
