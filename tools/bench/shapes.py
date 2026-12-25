#!/usr/bin/env python3
"""Deterministic generated programs in many shapes for compile-time scaling.

Each shape is a function (root, n) -> entry path relative to root. Program size
is proportional to n, so compiling shape(4 * n) should cost about four times
shape(n). Every program type-checks, runs, and prints one checksum line.

usage: shapes.py <shape|all> <n> <outdir>
"""

from __future__ import annotations

import pathlib
import sys

SHAPES = {}


def shape(base):
    """Register a shape; `base` is the size used by the scaling gate."""
    def deco(fn):
        SHAPES[fn.__name__] = (fn, base)
        return fn
    return deco


def _write(root, rel, lines):
    path = pathlib.Path(root) / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def _call_tree(calls, width=40):
    """Group many `s = ...;` statements into functions of bounded size."""
    out = []
    level = 0
    while len(calls) > width:
        nxt = []
        for i in range(0, len(calls), width):
            name = f"group{level}_{i // width}"
            out.append(f"i64 {name}(i64 x) {{")
            out.append("    i64 s = x;")
            out.extend("    " + c for c in calls[i:i + width])
            out.append("    return s;")
            out.append("}")
            nxt.append(f"s = {name}(s);")
        calls = nxt
        level += 1
    out.append("i32 main() {")
    out.append("    i64 s = 1;")
    out.extend("    " + c for c in calls)
    out.append("    print_i64(s);")
    out.append("    print_nl();")
    out.append("    return 0;")
    out.append("}")
    return out


@shape(1500)
def functions(root, n):
    """Many small functions with loops, branches and checked arithmetic."""
    out = []
    for i in range(n):
        out += [
            f"i64 fn_{i}(i64 x, i64 b) {{",
            "    i64 a = x;",
            "    i64 i = 0;",
            "    while (i < 3) {",
            f"        if (a % 2 == 0) {{ a = (a * 31 + b + {i}) % 1000003; }}"
            " else { a = a + b; }",
            "        i = i + 1;",
            "    }",
            "    return a;",
            "}",
        ]
    out += _call_tree([f"s = fn_{i}(s, 7);" for i in range(n)])
    _write(root, "main.agr", out)
    return "main.agr"


@shape(600)
def types(root, n):
    """Many structs and enums that nest, are built, matched and updated."""
    out = []
    for i in range(n):
        inner = f"Rec{i - 1}" if i % 8 else "i64"
        out += [
            f"struct Rec{i} {{",
            "    i64 id;",
            "    i32 weight;",
            f"    {inner} inner;",
            "}",
            f"enum State{i} {{",
            "    Idle,",
            "    Busy(i64),",
            "    Pair(i64, i32)",
            "}",
            f"i64 step_{i}(State{i} st, i64 x) {{",
            "    match (st) {",
            f"        State{i}::Idle => {{ return x % 1000; }}",
            f"        State{i}::Busy(v) => {{ return (v + x) % 1000; }}",
            f"        State{i}::Pair(v, w) => "
            "{ return (v + (w as i64)) % 1000; }",
            "    }",
            "}",
        ]
    calls = []
    for i in range(n):
        base = i - i % 8
        value = "s"
        for k in range(base, i + 1):
            value = f"Rec{k} {{ id: s, weight: {k % 90}, inner: {value} }}"
        out += [
            f"i64 use_{i}(i64 x) {{",
            "    i64 s = x;",
            f"    Rec{i} r = {value};",
            "    r.id = r.id + 1;",
            f"    State{i} st = State{i}::Pair(r.id, r.weight);",
            f"    return step_{i}(st, s) + step_{i}(State{i}::Busy(3), s);",
            "}",
        ]
        calls.append(f"s = use_{i}(s) % 1000;")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(400)
def generics(root, n):
    """Many distinct instantiations of generic types and functions."""
    out = [
        "struct Box[T] { T value; i64 tag; }",
        "struct Duo[A, B] { A first; B second; }",
        "T unbox[T](Box[T] b) { return b.value; }",
        "Box[T] rebox[T](T v, i64 tag) {"
        " return Box[T] { value: v, tag: tag }; }",
        "A duo_first[A, B](Duo[A, B] d) { return d.first; }",
        "Option[T] wrap[T](T v, bool some) {",
        "    if (some) { return Option[T]::Some(v); }",
        "    return Option[T]::None;",
        "}",
    ]
    calls = []
    for i in range(n):
        out += [
            f"struct Key{i} {{ i64 id; i32 extra; }}",
            f"i64 inst_{i}(i64 x) {{",
            f"    Key{i} k = Key{i} {{ id: x, extra: {i % 100} }};",
            f"    Box[Key{i}] b = rebox[Key{i}](k, {i});",
            f"    Duo[Key{i}, i64] d = Duo[Key{i}, i64] "
            f"{{ first: unbox[Key{i}](b), second: x }};",
            f"    Key{i} back = duo_first[Key{i}, i64](d);",
            f"    Option[Key{i}] o = wrap[Key{i}](back, x > 0);",
            "    match (o) {",
            "        Option::Some(v) => "
            "{ return v.id + (v.extra as i64); }",
            "        Option::None => { return 1; }",
            "    }",
            "}",
        ]
        calls.append(f"s = inst_{i}(s) % 100003;")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(150)
def modules(root, n):
    """Many modules in a layered import graph."""
    for i in range(n):
        deps = sorted({j for j in (i - 1, i // 2) if 0 <= j < i})
        out = [f"import mods::m{j};" for j in deps]
        out += [
            f"pub const LIMIT_{i}: i64 = {1000 + i};",
            f"pub struct Item{i} {{ i64 id; i64 cost; }}",
        ]
        for k in range(6):
            out += [
                f"i64 private_{i}_{k}(i64 x) {{",
                f"    if (x > LIMIT_{i}) {{ return x % LIMIT_{i}; }}",
                f"    return x + {k};",
                "}",
            ]
        out += [
            f"pub i64 m{i}_run(i64 x) {{",
            f"    Item{i} it = Item{i} {{ id: x % 1000, cost: {i} }};",
            "    i64 s = it.id + it.cost;",
        ]
        out += [f"    s = private_{i}_{k}(s);" for k in range(6)]
        out += [f"    s = s + LIMIT_{j};" for j in deps]
        out += ["    return s % 100003;", "}"]
        _write(root, f"mods/m{i}.agr", out)
    out = [f"import mods::m{i};" for i in range(n)]
    out += _call_tree([f"s = m{i}_run(s);" for i in range(n)])
    _write(root, "main.agr", out)
    _write(root, "lang.toml", [
        'name = "shapemodules"', 'version = "0.1.0"', 'entry = "main.agr"'])
    return "main.agr"


@shape(1500)
def long_function(root, n):
    """One function whose body grows: straight code, branches, block locals."""
    out = [
        "i64 long_body(i64 x) {",
        "    i64 a = x;",
        "    i64 b = 3;",
    ]
    for i in range(n):
        k = i % 4
        if k == 0:
            out.append(f"    a = (a * 7 + b + {i}) % 1000003;")
        elif k == 1:
            out.append(f"    if (a > {i}) {{ b = (b + a) % 997; }}"
                       f" else {{ b = b + {i % 13}; }}")
        elif k == 2:
            out.append(f"    {{ i64 t{i} = a ^ b; a = (t{i} + {i}) % 65521; }}")
        else:
            out.append(f"    while (b > {500 + i % 300}) {{ b = b - 211; }}")
    out += ["    return a + b;", "}"]
    out += _call_tree(["s = long_body(s);"])
    _write(root, "main.agr", out)
    return "main.agr"


@shape(400)
def many_locals(root, n):
    """One function with many simultaneously live locals."""
    out = ["i64 locals_body(i64 x) {", "    i64 v0 = x;"]
    for i in range(1, n):
        out.append(f"    i64 v{i} = (v{i - 1} + v{i // 2} + {i}) % 10007;")
    out.append("    i64 s = 0;")
    for i in range(0, n, 2):
        out.append(f"    s = s + v{i};")
    out += ["    return s;", "}"]
    out += _call_tree(["s = locals_body(s);"])
    _write(root, "main.agr", out)
    return "main.agr"


@shape(80)
def deep_expressions(root, n):
    """Deeply nested and very wide expressions."""
    out = []
    calls = []
    for i in range(n):
        deep = "x"
        for k in range(60):
            deep = f"(({deep} + {k % 7}) ^ {k})"
        wide = " + ".join(f"(x % {k + 2})" for k in range(120))
        out += [f"i64 expr_{i}(i64 v) {{",
                "    i64 x = v % 1000;",
                f"    i64 a = {deep};",
                f"    i64 b = {wide};",
                f"    return (a + b + {i}) % 100003;",
                "}"]
        calls.append(f"s = expr_{i}(s);")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(1)
def wide_expression(root, n):
    """One expression with a growing number of operands."""
    out = ["i64 wide(i64 x) {", "    return x % 7"]
    out += [f"        + (x % {k % 97 + 2}) * {k % 11}" for k in range(1200 * n)]
    out += ["        ;", "}"]
    out += _call_tree(["s = wide(s);"])
    _write(root, "main.agr", out)
    return "main.agr"


@shape(1500)
def strings(root, n):
    """Many distinct string literals and string operations."""
    out = []
    calls = []
    for i in range(0, n, 5):
        out.append(f"i64 text_{i}(i64 x) {{")
        out.append(f"    str label = \"label number {i} with some text\";")
        for k in range(1, 4):
            out.append(f"    if (x == {i + k}) "
                       f"{{ label = \"alternative {i + k} é\\n\"; }}")
        out.append(f"    if (label == \"shared literal\") {{ return {i}; }}")
        out.append(f"    if (label == \"unique tail {i}\") {{ return 7; }}")
        out.append("    return (x + str_len(label)) % 100003;")
        out.append("}")
        calls.append(f"s = text_{i}(s);")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(300)
def traits(root, n):
    """Many traits, implementations, and bounded generic calls."""
    out = [
        "trait Shared {",
        "    i64 key(Self v);",
        "}",
        "i64 key_of[T: Shared](T v) { return v.key(); }",
    ]
    calls = []
    for i in range(n):
        out += [
            f"trait Ops{i} {{",
            f"    i64 scale_{i}(Self v, i64 by);",
            "}",
            f"struct Obj{i} {{ i64 n; }}",
            f"impl Shared for Obj{i} {{",
            f"    i64 key(Obj{i} v) {{ return v.n + {i}; }}",
            "}",
            f"impl Ops{i} for Obj{i} {{",
            f"    i64 scale_{i}(Obj{i} v, i64 by) "
            "{ return (v.n * by) % 1009; }",
            "}",
            f"impl Obj{i} {{",
            f"    i64 plain(Obj{i} v) {{ return v.n + 1; }}",
            "}",
            f"i64 via_{i}[T: Ops{i} + Shared](T v) {{",
            f"    return v.scale_{i}(3);",
            "}",
            f"i64 trait_{i}(i64 x) {{",
            f"    Obj{i} o = Obj{i} {{ n: x }};",
            f"    Obj{i} p = Obj{i} {{ n: x + 1 }};",
            f"    Obj{i} q = Obj{i} {{ n: x + 2 }};",
            f"    return (key_of[Obj{i}](o) + via_{i}[Obj{i}](p)"
            " + q.plain()) % 10007;",
            "}",
        ]
        calls.append(f"s = trait_{i}(s);")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(1000)
def match_arms(root, n):
    """Large integer and string-free match statements and expressions."""
    out = ["i64 table(i64 x) {", "    match (x) {"]
    out += [f"        {i * 3} => {{ return {i * 7 % 1000}; }}"
            for i in range(n)]
    out += ["        _ => { return x % 100; }", "    }", "}",
            "i64 pick(i64 x) {", "    i64 r = match (x) {"]
    out += [f"        {i * 5} if x > {i % 3} => {i % 100}," for i in range(n)]
    out += ["        _ => 1", "    };", "    return r;", "}"]
    out += _call_tree(["s = table(s) + 3;", "s = pick(s) + 2;"])
    _write(root, "main.agr", out)
    return "main.agr"


@shape(1000)
def globals_consts(root, n):
    """Many module constants and globals with initializer dependencies."""
    out = ["const C0: i64 = 1;"]
    calls = []
    for i in range(1, n):
        out.append(f"const C{i}: i64 = (C{i - 1} + {i}) % 10007;")
    for i in range(0, n, 4):
        out.append(f"global g{i}: i64 = C{i};")
        out.append(f"i64 bump_{i}(i64 x) {{ g{i} = g{i} + x; "
                   f"return (g{i} + C{n - 1 - i}) % 10007; }}")
        calls.append(f"s = bump_{i}(s);")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(400)
def closures(root, n):
    """Many capturing closures and function values."""
    out = ["i64 apply(fn(i64) -> i64 f, i64 x) { return f(x); }"]
    calls = []
    for i in range(n):
        out += [
            f"fn(i64) -> i64 adder_{i}(i64 k) {{",
            f"    return fn(i64 x) -> i64 {{ return (x + k + {i}) % 10007; }};",
            "}",
            f"i64 closure_{i}(i64 x) {{",
            f"    fn(i64) -> i64 f = adder_{i}(x);",
            f"    return apply(f, {i});",
            "}",
        ]
        calls.append(f"s = closure_{i}(s);")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


@shape(500)
def contracts(root, n):
    """Many functions with contracts, arrays and bounds checks."""
    out = []
    calls = []
    for i in range(n):
        out += [
            f"i64 sum_{i}(i64 n) requires n >= 0 && n <= 8; "
            "ensures result >= 0;",
            "{",
            f"    i64[8] a = [1, 2, 3, 4, 5, 6, 7, {i % 50}];",
            "    i64 i = 0;",
            "    i64 s = 0;",
            "    while (i < n) invariant i >= 0 && i <= n; decreases n - i;",
            "    {",
            "        s = s + a[i];",
            "        i = i + 1;",
            "    }",
            "    return s;",
            "}",
        ]
        calls.append(f"s = s + sum_{i}(s % 9);")
    out += _call_tree(calls)
    _write(root, "main.agr", out)
    return "main.agr"


def generate(name, n, outdir):
    fn, _base = SHAPES[name]
    root = pathlib.Path(outdir)
    root.mkdir(parents=True, exist_ok=True)
    return root / fn(root, n)


def main():
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    names = list(SHAPES) if sys.argv[1] == "all" else [sys.argv[1]]
    for name in names:
        if name not in SHAPES:
            print(f"unknown shape {name}", file=sys.stderr)
            return 2
        print(generate(name, int(sys.argv[2]),
                       pathlib.Path(sys.argv[3]) / name))
    return 0


if __name__ == "__main__":
    sys.exit(main())
