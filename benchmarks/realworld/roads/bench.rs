// Route finder: Dijkstra and A* on a generated road network. See bench.agr.

const INFINITE: i64 = 1_000_000_000_000;

struct Rng(u64);

impl Rng {
    fn below(&mut self, n: i64) -> i64 {
        self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (self.0 >> 33) as i64 % n
    }
}

struct Road {
    a: i32,
    b: i32,
    cost: i32,
}

#[derive(Clone, Copy, Default)]
struct Edge {
    target: i32,
    cost: i32,
}

struct Graph {
    side: i64,
    first: Vec<i32>,
    edges: Vec<Edge>,
}

/// Binary min-heap; written out so that ties pop in the same order everywhere.
#[derive(Default)]
struct Heap {
    data: Vec<(i64, i32)>,
}

impl Heap {
    fn push(&mut self, key: i64, node: i32) {
        let mut i = self.data.len();
        self.data.push((key, node));
        while i > 0 {
            let up = (i - 1) / 2;
            if self.data[up].0 <= key {
                break;
            }
            self.data[i] = self.data[up];
            i = up;
        }
        self.data[i] = (key, node);
    }

    fn pop(&mut self) -> Option<(i64, i32)> {
        let last = self.data.pop()?;
        let n = self.data.len();
        if n == 0 {
            return Some(last);
        }
        let top = self.data[0];
        let mut i = 0;
        loop {
            let mut child = i * 2 + 1;
            if child >= n {
                break;
            }
            if child + 1 < n && self.data[child + 1].0 < self.data[child].0 {
                child += 1;
            }
            if last.0 <= self.data[child].0 {
                break;
            }
            self.data[i] = self.data[child];
            i = child;
        }
        self.data[i] = last;
        Some(top)
    }
}

fn generate(side: i64) -> Vec<Road> {
    let mut rng = Rng(5);
    let mut roads = Vec::new();
    let mut add = |a: i64, b: i64, cost: i64| roads.push(Road { a: a as i32, b: b as i32, cost: cost as i32 });
    for y in 0..side {
        for x in 0..side {
            let n = y * side + x;
            if x + 1 < side && rng.below(100) < 88 {
                add(n, n + 1, 10 + rng.below(90));
            }
            if y + 1 < side && rng.below(100) < 88 {
                add(n, n + side, 10 + rng.below(90));
            }
        }
    }
    for _ in 0..side {
        let y = rng.below(side);
        let x = rng.below(side);
        let length = 1 + rng.below(side - x);
        if length < side - x {
            add(y * side + x, y * side + x + length, length * 10 + 5);
        }
    }
    roads
}

impl Graph {
    fn new(side: i64, roads: &[Road]) -> Graph {
        let mut first = vec![0i32; (side * side) as usize + 1];
        for r in roads {
            first[r.a as usize] += 1;
            first[r.b as usize] += 1;
        }
        let mut total = 0;
        for f in &mut first {
            total += *f;
            *f = total;
        }
        let mut edges = vec![Edge::default(); roads.len() * 2];
        for r in roads.iter().rev() {
            for (from, target) in [(r.a, r.b), (r.b, r.a)] {
                let slot = &mut first[from as usize];
                *slot -= 1;
                edges[*slot as usize] = Edge { target, cost: r.cost };
            }
        }
        Graph { side, first, edges }
    }

    fn estimate(&self, n: i64, goal: Option<i64>) -> i64 {
        goal.map_or(0, |goal| {
            10 * ((n % self.side - goal % self.side).abs() + (n / self.side - goal / self.side).abs())
        })
    }

    fn search(&self, source: i64, goal: Option<i64>, dist: &mut [i64], parent: &mut [i32]) -> (i64, i64) {
        dist.fill(INFINITE);
        parent.fill(-1);
        let (mut settled, mut pushed) = (0, 1);
        let mut heap = Heap::default();
        dist[source as usize] = 0;
        heap.push(self.estimate(source, goal), source as i32);
        while let Some((key, n)) = heap.pop() {
            let base = dist[n as usize];
            if key > base + self.estimate(n as i64, goal) {
                continue;
            }
            settled += 1;
            if goal == Some(n as i64) {
                break;
            }
            let row = self.first[n as usize] as usize..self.first[n as usize + 1] as usize;
            for e in &self.edges[row] {
                let through = base + e.cost as i64;
                if through < dist[e.target as usize] {
                    dist[e.target as usize] = through;
                    parent[e.target as usize] = n;
                    heap.push(through + self.estimate(e.target as i64, goal), e.target);
                    pushed += 1;
                }
            }
        }
        (settled, pushed)
    }
}

fn path_length(parent: &[i32], goal: usize) -> usize {
    let mut hops = 0;
    let mut n = parent[goal];
    while n >= 0 {
        hops += 1;
        n = parent[n as usize];
    }
    hops
}

fn main() {
    let side: i64 = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(60);
    let nodes = side * side;
    let roads = generate(side);
    let g = Graph::new(side, &roads);
    println!("nodes {nodes} roads {}", roads.len());
    drop(roads);
    let mut dist = vec![INFINITE; nodes as usize];
    let mut parent = vec![-1; nodes as usize];
    let (settled, pushed) = g.search(0, None, &mut dist, &mut parent);
    let (mut unreachable, mut farthest, mut sum) = (0, 0, 0u64);
    for (i, &d) in dist.iter().enumerate() {
        if d == INFINITE {
            unreachable += 1;
        } else {
            sum = sum.wrapping_mul(31).wrapping_add(d as u64);
            if d > dist[farthest] {
                farthest = i;
            }
        }
    }
    println!("dijkstra settled {settled} pushed {pushed} unreachable {unreachable} sum {sum}");
    println!("farthest {farthest} cost {} hops {}", dist[farthest], path_length(&parent, farthest));
    let mut rng = Rng(77);
    for _ in 0..8 {
        let from = rng.below(nodes);
        let to = rng.below(nodes);
        let (settled, _) = g.search(from, Some(to), &mut dist, &mut parent);
        let d = dist[to as usize];
        if d == INFINITE {
            println!("route {from} to {to}: none, settled {settled}");
        } else {
            println!("route {from} to {to}: cost {d} hops {} settled {settled}", path_length(&parent, to as usize));
        }
    }
}
