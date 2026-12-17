# Aegir

Aegir is a C-family systems programming language with explicit types,
deterministic semantics, and no undefined behavior in well-typed code. M1
builds on M0's total core with structs and enums, exhaustive `match`, explicit
`as` casts, and a checked move/borrow model with parameter-only references,
implemented as a C11 compiler and bytecode VM with an independent Python
conformance oracle.

**Version:** `0.2.0-m1` (M1). The normative specification is [`spec/`](spec/00-overview.md)
and the normative grammar is [`grammar/grammar.ebnf`](grammar/grammar.ebnf);
this documentation is explanatory and defers to the specification.

## A taste of Aegir

```agr
struct Point { i32 x; i32 y; }

enum Shape {
    Dot,
    Line(i32),
    Rect(i32, i32)
}

i32 area(Shape s) {
    match (s) {
        Shape::Dot => { return 0; }
        Shape::Line(n) => { return n; }
        Shape::Rect(w, h) => { return w * h; }
    }
}

void bump(&mut Point p) {
    p.x = p.x + 1;
}

i32 main() {
    Point p = Point { y: 2, x: 40 };
    bump(&mut p);
    print_i32(p.x + p.y);
    print_nl();
    Shape s = Shape::Rect(6, 7);
    print_i32(area(s));
    print_nl();
    print_u32(-1 as u32);
    print_nl();
    return 0;
}
```

Expected output:

```text
43
42
4294967295
```

Statements end with semicolons, declarations put the type before the name,
newlines are plain whitespace (there is no automatic semicolon insertion and
no `:=`), and every local declaration has an explicit type and initializer.
Structs and enums have Copy scalar fields/payloads in M1 and are move-only;
references `&T`/`&mut T` are parameter-only, temporary views with static
borrow checking.

## Quick start

Build the compiler and run the hello-world example:

```sh
make && build/release/lang run examples/hello.agr
```

Check a file without executing it, or inspect the tool version and help:

```sh
build/release/lang check examples/hello.agr
build/release/lang version
build/release/lang --help
```

The CLI still has exactly four operations: `run`, `check`, `version`, and
`--help`.

## Why Aegir

- **C-family syntax that fits in one sitting.** Braces, semicolons, explicit
  types before names, C-like operator precedence, no ASI, no newline
  sensitivity, and no `:=`.
- **Deterministic and total by design.** Evaluation order is fixed; signed
  integer overflow traps instead of wrapping; unsigned arithmetic wraps by
  definition; there are no implicit numeric conversions, no truthiness, no
  `null`, no garbage collector, and no undefined behavior in well-typed
  programs.
- **Small, machine-checkable surface.** M1 has 20 keywords, 7 built-in types
  plus structs/enums and parameter-only references, 7 runtime builtins, and a
  fixed registry of 49 compile-time diagnostic codes and 4 runtime trap codes,
  governed by simplicity budgets in `spec/budgets.toml`.
- **Statically checked ownership.** Struct/enum values move; use after move is
  `E0401`; shared/mutable borrows are exclusive (`E0402`/`E0403`/`E0404`);
  reference locals/fields/returns are rejected (`E0327`); references cannot
  escape a call. No GC, RC, hidden clone, or destructor.
- **Fast feedback for people and agents.** Compilation reports at most one
  diagnostic per invocation, in a fixed phase order, with stable codes and
  caret-rendered source locations.
- **A foundation for later milestones.** Arrays/slices/pointers, generics and
  `Option`/`Result`, contracts/proofs, modules/stdlib, and a native release
  backend remain deferred beyond M1 and are not accepted by an M1 compiler.

## Documentation

- [Getting started](docs/guide/getting-started.md) — build, run, and learn the
  M1 language step by step.
- [Language reference](docs/reference/language.md) — lexical rules, grammar
  summary, built-in and user types, structs/enums, match, casts, ownership and
  borrows, statements, expressions, limits, builtins, and diagnostics.
- [CLI reference](docs/reference/cli.md) — `lang run`, `lang check`,
  `lang version`, `lang --help`, streams, and exit codes.
- [Error reference](docs/reference/errors.md) — every `E####` diagnostic and
  `R####` trap with meaning and a tested fix.
- [Compiler pipeline](docs/internals/pipeline.md) — M1 stages, module
  boundaries, bytecode v2, invariants, and test gates.
- [Coverage map](docs/reference/coverage.md) — grammar productions, keywords,
  builtins, CLI commands, and diagnostic codes mapped to their documentation.
- [Migration notes](docs/guide/migration/0.2.0-m1.md) — M0 to M1 changes and
  compatibility policy.
- [RFC template](docs/rfcs/0000-template.md) — how to propose language changes.
- [Normative specification](spec/00-overview.md) — `spec/00-overview.md`
  through `spec/08-errors.md`, plus `spec/diagnostics.md`,
  `spec/version.md`, `spec/features.toml`, and `spec/budgets.toml`.
- [Normative grammar](grammar/grammar.ebnf) — authoritative EBNF for M1.

## Repository layout

| Path | What it holds |
|---|---|
| `src/` | M1 compiler implementation by pipeline stage (driver, lexer, parser/AST, semantic/ownership checker, typed module/bytecode lowerer/encoder/verifier, VM/runtime) |
| `spec/` | normative specification (`00-overview.md` … `08-errors.md`, `diagnostics.md`, `version.md`, `features.toml`, `budgets.toml`) |
| `grammar/` | normative EBNF grammar (`grammar.ebnf`) |
| `tests/` | conformance tests (`tests/conformance/`), host unit tests (`tests/unit/`), and `tests/run-tests.sh` |
| `tools/` | reference interpreter (`tools/reference/refinterp.py`) and spec/simplicity checker (`tools/spec-check/check_spec.py`) |
| `examples/` | runnable M1 example programs (including `examples/hello.agr`) |
| `docs/` | guide, reference, internals, migration notes, and RFCs |
| `Makefile` | build and test entry points |
| `build/` | generated build outputs per configuration (for example `build/release/`, `build/debug/`, `build/asan/`); not committed |
| `README.md` | this overview |

## Building and testing

```sh
make                        # build the M1 compiler into build/release/lang
make spec-check             # validate feature matrix, grammar/diag coverage, budgets, deferred probes
make test                   # spec-check + conformance/test suite
make unit                   # host unit tests (bytecode v2, verifier, VM ops)
make CONFIG=asan test       # run the test suite under AddressSanitizer
tests/run-tests.sh --ref build/release/lang  # differential vs Python oracle
```

The M1 test suite is driven by `tests/run-tests.sh` and covers accepted feature
rows in `spec/features.toml`, including every registered diagnostic and trap
code, plus `--ref` differential checks against `tools/reference/refinterp.py`.
Deferred M1 features are not built or tested and are probed as rejected by
`make spec-check`.

## License

MIT. See [`LICENSE`](LICENSE) for the license text.
