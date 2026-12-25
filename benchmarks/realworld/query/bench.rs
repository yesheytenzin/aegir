// SQL-like query engine over an in-memory shop database. See bench.agr.
use std::ops::Range;

#[derive(PartialEq, Clone, Copy)]
enum Aggregate {
    Plain,
    Count,
    Sum,
    Min,
    Max,
    Avg,
}

#[derive(Clone, Copy)]
enum Instruction {
    Constant(i64),
    Column(usize),
    Binary(Operator),
    Not,
}

#[derive(Clone, Copy)]
enum Operator {
    Or,
    And,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    Add,
    Sub,
    Mul,
    Div,
}

struct Table {
    name: &'static str,
    width: usize,
    cells: Vec<i64>,
}

struct Column {
    name: &'static str,
    table: usize,
    offset: usize,
    is_text: bool,
}

#[derive(Default)]
struct Database {
    tables: Vec<Table>,
    columns: Vec<Column>,
    words: Vec<String>,
}

struct Item {
    kind: Aggregate,
    code: Range<usize>,
}

struct Join {
    table: usize,
    left: usize,
    right: usize,
}

struct Query {
    code: Vec<Instruction>,
    items: Vec<Item>,
    joins: Vec<Join>,
    filter: Range<usize>,
    group: Range<usize>,
    order: Option<(usize, bool)>,
    limit: usize,
}

struct Parser<'a> {
    text: &'a str,
    db: &'a Database,
    code: Vec<Instruction>,
    items: Vec<Item>,
}

impl Database {
    fn intern(&mut self, word: &str) -> i64 {
        let found = self.words.iter().position(|w| w == word);
        found.unwrap_or_else(|| {
            self.words.push(word.to_string());
            self.words.len() - 1
        }) as i64
    }

    fn add_table(&mut self, name: &'static str, columns: &'static str, cells: Vec<i64>) {
        let table = self.tables.len();
        let mut width = 0;
        for (offset, column) in columns.split(',').enumerate() {
            let is_text = column.ends_with('*');
            self.columns.push(Column { name: column.trim_end_matches('*'), table, offset, is_text });
            width += 1;
        }
        self.tables.push(Table { name, width, cells });
    }

    fn new(orders: i64) -> Database {
        let mut state = 606u64;
        let mut below = |n: i64| {
            state = state.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            (state >> 33) as i64 % n
        };
        let mut db = Database::default();
        let (customers, products) = (orders / 20 + 10, 500);
        let regions = ["north", "south", "east", "west"].map(|w| db.intern(w));
        let segments = ["retail", "wholesale", "online"].map(|w| db.intern(w));
        let first_category = db.words.len() as i64;
        for i in 0..12 {
            db.intern(&format!("category-{i}"));
        }
        let mut cells = Vec::new();
        for i in 0..orders {
            cells.push(i);
            cells.push(below(customers) * 3 + 1);
            cells.push(below(products) * 7 + 5);
            cells.push(1 + below(20));
            cells.push(100 + below(5000));
            cells.push(below(365));
        }
        db.add_table("orders", "o_id,o_customer,o_product,o_qty,o_price,o_day", cells);
        let mut cells = Vec::new();
        for i in 0..customers {
            cells.push(i * 3 + 1);
            cells.push(regions[0] + below(4));
            cells.push(segments[0] + below(3));
            cells.push(below(10000));
        }
        db.add_table("customers", "c_id,c_region*,c_segment*,c_credit", cells);
        let mut cells = Vec::new();
        for i in 0..products {
            cells.push(i * 7 + 5);
            cells.push(first_category + below(12));
            cells.push(50 + below(2000));
        }
        db.add_table("products", "p_id,p_category*,p_cost", cells);
        db
    }

    fn table(&self, name: &str) -> Result<usize, String> {
        self.tables.iter().position(|t| t.name == name).ok_or_else(|| format!("unknown table {name}"))
    }

    fn column(&self, name: &str) -> Result<usize, String> {
        self.columns.iter().position(|c| c.name == name).ok_or_else(|| format!("unknown column '{name}'"))
    }
}

impl<'a> Parser<'a> {
    fn peek(&mut self) -> Result<&'a str, String> {
        self.text = self.text.trim_start_matches(' ');
        let s = self.text.as_bytes();
        let word = |c: &u8| c.is_ascii_alphanumeric() || *c == b'_';
        let len = match s {
            [] => 0,
            [c, ..] if word(c) => s.iter().take_while(|c| word(c)).count(),
            [b'\'', rest @ ..] => rest.iter().position(|&c| c == b'\'').ok_or("unterminated text")? + 2,
            [b'<' | b'>', b'=' | b'>', ..] => 2,
            _ => 1,
        };
        Ok(&self.text[..len])
    }

    fn take(&mut self) -> Result<&'a str, String> {
        let token = self.peek()?;
        self.text = &self.text[token.len()..];
        Ok(token)
    }

    fn accept(&mut self, token: &str) -> Result<bool, String> {
        let found = self.peek()? == token;
        if found {
            self.text = &self.text[token.len()..];
        }
        Ok(found)
    }

    fn expect(&mut self, token: &str) -> Result<(), String> {
        if self.accept(token)? {
            return Ok(());
        }
        Err(format!("expected {token} but found '{}'", self.peek()?))
    }

    fn operand(&mut self) -> Result<(), String> {
        let token = self.take()?;
        if token == "(" {
            self.expression(1)?;
            return self.expect(")");
        }
        if token == "NOT" {
            self.expression(4)?;
            self.code.push(Instruction::Not);
            return Ok(());
        }
        self.code.push(if let Some(text) = token.strip_prefix('\'') {
            let word = &text[..text.len() - 1];
            Instruction::Constant(self.db.words.iter().position(|w| w == word).map_or(-1, |i| i as i64))
        } else if let Ok(value) = token.parse() {
            Instruction::Constant(value)
        } else {
            Instruction::Column(self.db.column(token)?)
        });
        Ok(())
    }

    fn expression(&mut self, lowest: i32) -> Result<(), String> {
        self.operand()?;
        loop {
            let (operator, precedence) = match self.peek()? {
                "OR" => (Operator::Or, 1),
                "AND" => (Operator::And, 2),
                "=" => (Operator::Eq, 4),
                "<>" => (Operator::Ne, 4),
                "<" => (Operator::Lt, 4),
                "<=" => (Operator::Le, 4),
                ">" => (Operator::Gt, 4),
                ">=" => (Operator::Ge, 4),
                "+" => (Operator::Add, 5),
                "-" => (Operator::Sub, 5),
                "*" => (Operator::Mul, 6),
                "/" => (Operator::Div, 6),
                _ => return Ok(()),
            };
            if precedence < lowest {
                return Ok(());
            }
            self.take()?;
            self.expression(precedence + 1)?;
            self.code.push(Instruction::Binary(operator));
        }
    }

    fn item(&mut self) -> Result<(), String> {
        let begin = self.code.len();
        let kind = match self.peek()? {
            "COUNT" => Aggregate::Count,
            "SUM" => Aggregate::Sum,
            "MIN" => Aggregate::Min,
            "MAX" => Aggregate::Max,
            "AVG" => Aggregate::Avg,
            _ => Aggregate::Plain,
        };
        if kind != Aggregate::Plain {
            self.take()?;
            self.expect("(")?;
        }
        if kind != Aggregate::Count || !self.accept("*")? {
            self.expression(1)?;
        }
        if kind != Aggregate::Plain {
            self.expect(")")?;
        }
        self.items.push(Item { kind, code: begin..self.code.len() });
        Ok(())
    }

    fn count(&mut self) -> Result<usize, String> {
        self.take()?.parse().map_err(|_| "expected a number".to_string())
    }

    fn query(mut self) -> Result<Query, String> {
        self.expect("SELECT")?;
        self.item()?;
        while self.accept(",")? {
            self.item()?;
        }
        self.expect("FROM")?;
        let name = self.take()?;
        if self.db.table(name)? != 0 {
            return Err("queries must start from orders".to_string());
        }
        let mut joins: Vec<Join> = Vec::new();
        while self.accept("JOIN")? {
            let name = self.take()?;
            let table = self.db.table(name)?;
            self.expect("ON")?;
            let left = self.take()?;
            let left = self.db.column(left)?;
            self.expect("=")?;
            let right = self.take()?;
            let right = self.db.column(right)?;
            if self.db.columns[left].table != 0 || self.db.columns[right].table != table {
                return Err("a join must compare an orders column with the new table".to_string());
            }
            joins.push(Join { table, left, right });
        }
        let begin = self.code.len();
        if self.accept("WHERE")? {
            self.expression(1)?;
        }
        let middle = self.code.len();
        if self.accept("GROUP")? {
            self.expect("BY")?;
            self.expression(1)?;
        }
        let (filter, group) = (begin..middle, middle..self.code.len());
        let mut order = None;
        if self.accept("ORDER")? {
            self.expect("BY")?;
            let column = self.count()?;
            if column < 1 || column > self.items.len() {
                return Err("ORDER BY position out of range".to_string());
            }
            order = Some((column - 1, self.accept("DESC")?));
        }
        let limit = if self.accept("LIMIT")? { self.count()? } else { usize::MAX };
        let extra = self.peek()?;
        if !extra.is_empty() {
            return Err(format!("unexpected '{extra}'"));
        }
        for instruction in &self.code {
            if let Instruction::Column(c) = instruction {
                let column = &self.db.columns[*c];
                if column.table != 0 && joins.iter().all(|j| j.table != column.table) {
                    return Err(format!("table of {} is not joined", column.name));
                }
            }
        }
        Ok(Query { code: self.code, items: self.items, joins, filter, group, order, limit })
    }
}

/// Open-addressing hash table, doubled when half full.
struct HashTable {
    slots: Vec<(i64, i64)>,
    used: usize,
}

impl HashTable {
    fn new(capacity: usize) -> HashTable {
        HashTable { slots: vec![(0, -1); capacity], used: 0 }
    }

    fn slot(&self, key: i64) -> usize {
        let mut slot = ((key as u64).wrapping_mul(11400714819323198485) >> 32) as usize % self.slots.len();
        while self.slots[slot].1 >= 0 && self.slots[slot].0 != key {
            slot += 1;
            if slot == self.slots.len() {
                slot = 0;
            }
        }
        slot
    }

    fn get(&self, key: i64) -> Option<usize> {
        let value = self.slots[self.slot(key)].1;
        (value >= 0).then_some(value as usize)
    }

    fn insert(&mut self, key: i64, value: usize) {
        if self.used * 2 >= self.slots.len() {
            let bigger = HashTable::new(self.slots.len() * 2);
            let old = std::mem::replace(self, bigger);
            for (k, v) in old.slots.into_iter().filter(|s| s.1 >= 0) {
                self.insert(k, v as usize);
            }
        }
        let slot = self.slot(key);
        self.slots[slot] = (key, value as i64);
        self.used += 1;
    }
}

fn evaluate(code: &[Instruction], db: &Database, rows: &[usize], stack: &mut Vec<i64>) -> i64 {
    for instruction in code {
        let value = match *instruction {
            Instruction::Constant(v) => v,
            Instruction::Column(c) => {
                let column = &db.columns[c];
                db.tables[column.table].cells[rows[column.table] + column.offset]
            }
            Instruction::Not => (stack.pop().unwrap() == 0) as i64,
            Instruction::Binary(operator) => {
                let b = stack.pop().unwrap();
                let a = stack.pop().unwrap();
                match operator {
                    Operator::Or => (a != 0 || b != 0) as i64,
                    Operator::And => (a != 0 && b != 0) as i64,
                    Operator::Eq => (a == b) as i64,
                    Operator::Ne => (a != b) as i64,
                    Operator::Lt => (a < b) as i64,
                    Operator::Le => (a <= b) as i64,
                    Operator::Gt => (a > b) as i64,
                    Operator::Ge => (a >= b) as i64,
                    Operator::Add => a + b,
                    Operator::Sub => a - b,
                    Operator::Mul => a * b,
                    Operator::Div => a / b,
                }
            }
        };
        stack.push(value);
    }
    stack.pop().unwrap()
}

fn sort_rows(output: &[i64], width: usize, column: usize, descending: bool, order: &mut Vec<usize>) {
    let n = order.len();
    let mut spare = Vec::with_capacity(n);
    let mut run = 1;
    while run < n {
        spare.clear();
        for left in (0..n).step_by(run * 2) {
            let (middle, end) = ((left + run).min(n), (left + run * 2).min(n));
            let (mut a, mut b) = (left, middle);
            while a < middle || b < end {
                let mut from_left = b >= end;
                if a < middle && b < end {
                    let (x, y) = (output[order[a] * width + column], output[order[b] * width + column]);
                    from_left = if descending { x >= y } else { x <= y };
                }
                if from_left {
                    spare.push(order[a]);
                    a += 1;
                } else {
                    spare.push(order[b]);
                    b += 1;
                }
            }
        }
        std::mem::swap(order, &mut spare);
        run *= 2;
    }
}

fn execute(q: &Query, db: &Database) {
    let width = q.items.len();
    let grouped = !q.group.is_empty() || q.items.iter().any(|i| i.kind != Aggregate::Plain);
    let mut joins = HashTable::new(64);
    let mut groups = HashTable::new(64);
    let (mut output, mut counts, mut order) = (Vec::new(), Vec::new(), Vec::new());
    let mut stack = Vec::new();
    let mut rows = vec![0; db.tables.len()];
    for (j, join) in q.joins.iter().enumerate() {
        let table = &db.tables[join.table];
        let offset = db.columns[join.right].offset;
        for (r, row) in table.cells.chunks_exact(table.width).enumerate() {
            joins.insert(row[offset] * 8 + j as i64, r * table.width);
        }
    }
    let orders = &db.tables[0];
    'rows: for (r, row) in orders.cells.chunks_exact(orders.width).enumerate() {
        rows[0] = r * orders.width;
        for (j, join) in q.joins.iter().enumerate() {
            let key = row[db.columns[join.left].offset];
            let Some(found) = joins.get(key * 8 + j as i64) else { continue 'rows };
            rows[join.table] = found;
        }
        if !q.filter.is_empty() && evaluate(&q.code[q.filter.clone()], db, &rows, &mut stack) == 0 {
            continue;
        }
        let mut group = counts.len();
        if grouped {
            let mut key = 0;
            if !q.group.is_empty() {
                key = evaluate(&q.code[q.group.clone()], db, &rows, &mut stack);
            }
            match groups.get(key) {
                Some(known) => group = known,
                None => groups.insert(key, group),
            }
        }
        let fresh = group == counts.len();
        if fresh {
            counts.push(0);
            order.push(group);
            output.resize(output.len() + width, 0);
        }
        counts[group] += 1;
        for (item, cell) in q.items.iter().zip(&mut output[group * width..]) {
            let value = match item.kind {
                Aggregate::Count => 1,
                _ => evaluate(&q.code[item.code.clone()], db, &rows, &mut stack),
            };
            *cell = match item.kind {
                _ if fresh => value,
                Aggregate::Plain => *cell,
                Aggregate::Min => value.min(*cell),
                Aggregate::Max => value.max(*cell),
                _ => *cell + value,
            };
        }
    }
    if let Some((column, descending)) = q.order {
        sort_rows(&output, width, column, descending, &mut order);
    }
    for &row in order.iter().take(q.limit) {
        let cells = q.items.iter().zip(&output[row * width..]).map(|(item, &value)| {
            if let ([Instruction::Column(c)], true) = (&q.code[item.code.clone()], item.kind != Aggregate::Count) {
                if db.columns[*c].is_text {
                    return db.words[value as usize].clone();
                }
            }
            if item.kind == Aggregate::Avg { (value / counts[row]).to_string() } else { value.to_string() }
        });
        println!("{}", cells.collect::<Vec<_>>().join(" | "));
    }
    println!("({} rows)", order.len());
}

fn run(db: &Database, text: &str) {
    println!("> {text}");
    match (Parser { text, db, code: Vec::new(), items: Vec::new() }).query() {
        Ok(q) => execute(&q, db),
        Err(e) => println!("error: {e}"),
    }
}

fn main() {
    let orders: i64 = std::env::args().nth(1).and_then(|a| a.parse().ok()).unwrap_or(2000);
    let db = Database::new(orders);
    run(&db, "SELECT c_region, COUNT(*), SUM(o_qty * o_price) FROM orders JOIN customers ON o_customer = c_id GROUP BY c_region ORDER BY 3 DESC");
    run(&db, "SELECT p_category, AVG(o_price), MAX(o_qty), SUM(o_qty * (o_price - p_cost)) FROM orders JOIN products ON o_product = p_id WHERE o_day >= 90 AND o_day < 180 GROUP BY p_category ORDER BY 4 DESC LIMIT 5");
    run(&db, "SELECT o_id, o_qty * o_price, c_region FROM orders JOIN customers ON o_customer = c_id WHERE c_segment = 'retail' AND o_qty * o_price > 40000 ORDER BY 2 DESC LIMIT 6");
    run(&db, "SELECT o_customer, COUNT(*), SUM(o_qty) FROM orders WHERE NOT o_day = 13 GROUP BY o_customer ORDER BY 3 DESC LIMIT 5");
    run(&db, "SELECT o_day / 30, MIN(o_price), MAX(o_price), COUNT(*) FROM orders JOIN products ON o_product = p_id JOIN customers ON o_customer = c_id WHERE p_category = 'category-3' OR c_region = 'north' AND c_credit > 5000 GROUP BY o_day / 30 ORDER BY 1");
    run(&db, "SELECT o_id, o_price FROM orders WHERE o_qty + 1 > 15 ORDER BY 2 LIMIT 3");
    run(&db, "SELECT o_nope FROM orders");
    run(&db, "SELECT o_id FROM orders WHERE");
    run(&db, "SELECT o_id FROM archive");
    run(&db, "SELECT c_region FROM orders");
    run(&db, "SELECT o_id FROM orders ORDER 2");
    run(&db, "SELECT o_id FROM orders WHERE c_region = 'north");
}
