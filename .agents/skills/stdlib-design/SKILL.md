---
name: stdlib-design
description: Design and implement the standard library of a new language — module layout, prelude, API/naming review, error types, doc comments with tested examples, stability markers, zero-hidden-allocation performance rules, and stdlib tests. Use when adding or changing stdlib modules/functions, prelude contents, API conventions, deprecations, or stdlib docs/tests.
license: MIT
---

# Standard Library Design

The stdlib is written **in the language** (`stdlib/`), ships with the compiler, is versioned with the language, and is held to the same verification gate (`language-blueprint`) plus performance rules. It must feel small, unsurprising, and allocation-explicit.

## Layout and scope

```text
stdlib/
  prelude.agr            # auto-imported: Option, Result, basic traits/ops, print helpers, assert
  core/                  # primitives: numeric ops/types helpers, comparisons, conversions, ranges, iterators
  collections/           # Vec/Slice growable, Map, Set, Deque — explicit alloc/capacity, no hidden growth in hot loops
  text/                  # String/str utf8, formatting (format spec), parse helpers, paths? (paths in io)
  io/                    # stdin/stdout/stderr, files, buffered readers/writers, errors
  math/                  # int/float math, checked ops, random (seedable, explicit RNG state)
  os/                    # env/args? process spawn, time, threads/channels wrappers (runtime-and-ffi)
  testing/               # assert helpers for tests (used by `lang test`), not auto-imported into normal code
  README.md              # module list, stability, dependency rules
```

- **Prelude is minimal:** Option/Result + helpers, numeric primitives, string/print basics, assertions. If a function needs an import in Go/Rust, it needs an import here; prelude grows only by RFC.
- **Modules have a single responsibility and explicit dependencies** (DAG; stdlib module importing another must be allowed by `stdlib/README.md`; no cycles). No module reaches into compiler internals or `src/` internals; only documented runtime primitives (`runtime-and-ffi`).
- **No hidden allocation, locking, or global mutable state** in stdlib APIs unless named (e.g. `os.args()` documented as process-lifetime). Functions that allocate or copy say so in doc cost line; borrowed vs owned params/returns follow `ownership-and-memory-model`.
- **Error types are explicit per module** (`io.Error`, `parse.Error`, etc. as sum types with stable variants); no panics except documented programmer errors (`assert`, `unreachable`, index on proven range `unchecked` inside stdlib). Every fallible function returns `Result`/`Option`; panics section required in docs.
- **Naming/API conventions** documented in `stdlib/README.md`: `snake_case` functions, `PascalCase` types, verb-first methods, no abbreviations unless standard, consistent receiver/argument order, constructors `new`/`with_capacity`, no return-type overloading. Every public symbol has a doc comment per `language-docs` (summary, example, panics, errors, cost when non-obvious) validated by `lang doc --check`.
- **Stability markers:** `stable` (default in non-experimental modules), `experimental` (may break, requires opt-in import/feature flag or `experimental` module), `deprecated` (with replacement + migration note). Marked in doc comments and in `stdlib/README.md`; removal follows `compatibility-and-migration`. Prelude items are highest-stability.
- **No optional hidden dependencies:** stdlib depends only on libc/runtime primitives + lang; anything needing extra libs (regex JIT, TLS, compression) is a package, not stdlib, unless an RFC accepts it.

## Implementation and quality gates

- Stdlib is compiled by the same compiler and runs the same **verification gate**: contracts (`requires`/`ensures`) on core functions where statically provable (e.g. slice bounds, parse results), `unchecked` only with proof/invariant and recorded waiver (`ownership-and-memory-model`), conformance tests in `tests/conformance/stdlib/<module>/`, property/fuzz tests for parsers (`format`, `parse`), benchmarks for hot paths (collections push/iter, string concat, formatting) vs C/Rust baselines (`optimizer-and-benchmarks`).
- **Doc examples are tests** (`language-docs`); docs generated via `lang doc` from source comments, never hand-written duplicates.
- **Dependency direction enforced** by a script/CI check (`stdlib/README.md` graph vs actual imports); cycle or forbidden import fails build.
- Stdlib tests are part of `lang test` (stdlib suite always included), so a compiler change that breaks stdlib is caught immediately; stdlib is run under ASan/UBSan/TSan configs too.
- Feature flags: experimental modules behind `--features`/manifest or explicit import path, not silently available in stable prelude.

## Workflow for adding/changing a stdlib API

1. Check existing modules/names for duplication; if design is non-obvious or widely-used, write an RFC or at least update `docs/rfcs/` for cross-cutting semantics (ownership of returned data, error type, cost).
2. Write the signature + doc comment (summary, example, panics, errors, cost) and conformance tests (including failure/edge cases) before or with the implementation.
3. Implement in `stdlib/` in the language; handle error paths explicitly; no hidden allocation/locks; follow ownership rules (borrow when possible, explicit `clone` when returning owned data).
4. Add verification contracts where applicable + `unchecked` waivers with proofs.
5. Run gate: `lang test`, `lang verify`, `lang docs --check`, `lang spec-check` (feature/doc coverage if public docs reference), `lang bench --check` for hot paths; sanitizers.
6. Update `stdlib/README.md` stability map and `CHANGELOG.md`; breaking changes need migration note and deprecation cycle first.

## Checklist

- [ ] Module fits layout, has single responsibility, imports respect DAG; no compiler internals.
- [ ] Naming/API conventions met; no duplicate of existing API; prelude unaffected unless RFC.
- [ ] Doc comment complete (summary, example tested, panics, errors, cost/non-obvious semantics); `lang doc --check` passes.
- [ ] Fallible → Result/Option; panic only documented; error type variants stable.
- [ ] Ownership/cost explicit; zero hidden allocations/locks/global state; benchmarked hot paths within tolerance.
- [ ] Conformance + property/fuzz tests included; sanitizer configs green; contracts/proofs added or runtime-checked documented.
- [ ] Stability marker set; breaking change has deprecation/migration path; `stdlib/README.md` + CHANGELOG updated.
