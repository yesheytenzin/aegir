# How to add a feature to the bootstrap compiler

The self-hosted compiler in `bootstrap/` intentionally implements a documented
subset (`spec/bootstrap.md` §19.1), not the full host language. Adding a
feature means deciding explicitly whether it belongs in the subset, then
keeping spec, host, bootstrap, tests, and docs in lockstep.

## Rule: spec and tests first

1. Add the feature to `spec/` (and grammar/features/diagnostics as needed) and
   to the host C compiler/native backends with conformance tests (including
   `--backend=native` direct machine-code parity where relevant);
   `make spec-check` and `make test` must pass with the host compiler first.
   The host compiler and reference interpreter are the semantic oracle.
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
3. Run `make bootstrap selfhost-test` and `make gate`. Stage1 is built by
   stage0 with `--backend=native` (no host C compiler); stage2/fixpoint still
   compile emitted C with the host `CC`. A fixpoint diff is a
   compiler/determinism bug: diagnose with `diff -u` on emitted C; never accept
   a new golden blindly.

## Implementation map (bootstrap/)

| Stage | File | Notes |
|---|---|---|
| shared tables/helpers | `bootstrap/common.agr` | Flat structs with `buf`/`str` fields (<=16 fields), node/type/string tables, enum/variant tables, generic/trait/impl/monomorphization metadata in `TypeTab.gen`, contract/old-snapshot ranges, `num_str`, builtin names |
| lexer | `bootstrap/lexer.agr` | Keyword/operator/punctuation token kinds (including `pub`/`trait`/`impl`/`fn`; token kinds `pub`=86, `trait`=87, `impl`=88, `fn`=89), predeclared `Thread`/`buf`; identifiers and decoded string literals interned in `StrTab`; token arrays in `TokTab` |
| parser | `bootstrap/parser.agr` | Recursive descent with `Cursor` and active type-parameter scope; AST nodes as parallel columns in `AstTab`; child/name/contract/type-arg lists in `ListTab`; generics/bounds, traits/impls, method calls, enums/match, contracts, `extern "C"`, `spawn`, and enum constructors; imports must precede declarations |
| sema | `bootstrap/sema.agr` | Scopes/slots and packed reference/move state in `SemaCtx`; type checks, literal coercion, generic instantiations and cached monomorphization, AST clone/substitution for generic bodies, trait/supertrait bound solving and coherence, static method dispatch, Option/Result `?` propagation, struct/enum/field/ref/array/call/spawn/extern/contract resolution, borrow/lifetime/move conflict checks, exhaustive match and Send checks; unsupported constructs fail cleanly |
| C backend | `bootstrap/codegen.agr` | Typed union temporaries (`ag_val ag_tN`), deterministic `if`/`goto` control flow (short-circuit, `for`/`while` continue/step, contract checks and loop measures), dependency-ordered aggregate typedefs, enum tagged unions, generic function/method instances, `slot_get_opt`/`slot_try_push` and Result `?` early returns, extern prototypes/calls, spawn trampolines, bounds checks, builtins via `librt` |
| CLI/loader | `bootstrap/main.agr` | `langc <entry.agr> [stdlib-root]`; module resolution/dedup, auto-loads `stdlib/prelude.agr`; emits C to stdout |

Constraints when editing `bootstrap/`:

* The source must stay within the bootstrap subset (`spec/bootstrap.md`
  §19.1). The subset supports contracts, enums/`match`, value-only `extern
  "C"`, `spawn`/`Thread`, `drop`/`unchecked`, compound assignment, reference
  locals/borrows, non-escaping reference returns, borrow/move conflict checks,
  explicit generic type parameters with monomorphization, static traits/impls/
  bounds/method dispatch, prelude Option/Result with `?` propagation, and the
  generic `core`/`math`/`text::string`/`collections` stdlib subset. It does not
  include reference fields/payloads or stored references in aggregates,
  inhabited recursive aggregates/boxed layout, `loop`/`do ... while`, loop
  labels/labeled jumps, `defer`, `for` loop contracts, runtime-initialized/
  non-scalar mutable globals, non-extern prototypes or explicit `global`
  declarations, generic/contract-bearing prototypes, module/block-scope
  constants, bitwise/shift operators, floats, closures, `goto`/general labels,
  match extensions/non-local scrutinees, error values/typed exceptions, the
  concurrency extension (`chan[T]`/`mutex[T]`/`atomic[T]` payloads, ordering/
  fence builtins, `select`, `scope`, `async`/`await`), valid `@repr(c)`
  attribute acceptance, or host module privacy/`E0371` enforcement. The current
  compiler source stays conservative and uses only simple non-generic structs/
  functions/contracts, `buf` buffers for dynamic scratch, flat structs (<=16
  fields) for state, `&mut` refs as parameters (or lexically scoped reference
  locals when needed), and explicit types/initializers.
* Keep the host compiler build warning-free and `aegir fmt --check`/`aegir lint`
  clean on `bootstrap/*.agr`; run those checks in `make gate`.
* Do not add compiler-private C helpers: use documented builtins/librt. Any
  new runtime builtin requires full spec/features/diagnostics/VM/native/ref
  parity per the normal contribution workflow.
* Preserve determinism: no uninitialized outputs, pointer/order dependence,
  timestamps, or environment-sensitive paths in emitted C.

## Dual stdlib and parity

`tests/bootstrap/cases/stdlib_subset.agr` and
`tests/bootstrap/cases/stdlib_generics.agr` import the supported stdlib subset
modules (`prelude`, `io`, `testing`, `os`, `core`, `math`, `text::string`, and
`collections/{vec,map,set}`). `make selfhost-test` compiles/runs them under
stage1 and stage2, compares emitted C, and checks host fmt/lint/doc. Additional
parity cases cover generics/monomorphization, trait bounds/supertraits/
dispatch, prelude Option/Result and `?` propagation, collections, enums/match,
contracts (including trap-code parity), `spawn`, `drop`/`unchecked`, compound
assignment, reference locals/returns, borrow and move conflicts, scalar
reference dereference, native `extern "C"` interop, negative rejection
(including invalid dereference/borrow/drop-aggregate/unchecked/trait/generic
cases), and deterministic C emission. To expand std support, first ensure the
module uses only subset features, then add it to the dual compile/check matrix
and update `spec/bootstrap.md` §19.4 and `docs/internals/bootstrap.md` (honestly
noting unsupported modules/features such as inhabited recursive aggregates,
reference storage, constants, floats, match extensions, and interpolation).
Modules may rely on the auto-loaded prelude `Option`/`Result`.
