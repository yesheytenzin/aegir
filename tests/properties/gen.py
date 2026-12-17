#!/usr/bin/env python3
"""Typed-by-construction random Aegir program generator for M2 property tests."""
from __future__ import annotations

import argparse
import random


def gen_program(seed: int) -> str:
    rng = random.Random(seed)
    n = rng.randint(4, 12)
    lines = []
    lines.append("enum Kind { A, B(i32), C(i32, i32) }")
    lines.append("struct Point { i32 x; i32 y; }")
    lines.append("")
    lines.append("i32 main() {")
    lines.append(f"    i32 a = {rng.randint(0, 50)};")
    lines.append(f"    i32 b = {rng.randint(0, 50)};")
    lines.append(f"    i32 c = {rng.randint(0, 20)};")
    lines.append(f"    u32 u = {rng.randint(0, 100)};")
    lines.append("    i64 sum = 0;")
    lines.append(f"    Point p = Point {{ x: {rng.randint(0, 20)}, y: {rng.randint(0, 20)} }};")
    lines.append("    Kind k = Kind::A;")
    lines.append("    i32 i = 0;")
    lines.append(f"    while (i < {n}) {{")
    ops = ["a", "b", "if", "u", "sum", "point", "match", "cast"]
    rng.shuffle(ops)
    for op in ops[: rng.randint(3, len(ops))]:
        if op == "a":
            k = rng.randint(1, 50)
            lines.append(f"        a = (a + {k}) % 1000;")
        elif op == "b":
            k = rng.randint(2, 9)
            lines.append(f"        b = (b * {k}) % 997;")
        elif op == "if":
            lines.append("        if (a < b) {")
            lines.append("            c = c + a;")
            lines.append("        } else {")
            lines.append("            c = c - b;")
            lines.append("        }")
        elif op == "u":
            k = rng.randint(1, 100)
            lines.append(f"        u = u + {k};")
        elif op == "sum":
            lines.append("        sum = sum + (a as i64);")
        elif op == "point":
            lines.append("        p.x = p.x + a;")
            lines.append("        p.y = p.y - b;")
        elif op == "match":
            choice = rng.randint(0, 2)
            if choice == 0:
                lines.append("        k = Kind::A;")
            elif choice == 1:
                lines.append(f"        k = Kind::B({rng.randint(1, 20)});")
            else:
                lines.append(
                    f"        k = Kind::C({rng.randint(1, 10)}, {rng.randint(1, 10)});"
                )
            lines.append("        match (k) {")
            lines.append("            Kind::A => { c = c + 3; }")
            lines.append("            Kind::B(n) => { c = c + n; }")
            lines.append("            Kind::C(x, y) => { c = c + x - y; }")
            lines.append("        }")
        elif op == "cast":
            lines.append("        c = ((c as u32) + 7) as i32;")
    lines.append("        i = i + 1;")
    lines.append("    }")
    lines.append("    print_i32(a);")
    lines.append("    print_nl();")
    lines.append("    print_i32(b);")
    lines.append("    print_nl();")
    lines.append("    print_i32(c);")
    lines.append("    print_nl();")
    lines.append("    print_u32(u);")
    lines.append("    print_nl();")
    lines.append("    print_i64(sum);")
    lines.append("    print_nl();")
    lines.append("    print_i32(p.x);")
    lines.append("    print_nl();")
    lines.append("    print_i32(p.y);")
    lines.append("    print_nl();")
    lines.append("    return 0;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--out", default="-")
    args = ap.parse_args()
    text = gen_program(args.seed)
    if args.out == "-":
        print(text, end="")
    else:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
