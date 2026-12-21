# 0001: Ownership, Lifetimes, and `Drop`

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `memory.value_categories`, `memory.moves`, `memory.branches_loops`, `memory.borrows`, `memory.reference_mutation`, `memory.reference_locals`, `memory.reference_returns`, `memory.reference_storage`, `memory.drop_raii`, `memory.field_move`, `memory.no_gc_cost_model`
- **Affects:** types / semantics / memory model / stdlib / internals

## Summary

Aegir's memory model is value semantics with explicit moves, deterministic
`drop` destructors (RAII), non-escaping lexical reference views, and reference
storage in struct fields, enum payloads, fixed reference arrays, and generic
aggregates under conservative lexical-origin/lifetime rules. There is no
tracing garbage collector, no reference counting, no hidden clone, and no
implicit cleanup. This RFC freezes the accepted rules that are already
normative in [`spec/07-memory.md`](../../spec/07-memory.md) (especially
§07.1–§07.3, §07.8–§07.10) and [`spec/03-types.md`](../../spec/03-types.md)
§03.18, together with `E0408`, the reference-local/reference-return subset,
and stored-reference origin/capability rules, and records what remains
explicitly deferred: non-conservative partial moves/drop glue, explicit
allocator/arena interfaces, and optional `Rc`/`Arc`/`Gc` library types.

## Motivation

Production Aegir code needs predictable destruction, no use-after-free or
use-after-move in safe code, and a cost model with no hidden allocation or
copying, without adopting a tracing collector or a second ownership
mechanism. The current implementation already enforces value/move rules
(`E0401`), borrow conflicts (`E0402`–`E0407`), non-escaping reference lifetimes
(`E0408`), and deterministic `drop` destructors (`E0349`), and `MutexGuard`
in `stdlib/sync` depends on them. The production plan asks for one fully
specified ownership model (Phase 1 items 1–2) before the IR and emitter are
reworked; this RFC records the accepted model and the remaining deferral
boundary so later work does not introduce overlapping rules.

## Guide-level explanation

Values of user `struct` and `enum` types are move-only. Assigning, passing,
returning, or discarding them transfers ownership; using the source afterward
is `E0401`. Scalars, `str`, fixed arrays of Copy scalars, concurrency handles,
and references are Copy views/values, with the reference restrictions below.

```agr
struct File {
    i32 id;
}

drop File {
    print_i32(self.id); print_nl(); // expect: 7
}

i32 consume(File f) {
    return f.id;
}

i32 main() {
    File a = File { id: 7 };
    File b = a;
    print_i32(consume(b)); print_nl(); // expect: 7
    return 0;
}
```

Expected output (the destructor runs once for the callee parameter, after the
return value is computed, and never for the moved-from bindings):

```text
7
7
```

References are non-owning views used as parameters, lexically scoped locals,
or non-escaping returns. A reference local borrows a local variable until the
end of its enclosing scope; a reference return must originate from a
reference parameter. Returning a borrow of a local, returning a local-origin
reference, or initializing a reference local from an unprovable expression is
`E0408`.

```agr
&i32 forward(&i32 p) {
    &i32 r = p;
    return r;
}

void bump(&mut i32 p) {
    *p = *p + 1;
}

i32 main() {
    i32 x = 5;
    bump(&mut x);
    print_i32(*forward(&x)); print_nl(); // expect: 6
    return 0;
}
```

Expected output: `6`.

The rules a user must remember are:

* Move values when ownership changes; reinitialize before reuse.
* A shared borrow (`&x`) allows other shared borrows and reads but blocks
  mutation, moves, and `&mut`; a mutable borrow (`&mut x`) is exclusive.
* Reference locals keep their borrow for the whole lexical scope, not to the
  last use.
* Never move an outer non-Copy value inside a `while` condition or body
  (`E0401`).
* `drop Type { ... }` declares one destructor for a non-generic struct; the
  destructor receives `self` and cannot move it. Drop-managed types live in
  locals, parameters, and returns, not in aggregate fields or enum payloads
  (`E0349`).
* Move-out of a non-Copy field marks the whole root moved; moving a field out
  of a reference is `E0407` and out of a drop-managed value is `E0349`.
* References may be stored in struct fields, enum payloads, fixed reference
  arrays (`&T[N]`/`&mut T[N]`), and generic aggregates under the lexical-origin
  and capability-consumption rules of §07.2; reference fields cannot appear in
  drop-managed structs (`E0349`) and reference-containing types are not Send.
  Escaping returns/stores remain `E0408`; casts/constants/globals/slot type
  arguments remain `E0327`.

## Reference-level specification

### Accepted current semantics

The normative rules are [`spec/07-memory.md`](../../spec/07-memory.md) §07.1–
§07.3, §07.8–§07.10 and [`spec/03-types.md`](../../spec/03-types.md) §03.18;
the grammar productions are in [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf)
(`drop_decl`; reference syntax reuses `type`, `unary_expr`, and
`postfix_expr`). Diagnostics are registered in
[`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2 and documented at
[`docs/reference/errors.md`](../reference/errors.md#E0408).

1. **Value categories.** Copy types are `bool`, `i32`, `i64`, `u32`, `u64`,
   `f32`, `f64`, `str`, `chan`, `mutex`, `atomic`, `buf`, and fixed arrays of
   Copy scalar/`str` elements. User `struct`/`enum` values and `Thread` are
   move-only. `&T`/`&mut T` are non-owning Copy views whose use is restricted
   to parameters, lexically scoped locals, and non-escaping returns; they
   cannot be assigned as bindings, cannot be copied when mutable (`E0402`), or
   placed in casts/constants/globals/slot type arguments (`E0327`); they may be
   stored in fields, payloads, reference arrays, and generic arguments under
   the lexical-origin rules of §07.2 (`E0408` for escapes). A shared reference
   copy inherits its source's origin.
2. **Moves and state.** A value is moved in consuming contexts: local
   initializers, assignment RHS, by-value call arguments, `return`, and
   discarded non-Copy expression statements. The moved binding is unusable
   (`E0401`) until reinitialized by a compatible assignment. Copy reads and
   Copy fields never move an aggregate. Move state merges conservatively at
   branches/match and resets to entry state after loops; outer non-Copy
   values cannot be moved inside `while` conditions or bodies. Temporaries
   have no binding to move.
3. **Lexical borrows and exclusivity.** `&x`/`&mut x` require exactly a local
   variable identifier target (`E0405`). A borrow passed as a call argument
   is active through the call, and through the enclosing statement when the
   call returns a reference; a borrow initializing a reference local is a
   lexical borrow active until the end of that local's enclosing block.
   While a shared borrow is active, reads and additional shared borrows are
   allowed; mutation is `E0403`, moving is `E0402`, and `&mut` is `E0402`.
   While a mutable borrow is active, direct reads/borrows (`E0402`) and
   assignments (`E0403`) of the target are rejected; access through the
   reference is allowed. Reborrow conflicts are `E0402`. A `match` scrutinee
   is borrowed shared for the match. `E0404` rejects writes through shared
   references and `E0406` rejects assigning reference bindings.
4. **Reference locals and returns.** A `&T`/`&mut T` local must be initialized
   by a borrow of a non-reference local (local origin) or by a shared
   reference variable of the exact same type (external origin inherited);
   anything else is `E0408`. A reference-returning function must return an
   external-origin reference variable (a reference parameter or a copied
   shared reference parameter); returning `&x`, a local-origin reference, or
   a call result is `E0408`. A reference-returning call keeps its argument
   borrows through the enclosing statement and may be dereferenced, field
   accessed, or passed onward in that statement, but cannot be bound to a
   reference local or returned (`E0408`), and assignment through a returned
   reference is not an accepted lvalue form. Dereferencing a non-Copy
   referent in value position is `E0407`.
5. **Field moves.** Reading a non-Copy field in a consuming context moves the
   field; the current conservative rule marks the whole root binding moved
   (`E0401` on any later use). Moving out of a reference is `E0407`; moving a
   field out of a drop-managed struct is `E0349`; non-identifier/indirect
   field roots are `E0407`; Copy fields never move the aggregate.
6. **Destructors and destruction points.** `drop Type { ... }` declares the
   single destructor for a non-generic struct; duplicate/unknown/non-struct/
   generic targets are `E0349`. The body is a `void` function with an implicit
   `self`; moving `self` is `E0349` and destructor bodies cannot be called
   explicitly. Drop-managed values cannot be struct fields or enum payloads
   directly or transitively (`E0349`), so no recursive drop glue is generated.
   Destruction runs exactly once for each live owned value in deterministic
   order: normal scope exit and loop-iteration end in reverse declaration
   order (innermost scope first), parameters after body locals in reverse
   parameter order, early `return`/`break`/`continue`/`?` in reverse
   declaration order, and discarded drop-managed temporaries at the end of
   their statement. On return, `ensures` runs before destructors; a trapping
   `ensures` aborts and skips them. Reassignment destroys the previous live
   value before storing the new one; a move clears the source's liveness; a
   move into a parameter transfers destruction to the callee.
7. **Lowering and cost model.** Lowering adds one hidden `bool` drop flag per
   drop-managed local/parameter and emits guarded ordinary calls at the
   destruction points; no new opcode or bytecode version is introduced.
   Moves, borrows, field reads, and destruction are O(1) ownership operations
   plus any destructor body; there is no allocation, boxing, reference
   counting, or tracing GC. `stdlib/sync`'s `MutexGuard`
   ([`stdlib/sync.agr`](../../stdlib/sync.agr)) is the accepted RAII example.
   VM, Python reference interpreter, and native execution have parity for all
   of these rules.

### Deferred items and open policy decisions

The following are **not** accepted in the current model. They require a
future RFC/design review and maintainer sign-off before implementation; their
syntax and details are undecided:

* Binding a call result returning a reference to a reference local, returning
  a call result reference, copying a `&mut` reference into a local, and
  assigning through a returned reference remain rejected (`E0408`/`E0402`);
  reference storage itself is accepted under the conservative lexical rules of
  §07.2 (reference fields/payloads, reference arrays, generic reference
  storage, mutable-capability consumption, and drop/defer/Send restrictions).
* Partial moves and field-level drop glue, including moving fields out of
  aggregates without marking the whole root moved, and destructors on
  aggregate fields (`E0349` today).
* Optional shared-ownership library types (`Rc`/`Arc`), explicit allocator/
  arena interfaces, language-level allocator syntax, `defer`, interior
  mutability, and non-Copy generic collection storage.
* Generic destructors (`E0349`) and drop-managed types in aggregates.
* Tracing garbage collection is explicitly excluded from the default model
  and any post-1.0 opt-in would have to be a named library type (`Gc[T]`),
  never implicit.

## Proof obligations and tests

There are no machine-checked obligation IDs for ownership; the rules are
enforced by semantic analysis and checked by differential and negative tests.
The invariants are: no use-after-move (`E0401`), no conflicting borrow
(`E0402`), no mutation through/while borrowed (`E0403`/`E0404`), no invalid
borrow target (`E0405`), no reference reassignment (`E0406`), no move out of
borrowed content (`E0407`), no escaping/dangling reference (`E0408`), and
exactly-once destruction for live drop-managed values (including move,
reassignment, `return`, `break`, `continue`, `?`, and `ensures` ordering).

* Conformance: `tests/conformance/memory/moves.agr`, `borrows.agr`,
  `ref_locals.agr`, `ref_returns.agr`, `drop_raii.agr`,
  `field_move.agr`, `ensures_before_drop_fallthrough.agr`,
  `ensures_before_drop_nested_return.agr`, `ensures_pass_fallthrough_drop.agr`,
  and `tests/conformance/concurrency/guard_sync.agr`.
* Negative diagnostics: `tests/conformance/diagnostics/e0401_*`, `e0402_*`,
  `e0403_*`, `e0404_*`, `e0405_*`, `e0406_*`, `e0407_*`, `e0408_*`, and
  `e0349_*` fixtures (each listed in `spec/features.toml` rows).
* Cross-engine parity: `tests/run-tests.sh --ref --native` compares VM,
  Python reference interpreter, and native stdout/exit/traps; the reference
  interpreter implements the same move/drop checks and drop flags.
* Properties, fuzzing, sanitizers, mutation: `make property` compares typed
  generated programs across VM/ref/native; `make mutation` mutates
  conformance/trap/diagnostic expectations; `make CONFIG=asan test` and
  `make tsan-test` cover memory/concurrency paths. The Phase 0 baseline
  inventory and commands are in
  [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety baseline".
* Benchmarks: moves/borrows/destruction must not add hidden allocation; the
  cost model is part of [`spec/07-memory.md`](../../spec/07-memory.md) §07.4
  and must remain consistent with `make bench-strict` compile/runtime budgets
  (`spec/budgets.toml`).

## Alternatives considered

* **Tracing GC by default** — rejected: non-deterministic pauses, hidden
  allocation, and a runtime/ABI burden incompatible with the no-hidden-cost
  model; remains explicitly out of the default model.
* **Reference counting by default** — rejected: hidden atomic/non-atomic
  updates on copy and cycles require separate machinery; `Rc`/`Arc` library
  types remain optional future work.
* **C-style raw pointers and manual free** — rejected: violates safe-code
  memory safety; raw pointer operations would live behind the `unchecked`
  boundary in a future RFC ([0002](0002-slices-pointers-unchecked.md)).
* **Full Rust-style explicit lifetime parameters** — rejected for the current
  surface: lexical borrows plus external-origin reference returns cover
  production needs without adding lifetime syntax; aggregate reference
  storage is governed by conservative lexical-origin/lifetime rules in §07.2,
  with explicit rejected escape forms (`E0408`).
* **`defer` statements instead of `drop`** — rejected: `drop` gives
  type-directed, move-aware, zero-overhead deterministic cleanup and powers
  RAII guards; `defer` remains deferred in `spec/00-overview.md` §00.6.
* **Implicit field-level moves/drop glue** — deferred rather than accepted:
  the conservative root-move rule and no-drop-in-aggregates rule are sound
  and testable today; a richer model needs its own lifetime/drop design.

## Compatibility and migration

`drop` is a reserved keyword and `drop Type { ... }` is new syntax;
`E0349` and `E0408` are appended diagnostic codes and never repurpose prior
codes. Existing identifiers named `drop` must be renamed (manual step;
`docs/guide/migration/0.6.0-m6.md`). Reference locals and non-escaping returns
reuse existing `&`/`&mut` syntax; previously rejected reference forms either
become accepted (locals/returns from parameters) or remain `E0327`/`E0408`.
The M5 compatibility corpus remains valid. The additions are tracked for the
M6 integration lane while the branch retains the `0.6.0-m5` version string
until milestone integration per [`spec/version.md`](../../spec/version.md)
§V.3 and [`spec/compatibility.md`](../../spec/compatibility.md) §20.7.
