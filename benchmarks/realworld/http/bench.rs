// HTTP/1.1 request parser, trie router and handlers. See bench.agr.

enum HttpError {
    BadRequestLine,
    BadVersion,
    BadHeader,
    BadLength,
    BadEscape,
}

struct Rng(u64);

impl Rng {
    fn below(&mut self, n: i64) -> i64 {
        self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (self.0 >> 33) as i64 % n
    }
}

struct Request<'a> {
    method: &'a str,
    path: &'a str,
    query: &'a str,
    headers: Vec<(&'a str, &'a str)>,
    body: &'a str,
}

#[derive(PartialEq, Clone, Copy)]
enum Kind {
    Literal,
    Param,
    Rest,
}

struct Node {
    segment: &'static str,
    kind: Kind,
    children: Vec<usize>,
    route: Option<usize>,
}

struct Router {
    nodes: Vec<Node>,
}

struct Reply {
    status: usize,
    kind: &'static str,
    body: String,
}

fn make_target(rng: &mut Rng) -> String {
    let id = rng.below(5000);
    match rng.below(12) {
        0..=2 => format!("/api/users/{id}"),
        3..=4 => format!("/api/users/{id}/posts/{}", rng.below(40)),
        5..=7 => {
            let escape = if rng.below(30) == 0 { "%G1" } else { "%C3%A9" };
            format!("/api/search?q=caf{escape}+number%20{id}&page={}&sort=asc", rng.below(9))
        }
        8..=9 if id % 2 == 0 => format!("/static/css/theme-{}/main.css?v={id}", id % 10),
        8..=9 => format!("/static/js/app.{}.js", id % 100),
        10 => "/health".to_string(),
        _ => format!("/unknown/{id}"),
    }
}

fn make_request(rng: &mut Rng) -> String {
    let roll = rng.below(100);
    let version = if roll == 0 { "HTTP/3" } else { "HTTP/1.1" };
    let host = if roll == 1 {
        "Host shop.example.com\r\n"
    } else {
        "Host: shop.example.com\r\nUser-Agent: load/1.0 (x86_64)\r\nAccept: */*\r\n"
    };
    if roll < 20 {
        let mut order = format!("sku=A-{}&qty={}&note=gift", rng.below(900), rng.below(12));
        if roll < 4 {
            order = "sku=missing".to_string();
        }
        let length = if roll == 5 { order.len() + 7 } else { order.len() };
        return format!("POST /api/orders {version}\r\n{host}content-length: {length}\r\n\r\n{order}");
    }
    let mut cookie = String::new();
    if roll % 3 == 0 {
        cookie = format!("Cookie: theme=dark; session=s{}\r\n", rng.below(10000));
    }
    if roll < 26 {
        return format!("DELETE /api/users/{} {version}\r\n{host}{cookie}\r\n", rng.below(5000));
    }
    if roll == 26 {
        return format!("GET\r\n{host}\r\n");
    }
    let tag = if roll % 5 == 0 { format!("If-None-Match: \"{roll}\"\r\n") } else { String::new() };
    format!("GET {} {version}\r\n{host}{tag}{cookie}\r\n", make_target(rng))
}

impl<'a> Request<'a> {
    fn parse(text: &'a str) -> Result<Request<'a>, HttpError> {
        let (line, mut rest) = text.split_once("\r\n").ok_or(HttpError::BadRequestLine)?;
        let (method, line) = line.split_once(' ').ok_or(HttpError::BadRequestLine)?;
        let (target, version) = line.split_once(' ').ok_or(HttpError::BadRequestLine)?;
        if method.is_empty() || !target.starts_with('/') {
            return Err(HttpError::BadRequestLine);
        }
        if version != "HTTP/1.1" {
            return Err(HttpError::BadVersion);
        }
        let (path, query) = target.split_once('?').unwrap_or((target, ""));
        let mut headers = Vec::new();
        loop {
            let (line, next) = rest.split_once("\r\n").ok_or(HttpError::BadHeader)?;
            rest = next;
            if line.is_empty() {
                break;
            }
            let (name, value) = line.split_once(':').ok_or(HttpError::BadHeader)?;
            if name.is_empty() {
                return Err(HttpError::BadHeader);
            }
            headers.push((name, value.trim()));
        }
        let r = Request { method, path, query, headers, body: rest };
        let length = r.header("Content-Length").map_or(Ok(0), |v| v.parse());
        if length != Ok(rest.len()) {
            return Err(HttpError::BadLength);
        }
        Ok(r)
    }

    fn header(&self, name: &str) -> Option<&'a str> {
        self.headers.iter().find(|(n, _)| n.eq_ignore_ascii_case(name)).map(|&(_, v)| v)
    }
}

fn form_value<'a>(form: &'a str, key: &str) -> Option<&'a str> {
    form.split('&').filter_map(|pair| pair.split_once('=')).find(|(k, _)| *k == key).map(|(_, v)| v)
}

fn decoded_sum(s: &str) -> Result<i64, HttpError> {
    let bytes = s.as_bytes();
    let hex = |i: usize| bytes.get(i).and_then(|&b| (b as char).to_digit(16)).ok_or(HttpError::BadEscape);
    let (mut sum, mut i) = (0, 0);
    while i < bytes.len() {
        let mut c = bytes[i] as u32;
        if c == '+' as u32 {
            c = 32;
        } else if c == '%' as u32 {
            c = hex(i + 1)? * 16 + hex(i + 2)?;
            i += 2;
        }
        sum = (sum * 33 + c as i64) % 1000003;
        i += 1;
    }
    Ok(sum)
}

impl Router {
    fn new() -> Router {
        Router { nodes: vec![Node { segment: "", kind: Kind::Literal, children: Vec::new(), route: None }] }
    }

    fn child(&mut self, parent: usize, segment: &'static str) -> usize {
        let found = self.nodes[parent].children.iter().copied().find(|&n| self.nodes[n].segment == segment);
        found.unwrap_or_else(|| {
            let kind = match segment.as_bytes().first() {
                Some(b':') => Kind::Param,
                Some(b'*') => Kind::Rest,
                _ => Kind::Literal,
            };
            let id = self.nodes.len();
            self.nodes.push(Node { segment, kind, children: Vec::new(), route: None });
            self.nodes[parent].children.push(id);
            id
        })
    }

    fn add(&mut self, method: &'static str, path: &'static str, route: usize) {
        let mut node = self.child(0, method);
        for segment in path[1..].split('/') {
            node = self.child(node, segment);
        }
        self.nodes[node].route = Some(route);
    }

    fn find<'a>(&self, parent: usize, path: Option<&'a str>, params: &mut Vec<&'a str>) -> Option<usize> {
        let Some(path) = path else { return self.nodes[parent].route };
        let (segment, next) = match path.split_once('/') {
            Some((segment, next)) => (segment, Some(next)),
            None => (path, None),
        };
        for &n in &self.nodes[parent].children {
            let node = &self.nodes[n];
            if node.kind == Kind::Rest {
                params.push(path);
                return node.route;
            }
            if node.kind == Kind::Param || node.segment == segment {
                if node.kind == Kind::Param {
                    params.push(segment);
                }
                if let Some(route) = self.find(n, next, params) {
                    return Some(route);
                }
                if node.kind == Kind::Param {
                    params.pop();
                }
            }
        }
        None
    }

    fn lookup<'a>(&self, r: &Request<'a>, params: &mut Vec<&'a str>) -> Option<usize> {
        params.clear();
        let method = self.nodes[0].children.iter().find(|&&n| self.nodes[n].segment == r.method)?;
        self.find(*method, Some(&r.path[1..]), params)
    }
}

fn reply(status: usize, body: String) -> Reply {
    Reply { status, kind: "application/json", body }
}

fn reject(e: HttpError) -> Reply {
    let reason = match e {
        HttpError::BadVersion => return reply(505, r#"{"error":"version not supported"}"#.to_string()),
        HttpError::BadRequestLine => "bad request line",
        HttpError::BadHeader => "bad header",
        HttpError::BadLength => "bad length",
        HttpError::BadEscape => "bad escape",
    };
    reply(400, format!(r#"{{"error":"{reason}"}}"#))
}

fn content_type(path: &str) -> &'static str {
    if path.ends_with(".css") {
        "text/css"
    } else if path.ends_with(".js") {
        "text/javascript"
    } else {
        "application/octet-stream"
    }
}

fn handle(route: Option<usize>, r: &Request, params: &[&str]) -> Reply {
    let number = |s: Option<&str>, fallback: i64| s.and_then(|p| p.parse().ok()).unwrap_or(fallback);
    let id = number(params.first().copied(), -1);
    match route {
        Some(0) => reply(200, r#"{"status":"ok"}"#.to_string()),
        Some(1) if id % 7 == 0 => reply(404, r#"{"error":"no such user"}"#.to_string()),
        Some(1) => {
            reply(200, format!(r#"{{"id":{id},"name":"user-{}","active":{}}}"#, id * 31 % 977, id % 2 == 0))
        }
        Some(2) => {
            let post = number(params.get(1).copied(), -1);
            reply(200, format!(r#"{{"user":{id},"post":{post},"likes":{}}}"#, id * post % 113))
        }
        Some(3) if !r.header("cookie").unwrap_or("").contains("session=") => {
            reply(401, r#"{"error":"sign in first"}"#.to_string())
        }
        Some(3) => reply(204, String::new()),
        Some(4) => {
            let quantity = number(form_value(r.body, "qty"), 0);
            let sku = form_value(r.body, "sku").unwrap_or("");
            if quantity < 1 {
                reply(422, format!(r#"{{"error":"bad quantity","sku":"{sku}"}}"#))
            } else {
                reply(201, format!(r#"{{"sku":"{sku}","qty":{quantity},"total":{}}}"#, quantity * 1995))
            }
        }
        Some(5) => {
            let page = number(form_value(r.query, "page"), 0);
            match decoded_sum(form_value(r.query, "q").unwrap_or("")) {
                Ok(sum) => reply(200, format!(r#"{{"page":{page},"hits":{},"token":"{sum:06x}"}}"#, sum % 50)),
                Err(e) => reject(e),
            }
        }
        Some(6) if r.header("if-none-match").is_some() => reply(304, String::new()),
        Some(6) => Reply { status: 200, kind: content_type(params[0]), body: format!("/* {} */", params[0]) },
        _ => reply(404, format!(r#"{{"error":"no route for {}"}}"#, r.path)),
    }
}

fn hash_text(h: u64, s: &str) -> u64 {
    s.bytes().fold(h, |h, b| (h ^ b as u64).wrapping_mul(1099511628211))
}

fn main() {
    let count: usize = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(2000);
    let mut t = Router::new();
    t.add("GET", "/health", 0);
    t.add("GET", "/api/users/:id", 1);
    t.add("GET", "/api/users/:id/posts/:post", 2);
    t.add("DELETE", "/api/users/:id", 3);
    t.add("POST", "/api/orders", 4);
    t.add("GET", "/api/search", 5);
    t.add("GET", "/static/*file", 6);
    let mut rng = Rng(8080);
    let mut statuses = [0usize; 600];
    let (mut h, mut received, mut sent) = (14695981039346656037, 0, 0);
    for _ in 0..count {
        let text = make_request(&mut rng);
        received += text.len();
        let mut params = Vec::new();
        let out = match Request::parse(&text) {
            Ok(r) => handle(t.lookup(&r, &mut params), &r, &params),
            Err(e) => reject(e),
        };
        let head = format!(
            "HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\n\r\n",
            out.status, out.kind, out.body.len()
        );
        h = hash_text(hash_text(h, &head), &out.body);
        sent += head.len() + out.body.len();
        statuses[out.status] += 1;
    }
    println!("received {received} sent {sent} hash {h}");
    for (status, n) in statuses.iter().enumerate().filter(|(_, n)| **n > 0) {
        println!("{status} {n}");
    }
}
