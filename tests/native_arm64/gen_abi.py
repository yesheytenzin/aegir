#!/usr/bin/env python3
"""Generate a C <-> Aegir calling-convention test program.

Usage: gen_abi.py <seed> <prefix>

Writes <prefix>.agr, <prefix>.c, and <prefix>.exp (the expected stdout, computed
here). Each program has random signatures of up to 14 parameters over scalars
and @repr(c) structs, weighted toward homogeneous float structs. Every
signature is called Aegir->C, C->Aegir, Aegir->Aegir, through function pointers
in both directions, and through a C callback. Callees hash all fields of all
parameters and derive the result from the hash, so any misplaced byte shows.
"""
import random
import sys

SCALARS = {"i32": "int32_t", "i64": "int64_t", "u32": "uint32_t",
           "u64": "uint64_t", "bool": "bool", "f32": "float", "f64": "double"}
MASK = (1 << 64) - 1
NSTRUCTS = 6
NFUNCS = 14


class Gen:
    def __init__(self, seed):
        self.rng = random.Random(seed)
        self.structs = {}
        for i in range(NSTRUCTS):
            self.structs["S%d" % i] = self.fields()

    def fields(self):
        r = self.rng
        names = list(SCALARS)
        kind = r.random()
        if kind < 0.4:
            fields = [r.choice(["f32", "f64"])] * r.randint(1, 5)
            if r.random() < 0.2:
                fields[r.randrange(len(fields))] = r.choice(names)
            return fields
        if kind < 0.6 and self.structs:
            pool = list(self.structs) + names
            return [r.choice(pool) for _ in range(r.randint(1, 3))]
        return [r.choice(names) for _ in range(r.randint(1, 6))]

    def ctype(self, t):
        return SCALARS.get(t, t)

    def leaves(self, t, path):
        if t in self.structs:
            for i, f in enumerate(self.structs[t]):
                yield from self.leaves(f, "%s.f%d" % (path, i))
        else:
            yield t, path

    def aggregate(self, t, parts, c):
        if c:
            return "(%s){%s}" % (t, ", ".join(
                ".f%d = %s" % p for p in enumerate(parts)))
        return "%s { %s }" % (t, ", ".join(
            "f%d: %s" % p for p in enumerate(parts)))

    def literal(self, t, vals, c):
        if t in self.structs:
            return self.aggregate(
                t, [self.literal(f, vals, c) for f in self.structs[t]], c)
        v = self.rng.randint(1, 100)
        if t == "bool":
            vals.append(v & 1)
            return "true" if v & 1 else "false"
        vals.append(v)
        if t in ("f32", "f64"):
            return "%d.0%s" % (v, "f" if c and t == "f32" else "")
        return str(v)

    def result(self, t, c, counter):
        if t in self.structs:
            return self.aggregate(
                t, [self.result(f, c, counter) for f in self.structs[t]], c)
        counter[0] += 1
        k = counter[0]
        if t == "bool":
            return "((h + %d) %% 2 == 0)" % k
        if c:
            return "(%s)((h + %du) %% 97u)" % (SCALARS[t], k)
        expr = "((h + %d) %% 97)" % k
        return expr if t == "u64" else "(%s as %s)" % (expr, t)

    def result_values(self, t, h):
        out = []
        for i, (leaf, _) in enumerate(self.leaves(t, "")):
            v = (h + i + 1) & MASK
            out.append(int(v % 2 == 0) if leaf == "bool" else v % 97)
        return out

    def hash_code(self, t, path, c):
        out = []
        for leaf, p in self.leaves(t, path):
            if c:
                out.append("h = h * 31u + (uint64_t)%s;" % p)
            elif leaf == "bool":
                out.append("if (%s) { h = h * 31 + 1; } else { h = h * 31; }"
                           % p)
            elif leaf == "u64":
                out.append("h = h * 31 + %s;" % p)
            else:
                out.append("h = h * 31 + (%s as u64);" % p)
        return " ".join(out)


def hash_values(vals, h):
    for v in vals:
        h = (h * 31 + v) & MASK
    return h


def generate(seed):
    g = Gen(seed)
    agr, main, expected = [], [], []
    c = ["#include <stdbool.h>", "#include <stdint.h>"]
    for name, fields in g.structs.items():
        agr.append("@repr(c) struct %s { %s }" % (name, " ".join(
            "%s f%d;" % (f, i) for i, f in enumerate(fields))))
        c.append("typedef struct %s { %s } %s;" % (name, " ".join(
            "%s f%d;" % (g.ctype(f), i) for i, f in enumerate(fields)), name))
    pool = list(SCALARS) + list(g.structs) * 2
    for k in range(NFUNCS):
        params = [g.rng.choice(pool) for _ in range(g.rng.randint(0, 14))]
        ret = g.rng.choice(pool)
        types = ", ".join(params)
        alist = ", ".join("%s p%d" % (t, i) for i, t in enumerate(params))
        clist = ", ".join("%s p%d" % (g.ctype(t), i)
                          for i, t in enumerate(params)) or "void"
        cret = g.ctype(ret)

        def body(is_c):
            parts = [g.hash_code(t, "p%d" % i, is_c)
                     for i, t in enumerate(params)]
            return "%s h = %d; %s return %s;" % (
                "uint64_t" if is_c else "u64", k, " ".join(parts),
                g.result(ret, is_c, [0]))

        agr += ['extern "C" %s c%d(%s);' % (ret, k, alist),
                'extern "C" u64 direct%d();' % k,
                'extern "C" u64 callback%d(fn(%s) -> %s cb);' % (k, types, ret),
                'extern "C" %s a%d(%s) { %s }' % (ret, k, alist, body(False)),
                "%s i%d(%s) { %s }" % (ret, k, alist, body(False))]
        c += ["%s c%d(%s) { %s }" % (cret, k, clist, body(True)),
              "%s a%d(%s);" % (cret, k, clist)]

        def call(is_c):
            vals = []
            args = ", ".join(g.literal(t, vals, is_c) for t in params)
            out = g.result_values(ret, hash_values(vals, k))
            return args, hash_values(out, 7)

        for name, sig, callee, uses in (
                ("direct%d" % k, "void", "a%d" % k, [""]),
                ("callback%d" % k, "%s (*cb)(%s)" % (cret, clist), "cb",
                 ["i%d" % k, "a%d" % k])):
            args, want = call(True)
            c.append("uint64_t %s(%s) { %s r = %s(%s); uint64_t h = 7u; %s "
                     "return h; }" % (name, sig, cret, callee, args,
                                      g.hash_code(ret, "r", True)))
            for use in uses:
                main.append("print_u64(%s(%s)); print_nl();" % (name, use))
                expected.append(want)
        for callee in ("c%d" % k, "a%d" % k, "i%d" % k, "g"):
            args, want = call(False)
            bind = ""
            if callee == "g":
                bind = "fn(%s) -> %s g = %s%d; " % (
                    types, ret, g.rng.choice("cai"), k)
            main.append("{ %s%s r = %s(%s); u64 h = 7; %s print_u64(h); "
                        "print_nl(); }" % (bind, ret, callee, args,
                                           g.hash_code(ret, "r", False)))
            expected.append(want)
    agr.append('i32 main() {\n    unchecked "proof: signatures match the C '
               'helper" {\n        %s\n    }\n    return 0;\n}'
               % "\n        ".join(main))
    return agr, c, expected


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    agr, c, expected = generate(int(sys.argv[1]))
    for ext, lines in ((".agr", agr), (".c", c), (".exp", expected)):
        with open(sys.argv[2] + ext, "w", encoding="utf-8") as f:
            f.write("".join("%s\n" % line for line in lines))


if __name__ == "__main__":
    main()
