# 0002: Slices, Pointers, and the `unchecked` Boundary

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `types.slices`, `types.raw_pointers`, `memory.dynamic_array_literals`, `safety.unchecked_boundary`, `safety.unchecked_report`, `types.arrays`, `memory.heap_buf`, `memory.reference_locals`, `memory.reference_returns`, `diag.E0368`, `diag.R0014`; pointer/slice/string/callback FFI completed by the extended RFC [0004](0004-ffi-contract.md) (`deferred.string_index_ops` completed by later string-index/interpolation/format-specifier slices)
- **Affects:** syntax / types / semantics / memory model / tooling / security

## Summary

Aegir has fixed bounds-checked arrays (`T[N]`), Copy runtime slot handles
(`buf`), fat-pointer slices (`&[T]`/`&mut [T]`), nullable Copy raw pointers
(`*T`/`*mut T`), dynamic-array literals in slice contexts, and the explicit
unsafe-boundary syntax `unchecked "annotation" { ... }`: it is lexically
scoped, requires a proof/invariant or registered `waiver: <id>`, never
disables runtime checks, and is reported by `aegir audit`. Raw pointer creation
casts, dereference, writes, and pointer arithmetic require an enclosing
`unchecked` block (`E0368` outside), while slice bounds checks remain active
inside it. This RFC freezes the accepted `unchecked` boundary, waiver registry,
audit report, and array/slice/pointer/string/buffer model from
[`spec/07-memory.md`](../../spec/07-memory.md) §07.11–§07.12,
[`spec/05-statements.md`](../../spec/05-statements.md) §05.14,
[`spec/03-types.md`](../../spec/03-types.md) §03.15/§03.17/§03.22,
[`spec/04-expressions.md`](../../spec/04-expressions.md) §04.23, and
[`spec/tooling.md`](../../spec/tooling.md) §17.9, and records the remaining
deferral boundary (later completed by the extended RFC [0004](0004-ffi-contract.md)).

## Motivation

Safe code must not reach unsafe behavior implicitly, and every unsafe surface
must be enumerable and reviewable, including raw pointer operations and
pointer-bearing FFI. Production Aegir ships runtime/stdlib code that needs a
documented escape hatch for ownership/aliasing boundaries while preserving all
bounds/overflow checks; the `unchecked` block plus waiver registry and
`aegir audit` provide that single mechanism. Slices are safe non-owning views
with checked indexing/slicing; raw pointers, pointer arithmetic, and
process-lifetime dynamic-array literals extend the same model under the
`unchecked` boundary without inventing a second unsafe syntax.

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

`aegir audit stdlib --json` reports every site and validates annotations and
waiver paths; a missing, mismatched, or invalid site exits 1. The repository's
only stdlib sites are the single-owner buffer release boundaries: the
`stdlib-vec-free-001` waiver in `stdlib/collections/vec.agr` and inline
`invariant:` sites in `map_free`/`set_free`.

Fixed arrays are safe and Copy for Copy scalar/`str` elements; indexing takes
an `i64` and traps `R0010` when out of range. Slices `&[T]`/`&mut [T]` are
non-owning Copy views into local fixed arrays, other slices, or process-lifetime
dynamic-array literals; indexing and range slicing are bounds-checked (`R0010`
on failure), and `slice_len` returns the length. Raw pointers `*T`/`*mut T` are
nullable Copy machine pointers whose creation casts, dereference, stores, and
arithmetic require a lexical `unchecked` block (`E0368` outside); null
dereference or pointer arithmetic traps `R0014`, and non-null dangling,
out-of-bounds, or after-free use is the documented `unchecked` UB boundary.
Dynamic-array literals `[e0, ...]` in slice context allocate fresh
process-lifetime runtime-owned storage. `str_slice` returns a bounds-checked
view of immutable string bytes (`R0011`), and `buf_*`/`slot_*` remain
runtime-owned slot handles, not pointers. Pointer/string/slice FFI mapping was
completed by the extended RFC [0004](0004-ffi-contract.md) under the same
`unchecked` boundary.

## Reference-level specification

### Accepted current semantics

1. **Fixed arrays.** `T[N]` stores `N` elements inline, `1 <= N <= 65,536`,
   with `T` a Copy scalar (`bool`, integer, `f32`/`f64`, or `str`); arrays of
   arrays, references, aggregates, or `void` are `E0343`, as are `N = 0` and
   `N > 65,536`. Array literals require an expected `T[N]` with the same
   length (`E0344`); indexing requires `base: T[N]` and an `i64` index
   (`E0344`), evaluates `base` then `index` left-to-right once, and traps
   `R0010` for a negative/out-of-range index before any load/store. Arrays are
   Copy (element-wise); slices are a separate type (§ item 6), string indexing
   `s[i]` is accepted and bounds-checked (`R0011`), and interpolation/format
   specifiers are accepted while printf-style format macros remain deferred.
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
   free-form justification) are classified as `annotation`. `aegir audit`
   classifies each site as `annotation`, `waiver`, `missing-waiver`, or
   `invalid`; `missing-waiver` and `invalid` exit 1, valid sites exit 0, and
   malformed/duplicate-id/missing explicit registries or usage errors exit 2.
   Waiver paths match only the exact normalized path or the same `realpath`
   (no suffix spoofing).
5. **`aegir audit` CLI and output.** `aegir audit [paths...] [--json]
   [--waivers <path>]` recursively scans `.agr` files under each path
   deterministically (default current directory), requires no `main`, never
   modifies files, and uses the lexer rather than a full compile. Text output
   is one line per site plus
   `unchecked report: sites=N annotated=A waived=W invalid=I ok=bool`. JSON
   output is one deterministic `schema_version: 1` object with `sites`
   (`path`, `line`, `col`, `kind`, `annotation`, `waiver`, `ok`), `count`,
   `annotated`, `waived`, `invalid`, and `ok` fields, as specified in
   [`spec/tooling.md`](../../spec/tooling.md) §17.9.
6. **Slices, raw pointers, and dynamic-array literals (M6).**
   * Slice types are `&[T]` (shared) or `&mut [T]` (mutable unique view) for
     Copy scalar/`str` `T`; `&[void]` is `E0319` and invalid elements `E0343`.
     Slices are allowed as parameter/local/return types, rejected in
     fields/payloads/casts/generic arguments (`E0327`), and laid out as a
     16-byte, 8-byte-aligned `{ pointer, i64 length }` fat pointer. Slice
     locals have immutable bindings (`E0406`); shared slices are Copy, mutable
     slice copies are `E0402`, and borrows follow §07.2 with escaping
     `E0408`.
   * Slice creation uses `&arr`/`&mut arr`, `&arr[lo..hi]`/`&mut arr[lo..hi]`,
     slice ranges `s[lo..hi]`, or a slice-context dynamic-array literal
     `[e0, ...]`. Ranges require `0 <= lo <= hi <= len`; indexing requires
     `0 <= i < len`; violations trap `R0010`. `slice_len(s: &[T]|&mut [T])
     -> i64` is a non-trapping builtin. Dynamic-array literals allocate fresh
     process-lifetime runtime-owned storage (0–65,536 elements, allocation
     failure/limit `R0013`, empty `[]` yields `{null, 0}`), with no source free.
   * Raw pointer types `*T` (read-only) and `*mut T` (read-write) target Copy
     scalars/`str`; `*void` is `E0319` and invalid targets `E0343`. Pointers
     are nullable Copy 8-byte/8-byte-aligned machine values allowed in
     locals/parameters/returns/fields/payloads, but rejected in FFI signatures
     (`E0330`). Null is `0 as *T`/`*mut T` or an empty slice cast; otherwise
     casts require a matching reference/slice pointee/element type, shared
     views cannot cast to `*mut`, and mismatches/shared-to-mut/nonzero
     integer casts are `E0324`; no pointer-integer or pointer-pointer casts
     exist.
   * Every pointer creation cast, dereference, store, and arithmetic operation
     requires a lexical `unchecked` block, otherwise `E0368` at the operator.
     `*p`/`*p = v` evaluate `p` (`*p = v` requires `*mut T`; writing through
     `*T` is `E0404`) and trap `R0014` when null. `p + i64`, `p - i64`,
     `p += i64`, and `p -= i64` require an exact `i64` offset (`E0314`),
     trap `R0014` for null `p`, check offset arithmetic (`R0002`), and yield
     the same pointer type; no pointer subtraction/comparison exists.
   * Typed construction/stride preserves `alignof(T)`. Null dereference and
     null arithmetic trap `R0014` in VM, reference, and native execution.
     Non-null pointers that are dangling, out-of-bounds, or used after their
     backing object ends are **undefined behavior inside the `unchecked`
     boundary**; callers must prove non-null, alignment, provenance, liveness,
     and in-bounds reachability, and ASan/UBSan runs catch native memory
     errors. Slice bounds and allocation checks remain active inside
     `unchecked`.
7. **Repository baseline.** The checked-in registry records exactly one
   waiver, `stdlib-vec-free-001` (`stdlib/collections/vec.agr`), plus the two
   inline invariant sites in `stdlib/collections/map.agr` and `set.agr`;
   `aegir audit stdlib --json` reports `count=3 annotated=2 waived=1 invalid=0
   ok=true`. The runtime C unsafe surface (`src/runtime/rt.c`: allocator,
   memory/string copies, POSIX I/O, pthreads, C11 atomics) and the compiler
   trusted core are outside Aegir's `unchecked` syntax and are inventoried in
   [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety
   baseline" and [`trusted-core.md`](../internals/trusted-core.md).

### Deferred items and open policy decisions

Slices, raw pointers, and dynamic-array literals are accepted
(`types.slices`, `types.raw_pointers`,
`memory.dynamic_array_literals`; `deferred.slices_pointers` is removed from
[`spec/features.toml`](../../spec/features.toml)). The following remain
deferred and require a future RFC and maintainer sign-off:

* Pointer/string/slice marshalling, callbacks, and raw ownership/allocator
  transfer in FFI (completed by extended RFC [0004](0004-ffi-contract.md), RFC
  [0004](0004-ffi-contract.md)); FFI signatures involving pointers or slices
  remain `E0330` and any future surface must respect the `unchecked` boundary.
* Pointer-to-pointer/pointer-to-integer/nonzero-integer-to-pointer casts,
  pointer subtraction/ordering, and pointer types over non-Copy or generic
  targets; no such syntax is accepted.
* Runtime provenance/alignment/out-of-bounds checking for non-null raw
  pointers beyond deterministic null traps (`R0014`) and retained slice
  checks (`R0010`); non-null dangling/out-of-bounds use remains documented
  `unchecked` UB backed by proof/audit and ASan/UBSan.
* Owning dynamic collections, slice-mapped stdlib APIs, and source-level
  free/deallocation for dynamic-array literals; literals use process-lifetime
  runtime-owned storage, and broader allocation/lifetime integration remains
  with RFC [0001](0001-ownership-lifetimes-drop.md).
* Whether `aegir audit` should later inventory C runtime unsafe sites
  statically; today it scans Aegir `unchecked` blocks only, while the C
  surface is tracked by `unsafe-audit.md`, ASan/UBSan/TSan, fuzzing, and the
  security suite.

## Proof obligations and tests

Invariants: every accepted `unchecked` site has a non-empty printable
annotation or a matching valid waiver; safe syntax has no implicit path into
unchecked pointer operations; no runtime check is disabled by `unchecked`;
every stdlib `buf_free` boundary is inside a visible/unchecked site;
arrays/slices/strings/buffers/pointers follow registered traps (`R0010`,
`R0011`, `R0013`, `R0014`, plus overflow `R0002`) and borrow diagnostics
(`E0324`, `E0327`, `E0343`, `E0344`, `E0368`, `E0402`–`E0408`).

* Conformance: `tests/conformance/safety/unchecked_block.agr`,
  `tests/conformance/safety/pointers_unchecked.agr`,
  `tests/conformance/memory/slices_basic.agr`,
  `tests/conformance/memory/dynamic_array_literals.agr`,
  `tests/conformance/optimizer/slices_pointers.agr`,
  `tests/conformance/types/aggregate_dag.agr`,
  `tests/conformance/m4/arrays_for.agr`, `tests/conformance/m4/strings.agr`,
  `tests/conformance/memory/buf_free_idempotent.agr`,
  `tests/conformance/runtime/trap_array_oob.agr`,
  `trap_string_oob.agr`, `trap_alloc.agr`,
  `trap_slice_index_oob.agr`, `trap_slice_range_oob.agr`,
  `trap_slice_negative.agr`, `trap_null_pointer.agr`,
  `trap_null_pointer_arith.agr`.
* Diagnostics: `tests/conformance/diagnostics/e0350_unchecked_empty.agr`,
  `e0350_unchecked_nul.agr`, `e0350_unchecked_control.agr`, the
  `E0343`/`E0344` array fixtures, and the new `E0306`/`E0314`/`E0324`/
  `E0327`/`E0343`/`E0344`/`E0368`/`E0402`–`E0408` slice/pointer fixtures.
* Tool tests: `tests/tools/run_tool_tests.sh` covers `audit-help`,
  `audit-stdlib`, `audit-ok`, `audit-missing-waiver`, `audit-waiver-approved`,
  `audit-bad-registry`, `audit-fake-waiver-path`, `audit-stdlib-deterministic`,
  malformed/duplicate/missing-path registries, non-printable annotations,
  the checker enforcing every stdlib `buf_free` lies inside an
  `unchecked` boundary, and `slice-fmt`, `slice-fmt-roundtrip`,
  `slice-fmt-run`, `slice-audit-json`, `slice-audit-json-report`,
  `slice-lint`, `slice-ir`, and `slice-ir-opcodes`; LSP slice/pointer
  diagnostics, hover, definition, and completion cases are in
  `tests/lsp/run_lsp_tests.py`; tree-sitter coverage is in
  `grammar/tree-sitter/test/corpus/slices_pointers.txt`.
* Security/sanitizers/fuzzing: `tests/security/run_security_tests.py` covers
  hostile inputs, path/symlink handling, and memory-bound checks under
  ASan/UBSan; `make CONFIG=asan test`, `make tsan-test`, `make fuzz`,
  `make property`, and `make mutation` exercise the corpus and runtime/trap
  expectations. The unsafe inventory and commands are recorded in
  [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety baseline".
* Benchmarks: fixed-array/slice indexing, slice construction, and raw
  pointer operations remain on the hot paths measured by `make bench-strict`
  and must not regress the strict C/Rust budgets in
  [`spec/budgets.toml`](../../spec/budgets.toml).

## Alternatives considered

* **Allow raw pointers/unchecked operations in safe syntax** — rejected: safe
  code must not reach undefined behavior without an explicit auditable token.
* **Disable runtime checks inside `unchecked`** — rejected: checks are cheap
  and proof-backed elision is the only removal path; `unchecked` is an audit
  boundary, not a check-suppression switch.
* **A second unsafe mechanism (attributes, compiler intrinsics, C-style
  `unsafe fn`)** — rejected: one explicit boundary (`unchecked`) plus the
  runtime/TCB inventory avoids overlapping escape hatches.
* **Slices as owning collections or the primary array abstraction** —
  rejected for this step: slices are non-owning views, fixed arrays remain the
  inline storage type, and process-lifetime dynamic-array literals cover
  read-only temporary storage without introducing owning/generic lifetimes.
* **Waiver-free proof-only annotations** — rejected for stdlib buffer release:
  the runtime handle convention is an ownership invariant that benefits from
  an approved, path-checked waiver registry; inline proofs remain the
  preferred form for new code.

## Compatibility and migration

`unchecked` is a reserved keyword and `unchecked "..." { ... }` is new
syntax; `E0350` is an appended diagnostic code, and `aegir audit` is an
additive CLI subcommand/schema. Existing identifiers named `unchecked` must
be renamed (`docs/guide/migration/0.6.0-m6.md`). Existing arrays, strings,
and buffers are unchanged; `unchecked` blocks do not alter runtime semantics.
The waiver registry is versioned schema 1; malformed or duplicate entries are
rejected rather than silently ignored. Slices (`&[T]`/`&mut [T]`), raw
pointers (`*T`/`*mut T`), dynamic-array literals, the `..` range token, and the
`slice_len` builtin are additive M6 syntax/semantics; `E0368` and `R0014` are
appended, `deferred.slices_pointers` is removed from the feature matrix, and
pointer/string/slice FFI mapping was completed by extended RFC
[0004](0004-ffi-contract.md). They are
host-language features and remain excluded from the stage0 self-hosted subset
([`spec/bootstrap.md`](../../spec/bootstrap.md)). See
[`spec/compatibility.md`](../../spec/compatibility.md) §20 and
[`spec/version.md`](../../spec/version.md) §V.3 for the pre-1.0 lane.
