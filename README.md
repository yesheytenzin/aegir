# Aegir

Aegir is a C-family systems programming language with explicit types,
deterministic semantics, and no undefined behavior in well-typed code. M3
builds on M2's verified bytecode/IR, native AOT C backend, `librt`, optimizer,
value-only FFI, and OS-thread concurrency with runtime-checked contracts
(`requires`/`ensures`/`invariant`/`decreases`, traps `R0006`–`R0009`), a
`lang verify` proof gate (built-in and optional external SMT solver,
obligations/IDs/hashes, waivers, cache, counterexamples), source-located trap
stack reports with bytecode v4 line tables and `#line`/DWARF debug info,
`-v`/JSON stage timing, versioned JSON diagnostics, a security threat
model/regression suite, and mirrored CI/release engineering.

**Version:** `0.4.0-m3` (M3). The normative specification is [`spec/`](spec/00-overview.md)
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

M3 adds function and loop contracts with `lang verify`:

```agr
i32 sum_to(i32 n) requires n >= 0;
{
    i32 i = 0;
    i32 s = 0;
    while (i < n) invariant i >= 0 && i <= n; decreases n - i;
    {
        s = s + i;
        i = i + 1;
    }
    return s;
}
```

`lang verify` proves the loop invariant/decreases and call-site precondition
obligations (built-in linear-arithmetic solver; `--solver <path>` optionally
uses `z3 -smt2 -in`), writes `build/verify/obligations.json` and
`waivers.json`, and exits nonzero when an obligation is failed/unknown or a
waiver is unjustified. Runtime contract checks are always enabled (VM, native,
and reference) and trap with source-located stack frames.

M2 also includes threads/channels/mutexes/atomics and value-only FFI:

```agr
void producer(chan c, i32 n) {
    i32 i = 1;
    while (i <= n) {
        chan_send(c, i as i64);
        i = i + 1;
    }
    chan_close(c);
}

i32 main() {
    chan c = chan_create(2);
    Thread t = spawn producer(c, 100);
    i64 sum = 0;
    i64 v = 0;
    while (chan_recv(c, &mut v)) {
        sum = sum + v;
    }
    join(t);
    print_i64(sum);
    print_nl();
    return 0;
}
```

Output: `5050`.

Statements end with semicolons, declarations put the type before the name,
newlines are plain whitespace (there is no automatic semicolon insertion and
no `:=`), and every local declaration has an explicit type and initializer.
Structs/enums are move-only; `Thread` is move-only; `chan`/`mutex`/`atomic`
are Copy Send/Share handles; references `&T`/`&mut T` are parameter-only
temporary views with static borrow checking.

## Quick start

Build the compiler, runtime library, and run the hello-world example:

```sh
make && build/release/lang run examples/hello.agr
build/release/lang run examples/m3_tour.agr
build/release/lang verify examples/m3_tour.agr --list
```

Build and run a native executable, or inspect deterministic IR/C:

```sh
build/release/lang build examples/hello.agr -o /tmp/hello_native
/tmp/hello_native
build/release/lang build --emit=ir examples/hello.agr
build/release/lang build --emit=c examples/hello.agr
build/release/lang run --release examples/hello.agr
```

Check a file without executing it, or inspect version/help:

```sh
build/release/lang check examples/hello.agr
build/release/lang version    # aegir 0.4.0-m3
build/release/lang --help
```

## Why Aegir

- **C-family syntax that fits in one sitting.** Braces, semicolons, explicit
  types before names, C-like operator precedence, no ASI, no newline
  sensitivity, and no `:=`.
- **Deterministic and total by design.** Evaluation order is fixed; signed
  integer overflow traps instead of wrapping; unsigned arithmetic wraps by
  definition; there are no implicit numeric conversions, no truthiness, no
  `null`, no garbage collector, and no undefined behavior in well-typed
  programs.
- **Small, machine-checkable surface.** M3 has 29 keywords, 11 built-in type
  keywords plus the predeclared `Thread` type name, structs/enums and
  parameter-only references, 21 runtime builtins, and a fixed registry of 53
  compile-time diagnostic codes and 10 runtime trap codes, governed by
  simplicity/compile budgets in `spec/budgets.toml`.
- **Statically checked ownership and concurrency.** Struct/enum/`Thread` values
  move; use after move is `E0401`; shared/mutable borrows are exclusive
  (`E0402`–`E0404`); references cannot escape a call or cross a thread
  (`E0332`); `chan`/`mutex`/`atomic` are synchronized Copy Send/Share handles.
- **Real speed.** `lang build` emits plain C11 from verified bytecode, runs a
  verified cheap optimizer (constant folding, DCE, proof-backed identity check
  elision), compiles with `cc -O2 -Wall -Wextra -Werror`, and links `librt`;
  the dev VM (`lang run`) and Python reference interpreter remain oracles for
  differential testing.
- **Safe boundaries.** `extern "C"` accepts only value C-compatible scalars
  and flat structs (no pointers/strings/callbacks yet); native links the C
  symbol, while the VM/reference trap `R0005` if an extern call executes.
- **Trust gate for agents and people.** Contracts are documented in
  `spec/contracts.md`; `lang verify` gives deterministic obligation IDs,
  content hashes, proved/failed/unknown statuses, counterexamples, and a
  content-addressed proof cache. Runtime traps report exact `.agr` file/line/
  column frames identically in VM, native, and reference engines; `#line` and
  `-g` map gdb/lldb breakpoints and frames back to `.agr` lines.
- **Fast feedback for people and agents.** Compilation reports at most one
  diagnostic per invocation in fixed phase order, with stable codes and
  caret-rendered byte-column locations; `--json` emits a versioned machine
  schema and `-v` prints stable stage timings to stderr.

## Documentation

- [Getting started](docs/guide/getting-started.md) — build, run, and learn the
  M1/M2 language step by step.
- [Language reference](docs/reference/language.md) — lexical/grammar summary,
  types, structs/enums, match, casts, ownership/borrows, M2 FFI/concurrency,
  statements, expressions, limits, builtins, and diagnostics.
- [CLI reference](docs/reference/cli.md) — `lang run`, `lang build`, `lang
  check`, `lang verify`, `lang version`, `--help`, `--emit`, optimization/link
  flags, `--json`, `-v`, streams, and exit codes.
- [Error reference](docs/reference/errors.md) — every `E####` diagnostic and
  `R####` trap with meaning and a tested fix.
- [Compiler pipeline](docs/internals/pipeline.md) — M3 stages, verify/debug
  modules, bytecode v4, invariants, and test gates.
- [Contracts and verification spec](spec/contracts.md) — normative contracts,
  runtime traps, obligations/solvers/waivers/cache, and `lang verify`.
- [Debugging guide](docs/internals/debugging.md) — gdb/lldb, `#line`/DWARF,
  trap stack frames, stripped binaries, and profiling.
- [Security model](docs/internals/security.md) and [trusted core](docs/internals/trusted-core.md) —
  threat model, boundaries, limits, TCB, and audit rules.
- [Release process](docs/internals/release-process.md), [CHANGELOG](CHANGELOG.md),
  [CONTRIBUTING](CONTRIBUTING.md), and [SECURITY](SECURITY.md).
- [Runtime/FFI ABI](docs/internals/abi.md) — `librt` ABI, layout, concurrency
  primitives, and FFI contract.
- [Optimizer notes](docs/internals/optimizer.md) — verified passes, assumptions,
  check-elision proofs, and limits.
- [Unsafe/FFI audit](docs/internals/unsafe-audit.md) — TCB, untrusted input
  boundaries, fuzz/property coverage.
- [Coverage map](docs/reference/coverage.md) — grammar productions, keywords,
  builtins, CLI/backends, and diagnostic codes mapped to documentation.
- [Migration notes 0.4.0-m3](docs/guide/migration/0.4.0-m3.md) — M2 to M3
  changes and compatibility policy.
- [Migration notes 0.3.0-m2](docs/guide/migration/0.3.0-m2.md) — M1 to M2
  changes and compatibility policy.
- [Migration notes 0.2.0-m1](docs/guide/migration/0.2.0-m1.md) — M0 to M1.
- [RFC template](docs/rfcs/0000-template.md) — how to propose language changes.
- [Normative specification](spec/00-overview.md) — `spec/00`–`08`,
  `spec/concurrency.md`, `spec/ffi.md`, `spec/runtime.md`,
  `spec/contracts.md`, `spec/diagnostics.md`, `spec/version.md`,
  `spec/features.toml`, `spec/budgets.toml`.
- [Normative grammar](grammar/grammar.ebnf) — authoritative EBNF for M3.

## Repository layout

| Path | What it holds |
|---|---|
| `src/` | M3 compiler implementation by pipeline stage (driver, lexer, parser/AST, semantic/ownership checker, typed IR/lower/encoder/verifier/layout/optimizer, C codegen, VM, runtime `librt`, verifier `verify`, common) |
| `spec/` | normative specification (`00-overview.md` … `08-errors.md`, `concurrency.md`, `ffi.md`, `runtime.md`, `contracts.md`, `diagnostics.md`, `version.md`, `features.toml`, `budgets.toml`) |
| `grammar/` | normative EBNF grammar (`grammar.ebnf`) |
| `tests/` | conformance tests (`tests/conformance/`), host unit tests (`tests/unit/`), FFI interop (`tests/ffi/`), golden IR/C (`tests/golden/`), libFuzzer targets/corpus (`tests/fuzz/`), property generator (`tests/properties/`), verify runner (`tests/verify/`), security suite (`tests/security/`), debug/gdb tests (`tests/debug/`), examples check (`tests/examples/`), and `tests/run-tests.sh` |
| `scripts/` | local CI mirror (`ci-local.sh`), release dry-run/reproducible tarball (`release.sh`), forbidden-call security scan (`check-forbidden.sh`) |
| `tools/` | reference interpreter (`tools/reference/refinterp.py`), spec/simplicity checker (`tools/spec-check/check_spec.py`), benchmark runner (`tools/bench/run_bench.py`) |
| `examples/` | runnable M1/M2 example programs |
| `benchmarks/` | `bench.agr` + C + Rust baselines, expected outputs, runner docs/results |
| `docs/` | guide, reference, internals, migration notes, and RFCs |
| `Makefile` | build/test/verify/security/debug/fuzz/property/bench/TSan/gate entry points |
| `.github/workflows/` | pinned CI matrix and scheduled nightly fuzz/security/bench workflows |
| `VERSION` | single-source version (`0.4.0-m3`) read by the build and `lang version` |
| `build/` | generated build outputs per configuration (`build/release/`, `build/debug/`, `build/asan/`, `build/tsan/`, `build/fuzz/`); not committed |
| `README.md` | this overview |

## Building and testing

```sh
make                        # build build/release/lang + librt.a
make CONFIG=debug           # debug compiler/runtime
make CONFIG=asan            # ASan/UBSan compiler/runtime
make tsan                   # TSan compiler/runtime
make spec-check             # validate feature matrix, grammar/diag/version coverage, budgets, deferred probes
make unit                   # host unit tests (bytecode v4, verifier, optimizer, emitter, contracts/solver/cache, layout, runtime, trap spans)
make verify                 # lang verify annotations, soundness mutations, solvers, cache, waivers
make test                   # spec-check + conformance VM/ref/native + FFI + goldens + properties + verify + security + debug
make security               # adversarial/limit/injection/bytecode/cache tests + forbidden-call scan
make debug-test             # gdb .agr line mapping, #line/DWARF, trap frames, -v/JSON schema tests
make fuzz                   # clang libFuzzer smoke targets (lexer/parser/typecheck/bytecode/IR)
make property               # deterministic random well-typed program differential
make bench                  # release runtime benchmarks vs C/Rust + compile budgets
make tsan-test              # concurrency conformance under ThreadSanitizer
make gate                   # local CI mirror (scripts/ci-local.sh)
make release-dry-run        # scripts/release.sh --dry-run (version/changelog/reproducible tarball/checksums)
tests/run-tests.sh --ref build/release/lang             # VM vs Python oracle
tests/run-tests.sh --ref --native build/release/lang    # VM vs native vs Python
```

The M3 test suite is driven by `tests/run-tests.sh` and covers accepted feature
rows in `spec/features.toml`, including every registered diagnostic and trap
code, plus `--ref` differential checks against
`tools/reference/refinterp.py` and `--native` checks of the C backend. Deferred
M3 features are not built or tested and are probed as rejected by
`make spec-check`. CI mirrors these gates in `.github/workflows/ci.yml`; the
local mirror is `scripts/ci-local.sh` / `make gate`.

## Deferred beyond M3

Arrays/slices/pointers, generics, `Option`/`Result`, floats, string
operations, nested aggregates, reference locals/fields/returns, modules/
packages/manifests, globals/constants, compound assignment, bitwise operators,
`unchecked` blocks/proof-assistant export/refinement types, RC/drop,
pointer/string/callback FFI, generic concurrency payloads/RAII guards/relaxed
orderings/select/async, warnings (`W####`), extra CLI subcommands
(`test`/`bench`/`fmt`/`doc`/`lint`/`lsp`), incremental/package builds,
aggressive optimizers/LTO, and self-hosting remain deferred; see
[`spec/00-overview.md` §00.6](spec/00-overview.md) and the `deferred.*` rows
in `spec/features.toml`.

## License

MIT. See [`LICENSE`](LICENSE) for the license text.
