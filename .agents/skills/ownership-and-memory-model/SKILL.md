---
name: ownership-and-memory-model
description: Design, implement, and audit the ownership/memory model of a safe systems language — value semantics, moves and borrow checking or RC, aliasing/mutability rules, no-GC cost model, and proof-gated unchecked blocks. Use when implementing ownership checks, reference counting, borrow errors, memory-related diagnostics, cost-model guarantees, or auditing for hidden allocations/UB.
license: MIT
---

# Ownership and Memory Model

The language promises Rust-level memory safety with C-level runtime cost and no tracing GC. Enforce that in three places: the spec (`spec/memory.md`), the type/borrow checker, and codegen/runtime tests. Never let safety or cost be "probably fine".

## The contract to implement

1. **Values are values.** Structs/enums/tuples are stack-allocated with C-compatible layout unless dynamically sized (slice/string) or recursive. No hidden heap boxing of `Option[T]`, enums, or small structs. Moving a value copies its bits; copying a large value without a move is an explicit `.clone()` or diagnostic.
2. **One owner, move by default.** Using a moved value is a compile error with span ("value moved here, used here"). Copy types (primitives, small `Copy` structs declared in spec) are explicit. No implicit closure captures by clone; capture mode is explicit (`move`/borrow).
3. **Mutability is exclusive.** `mut` markers; a `&mut` borrow excludes any other read/write borrow for its lifetime (lexical/NLL checked). Shared borrows are read-only. The aliasing rule applies to locals, fields, slices, and FFI-exposed references; write the exact rule in `spec/memory.md`.
4. **Lifetimes stay mostly invisible.** Function-boundary lifetimes inferred; if a return references an input, rules specify which input (single input or explicit `'a` annotation only when ambiguous). Reject escaping references to locals at compile time. If full lifetime inference is too costly, fall back to **non-atomic RC with `Weak[T]`**, explicit `clone`, and forbid strong cycles via construction rules (tested). Pick one model in the spec; do not mix silently.
5. **No tracing GC, ever in the default model.** If offered, GC is an explicit opt-in library with its own `Gc[T]` type, never implicit for ordinary allocation. Release code for borrowed values must not insert RC increments/decrements — verify via codegen inspection tests and benchmarks.
6. **`unchecked` blocks are proof-gated.** Syntax `unchecked { ... }` waives specified checks (bounds, overflow, aliasing, FFI). Every `unchecked` block MUST have either a `requires`-style precondition discharged by `lang verify` or an adjacent `// invariant: ...` documenting the proof plus a conformance test. The compiler records each waiver (file, line, checks waived) into `build/verify/waivers.json`; `lang verify` fails on missing/unsatisfied justification. No silent unsafe in stdlib without a documented invariant.
7. **Cost model is normative.** `spec/memory.md` states the release-mode cost of: value copy, move, borrow, clone, RC inc/dec, slice/string growth, allocation, bounds check, overflow check, `unchecked`. Any hidden allocation/copy/lock is a bug.
8. **Destructors/cleanup are deterministic.** Explicit `drop`/cleanup runs exactly once on scope exit and on error/early return (`defer` or RAII-like rules in spec); no finalizers. Double-drop/use-after-free is rejected statically as far as possible and otherwise caught by ASan tests; runtime checks stay in debug builds.
9. **FFI boundary is explicit.** `@repr(c)` structs and raw pointers are marked; passing ownership across FFI is documented (`takes ownership`/`borrows`); safe wrappers required, and `unchecked` is required at the call site or module level with a proof/invariant.

## Implementation guidance (compiler in C)

- Ownership state lives on the typed AST in `src/sema/` (borrow scopes, move flags) and is consumed by lowering to insert explicit drop/clone/RC only where specified. Do not encode lifetime rules in codegen heuristics.
- Borrow checking algorithm: scope/borrow-region graph over locals + paths, NLL-style liveness if feasible; otherwise documented lexical rule. Keep it O(n) over AST with interned symbols; guard recursion depth.
- Every borrow/move error is a registered diagnostic with two spans (first borrow/move, second conflicting use) and a fix suggestion (e.g. "insert `.clone()` here", "make parameter `mut`").
- Debug runtime checks: double-drop sentinel, use-after-move poison in debug, allocator tracking for tests. No check is left on in `--release` unless specified.

## Tests and gates

- `tests/conformance/memory/`: move semantics, borrow exclusivity, escape rejection, clone vs move, slices, recursion, `Option` layout (size/alignment golden tests vs spec), drop order, FFI ownership.
- Diagnostics goldens for each ownership error with both spans + codes.
- Codegen inspection: emit C for hot benchmarks and assert zero RC ops around borrows, zero allocations in `for i in 0..len(a)` loops, no bounds checks after proved range elision (see `optimizer-and-benchmarks`).
- Property/fuzz: generated well-typed programs run under ASan/UBSan + reference interpreter; runtime invariant checker asserts no OOB/UAF/double-free/race and that waiver list matches source.
- Verification: `lang verify` proves preconditions on `unchecked` blocks and any memory contracts; obligation IDs recorded per `contracts-and-proofs`.
- Benchmarks vs C/Rust baselines for allocation/RC-heavy workloads; regressions fail CI.

## Checklist

- [ ] `spec/memory.md` updated first with exact ownership/aliasing/cost rules.
- [ ] Checker enforces moved-value, exclusive-mut, escape rules; errors have dual spans + codes.
- [ ] Codegen inserts no hidden clone/box/RC/lock; inspection tests prove it.
- [ ] Every `unchecked` block earns its waiver (proof or invariant + test) and is listed in waivers report.
- [ ] Debug sentinels + ASan/UBSan suites clean; property tests pass.
- [ ] No tracing GC in default runtime; opt-in GC isolated if present.
