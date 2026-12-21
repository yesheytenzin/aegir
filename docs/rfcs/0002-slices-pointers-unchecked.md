# 0002: Slices, Pointers, and the `unchecked` Boundary

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `safety.unchecked_boundary`, `safety.unchecked_report`, `types.arrays`, `memory.heap_buf`, `memory.reference_locals`, `memory.reference_returns`; deferred rows `deferred.slices_pointers`, `deferred.ffi_pointers` (`deferred.string_index_ops` completed by later string-index/interpolation/format-specifier slices)
- **Affects:** syntax / types / semantics / memory model / tooling / security

## Summary

Aegir currently has fixed bounds-checked arrays (`T[N]`) and Copy runtime slot
handles (`buf`), but no user-visible slice or raw-pointer type. Its only
explicit unsafe-boundary syntax is `unchecked "annotation" { ... }`: it is
lexically scoped, requires a proof/invariant or registered `waiver: <id>`,
never disables runtime checks, and is reported by `lang audit`. This RFC
freezes the accepted `unchecked` boundary, waiver registry, audit report, and
current array/string/buffer model from
[`spec/07-memory.md`](../../spec/07-memory.md) §07.11,
[`spec/05-statements.md`](../../spec/05-statements.md) §05.14,
[`spec/03-types.md`](../../spec/03-types.md) §03.15/§03.17, and
[`spec/tooling.md`](../../spec/tooling.md) §17.9, and explicitly defers slices
and raw pointers to a future RFC.

## Motivation

Safe code must not reach unsafe behavior implicitly, and every unsafe surface
must be enumerable and reviewable before slices/pointers or pointer-bearing
FFI are added. Production Aegir ships runtime/stdlib code that needs a
documented escape hatch for ownership/aliasing boundaries while preserving all
bounds/overflow checks; the current `unchecked` block plus waiver registry and
`lang audit` provide that single mechanism. The production plan asks to
inventory existing unsafe surfaces (Phase 0 item 5) and then add slices/raw
pointers only inside this boundary (Phase 1 item 3 and the FFI boundary),
without inventing a second unsafe syntax.

## Guide-level explanation

`unchecked` marks a lexically scoped block for audit. The annotation is a
non-empty printable string; it does not disable checks in the compiler,
runtime, or generated code. Nested blocks and nested `unchecked` blocks are
allowed, and locals inside are scoped and dropped normally.

```agr
i32 f(i32 x) {
    unchecked "invariant: x is in 0..100" {
        i32 y = x + 1;
        unchecked "proof: y <= 101 by construction" {
            return y;
        }
    }
}

i32 main() {
    print_i32(f(4)); print_nl(); // expect: 5
    return 0;
}
```

Expected output: `5`.

A waiver-based site names an approved registry entry in
[`spec/unchecked-waivers.toml`](../../spec/unchecked-waivers.toml) (the audit
tool checks that the annotated file path matches the registered entry):

```agr
void release(buf b) {
    unchecked "waiver: stdlib-vec-free-001" {
        buf_free(b);
    }
}
```

`lang audit stdlib --json` reports every site and validates annotations and
waiver paths; a missing, mismatched, or invalid site exits 1. The repository's
only stdlib sites are the single-owner buffer release boundaries: the
`stdlib-vec-free-001` waiver in `stdlib/collections/vec.agr` and inline
`invariant:` sites in `map_free`/`set_free`.

Fixed arrays are safe and Copy for Copy scalar/`str` elements; indexing takes
an `i64` and traps `R0010` when out of range. There is no slice type or raw
pointer syntax: `str_slice` returns a bounds-checked view of immutable string
bytes (`R0011`), and `buf_*`/`slot_*` are runtime-owned slot handles, not
pointers. Raw pointers, pointer arithmetic, dynamic-array literals, and
slice-mapped FFI are deferred and must require `unchecked` when added.

## Reference-level specification

### Accepted current semantics

1. **Fixed arrays.** `T[N]` stores `N` elements inline, `1 <= N <= 65,536`,
   with `T` a Copy scalar (`bool`, integer, `f32`/`f64`, or `str`); arrays of
   arrays, references, aggregates, or `void` are `E0343`, as are `N = 0` and
   `N > 65,536`. Array literals require an expected `T[N]` with the same
   length (`E0344`); indexing requires `base: T[N]` and an `i64` index
   (`E0344`), evaluates `base` then `index` left-to-right once, and traps
   `R0010` for a negative/out-of-range index before any load/store. Arrays are
   Copy (element-wise); there is no slice type and no string indexing operator
   (`deferred.string_index_ops`, subsequently completed by the accepted string
   indexing/ordering, interpolation, and format-specifier slices).
2. **Strings and buffers.** `str_slice(str, start, count)` returns a view into
   immutable string bytes with bounds traps `R0011` and no allocation.
   `buf_new`/`buf_reserve`/`buf_free` and `slot_load`/`slot_store`/`slot_get_opt`/
   `slot_try_push` expose process-owned runtime slot storage; handles are Copy
   (not Send), slot indices/bounds trap `R0010`, allocation/overflow traps
   `R0013`, and `buf_free` is idempotent while keeping tracked handles valid.
   The stdlib treats buffers as single-owner values by convention; those
   ownership boundaries are the audited `unchecked` sites.
3. **`unchecked` syntax and scope.** `unchecked "annotation" { statement* }` is
   the only unsafe-boundary token (`unchecked_stmt` in
   [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); §05.14). It introduces
   a nested lexical block scope (locals end and drop in reverse order), is
   allowed wherever a statement is allowed (including nested), and preserves
   control-flow guarantees. Malformed syntax is `E0202`. The annotation's
   decoded byte length must be non-zero and contain no NUL or non-printable
   control byte, otherwise `E0350` at the string literal.
4. **Non-disablement and audit classification.** An `unchecked` block never
   disables bounds, overflow, division, contract, or trap checks; generated
   bytecode/C and the runtime keep all checks active. An annotation starting
   with `waiver:` names an approved entry in
   [`spec/unchecked-waivers.toml`](../../spec/unchecked-waivers.toml)
   (schema 1; each `[[waiver]]` has unique non-empty `id`, `path`, `reason`,
   optional `owner`). Other non-empty annotations (`proof:`, `invariant:`, or
   free-form justification) are classified as `annotation`. `lang audit`
   classifies each site as `annotation`, `waiver`, `missing-waiver`, or
   `invalid`; `missing-waiver` and `invalid` exit 1, valid sites exit 0, and
   malformed/duplicate-id/missing explicit registries or usage errors exit 2.
   Waiver paths match only the exact normalized path or the same `realpath`
   (no suffix spoofing).
5. **`lang audit` CLI and output.** `lang audit [paths...] [--json]
   [--waivers <path>]` recursively scans `.agr` files under each path
   deterministically (default current directory), requires no `main`, never
   modifies files, and uses the lexer rather than a full compile. Text output
   is one line per site plus
   `unchecked report: sites=N annotated=A waived=W invalid=I ok=bool`. JSON
   output is one deterministic `schema_version: 1` object with `sites`
   (`path`, `line`, `col`, `kind`, `annotation`, `waiver`, `ok`), `count`,
   `annotated`, `waived`, `invalid`, and `ok` fields, as specified in
   [`spec/tooling.md`](../../spec/tooling.md) §17.9.
6. **Repository baseline.** The checked-in registry records exactly one
   waiver, `stdlib-vec-free-001` (`stdlib/collections/vec.agr`), plus the two
   inline invariant sites in `stdlib/collections/map.agr` and `set.agr`;
   `lang audit stdlib --json` reports `count=3 annotated=2 waived=1 invalid=0
   ok=true`. The runtime C unsafe surface (`src/runtime/rt.c`: allocator,
   memory/string copies, POSIX I/O, pthreads, C11 atomics) and the compiler
   trusted core are outside Aegir's `unchecked` syntax and are inventoried in
   [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety
   baseline" and [`trusted-core.md`](../internals/trusted-core.md).

### Deferred items and open policy decisions

Slices and raw pointers are **not accepted** today (`deferred.slices_pointers`
in [`spec/features.toml`](../../spec/features.toml); listed in
[`spec/00-overview.md`](../../spec/00-overview.md) §00.6). The following
require a future RFC and maintainer sign-off; their syntax and semantics are
undecided:

* User-visible slice types (length-delimited borrowed views and/or owned
  dynamic arrays), their type spelling, mutability rules, element-type
  restrictions, string/indexing interactions, and lifetime integration with
  RFC [0001](0001-ownership-lifetimes-drop.md).
* Raw pointer types, pointer arithmetic, nullability/alignment/validity rules,
  allocation/deallocation APIs, and how pointer operations integrate with the
  `unchecked` annotation/waiver requirement.
* Pointer/string/slice marshalling and callbacks in FFI
  (`deferred.ffi_pointers`, RFC [0004](0004-ffi-contract.md)); any such
  surface must require the `unchecked` boundary per §07.11.
* Dynamic-array literals and non-Copy generic collections.
* Whether `lang audit` should later inventory C runtime unsafe sites
  statically; today it scans Aegir `unchecked` blocks only, while the C
  surface is tracked by `unsafe-audit.md`, ASan/UBSan/TSan, fuzzing, and the
  security suite.

## Proof obligations and tests

Invariants: every accepted `unchecked` site has a non-empty printable
annotation or a matching valid waiver; safe syntax has no implicit path into
unchecked behavior; no runtime check is disabled by `unchecked`; every stdlib
`buf_free` boundary is inside a visible/unchecked site; arrays/strings/buffers
trap with registered codes (`R0010`–`R0013`).

* Conformance: `tests/conformance/safety/unchecked_block.agr`,
  `tests/conformance/types/aggregate_dag.agr`,
  `tests/conformance/m4/arrays_for.agr`, `tests/conformance/m4/strings.agr`,
  `tests/conformance/memory/buf_free_idempotent.agr`,
  `tests/conformance/runtime/trap_array_oob.agr`,
  `trap_string_oob.agr`, `trap_alloc.agr`.
* Diagnostics: `tests/conformance/diagnostics/e0350_unchecked_empty.agr`,
  `e0350_unchecked_nul.agr`, `e0350_unchecked_control.agr`, and the
  `E0343`/`E0344` array fixtures.
* Tool tests: `tests/tools/run_tool_tests.sh` covers `audit-help`,
  `audit-stdlib`, `audit-ok`, `audit-missing-waiver`, `audit-waiver-approved`,
  `audit-bad-registry`, `audit-fake-waiver-path`, `audit-stdlib-deterministic`,
  malformed/duplicate/missing-path registries, non-printable annotations, and
  the checker enforcing every stdlib `buf_free` lies inside an
  `unchecked` boundary.
* Security/sanitizers/fuzzing: `tests/security/run_security_tests.py` covers
  hostile inputs, path/symlink handling, and memory-bound checks under
  ASan/UBSan; `make CONFIG=asan test`, `make tsan-test`, `make fuzz`,
  `make property`, and `make mutation` exercise the corpus and runtime/trap
  expectations. The unsafe inventory and commands are recorded in
  [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety baseline".
* Benchmarks: fixed-array indexing and slot buffers remain on the hot paths
  measured by `make bench-strict`; future slices/pointers must not regress the
  strict C/Rust budgets in [`spec/budgets.toml`](../../spec/budgets.toml).

## Alternatives considered

* **Allow raw pointers/unchecked operations in safe syntax** — rejected: safe
  code must not reach undefined behavior without an explicit auditable token.
* **Disable runtime checks inside `unchecked`** — rejected: checks are cheap
  and proof-backed elision is the only removal path; `unchecked` is an audit
  boundary, not a check-suppression switch.
* **A second unsafe mechanism (attributes, compiler intrinsics, C-style
  `unsafe fn`)** — rejected: one explicit boundary (`unchecked`) plus the
  runtime/TCB inventory avoids overlapping escape hatches.
* **Slices as the primary array abstraction now** — deferred: adding slice
  lifetimes and mutability before the ownership/lifetime surface is finalized
  would duplicate rules; fixed arrays and `buf` suffice for the current
  surface.
* **Waiver-free proof-only annotations** — rejected for stdlib buffer release:
  the runtime handle convention is an ownership invariant that benefits from
  an approved, path-checked waiver registry; inline proofs remain the
  preferred form for new code.

## Compatibility and migration

`unchecked` is a reserved keyword and `unchecked "..." { ... }` is new
syntax; `E0350` is an appended diagnostic code, and `lang audit` is an
additive CLI subcommand/schema. Existing identifiers named `unchecked` must
be renamed (`docs/guide/migration/0.6.0-m6.md`). Existing arrays, strings,
and buffers are unchanged; `unchecked` blocks do not alter runtime semantics.
The waiver registry is versioned schema 1; malformed or duplicate entries are
rejected rather than silently ignored. Slices/raw pointers are not accepted
syntax and remain `deferred.slices_pointers`; adding them later requires a
new RFC and migration/spec updates. See
[`spec/compatibility.md`](../../spec/compatibility.md) §20 and
[`spec/version.md`](../../spec/version.md) §V.3 for the pre-1.0 lane.
