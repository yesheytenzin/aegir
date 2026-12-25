// Ray tracer with a worker pool. See bench.agr.
use std::ops::{Add, Mul, Sub};
use std::sync::{mpsc, Mutex};
use std::thread;

const WORKERS: usize = 4;
const SPAN: usize = 16;
const SPHERES: usize = 48;
const MAX_BOUNCES: usize = 4;
const FAR: f64 = 1000000000.0;

#[derive(Clone, Copy)]
struct Vec3 {
    x: f64,
    y: f64,
    z: f64,
}

struct Sphere {
    center: Vec3,
    radius: f64,
    color: Vec3,
    mirror: f64,
}

struct Span {
    start: usize,
    pixels: [u32; SPAN],
}

fn vec3(x: f64, y: f64, z: f64) -> Vec3 {
    Vec3 { x, y, z }
}

impl Add for Vec3 {
    type Output = Vec3;
    fn add(self, b: Vec3) -> Vec3 {
        vec3(self.x + b.x, self.y + b.y, self.z + b.z)
    }
}

impl Sub for Vec3 {
    type Output = Vec3;
    fn sub(self, b: Vec3) -> Vec3 {
        vec3(self.x - b.x, self.y - b.y, self.z - b.z)
    }
}

impl Mul<f64> for Vec3 {
    type Output = Vec3;
    fn mul(self, k: f64) -> Vec3 {
        vec3(self.x * k, self.y * k, self.z * k)
    }
}

impl Vec3 {
    fn dot(self, b: Vec3) -> f64 {
        self.x * b.x + self.y * b.y + self.z * b.z
    }

    fn normalize(self) -> Vec3 {
        self * (1.0 / square_root(self.dot(self)))
    }
}

fn square_root(x: f64) -> f64 {
    if x <= 0.0 {
        return 0.0;
    }
    let mut guess = if x > 1.0 { x } else { 1.0 };
    for _ in 0..64 {
        let better = 0.5 * (guess + x / guess);
        if better >= guess {
            break;
        }
        guess = better;
    }
    guess
}

fn build_scene() -> Vec<Sphere> {
    let mut state = 42u64;
    let mut unit = || {
        state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        ((state >> 33) % 1000000) as f64 / 1000000.0
    };
    let sphere = |i: usize| {
        let radius = 0.3 + unit() * 0.5;
        let x = (i % 8) as f64 * 1.7 - 6.0 + unit();
        let z = (i / 8) as f64 * 1.9 + unit();
        let mut shade = || 0.2 + unit() * 0.8;
        let color = vec3(shade(), shade(), shade());
        Sphere { center: vec3(x, radius, z), radius, color, mirror: unit() * 0.7 }
    };
    (0..SPHERES).map(sphere).collect()
}

fn nearest(scene: &[Sphere], origin: Vec3, dir: Vec3) -> (f64, Option<&Sphere>) {
    let mut best = (FAR, None);
    for s in scene {
        let to = s.center - origin;
        let middle = to.dot(dir);
        let inside = middle * middle - to.dot(to) + s.radius * s.radius;
        if inside > 0.0 {
            let half = square_root(inside);
            let mut distance = middle - half;
            if distance < 0.0001 {
                distance = middle + half;
            }
            if distance > 0.0001 && distance < best.0 {
                best = (distance, Some(s));
            }
        }
    }
    best
}

fn channel_byte(v: f64) -> u32 {
    if v >= 1.0 { 255 } else { (v * 255.0) as u32 }
}

fn trace(scene: &[Sphere], mut origin: Vec3, mut dir: Vec3, light: Vec3) -> u32 {
    let mut sum = vec3(0.0, 0.0, 0.0);
    let mut weight = 1.0;
    for _ in 0..MAX_BOUNCES {
        let (distance, sphere) = nearest(scene, origin, dir);
        let floor = if dir.y < -0.0001 { -origin.y / dir.y } else { FAR };
        if sphere.is_none() && floor >= 1000.0 {
            let sky = 0.5 * (dir.y + 1.0);
            sum = sum + vec3(1.0 - sky * 0.5, 1.0 - sky * 0.3, 1.0) * weight;
            break;
        }
        let (point, normal, color, mirror) = match sphere {
            Some(s) if floor >= distance => {
                let point = origin + dir * distance;
                (point, (point - s.center).normalize(), s.color, s.mirror)
            }
            _ => {
                let point = origin + dir * floor;
                let square = (point.x + 1000.0) as i64 + (point.z + 1000.0) as i64;
                let color = if square % 2 == 0 { vec3(0.2, 0.3, 0.2) } else { vec3(0.9, 0.9, 0.9) };
                (point, vec3(0.0, 1.0, 0.0), color, 0.1)
            }
        };
        let start = point + normal * 0.001;
        let mut bright = 0.15;
        let facing = normal.dot(light);
        if facing > 0.0 && nearest(scene, start, light).1.is_none() {
            bright += 0.85 * facing;
        }
        sum = sum + color * (weight * bright * (1.0 - mirror));
        weight *= mirror;
        if weight < 0.01 {
            break;
        }
        dir = dir + normal * (-2.0 * dir.dot(normal));
        origin = start;
    }
    channel_byte(sum.x) << 16 | channel_byte(sum.y) << 8 | channel_byte(sum.z)
}

fn worker(width: usize, height: usize, rows: &Mutex<mpsc::Receiver<usize>>, spans: mpsc::SyncSender<Span>) {
    let scene = build_scene();
    let light = vec3(-0.5, 0.8, -0.4).normalize();
    loop {
        let next = rows.lock().unwrap().recv();
        let Ok(y) = next else { return };
        for left in (0..width).step_by(SPAN) {
            let pixels = std::array::from_fn(|i| {
                let u = ((left + i) as f64 + 0.5) / width as f64 - 0.5;
                let v = 0.5 - (y as f64 + 0.5) / height as f64;
                let aim = vec3(u * 1.6, v * 0.9 - 0.25, 1.0);
                trace(&scene, vec3(0.0, 2.6, -6.0), aim.normalize(), light)
            });
            spans.send(Span { start: y * width + left, pixels }).unwrap();
        }
    }
}

fn main() {
    let width: usize = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(64) / SPAN * SPAN;
    let height = width * 9 / 16;
    let mut image = vec![0u32; width * height];
    let (row_sender, rows) = mpsc::sync_channel(16);
    let (span_sender, spans) = mpsc::sync_channel::<Span>(256);
    let rows = Mutex::new(rows);
    thread::scope(|s| {
        for _ in 0..WORKERS {
            let sender = span_sender.clone();
            let rows = &rows;
            s.spawn(move || worker(width, height, rows, sender));
        }
        drop(span_sender);
        s.spawn(move || (0..height).for_each(|y| row_sender.send(y).unwrap()));
        for span in spans {
            image[span.start..span.start + SPAN].copy_from_slice(&span.pixels);
        }
    });
    let hash = image.iter().fold(14695981039346656037u64, |h, &p| (h ^ p as u64).wrapping_mul(1099511628211));
    println!("{width}x{height} workers {WORKERS} hash {hash}");
    for row in 0..18 {
        let shade = |column: usize| {
            let p = image[row * height / 18 * width + column * width / 64];
            b" .:-=+*#%@"[(((p >> 16) + (p >> 8 & 255) + (p & 255)) * 10 / 766) as usize] as char
        };
        println!("{}", (0..64).map(shade).collect::<String>());
    }
}
