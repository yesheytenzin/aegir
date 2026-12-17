# Aegir

Aegir is a C-family systems programming language with explicit types,
deterministic semantics, and no undefined behavior in well-typed code. M0 is
the first milestone: a small, total core implemented as a C compiler and
bytecode VM.

**Version:** `0.1.0-m0` (M0). The normative specification is [`spec/`](spec/00-overview.md)
and the normative grammar is [`grammar/grammar.ebnf`](grammar/grammar.ebnf);
this documentation is explanatory and defers to the specification.

## A taste of Aegir

```agr
i32 add(i32 a, i32 b) {
    return a + b;
}

i32 main() {
    i32 x = 20;
    i32 y = 22;
    print_i32(add(x, y));
    print_nl();
    return 0;
}
```

Expected output:

```text
42
```

Statements end with semicolons, declarations put the type before the name,
newlines are plain whitespace (there is no automatic semicolon insertion and
no `:=`), and every local declaration has an explicit type and initializer.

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

## Why Aegir

- **C-family syntax that fits in one sitting.** Braces, semicolons, explicit
  types before names, C-like operator precedence, no ASI, no newline
  sensitivity, and no `:=`.
- **Deterministic and total by design.** Evaluation order is fixed;
  signed integer overflow traps instead of wrapping; unsigned arithmetic wraps
  by definition; there are no implicit numeric conversions, no truthiness, no
  `null`, no garbage collector, and no undefined behavior in well-typed
  programs.
- **Small, machine-checkable surface.** M0 has 15 keywords, 7 built-in types,
  7 runtime builtins, and a fixed registry of 32 compile-time diagnostic codes
  and 4 runtime trap codes.
- **Fast feedback for people and agents.** Compilation reports at most one
  diagnostic per invocation, in a fixed phase order, with stable codes and
  caret-rendered source locations.
- **A foundation for later milestones.** Ownership, structs/enums, generics,
  contracts/proofs, and a native release backend are deferred beyond M0 and
  are not accepted by an M0 compiler.

## Documentation

- [Getting started](docs/guide/getting-started.md) — build, run, and learn the
  M0 language step by step.
- [Language reference](docs/reference/language.md) — lexical rules, grammar
  summary, types, declarations, expressions, statements, limits, builtins,
  and diagnostics.
- [CLI reference](docs/reference/cli.md) — `lang run`, `lang check`,
  `lang version`, `lang --help`, streams, and exit codes.
- [Error reference](docs/reference/errors.md) — every `E####` diagnostic and
  `R####` trap with meaning and a tested fix.
- [Compiler pipeline](docs/internals/pipeline.md) — M0 stages, module
  boundaries, invariants, and test gates.
- [Coverage map](docs/reference/coverage.md) — grammar productions, keywords,
  builtins, CLI commands, and diagnostic codes mapped to their documentation.
- [Migration notes](docs/guide/migration/0.1.0-m0.md) — the initial M0
  baseline and compatibility policy.
- [RFC template](docs/rfcs/0000-template.md) — how to propose language changes.
- [Normative specification](spec/00-overview.md) — `spec/00-overview.md`
  through `spec/08-errors.md`, plus `spec/diagnostics.md`,
  `spec/version.md`, and `spec/features.toml`.
- [Normative grammar](grammar/grammar.ebnf) — authoritative EBNF for M0.

## Repository layout

| Path | What it holds |
|---|---|
| `src/` | M0 compiler implementation, organized by pipeline stage (driver, lexer, parser/AST, semantic checker, typed IR, bytecode VM/runtime) |
| `spec/` | normative specification (`00-overview.md` … `08-errors.md`, `diagnostics.md`, `version.md`, `features.toml`) |
| `grammar/` | normative EBNF grammar (`grammar.ebnf`) |
| `tests/` | conformance tests (`tests/conformance/`) and the test entry point (`tests/run-tests.sh`) |
| `tools/` | reference interpreter and supporting tooling (`tools/reference/`) |
| `examples/` | runnable M0 example programs (including `examples/hello.agr`) |
| `docs/` | guide, reference, internals, migration notes, and RFCs |
| `Makefile` | build and test entry points |
| `build/` | generated build outputs per configuration (for example `build/release/`, `build/asan/`); not committed |
| `README.md` | this overview |

## Building and testing

```sh
make                        # build the M0 compiler into build/release/lang
make test                   # run the conformance/test suite
make CONFIG=asan test       # run the test suite under AddressSanitizer
```

The M0 test suite is driven by `tests/run-tests.sh` and covers the accepted
feature rows in `spec/features.toml`, including every diagnostic and trap
code. Deferred M1 features are not built or tested in M0.

## License

MIT. See [`LICENSE`](LICENSE) for the license text.
