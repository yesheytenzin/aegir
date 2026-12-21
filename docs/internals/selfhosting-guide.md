# How to add a feature to the bootstrap compiler

The self-hosted compiler in `bootstrap/` intentionally implements a documented
subset (`spec/bootstrap.md` §19.1), not the full host language. Adding a
feature means deciding explicitly whether it belongs in the subset, then
keeping spec, host, bootstrap, tests, and docs in lockstep.

## Rule: spec and tests first

1. Add the feature to `spec/` (and grammar/features/diagnostics as needed) and
   to the host C compiler with conformance tests; `make spec-check` and
   `make test` must pass with the host compiler first. The host compiler and
   reference interpreter are the semantic oracle.
2. Decide subset status:
   * **In subset:** update `spec/bootstrap.md` §19.1, implement in `bootstrap/`
     using only already-supported subset constructs (or extend the subset in a
     separate, spec-tested change), add a `tests/bootstrap/cases/` or existing
     conformance case covered by `tests/bootstrap/run_selfhost_tests.sh`, and
     keep stage1/stage2 emission deterministic.
   * **Deferred:** add/update the deferred row in `spec/features.toml`, record
     the reason and migration/limitation in `spec/bootstrap.md` §19.6 and
     `docs/internals/bootstrap.md`, and ensure the self-hosted compiler rejects
     the construct cleanly (non-zero exit + diagnostic text).
3. Run `make bootstrap selfhost-test` and `make gate`. A fixpoint diff is a
   compiler/determinism bug: diagnose with `diff -u` on emitted C; never accept
   a new golden blindly.

## Implementation map (bootstrap/)

| Stage | File | Notes |
|---|---|---|
| shared tables/helpers | `bootstrap/common.agr` | Flat structs with `buf`/`str` fields (<=16 fields), node/type/string tables, enum/variant tables, contract/old-snapshot ranges, `num_str`, builtin names |
| lexer | `bootstrap/lexer.agr` | Keyword/operator/punctuation token kinds, predeclared `Thread`/`buf`; identifiers and decoded string literals interned in `StrTab`; token arrays in `TokTab` |
| parser | `bootstrap/parser.agr` | Recursive descent with `Cursor`; AST nodes as parallel columns in `AstTab`; child/name/contract lists in `ListTab`; enums/match, contracts, `extern "C"`, `spawn`, and enum constructors; imports must precede declarations |
| sema | `bootstrap/sema.agr` | Scopes/slots and packed reference/move state in `SemaCtx`; type checks, literal coercion, struct/enum/field/ref/array/call/spawn/extern/contract resolution, borrow/lifetime/move conflict checks, exhaustive match and Send checks; unsupported constructs fail cleanly |
| C backend | `bootstrap/codegen.agr` | Typed union temporaries (`ag_val ag_tN`), deterministic `if`/`goto` control flow (short-circuit, `for`/`while` continue/step, contract checks and loop measures), enum tagged unions, extern prototypes/calls, spawn trampolines, bounds checks, builtins via `librt` |
| CLI/loader | `bootstrap/main.agr` | `langc <entry.agr> [stdlib-root]`; module resolution/dedup; emits C to stdout |

Constraints when editing `bootstrap/`:

* The source must stay within the bootstrap subset (`spec/bootstrap.md`
  §19.1): no generics/type parameters, reference fields/payloads or stored
  §19.1): no generics/type parameters, reference fields/payloads or stored
  references in aggregates, `loop`/`do ... while`, loop labels/labeled jumps,
  `defer`, `for` loop contracts, mutable globals (including runtime
  initialization, scalar/float/str/handle/aggregate/array/reference storage,
  drop cleanup, restricted borrows and reference aliases), generic/contract-
  bearing prototypes, and static traits/impls/bounds/method calls (host-only;
  all mutable globals, non-extern prototypes, traits, and generic constraints
  remain host-only), module/block-scope
  constants, bitwise/shift
  operators, floats, or closures. Contracts, enums/`match`, value-only
  `extern "C"`, `spawn`/`Thread`, `drop`/`unchecked`, compound assignment,
  reference locals/borrows, non-escaping reference returns, and borrow/move
  conflict checks are available to compiled programs and may be used by the
  compiler source, although the current source stays conservative. Use `buf`
  buffers for dynamic scratch, flat structs (<=16 fields) for state, `&mut`
  refs as parameters (or lexically scoped reference locals when needed), and
  explicit types/initializers.
* Keep the host compiler build warning-free and `lang fmt --check`/`lang lint`
  clean on `bootstrap/*.agr`; run those checks in `make gate`.
* Do not add compiler-private C helpers: use documented builtins/librt. Any
  new runtime builtin requires full spec/features/diagnostics/VM/native/ref
  parity per the normal contribution workflow.
* Preserve determinism: no uninitialized outputs, pointer/order dependence,
  timestamps, or environment-sensitive paths in emitted C.

## Dual stdlib and parity

`tests/bootstrap/cases/stdlib_subset.agr` imports the supported stdlib subset
modules (`io`, `testing`, `os`). `make selfhost-test` compiles/runs it under
stage1 and stage2, compares emitted C, and checks host fmt/lint/doc. Additional
parity cases cover enums/match, contracts (including trap-code parity),
`spawn`, `drop`/`unchecked`, compound assignment, reference locals/returns,
borrow and move conflicts, scalar reference dereference, native `extern "C"`
interop, negative rejection (including invalid dereference/borrow/drop-aggregate/
unchecked cases), and deterministic C emission. To expand std support, first ensure the module uses only subset
features, then add it to the dual compile/check matrix and update
`spec/bootstrap.md` §19.4 and `docs/internals/bootstrap.md` (honestly noting
unsupported modules such as generics-heavy `core`/prelude/collections and
`math`/`text::string` that depend on generic `Option`).
