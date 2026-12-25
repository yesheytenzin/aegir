// Script language: tokenizer, one-pass compiler and stack machine. See bench.agr.
use std::collections::HashMap;

#[derive(Clone, Copy)]
enum Op {
    Push, Load, Store, Add, Sub, Mul, Div, Mod, Lt, Le,
    Eq, Ne, Jmp, Jz, Call, Ret, Print, Get, Set, Entry,
}

#[derive(Clone, Copy)]
struct Instr {
    op: Op,
    arg: i64,
}

#[derive(Clone, Copy, PartialEq)]
enum Token {
    End,
    Int,
    Name,
    Op,
}

const STACK_SIZE: usize = 4096;
const MEMORY_SIZE: usize = 65536;

type Outcome<T> = Result<T, String>;

struct Compiler<'a> {
    src: &'a str,
    pos: usize,
    kind: Token,
    text: &'a str,
    value: i64,
    code: Vec<Instr>,
    functions: HashMap<&'a str, i64>,
    locals: HashMap<&'a str, i64>,
}

fn is_name(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'_'
}

impl<'a> Compiler<'a> {
    fn peek(&self) -> u8 {
        self.src.as_bytes().get(self.pos).copied().unwrap_or(0)
    }

    fn advance(&mut self) {
        while self.peek() == b' ' || self.peek() == b'\n' {
            self.pos += 1;
        }
        let begin = self.pos;
        let ch = self.peek();
        if ch == 0 {
            self.kind = Token::End;
            self.text = "end of script";
            return;
        }
        if ch.is_ascii_digit() {
            self.kind = Token::Int;
            self.value = 0;
            while self.peek().is_ascii_digit() {
                self.value = self.value * 10 + (self.peek() - b'0') as i64;
                self.pos += 1;
            }
        } else if is_name(ch) {
            self.kind = Token::Name;
            while is_name(self.peek()) {
                self.pos += 1;
            }
        } else {
            self.kind = Token::Op;
            self.pos += 1;
            if matches!(ch, b'<' | b'=' | b'!') && self.peek() == b'=' {
                self.pos += 1;
            }
        }
        self.text = &self.src[begin..self.pos];
    }

    fn accept(&mut self, text: &str) -> bool {
        let hit = self.kind != Token::Int && self.text == text;
        if hit {
            self.advance();
        }
        hit
    }

    fn expect(&mut self, text: &str) -> Outcome<()> {
        if self.accept(text) {
            return Ok(());
        }
        Err(format!("expected '{text}' before '{}' at {}", self.text, self.pos))
    }

    fn expect_name(&mut self) -> Outcome<&'a str> {
        if self.kind != Token::Name {
            return Err(format!("expected a name before '{}' at {}", self.text, self.pos));
        }
        let name = self.text;
        self.advance();
        Ok(name)
    }

    fn emit(&mut self, op: Op, arg: i64) -> usize {
        self.code.push(Instr { op, arg });
        self.code.len() - 1
    }

    fn patch(&mut self, at: usize) {
        self.code[at].arg = self.code.len() as i64;
    }

    fn function_entry(&self, name: &str) -> Outcome<i64> {
        self.functions.get(name).copied().ok_or_else(|| format!("unknown function '{name}'"))
    }

    fn primary(&mut self) -> Outcome<()> {
        if self.kind == Token::Int {
            self.emit(Op::Push, self.value);
            self.advance();
            return Ok(());
        }
        if self.accept("(") {
            self.expression()?;
            return self.expect(")");
        }
        let name = self.expect_name()?;
        if name == "mem" {
            self.expect("[")?;
            self.expression()?;
            self.expect("]")?;
            self.emit(Op::Get, 0);
            return Ok(());
        }
        if self.accept("(") {
            let mut args = 0;
            while !self.accept(")") {
                if args > 0 {
                    self.expect(",")?;
                }
                self.expression()?;
                args += 1;
            }
            let entry = self.function_entry(name)?;
            self.emit(Op::Call, entry * 16 + args);
            return Ok(());
        }
        let slot = *self.locals.get(name).ok_or_else(|| format!("unknown variable '{name}'"))?;
        self.emit(Op::Load, slot);
        Ok(())
    }

    fn term(&mut self) -> Outcome<()> {
        self.primary()?;
        loop {
            let op = if self.accept("*") {
                Op::Mul
            } else if self.accept("/") {
                Op::Div
            } else if self.accept("%") {
                Op::Mod
            } else {
                return Ok(());
            };
            self.primary()?;
            self.emit(op, 0);
        }
    }

    fn sum(&mut self) -> Outcome<()> {
        self.term()?;
        loop {
            let op = if self.accept("+") {
                Op::Add
            } else if self.accept("-") {
                Op::Sub
            } else {
                return Ok(());
            };
            self.term()?;
            self.emit(op, 0);
        }
    }

    fn expression(&mut self) -> Outcome<()> {
        self.sum()?;
        let op = if self.accept("<") {
            Op::Lt
        } else if self.accept("<=") {
            Op::Le
        } else if self.accept("==") {
            Op::Eq
        } else if self.accept("!=") {
            Op::Ne
        } else {
            return Ok(());
        };
        self.sum()?;
        self.emit(op, 0);
        Ok(())
    }

    fn block(&mut self) -> Outcome<()> {
        self.expect("{")?;
        while !self.accept("}") {
            self.statement()?;
        }
        Ok(())
    }

    fn statement(&mut self) -> Outcome<()> {
        if self.accept("while") {
            let top = self.code.len() as i64;
            self.expression()?;
            let exit = self.emit(Op::Jz, 0);
            self.block()?;
            self.emit(Op::Jmp, top);
            self.patch(exit);
            return Ok(());
        }
        if self.accept("if") {
            self.expression()?;
            let skip = self.emit(Op::Jz, 0);
            self.block()?;
            if self.accept("else") {
                let done = self.emit(Op::Jmp, 0);
                self.patch(skip);
                self.block()?;
                self.patch(done);
            } else {
                self.patch(skip);
            }
            return Ok(());
        }
        if self.accept("return") {
            self.expression()?;
            self.emit(Op::Ret, 0);
        } else if self.accept("print") {
            self.expression()?;
            self.emit(Op::Print, 0);
        } else {
            let name = self.expect_name()?;
            if name == "mem" {
                self.expect("[")?;
                self.expression()?;
                self.expect("]")?;
                self.expect("=")?;
                self.expression()?;
                self.emit(Op::Set, 0);
            } else {
                self.expect("=")?;
                self.expression()?;
                let next = self.locals.len() as i64;
                let slot = *self.locals.entry(name).or_insert(next);
                self.emit(Op::Store, slot);
            }
        }
        self.expect(";")
    }

    fn function(&mut self) -> Outcome<()> {
        self.expect("fn")?;
        let name = self.expect_name()?;
        let entry = self.emit(Op::Entry, 0);
        self.functions.insert(name, entry as i64);
        self.locals.clear();
        self.expect("(")?;
        while !self.accept(")") {
            if !self.locals.is_empty() {
                self.expect(",")?;
            }
            let param = self.expect_name()?;
            self.locals.insert(param, self.locals.len() as i64);
        }
        self.block()?;
        self.emit(Op::Push, 0);
        self.emit(Op::Ret, 0);
        self.code[entry].arg = self.locals.len() as i64;
        Ok(())
    }
}

fn compile(src: &str) -> Outcome<(Vec<Instr>, usize)> {
    let mut c = Compiler {
        src,
        pos: 0,
        kind: Token::End,
        text: "",
        value: 0,
        code: Vec::new(),
        functions: HashMap::new(),
        locals: HashMap::new(),
    };
    c.advance();
    while c.kind != Token::End {
        c.function()?;
    }
    let entry = c.function_entry("main")? as usize;
    Ok((c.code, entry))
}

fn cell(memory: &mut [i64], i: i64) -> Outcome<&mut i64> {
    memory.get_mut(i as usize).ok_or_else(|| format!("address {i} out of range"))
}

fn run(code: &[Instr], entry: usize, argument: i64, stack: &mut [i64], memory: &mut [i64]) -> Outcome<i64> {
    let mut steps = 0;
    let mut fp = 0usize;
    let mut locals = code[entry].arg as usize;
    stack[0] = argument;
    stack[locals] = -1;
    let mut sp = locals + 3;
    let mut pc = entry as i64 + 1;
    while pc >= 0 {
        let Instr { op, arg } = code[pc as usize];
        pc += 1;
        steps += 1;
        if sp + 32 >= STACK_SIZE {
            return Err("stack overflow".into());
        }
        match op {
            Op::Push => {
                stack[sp] = arg;
                sp += 1;
            }
            Op::Load => {
                stack[sp] = stack[fp + arg as usize];
                sp += 1;
            }
            Op::Store => {
                sp -= 1;
                stack[fp + arg as usize] = stack[sp];
            }
            Op::Add => {
                sp -= 1;
                stack[sp - 1] += stack[sp];
            }
            Op::Sub => {
                sp -= 1;
                stack[sp - 1] -= stack[sp];
            }
            Op::Mul => {
                sp -= 1;
                stack[sp - 1] *= stack[sp];
            }
            Op::Div | Op::Mod => {
                sp -= 1;
                let d = stack[sp];
                if d == 0 {
                    return Err("division by zero".into());
                }
                let n = stack[sp - 1];
                stack[sp - 1] = if matches!(op, Op::Div) { n / d } else { n % d };
            }
            Op::Lt => {
                sp -= 1;
                stack[sp - 1] = (stack[sp - 1] < stack[sp]) as i64;
            }
            Op::Le => {
                sp -= 1;
                stack[sp - 1] = (stack[sp - 1] <= stack[sp]) as i64;
            }
            Op::Eq => {
                sp -= 1;
                stack[sp - 1] = (stack[sp - 1] == stack[sp]) as i64;
            }
            Op::Ne => {
                sp -= 1;
                stack[sp - 1] = (stack[sp - 1] != stack[sp]) as i64;
            }
            Op::Jmp => pc = arg,
            Op::Jz => {
                sp -= 1;
                if stack[sp] == 0 {
                    pc = arg;
                }
            }
            Op::Call => {
                let target = (arg / 16) as usize;
                let base = sp - (arg % 16) as usize;
                let count = code[target].arg as usize;
                if base + count + 32 >= STACK_SIZE {
                    return Err("stack overflow".into());
                }
                stack[base + count] = pc;
                stack[base + count + 1] = fp as i64;
                stack[base + count + 2] = locals as i64;
                fp = base;
                locals = count;
                sp = base + count + 3;
                pc = target as i64 + 1;
            }
            Op::Ret => {
                let result = stack[sp - 1];
                let link = fp + locals;
                pc = stack[link];
                stack[fp] = result;
                sp = fp + 1;
                fp = stack[link + 1] as usize;
                locals = stack[link + 2] as usize;
            }
            Op::Print => {
                sp -= 1;
                println!("{}", stack[sp]);
            }
            Op::Get => stack[sp - 1] = *cell(memory, stack[sp - 1])?,
            Op::Set => {
                sp -= 2;
                *cell(memory, stack[sp])? = stack[sp + 1];
            }
            Op::Entry => return Err("bad opcode".into()),
        }
    }
    Ok(steps)
}

fn execute(src: &str, argument: i64, stack: &mut [i64], memory: &mut [i64]) {
    let outcome = compile(src).and_then(|(code, entry)| {
        let steps = run(&code, entry, argument, stack, memory)?;
        // The other versions store an instruction in two slots.
        println!("code {} steps {steps}", code.len() * 2);
        Ok(())
    });
    if let Err(e) = outcome {
        println!("error: {e}");
    }
}

const PROGRAM: &str = "fn collatz(n) {
  steps = 0;
  while n != 1 {
    if n % 2 == 0 { n = n / 2; } else { n = 3 * n + 1; }
    steps = steps + 1;
  }
  return steps;
}
fn fib(n) {
  if n < 2 { return n; }
  return fib(n - 1) + fib(n - 2);
}
fn sieve(limit) {
  i = 0;
  while i < limit { mem[i] = 1; i = i + 1; }
  i = 2;
  count = 0;
  while i < limit {
    if mem[i] == 1 {
      count = count + 1;
      j = i * i;
      while j < limit { mem[j] = 0; j = j + i; }
    }
    i = i + 1;
  }
  return count;
}
fn main(n) {
  best = 0; at = 0; i = 1;
  while i <= n {
    steps = collatz(i);
    if best < steps { best = steps; at = i; }
    i = i + 1;
  }
  print at;
  print best;
  k = 0; total = 0;
  while k < n { total = total + fib(k % 21); k = k + 11; }
  print total;
  print sieve(n * 2);
}
";

fn main() {
    let n: i64 = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(300);
    let mut stack = vec![0; STACK_SIZE];
    let mut memory = vec![0; MEMORY_SIZE];
    for src in [
        PROGRAM,
        "fn main(n) { return n / (n - n); }",
        "fn f(n) { return f(n + 1); } fn main(n) { return f(n); }",
        "fn main(n) { mem[0 - 1] = n; }",
        "fn main(n) { return x; }",
        "fn main(n) { print (n + 1; }",
        "fn main(n) { while n {",
        "fn helper() { }",
    ] {
        execute(src, n, &mut stack, &mut memory);
    }
}
