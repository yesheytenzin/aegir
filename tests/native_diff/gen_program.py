#!/usr/bin/env python3
"""Generate a random Aegir program for comparing the execution paths.

Usage: gen_program.py <seed> [output]

A program is a pure function of its seed. It always terminates, and it may
trap or end with an uncaught exception. The shapes are chosen for the direct
machine-code backend: many simultaneously live values, calls with more
arguments than registers, structs by value and by reference, nested loops,
buffers, floats next to integers, checked arithmetic that sometimes fails, and
exceptions that cross calls.
"""
import random
import sys

INTS = ("i32", "i64", "u32", "u64")
FLOATS = ("f32", "f64")
SCALARS = INTS + FLOATS + ("bool",)
WIDTH = {"i32": 32, "u32": 32, "i64": 64, "u64": 64}
EDGE = {
    "i32": [0, 1, 2, 7, 10, 31, 255, 4096, 65535, 2147483647],
    "i64": [0, 1, 3, 10, 63, 4095, 65536, 2147483648, 4294967295,
            1099511627776, 9223372036854775807],
    "u32": [0, 1, 5, 10, 255, 65536, 2147483648, 4294967295],
    "u64": [0, 1, 6, 10, 255, 4294967295, 4294967296,
            9223372036854775808, 18446744073709551615],
}
FLOAT_LITS = ["0.0", "1.0", "0.5", "2.0", "3.25", "0.1", "1e10", "1e-3",
              "123456.789", "1e30"]


class Function:
    def __init__(self, name, params, ret, throws):
        self.name = name
        self.params = params  # (type, name)
        self.ret = ret
        self.throws = throws


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.out = []
        self.depth = 0
        self.n = 0
        self.structs = {}
        self.funcs = []
        self.globals = []
        self.vars = []      # (type, name, mutable)
        self.arrays = []    # (element type, length, name)
        self.vecs = []      # names of Vec[i64]
        self.refs = []      # (struct type, name, mutable)
        self.loops = 0
        self.can_throw = False
        self.ret = "void"
        self.cost = 1       # product of enclosing loop counts
        # Some programs avoid trapping so that the later parts run too.
        self.risk = self.r.choice([0.0, 0.0, 0.01, 0.05])

    # -- output -----------------------------------------------------------

    def line(self, s):
        self.out.append("    " * self.depth + s)

    def name(self, prefix="v"):
        self.n += 1
        return "%s%d" % (prefix, self.n)

    # -- expressions ------------------------------------------------------

    def lit(self, t):
        r = self.r
        if t == "bool":
            return r.choice(["true", "false"])
        if t in FLOATS:
            if t == "f32":
                return "(%s as f32)" % r.choice(FLOAT_LITS)
            return r.choice(FLOAT_LITS)
        v = r.choice(EDGE[t]) if r.random() < 0.4 else r.randint(0, 100)
        if t[0] == "i" and r.random() < 0.2:
            return "(-%d as %s)" % (v, t) if t == "i64" else "(-%d)" % v
        return "(%d as %s)" % (v, t) if t != "i32" else str(v)

    def leaves(self, t):
        """Readable places of scalar type t."""
        found = [n for ty, n, _ in self.vars if ty == t]
        found += [n for ty, n in self.globals if ty == t]
        for ty, n, _ in self.vars + self.refs:
            if ty in self.structs:
                found += self.paths(ty, n, t)
        return found

    def paths(self, st, prefix, t):
        res = []
        for i, f in enumerate(self.structs[st]):
            p = "%s.f%d" % (prefix, i)
            if f == t:
                res.append(p)
            elif f in self.structs:
                res += self.paths(f, p, t)
        return res

    def index(self, length):
        """An i64 or i32 index, nearly always in bounds."""
        if self.r.random() < self.risk:
            return self.expr("i64", 1)
        if self.r.random() < 0.3:
            return str(self.r.randrange(length))
        return "((%s) & %d)" % (self.expr("i64", 1),
                                (1 << (length.bit_length() - 1)) - 1)

    def expr(self, t, d=3):
        r = self.r
        if d <= 0 or r.random() < 0.15:
            places = self.leaves(t)
            if places and r.random() < 0.85:
                return r.choice(places)
            return self.lit(t)
        if t == "bool":
            return self.bool_expr(d)
        if t in FLOATS:
            return self.float_expr(t, d)
        return self.int_expr(t, d)

    def small(self, t, d):
        """An integer whose magnitude is bounded, so sums rarely overflow."""
        if t[0] == "u":
            return self.expr(t, d)
        mask = self.r.choice([15, 255, 1023, 65535 if t == "i64" else 4095])
        return "((%s) & %d)" % (self.expr(t, d), mask)

    def int_expr(self, t, d):
        r = self.r
        k = r.random()
        signed = t[0] == "i"
        if k < 0.34:
            op = r.choice(["+", "-", "*", "+", "-"])
            if signed and r.random() >= self.risk:
                return "(%s %s %s)" % (self.small(t, d - 1), op,
                                       self.small(t, d - 1))
            return "(%s %s %s)" % (self.expr(t, d - 1), op,
                                   self.expr(t, d - 1))
        if k < 0.46:
            return "(%s %s %s)" % (self.expr(t, d - 1),
                                   r.choice(["&", "|", "^"]),
                                   self.expr(t, d - 1))
        if k < 0.54:
            if r.random() < 0.5:
                cnt = str(r.randrange(WIDTH[t]))
            elif r.random() < self.risk:
                cnt = "(%s)" % self.expr(t, 1)
            else:
                cnt = "((%s) & %d)" % (self.expr(t, d - 1), WIDTH[t] - 1)
            return "((%s) %s %s)" % (self.expr(t, d - 1),
                                     r.choice(["<<", ">>"]), cnt)
        if k < 0.66:
            op = r.choice(["/", "%"])
            if r.random() < 0.6:
                c = r.choice([1, 2, 3, 5, 7, 8, 10, 60, 64, 100, 641, 1000,
                              65536, 1000000007, 2147483647])
                if signed and r.random() < 0.25:
                    return "((%s) %s (-%d))" % (self.small(t, d - 1), op, c)
                return "((%s) %s %d)" % (self.expr(t, d - 1), op, c)
            if r.random() < self.risk:
                return "((%s) %s (%s))" % (self.expr(t, d - 1), op,
                                           self.expr(t, d - 1))
            return "((%s) %s (%s | 1))" % (self.small(t, d - 1), op,
                                           self.small(t, d - 1))
        if k < 0.76:
            src = r.choice(SCALARS)
            return "((%s) as %s)" % (self.expr(src, d - 1), t)
        if k < 0.80:
            return "(~(%s))" % self.expr(t, d - 1)
        if k < 0.84 and signed:
            return "(-(%s))" % self.small(t, d - 1)
        if k < 0.92:
            arr = [a for a in self.arrays if a[0] == t]
            if arr:
                _, length, n = r.choice(arr)
                return "%s[%s]" % (n, self.index(length))
        if t == "i64" and self.vecs and k < 0.97:
            v = r.choice(self.vecs)
            return "option_unwrap_or[i64](vec_get[i64](&%s, %s), %s)" % (
                v, self.expr("i64", 1), self.lit("i64"))
        return self.call(t, d) or self.expr(t, 0)

    def float_expr(self, t, d):
        r = self.r
        k = r.random()
        if k < 0.6:
            return "(%s %s %s)" % (self.expr(t, d - 1),
                                   r.choice(["+", "-", "*", "/"]),
                                   self.expr(t, d - 1))
        if k < 0.7:
            return "(-(%s))" % self.expr(t, d - 1)
        if k < 0.88:
            src = r.choice([s for s in SCALARS if s != t])
            return "((%s) as %s)" % (self.expr(src, d - 1), t)
        return self.call(t, d) or self.expr(t, 0)

    def bool_expr(self, d):
        r = self.r
        k = r.random()
        if k < 0.6:
            t = r.choice(INTS + FLOATS)
            return "(%s %s %s)" % (
                self.expr(t, d - 1),
                r.choice(["==", "!=", "<", "<=", ">", ">="]),
                self.expr(t, d - 1))
        if k < 0.8:
            return "(%s %s %s)" % (self.expr("bool", d - 1),
                                   r.choice(["&&", "||"]),
                                   self.expr("bool", d - 1))
        if k < 0.9:
            return "(!(%s))" % self.expr("bool", d - 1)
        return self.call("bool", d) or self.expr("bool", 0)

    def struct_lit(self, st, d):
        return "%s { %s }" % (st, ", ".join(
            "f%d: %s" % (i, self.struct_lit(f, d) if f in self.structs
                         else self.expr(f, d))
            for i, f in enumerate(self.structs[st])))

    def call(self, t, d):
        """A call of a generated function with result t, or None."""
        if self.cost > 300:
            return None
        fs = [f for f in self.funcs
              if f.ret == t and (self.can_throw or not f.throws)]
        if not fs:
            return None
        return self.call_text(self.r.choice(fs), d)

    def call_text(self, f, d):
        args = []
        borrowed = set()
        for t, _ in f.params:
            if t.startswith("&mut "):
                st = t[5:]
                own = [n for ty, n, m in self.vars
                       if ty == st and m and n not in borrowed]
                if not own:
                    return None
                n = self.r.choice(own)
                borrowed.add(n)
                args.append("&mut " + n)
            elif t.startswith("&"):
                st = t[1:]
                own = [n for ty, n, m in self.vars
                       if ty == st and n not in borrowed]
                if not own:
                    return None
                n = self.r.choice(own)
                borrowed.add(n)
                args.append("&" + n)
            elif t in self.structs:
                args.append(None)
            else:
                args.append(None)
        # Values are computed after the borrows are fixed: they must not read
        # a variable that is lent mutably in the same call.
        saved = self.vars
        self.vars = [v for v in saved if v[1] not in borrowed]
        for i, (t, _) in enumerate(f.params):
            if args[i] is None:
                args[i] = (self.struct_lit(t, 1) if t in self.structs
                           else self.expr(t, d - 1))
        self.vars = saved
        return "%s(%s)" % (f.name, ", ".join(args))

    # -- statements -------------------------------------------------------

    def show(self, t, e):
        self.line("print_%s(%s); print_nl();" % (t, e))

    def scope(self):
        return (len(self.vars), len(self.arrays), len(self.vecs))

    def leave(self, mark):
        del self.vars[mark[0]:]
        del self.arrays[mark[1]:]
        del self.vecs[mark[2]:]

    def block(self, n):
        mark = self.scope()
        self.depth += 1
        for _ in range(n):
            self.stmt()
        self.depth -= 1
        self.leave(mark)

    def declare(self, t=None, d=3):
        t = t or self.r.choice(SCALARS + tuple(self.structs) + ("i64",) * 3)
        init = (self.struct_lit(t, 2) if t in self.structs
                else self.expr(t, d))
        n = self.name()
        self.line("%s %s = %s;" % (t, n, init))
        self.vars.append((t, n, True))
        return n

    def targets(self):
        res = [(t, n) for t, n, m in self.vars if m and t in SCALARS]
        res += list(self.globals)
        for ty, n, m in self.vars + self.refs:
            if m and ty in self.structs:
                # Only a direct field can be assigned.
                res += [(f, "%s.f%d" % (n, i))
                        for i, f in enumerate(self.structs[ty])
                        if f in SCALARS]
        return res

    def assign(self):
        places = self.targets()
        if not places:
            return self.declare()
        t, n = self.r.choice(places)
        if t in ("u32", "u64") and self.r.random() < 0.3:
            self.line("%s %s= %s;" % (n, self.r.choice("+-*&|^"),
                                      self.expr(t)))
        else:
            self.line("%s = %s;" % (n, self.expr(t)))

    def loop(self):
        r = self.r
        count = r.choice([2, 3, 5, 9, 17, 40])
        if self.loops >= 3 or self.cost * count > 4000:
            return self.assign()
        i = self.name("it")
        t = r.choice(["i32", "i64", "u32"])
        self.loops += 1
        self.cost *= count
        zero, one = ("0", "1") if t == "i32" else ("(0 as %s)" % t,
                                                   "(1 as %s)" % t)
        end = str(count) if t == "i32" else "(%d as %s)" % (count, t)
        if r.random() < 0.6:
            self.line("for (%s %s = %s; %s < %s; %s = %s + %s) {" %
                      (t, i, zero, i, end, i, i, one))
            self.vars.append((t, i, False))
            self.block(r.randint(1, 5))
            if r.random() < 0.2:
                self.line("    if (%s) { %s; }" % (
                    self.expr("bool", 2), r.choice(["break", "continue"])))
            self.line("}")
            self.vars.pop()
        else:
            self.line("%s %s = %s;" % (t, i, zero))
            self.line("while (%s < %s && %s) {" % (
                i, end, "true" if r.random() < 0.6 else self.expr("bool", 2)))
            self.line("    %s = %s + %s;" % (i, i, one))
            self.vars.append((t, i, False))
            self.block(r.randint(1, 5))
            self.line("}")
            self.vars.pop()
        self.loops -= 1
        self.cost //= count

    def stmt(self):
        r = self.r
        k = r.random()
        if k < 0.22:
            self.declare()
        elif k < 0.46:
            self.assign()
        elif k < 0.56:
            self.line("if (%s) {" % self.expr("bool", 2))
            self.block(r.randint(1, 3))
            if r.random() < 0.5:
                self.line("} else {")
                self.block(r.randint(1, 3))
            self.line("}")
        elif k < 0.68:
            self.loop()
        elif k < 0.73:
            self.array_stmt()
        elif k < 0.78:
            self.vec_stmt()
        elif k < 0.83:
            self.call_stmt()
        elif k < 0.86:
            self.throw_stmt()
        elif k < 0.90:
            self.match_stmt()
        elif k < 0.92 and self.loops == 0 and self.ret != "void":
            self.line("if (%s) { return %s; }" % (self.expr("bool", 2),
                                                  self.result()))
        elif k < 0.94:
            self.text_stmt()
        elif self.cost <= 40:
            t = r.choice(SCALARS)
            self.show(t, self.expr(t))
        else:
            self.assign()

    def array_stmt(self):
        r = self.r
        if self.arrays and r.random() < 0.6:
            t, length, n = r.choice(self.arrays)
            self.line("%s[%s] = %s;" % (n, self.index(length), self.expr(t)))
            return
        t = r.choice(INTS + ("f64",))
        length = r.choice([1, 2, 4, 7, 16])
        n = self.name("a")
        self.line("%s[%d] %s = [%s];" % (t, length, n, ", ".join(
            self.expr(t, 1) for _ in range(length))))
        self.arrays.append((t, length, n))

    def vec_stmt(self):
        r = self.r
        if self.vecs and r.random() < 0.7:
            v = r.choice(self.vecs)
            at = self.vecs.index(v)
            del self.vecs[at]  # it is lent to the call
            e = self.expr("i64", 2)
            i = self.index(16)
            self.vecs.insert(at, v)
            if r.random() < 0.6:
                self.line("vec_push[i64](&mut %s, %s);" % (v, e))
            else:
                self.line("if (vec_set[i64](&mut %s, %s, %s)) { g0 += 1; }" %
                          (v, i, e))
            return
        if self.loops:
            return self.assign()
        n = self.name("q")
        self.line("Vec[i64] %s = vec_new[i64]();" % n)
        c = self.name("it")
        self.line("for (i64 %s = 0; %s < %d; %s += 1) {" % (
            c, c, r.choice([1, 8, 40]), c))
        self.line("    vec_push[i64](&mut %s, %s * %d);" % (
            n, c, r.randint(1, 99)))
        self.line("}")
        self.vecs.append(n)

    def call_stmt(self):
        fs = [f for f in self.funcs if self.can_throw or not f.throws]
        if not fs or self.cost > 300:
            return self.declare()
        f = self.r.choice(fs)
        text = self.call_text(f, 3)
        if text is None:
            return self.declare()
        if f.ret == "void":
            self.line(text + ";")
        else:
            n = self.name()
            self.line("%s %s = %s;" % (f.ret, n, text))
            self.vars.append((f.ret, n, True))

    def throw_stmt(self):
        r = self.r
        if self.can_throw and r.random() < 0.5:
            self.line("if (%s) { throw Error::Code(%s); }" % (
                self.expr("bool", 2), self.expr("i64", 1)))
            return
        fs = [f for f in self.funcs if f.throws]
        if not fs or self.cost > 100:
            return self.assign()
        saved = self.can_throw
        self.can_throw = True
        e = self.name("e")
        self.line("try {")
        self.block(r.randint(1, 3))
        self.line("} catch (%s) {" % e)
        self.line("    match (%s) {" % e)
        m = self.name("m")
        c = self.name("c")
        self.line("        Error::Message(%s) => { print_str(%s); }" % (m, m))
        self.line("        Error::Code(%s) => { g1 = g1 ^ %s; }" % (c, c))
        self.line("    }")
        self.line("}")
        self.can_throw = saved

    def match_stmt(self):
        r = self.r
        n = self.name("k")
        kind = r.randrange(3)
        arg = ("Shape::A(%s, %s)" % (self.expr("i32", 2), self.expr("f64", 2)),
               "Shape::B(%s)" % self.expr("i64", 2), "Shape::C")[kind]
        other = "Shape::B(%s)" % self.expr("i64", 1)
        self.line("Shape %s = %s;" % (n, arg))
        self.line("if (%s) { %s = %s; }" % (self.expr("bool", 2), n, other))
        self.line("match (%s) {" % n)
        x, y, z = self.name("x"), self.name("x"), self.name("x")
        for head, binds in (("Shape::A(%s, %s)" % (x, y),
                             [("i32", x), ("f64", y)]),
                            ("Shape::B(%s)" % z, [("i64", z)]),
                            ("Shape::C", [])):
            self.line("    %s => {" % head)
            mark = self.scope()
            self.vars += [(t, b, False) for t, b in binds]
            self.depth += 1
            for t, b in binds:
                self.block_use(t, b)
            self.block(1)
            self.depth -= 1
            self.leave(mark)
            self.line("    }")
        self.line("}")

    def block_use(self, t, b):
        if t == "i32":
            self.line("    g0 = g0 ^ (%s as u32);" % b)
        elif t == "f64":
            self.line("    g2 = g2 + %s;" % b)
        else:
            self.line("    g1 = g1 ^ %s;" % b)

    def text_stmt(self):
        if self.cost > 40:
            return self.assign()
        t = self.r.choice(INTS + ("bool",))
        n = self.name("s")
        self.line("str %s = $\"%s={%s}\";" % (n, t, self.expr(t, 2)))
        self.line("print_str(%s); print_nl();" % n)
        self.line("if (str_len(%s) > 6) { g0 += (%s[%d] as u32); }" % (
            n, n, self.r.randrange(4)))

    # -- functions --------------------------------------------------------

    def result(self):
        if self.ret in self.structs:
            return self.struct_lit(self.ret, 2)
        return self.expr(self.ret)

    def dump(self):
        """Fold every visible value into the globals and print them."""
        for t, n, _ in self.vars:
            if t in self.structs:
                for s in SCALARS:
                    for p in self.paths(t, n, s):
                        self.fold(s, p)
            else:
                self.fold(t, n)
        for t, length, n in self.arrays:
            i = self.name("it")
            self.line("for (i64 %s = 0; %s < %d; %s += 1) {" % (
                i, i, length, i))
            self.depth += 1
            self.fold(t, "%s[%s]" % (n, i))
            self.depth -= 1
            self.line("}")

    def fold(self, t, e):
        if t in FLOATS:
            self.line("g0 = g0 * 31 + ((%s * 8.0) as i64 as u32);" %
                      (e if t == "f64" else "(%s as f64)" % e))
        else:
            self.line("g0 = g0 * 31 + (%s as u32);" % e)

    def body(self, n):
        for _ in range(n):
            self.stmt()

    def function(self, index):
        r = self.r
        kinds = list(SCALARS) + list(self.structs)
        nparams = r.choice([0, 1, 2, 3, 4, 6, 9, 14])
        params = []
        for i in range(nparams):
            t = r.choice(kinds)
            if t in self.structs and r.random() < 0.7:
                t = r.choice(["&", "&mut "]) + t
            params.append((t, "p%d_%d" % (index, i)))
        ret = r.choice(kinds + ["void", "i64", "i32"])
        f = Function("f%d" % index, params, ret, r.random() < 0.3)
        self.can_throw = f.throws
        self.ret = ret
        self.vars = [(t, n, True) for t, n in params if t[0] != "&"]
        self.refs = [(t.split()[-1].lstrip("&"), n, t.startswith("&mut"))
                     for t, n in params if t[0] == "&"]
        self.arrays = []
        self.vecs = []
        self.line("%s %s(%s)%s {" % (
            ret, f.name, ", ".join("%s %s" % p for p in params), ""))
        self.depth = 1
        # Values that stay live across everything below.
        for _ in range(r.choice([0, 2, 6, 18])):
            self.declare(r.choice(INTS + FLOATS), 2)
        self.body(r.randint(2, 9))
        if ret == "void":
            self.dump()
        else:
            if r.random() < 0.5:
                self.dump()
            self.line("return %s;" % self.result())
        self.depth = 0
        self.line("}")
        self.line("")
        self.refs = []
        self.funcs.append(f)

    def program(self):
        r = self.r
        self.line("import collections::vec;")
        self.line("")
        for i in range(r.randint(1, 4)):
            pool = list(SCALARS) + list(self.structs)
            self.structs["S%d" % i] = [r.choice(pool) for _ in
                                       range(r.choice([1, 2, 3, 5]))]
            self.line("struct S%d { %s }" % (i, " ".join(
                "%s f%d;" % (t, k)
                for k, t in enumerate(self.structs["S%d" % i]))))
        self.line("enum Shape { A(i32, f64), B(i64), C }")
        self.globals = [("u32", "g0"), ("i64", "g1"), ("f64", "g2")]
        self.line("global g0: u32 = 1;")
        self.line("global g1: i64 = 2;")
        self.line("global g2: f64 = 0.5;")
        self.line("")
        for i in range(r.randint(2, 6)):
            self.function(i)
        self.can_throw = r.random() < 0.3
        self.ret = "i32"
        self.vars = []
        self.arrays = []
        self.vecs = []
        self.line("i32 main() {")
        self.depth = 1
        for _ in range(r.choice([1, 4, 12])):
            self.declare()
        self.body(r.randint(4, 14))
        self.dump()
        self.show("u32", "g0")
        self.show("i64", "g1")
        self.show("f64", "g2")
        self.line("return ((g0 & 63) as i32);")
        self.depth = 0
        self.line("}")
        return "\n".join(self.out) + "\n"


def main():
    text = Gen(int(sys.argv[1])).program()
    if len(sys.argv) > 2:
        with open(sys.argv[2], "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
