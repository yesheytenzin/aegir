# Aegir M1 compiler pipeline

This page explains how an M1 `.agr` source file becomes observable program
behavior: the stages, their module boundaries, the diagnostic/trap model, the
test gates, and what is deferred beyond M1. The normative specification is
[`spec/`](../../spec/00-overview.md).

## Invariants

The M1 implementation preserves these properties on every input within the
normative limits:

- **Fixed phase order.** Driver/read → lex → parse → semantic check →
  lower/encode/decode/verify → VM execute (`lang run` only). See
  [`spec/00-overview.md` §00.4](../../spec/00-overview.md) and
  [`spec/08-errors.md` §08.1](../../spec/08-errors.md).
- **At most one diagnostic per invocation.** A lexical error anywhere takes
  precedence over syntax, which takes precedence over semantic errors. Each
  phase stops at its first error.
- **Deterministic diagnostics.** Same input produces the same code, line,
  byte column, and base message. Messages start with the registered base
  message in [`spec/diagnostics.md`](../../spec/diagnostics.md).
- **No safe-code undefined behavior.** A well-typed program either has a
  defined result or traps with a registered `R####` code; `lang check` never
  executes code and never traps. Moves/borrows prevent use-after-move,
  dangling references, and mutable alias conflicts statically.
- **Observable behavior is exactly stdout bytes, stderr bytes, and exit code.**
  Internal IR, type-table/bytecode encoding, arena layout, and memory layout
  are implementation details.
- **Limits are enforced before they can exhaust the host.** File size (16 MiB),
  identifier/string/int limits, block/statement/expression depth (256),
  parameters (255), struct fields (16), enum variants (64), payload entries
  (16), and runtime call depth (1024 active user activations) fail with the
  specified `E0205`/`E0105`/`E0106`/`E0107`/`R0003` codes.
- **No hidden GC/RC/clone.** Moves, borrows, field access, and casts are O(1)
  semantic operations (§07.4); the interpreter arena for aggregates is
  reclaimed at VM exit.

## Design

### End-to-end flow

```text
  .agr bytes
      │
      ▼
  [driver] ── CLI args, .agr extension, read file, file-size limit (E0205)
      │
      ▼
  [lexer] ── UTF-8/BOM/NUL, tokens (. : :: => &, keywords), literals, E01xx
      │  token stream (positions = 1-based line, byte column)
      ▼
  [parser] ── recursive descent + precedence climbing against grammar.ebnf
      │  AST (spans, struct/enum/match/cast/borrow forms); limits E0205; E02xx
      ▼
  [sema] ── type declaration pass → signature pass → main check → body pass
      │  typed AST: TypeIds, fields/variants, casts, local slots, call targets,
      │  move states, borrow records; E03xx/E04xx
      ├── lang check stops here: success exit 0, stdout/stderr empty
      ▼
  [ir/lower] ── lower typed AST + Program type table to BcModule (bytecode v2)
      │
      ▼
  [bytecode] ── encode module, decode untrusted bytes, verify type table +
      │           CFG/abstract stack/operand types (internal E0000 if broken)
      ▼
  [vm/runtime] ── stack VM with aggregate arena and local/reference values
      │  print builtins → stdout; traps R0001/R0002/R0003 (or R0000) → stderr
      ▼
  exit code: main's i32 & 0xFF, or 101 on trap
```

`lang run` is a compile-then-execute model: the VM executes bytecode produced
in-process; it does not invoke an external compiler, shell, or subprocess.
`lang check` runs only through the semantic checker.

### Module boundaries

| Module | Responsibility | May depend on |
|---|---|---|
| Driver / CLI | Parse the four CLI commands, validate `.agr` extension/operands, read source, enforce file-size limit, own stdout/stderr/exit codes (`0`/`1`/`2`/`101`). | Common, front end, VM |
| Common | Source spans/positions (byte offset → line/byte column), diagnostic registry/base messages, three-line caret rendering, internal error format `lang: internal error[E0000]: <detail>`. | Host C library |
| Lexer | Validate UTF-8/BOM/NUL; scan whole file into tokens; recognize 20 keywords and new punctuation; enforce lexical limits; emit `E01xx`/file-size `E0205`. | Common |
| Parser / AST | Consume tokens with bounded lookahead; build spanned AST matching `grammar/grammar.ebnf` (top_decl, struct/enum, match, variant, struct literals, casts, borrow/deref, lvalue assignments); enforce section 02.6 limits (`E0205`, including 16/64/16 aggregate limits). | Lexer tokens, Common, AST |
| Semantic checker (sema) | Type-declaration pass (collect/validate struct/enums, Copy scalar fields/payloads, duplicates), signature pass, main check, body pass: resolve TypeIds (including interned reference types), type expressions/literals/casts/match/constructors/fields, move-state tracking and merges, borrow conflict records, reference parameter rules, guaranteed return including match; emit `E03xx`/`E04xx`. | AST, Common |
| Typed IR / lowering | Lower typed AST and full type table (builtins, structs, enums, reference types) into `BcModule` bytecode v2 with aggregate/field/enum/cast/reference ops; internal errors via `E0000`. | Typed AST, Common |
| Bytecode encoder/decoder/verifier | Deterministic module encoding (magic `AGRM`, version 2, strings, type table, functions), bounds-checked decode of untrusted bytes, structural/type/CFG verifier including abstract stack types over TypeIds. | Typed IR, Common |
| VM / runtime | Execute verified bytecode from `main`; aggregate arena, value/reference representation, print builtins, checked signed arithmetic/division, call-depth limit (1024), traps `R0001`–`R0003` (`R0000` internal); flush stdout before trap. | Bytecode, Common |
| Reference interpreter (`tools/reference/`) | Independent executable semantics oracle for differential tests; not linked into compiler binary and not part of `lang` CLI. | Host runtime only |
| Spec-check (`tools/spec-check/`) | Validate feature matrix, grammar production coverage, diagnostic registry/docs anchors, simplicity budgets, orphan tests, and deferred probes against a built compiler. | Python stdlib, spec/, grammar/, docs/, tests/ |

### Diagnostics and traps

- Compile-time diagnostics (`E####`) are three lines: header
  `<path>:<line>:<col>: error[E####]: <message>`, source line, caret line
  (byte columns; tabs preserved). `E0000` uses
  `lang: internal error[E0000]: <detail>` with no caret block.
- The registry has 49 compile-time codes and 4 traps: `E0000`,
  `E0101`–`E0107` (lexical), `E0201`–`E0205` (syntax/limits),
  `E0301`–`E0319` (M0 semantics), `E0320`–`E0329` (user types/match/casts/
  reference placement/deref), `E0401`–`E0407` (moves and borrows), and
  `R0000`–`R0003`.
- Runtime traps write exactly `runtime error[R####]: <message>` to stderr,
  flush stdout first, and exit 101. `R0001` distinguishes `division by zero`
  vs `modulo by zero`; `R0002` is `integer overflow`; `R0003` is
  `call depth limit exceeded`; `R0000` is `internal VM error` (verified
  bytecode from a conforming compiler must not trigger it).
- CLI usage/environment errors exit 2 with `lang: error: <message>` plus a
  usage line; they carry no `E####` code.

## Failure modes and debugging

- **Wrong diagnostic phase/position** — lexical errors are found over the whole
  file first; parser errors left-to-right; sema order is type declarations,
  signatures, main, bodies. Check the byte column and caret byte rules.
- **M0 regressions** — M1 preserves M0's observable behavior; run all M0 and
  M1 conformance tests plus `--ref` differential against the Python oracle.
- **Move/borrow divergence between C and Python** — update both
  `src/sema/sema.c` and `tools/reference/refinterp.py` with a conformance test
  (the differential runner compares diagnostic code/line/column and outputs).
- **Signed overflow wrapped** — VM uses checked i32/i64 add/sub/mul/neg and
  min/-1; unsigned wraps and never traps `R0002`.
- **`R0000` on valid input** — bytecode encoder/verifier/VM defect; verified
  modules from valid source must not trigger it.
- **`E0000` on hostile input** — limits must be enforced before recursion or
  unbounded allocation.

## Tests and gates

- `make` builds the compiler (`build/release/lang`); `make CONFIG=debug` and
  `make CONFIG=asan` build sanitizer/debug variants with `-Werror`.
- `make test` depends on `spec-check` and runs `tests/run-tests.sh` over
  `tests/conformance/`; `tests/run-tests.sh --ref build/release/lang` also runs
  the Python reference interpreter and compares stdout/stderr/exit/diagnostics.
- `make unit` builds and runs host unit tests (`tests/unit/test_core.c`,
  including bytecode v2 encode/decode/verify and cast/ref/struct/enum VM ops).
- `make spec-check` runs `tools/spec-check/check_spec.py --lang $(BIN)`:
  checks accepted feature rows have spec sections/grammar rules/tests, every
  grammar production is covered by an accepted row, every test path exists and
  is referenced (no orphans), every registered diagnostic has a `diag.<CODE>`
  row with tests matching its expected code/trap, every code has an anchor in
  `docs/reference/errors.md`, deferred rows have no tests/grammar rules and
  point to §00.6, simplicity budgets in `spec/budgets.toml` are respected, and
  deferred-feature probes are rejected by the built compiler.
- `tools/reference/refinterp.py` is the independent oracle for differential
  tests.

## Deferred beyond M1

None of the following is accepted by an M1 compiler; they are listed with
`status = "deferred"` in `spec/features.toml` and in `spec/00-overview.md`
§00.6.

| Deferred area | Items |
|---|---|
| Control flow | `for`, `loop`, `do`/`while`, labeled `break`/`continue`, `goto`, `defer`, match expressions, wildcard/bool/integer patterns, match guards |
| Declarations | globals, constants, prototypes, function pointers, nested functions/types, overloading, defaults/variadics, type aliases, imports/modules/packages, methods |
| Types | floats, `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, `char`, arrays, slices, raw pointers, `Option`/`Result`, generics/monomorphization, nested aggregate fields, reference locals/fields/returns |
| Expressions | assignment-as-expression, compound assignment, `++`/`--`, bitwise/shift, ternary `?:`, string ops, indexing, lambdas/closures |
| Memory | RC/Arc, allocators, destructors, `unchecked`, explicit heap allocation, GC (never default), escaping/reference containers |
| Errors/verification | error values/`?`, exceptions, `assert`, contracts, proof obligations, `lang verify` |
| Tooling/backends | `lang build`/`test`/`bench`/`fmt`/`doc`/`verify`, `--json`, warnings `W####`, native AOT/C backend, optimizations, caches/package builds, LSP/editors, concurrency, FFI, self-hosting |

The `spec/features.toml` deferred IDs are: `deferred.for_loop`,
`deferred.match_extensions`, `deferred.option_result`,
`deferred.nested_aggregates`, `deferred.generics`, `deferred.floats`,
`deferred.arrays_slices_pointers`, `deferred.reference_storage`,
`deferred.string_ops`, `deferred.modules`, `deferred.globals_consts`,
`deferred.compound_assignment`, `deferred.bitwise`,
`deferred.contracts_verify`, `deferred.cli_json_warnings`,
`deferred.native_backend`, and `deferred.tooling`.

## See also

- [Normative overview and execution model](../../spec/00-overview.md)
- [Normative errors, diagnostics, and exit codes](../../spec/08-errors.md)
- [Diagnostic registry](../../spec/diagnostics.md)
- [Feature matrix](../../spec/features.toml)
- [Language reference](../reference/language.md)
- [CLI reference](../reference/cli.md)
- [Error reference](../reference/errors.md)
- [Coverage map](../reference/coverage.md)
