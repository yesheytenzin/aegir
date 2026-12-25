// JSON parser, validator and serializer. See bench.agr.

const MAX_DEPTH: i32 = 64;

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Null,
    False,
    True,
    Number,
    String,
    Array,
    Object,
}

enum JsonError {
    Eof(usize),
    BadByte(usize, u8),
    BadEscape(usize),
    BadNumber(usize),
    TooDeep(usize),
    Trailing(usize),
}

struct Node {
    kind: Kind,
    first: i32,
    next: i32,
    start: u32,
    len: u32,
}

struct Parser<'a> {
    src: &'a [u8],
    pos: usize,
    nodes: Vec<Node>,
    text: Vec<u8>,
}

type Parsed = Result<i32, JsonError>;

impl<'a> Parser<'a> {
    fn new(src: &'a [u8]) -> Self {
        Parser { src, pos: 0, nodes: Vec::new(), text: Vec::new() }
    }

    fn add_node(&mut self, kind: Kind) -> i32 {
        self.nodes.push(Node { kind, first: -1, next: -1, start: self.text.len() as u32, len: 0 });
        self.nodes.len() as i32 - 1
    }

    fn peek(&self) -> Option<u8> {
        self.src.get(self.pos).copied()
    }

    fn skip_ws(&mut self) {
        while let Some(b' ' | b'\n' | b'\r' | b'\t') = self.peek() {
            self.pos += 1;
        }
    }

    fn unexpected(&self) -> JsonError {
        match self.peek() {
            Some(c) => JsonError::BadByte(self.pos, c),
            None => JsonError::Eof(self.pos),
        }
    }

    fn word(&mut self, word: &[u8], kind: Kind) -> Parsed {
        for &w in word {
            if self.peek() != Some(w) {
                return Err(self.unexpected());
            }
            self.pos += 1;
        }
        Ok(self.add_node(kind))
    }

    fn digits(&mut self) -> usize {
        let from = self.pos;
        while matches!(self.peek(), Some(b'0'..=b'9')) {
            self.pos += 1;
        }
        self.pos - from
    }

    fn number(&mut self) -> Parsed {
        let begin = self.pos;
        if self.peek() == Some(b'-') {
            self.pos += 1;
        }
        let lead = self.peek();
        let n = self.digits();
        if n == 0 || (lead == Some(b'0') && n > 1) {
            return Err(JsonError::BadNumber(begin));
        }
        if self.peek() == Some(b'.') {
            self.pos += 1;
            if self.digits() == 0 {
                return Err(JsonError::BadNumber(begin));
            }
        }
        if let Some(b'e' | b'E') = self.peek() {
            self.pos += 1;
            if let Some(b'+' | b'-') = self.peek() {
                self.pos += 1;
            }
            if self.digits() == 0 {
                return Err(JsonError::BadNumber(begin));
            }
        }
        let id = self.add_node(Kind::Number);
        self.text.extend_from_slice(&self.src[begin..self.pos]);
        self.nodes[id as usize].len = (self.pos - begin) as u32;
        Ok(id)
    }

    fn push_utf8(&mut self, cp: u32) {
        if cp < 0x80 {
            self.text.push(cp as u8);
        } else if cp < 0x800 {
            self.text.push((0xc0 | cp >> 6) as u8);
            self.text.push((0x80 | (cp & 63)) as u8);
        } else {
            self.text.push((0xe0 | cp >> 12) as u8);
            self.text.push((0x80 | (cp >> 6 & 63)) as u8);
            self.text.push((0x80 | (cp & 63)) as u8);
        }
    }

    fn escape(&mut self) -> Result<(), JsonError> {
        let begin = self.pos;
        self.pos += 1;
        let c = self.peek();
        self.pos += 1;
        let plain = match c {
            Some(c @ (b'"' | b'\\' | b'/')) => c as u32,
            Some(b'n') => 10,
            Some(b't') => 9,
            Some(b'r') => 13,
            Some(b'b') => 8,
            Some(b'f') => 12,
            Some(b'u') => {
                let mut v = 0;
                for _ in 0..4 {
                    let digit = self.peek().and_then(|c| (c as char).to_digit(16));
                    v = v * 16 + digit.ok_or(JsonError::BadEscape(begin))?;
                    self.pos += 1;
                }
                v
            }
            _ => return Err(JsonError::BadEscape(begin)),
        };
        self.push_utf8(plain);
        Ok(())
    }

    fn string(&mut self) -> Parsed {
        if self.peek() != Some(b'"') {
            return Err(self.unexpected());
        }
        self.pos += 1;
        let id = self.add_node(Kind::String);
        loop {
            match self.peek() {
                Some(b'"') => break,
                Some(b'\\') => self.escape()?,
                Some(c) if c >= 32 => {
                    self.text.push(c);
                    self.pos += 1;
                }
                _ => return Err(self.unexpected()),
            }
        }
        self.pos += 1;
        let node = &mut self.nodes[id as usize];
        node.len = self.text.len() as u32 - node.start;
        Ok(id)
    }

    fn link(&mut self, parent: i32, last: i32, child: i32) -> i32 {
        if last < 0 {
            self.nodes[parent as usize].first = child;
        } else {
            self.nodes[last as usize].next = child;
        }
        child
    }

    fn array(&mut self, depth: i32) -> Parsed {
        let id = self.add_node(Kind::Array);
        self.pos += 1;
        self.skip_ws();
        if self.peek() == Some(b']') {
            self.pos += 1;
            return Ok(id);
        }
        let mut last = -1;
        loop {
            let child = self.value(depth + 1)?;
            last = self.link(id, last, child);
            self.skip_ws();
            let c = self.peek();
            if c != Some(b',') && c != Some(b']') {
                return Err(self.unexpected());
            }
            self.pos += 1;
            if c == Some(b']') {
                return Ok(id);
            }
        }
    }

    fn object(&mut self, depth: i32) -> Parsed {
        let id = self.add_node(Kind::Object);
        self.pos += 1;
        self.skip_ws();
        if self.peek() == Some(b'}') {
            self.pos += 1;
            return Ok(id);
        }
        let mut last = -1;
        loop {
            self.skip_ws();
            let key = self.string()?;
            last = self.link(id, last, key);
            self.skip_ws();
            if self.peek() != Some(b':') {
                return Err(self.unexpected());
            }
            self.pos += 1;
            let value = self.value(depth + 1)?;
            last = self.link(id, last, value);
            self.skip_ws();
            let c = self.peek();
            if c != Some(b',') && c != Some(b'}') {
                return Err(self.unexpected());
            }
            self.pos += 1;
            if c == Some(b'}') {
                return Ok(id);
            }
        }
    }

    fn value(&mut self, depth: i32) -> Parsed {
        if depth > MAX_DEPTH {
            return Err(JsonError::TooDeep(self.pos));
        }
        self.skip_ws();
        match self.peek() {
            Some(b'{') => self.object(depth),
            Some(b'[') => self.array(depth),
            Some(b'"') => self.string(),
            Some(b'-' | b'0'..=b'9') => self.number(),
            Some(b't') => self.word(b"true", Kind::True),
            Some(b'f') => self.word(b"false", Kind::False),
            Some(b'n') => self.word(b"null", Kind::Null),
            _ => Err(self.unexpected()),
        }
    }

    fn document(&mut self) -> Parsed {
        let root = self.value(0)?;
        self.skip_ws();
        if self.pos < self.src.len() {
            return Err(JsonError::Trailing(self.pos));
        }
        Ok(root)
    }

    fn write(&self, id: i32, out: &mut Vec<u8>) {
        let node = &self.nodes[id as usize];
        let text = |n: &Node| &self.text[n.start as usize..(n.start + n.len) as usize];
        match node.kind {
            Kind::Null => out.extend_from_slice(b"null"),
            Kind::False => out.extend_from_slice(b"false"),
            Kind::True => out.extend_from_slice(b"true"),
            Kind::Number => out.extend_from_slice(text(node)),
            Kind::String => write_string(text(node), out),
            Kind::Array | Kind::Object => {
                let object = node.kind == Kind::Object;
                out.push(if object { b'{' } else { b'[' });
                let mut child = node.first;
                let mut n = 0;
                while child >= 0 {
                    if n > 0 {
                        out.push(if object && n % 2 == 1 { b':' } else { b',' });
                    }
                    self.write(child, out);
                    child = self.nodes[child as usize].next;
                    n += 1;
                }
                out.push(if object { b'}' } else { b']' });
            }
        }
    }
}

fn write_string(text: &[u8], out: &mut Vec<u8>) {
    const HEX: &[u8] = b"0123456789abcdef";
    out.push(b'"');
    for &c in text {
        match c {
            b'"' | b'\\' => out.extend_from_slice(&[b'\\', c]),
            b'\n' => out.extend_from_slice(b"\\n"),
            b'\t' => out.extend_from_slice(b"\\t"),
            0..=31 => {
                out.extend_from_slice(b"\\u00");
                out.push(HEX[(c >> 4) as usize]);
                out.push(HEX[(c & 15) as usize]);
            }
            _ => out.push(c),
        }
    }
    out.push(b'"');
}

fn push_int(out: &mut Vec<u8>, v: u64) {
    if v >= 10 {
        push_int(out, v / 10);
    }
    out.push(b'0' + (v % 10) as u8);
}

fn generate(records: u64) -> Vec<u8> {
    let mut state = 7u64;
    let mut below = |n: u64| {
        state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (state >> 33) % n
    };
    let mut out = b"[\n".to_vec();
    for i in 0..records {
        if i > 0 {
            out.extend_from_slice(b",\n");
        }
        out.extend_from_slice(b"  {\"id\": ");
        push_int(&mut out, i);
        out.extend_from_slice(b", \"name\": \"user-");
        push_int(&mut out, below(100000));
        out.extend_from_slice(b"\", \"bio\": \"likes \\\"tea\\\"\\n\\u00e9t\\u00E9 \\u20ac\\t");
        for _ in 0..below(8) {
            out.extend_from_slice(b"lorem ipsum ");
        }
        out.extend_from_slice(b"\\\\\", \"score\": -");
        push_int(&mut out, below(1000));
        out.extend_from_slice(b".");
        push_int(&mut out, below(1000));
        out.extend_from_slice(b"e-3, \"active\": ");
        out.extend_from_slice(["true", "false", "null"][below(3) as usize].as_bytes());
        out.extend_from_slice(b", \"tags\": [");
        for t in 0..below(5) {
            if t > 0 {
                out.extend_from_slice(b", ");
            }
            push_int(&mut out, below(1000000));
        }
        out.extend_from_slice(b"], \"geo\": {\"lat\": 27.4, \"lon\": {\"deg\": 89, \"min\": []}, \"x\": {}}}");
    }
    out.extend_from_slice(b"\n]\n");
    out
}

fn fnv(data: &[u8]) -> u64 {
    data.iter().fold(14695981039346656037, |h, &b| (h ^ b as u64).wrapping_mul(1099511628211))
}

fn round(src: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    let mut p = Parser::new(src);
    match p.document() {
        Ok(root) => {
            p.write(root, &mut out);
            println!("ok nodes {} text {} out {} hash {}", p.nodes.len(), p.text.len(), out.len(), fnv(&out));
        }
        Err(JsonError::Eof(pos)) => println!("unexpected end at {pos}"),
        Err(JsonError::BadByte(pos, c)) => println!("unexpected byte {c} at {pos}"),
        Err(JsonError::BadEscape(pos)) => println!("bad escape at {pos}"),
        Err(JsonError::BadNumber(pos)) => println!("bad number at {pos}"),
        Err(JsonError::TooDeep(pos)) => println!("nested too deeply at {pos}"),
        Err(JsonError::Trailing(pos)) => println!("trailing data at {pos}"),
    }
    out
}

fn main() {
    let records = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(100);
    let src = generate(records);
    println!("{}", src.len());
    let once = round(&src);
    let twice = round(&once);
    println!("{}", fnv(&once) == fnv(&twice));
    for bad in ["{\"a\": [1, 2, }", "[1, 2", "[01]", "[1.]", "\"bad \\q\"", "{\"a\" 1}", "[tru]", "[] x"] {
        round(bad.as_bytes());
    }
    round("[".repeat(100).as_bytes());
}
