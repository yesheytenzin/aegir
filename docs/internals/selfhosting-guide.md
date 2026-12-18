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
| shared tables/helpers | `bootstrap/common.agr` | Flat structs with `buf`/`str` fields (<=16 fields), node/type/string tables, `num_str`, builtin names |
| lexer | `bootstrap/lexer.agr` | Keyword/operator/punctuation token kinds; identifiers and decoded string literals interned in `StrTab`; token arrays in `TokTab` |
| parser | `bootstrap/parser.agr` | Recursive descent with `Cursor`; AST nodes as parallel columns in `AstTab`; child lists in `ListTab`; imports must precede declarations |
| sema | `bootstrap/sema.agr` | Scopes/slots in `SemaCtx`; exact type checks, integer literal coercion, struct/field/ref/array/call resolution; unsupported constructs fail cleanly |
| C backend | `bootstrap/codegen.agr` | Typed union temporaries (`ag_val ag_tN`), deterministic `if`/`goto` control flow (short-circuit, `for` continue/step), bounds checks, builtins via `librt` |
| CLI/loader | `bootstrap/main.agr` | `langc <entry.agr> [stdlib-root]`; module resolution/dedup; emits C to stdout |

Constraints when editing `bootstrap/`:

* The source itself must stay within the subset (no generics/enums/match/
  contracts/extern/spawn/globals/compound op). Use `buf` buffers for dynamic
  scratch, flat structs for state, `&mut` refs only as parameters, and explicit
  types/initializers.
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
stage1 and stage2, compares emitted C, and checks host fmt/lint/doc. To expand
std support, first ensure the module uses only subset features, then add it to
the dual compile/check matrix and update `spec/bootstrap.md` §19.4 and
`docs/internals/bootstrap.md` (honestly noting unsupported modules such as
generics-heavy collections/prelude helpers).
