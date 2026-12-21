# Aegir M2 — Ownership, Moves, References, and Memory Model

This section is normative. M1 keeps M0's value model for scalars/strings and
adds move-only struct/enum values, explicit shared/mutable references allowed
only as function parameters, and statically checked move and borrow rules.
There is no garbage collector, no reference counting, no hidden clone, and no
escape of references.

## §07.1 Value semantics, Copy types, and moves

* **Copy types:** `bool`, `i32`, `i64`, `u32`, `u64`, `str`, `chan`, `mutex`,
  and `atomic`. Copying a scalar copies its value; copying a `str` copies/share
  the immutable length-delimited byte sequence (sharing is unobservable
  because strings are immutable). `chan`/`mutex`/`atomic` are Copy Send/Share
  handles: copying the handle aliases one synchronized runtime object.
  Reference view types (`&T`, `&mut T`) are non-owning Copy views; they are
  copied/reborrowed only for the duration of an argument call (§07.2) and
  cannot be stored, assigned, returned, or placed in aggregates.
* **Move-only (non-Copy) types:** every user `struct` and `enum` value, and
  the `Thread` join handle. `Thread` moves behave like aggregate moves; it is
  not Send and is consumed by `join`/`detach` (§10.1). A
  value is **moved** when used by value in a consuming context:
  * a local declaration initializer (`T x = v;` where `v` is a variable
    expression of non-Copy type),
  * assignment right-hand side (`x = v;` / `p.x = v;` / `*r = v;`),
  * a call argument whose parameter type is the non-Copy type,
  * a `return v;` expression,
  * an expression statement evaluating/discarding a non-Copy variable value.
  After a move, the source variable's binding is in the **moved** state and
  MUST NOT be used as a value, read through a field access, borrowed, or
  matched (`E0401` at the use). Reading a field (`p.x`) does **not** move `p`
  because fields are Copy scalars. Passing/reading a Copy scalar never moves.
* **Reinitialization:** assigning a new value to a moved variable (with a
  compatible type) is valid and resets the binding to the unmoved state. The
  target of an assignment may be moved before assignment; the move check
  applies to the RHS and to reading the target as an lvalue place (a direct
  local target is not read; a field target reads the base as a place and
  requires the base not moved, `E0401`).
* **Self-assignment and aliasing:** `p = p;` for a non-Copy struct consumes the
  right-hand side (marking `p` moved) and immediately reinitializes the same
  binding, resulting in an allowed no-op; structurally, values are never
  aliased across two live variable bindings because moves transfer ownership
  and Copy types have no identity. Borrow expressions create temporary views
  whose conflicts are checked in §07.2.
* **Temporary values:** struct literals, enum constructors, and call results
  of non-Copy type produce owned temporary values. They can be moved into a
  local/argument/field/return directly; they have no binding to mark moved.
  Field access on a temporary struct is allowed; reading its Copy field has no
  move.
* **No implicit cleanup in M1:** without a `drop` declaration, moving or
  dropping values has no observable cleanup action and there is no `defer`
  syntax; production-track Phase 1 adds explicit `drop Type { ... }`
  destructors (§07.9).

## §07.2 Mutability and references

M1 preserved M0's rule that local variables and parameters are mutable
bindings; there is no `mut` declaration modifier. Production-track Phase 1
adds deterministic destructors/RAII (§07.9), move-out of aggregate fields
(§07.10), and the explicit `unchecked` boundary (§07.11). The keyword `mut` appears
only in mutable reference types `&mut T` and mutable borrow expressions
`&mut x`.

### Reference types and where they are allowed

* A reference type is `&T` (shared, read-only view) or `&mut T` (unique,
  read-write view), where `T` is any non-`void` value type (built-in scalar,
  `str`, struct, or enum). A reference to `void` is `E0319`; nested references
  are not syntactically constructible in a single `type` production (an `&&`
  lexes as logical AND and is a syntax error in type position).
* Reference types are **only allowed as function parameter types** (§06.4).
  A reference in a return type, local declaration type, struct field type,
  cast target, or enum payload type is rejected with `E0327` at the reference
  type start (`&`/type token), except reference-to-void which is `E0319`.
* Functions taking `&T` can read the pointee (scalar `*r` or fields `r.x`);
  functions taking `&mut T` can also write `*r = v` and `r.x = v`. Writing
  through a shared `&T` is `E0404` at the assignment target start.
* Reference parameter bindings themselves cannot be assigned (`r = ...` is
  `E0406`). Reference values cannot be returned or stored anywhere, so a
  reference can never outlive the call in which it was passed.

### Borrow expressions and targets

* `&x` creates a shared borrow of local variable `x`; `&mut x` creates a unique
  mutable borrow. The operand of `&`/`&mut` MUST be exactly a local variable
  identifier (not a parenthesized expression, literal, field, call, or
  reference variable). Otherwise report `E0405` at the `&` token. The target
  variable must be in scope (`E0301`/`E0316`), must have a non-reference
  non-void type (`E0405` for a reference variable), and must not be moved
  (`E0401` at the target identifier).
* The result type is the interned reference type `&T` or `&mut T` for the
  target's declared type `T`. A borrow expression may syntactically appear
  anywhere an expression is allowed; in practice only function arguments
  expecting a reference type are well-typed.

### Borrow conflicts and lifetimes

Borrows are tracked statically in source/evaluation order with deterministic
temporary lifetimes:

* A borrow expression passed as a call argument is active while evaluating all
  arguments of that call (left-to-right) and during the call, and ends when the
  call expression completes. A borrow expression in any other expression
  context is active until the end of its enclosing statement. A borrow used as
  the condition of `if`/`while` ends before the branch/body executes. A match
  scrutinee shared borrow (below) lasts for the arm checking/body of that
  match.
* While a **shared** borrow of `x` is active:
  * direct reads of `x` (including field reads) are allowed;
  * assigning to `x` or a field of `x`, moving `x`, or creating a mutable
    borrow `&mut x` is rejected: assignment is `E0403` at the target; moving is
    `E0402` at the use; `&mut x` is `E0402` at the `&` token;
  * additional shared borrows `&x` are allowed.
* While a **mutable** borrow of `x` is active:
  * direct reads of `x` (as a value or field base), direct assignments/moves
    of `x`, and any additional borrow of `x` (`&x` or `&mut x`) are rejected:
    direct reads/borrows are `E0402`, assignment is `E0403`;
  * access **through the reference** (`*r`, `r.x`, passing/reborrowing `r`) is
    allowed (when it is the reference that holds the mutable borrow) because
    it is the unique path authorized by that borrow.
* Passing or reborrowing a reference parameter variable `r` in a call
  argument creates a temporary borrow record on `r`'s binding for the call:
  reborrowing `&mut` requires no active borrow on `r`, and a shared reborrow
  conflicts with an active mutable borrow. Therefore `f(r, r)` where `r` is
  `&mut T` and `f` takes two `&mut T` parameters is `E0402` at the second
  argument. Passing a borrow expression `&mut x` twice in the same call
  (`f(&mut x, &mut x)`) is likewise `E0402` at the second `&`.
* A match statement borrows its local enum scrutinee **shared** for the
  duration of checking all arms: assignment to the scrutinee in any arm is
  `E0403`; a `&mut` borrow or conflicting mutable view is `E0402`; reading the
  scrutinee and matching it again after the match are allowed.
* Borrow conflict positions: `E0402` is reported at the offending `&` token
  for borrow expressions (or at the variable identifier for a direct read of a
  mutably borrowed variable / reborrow conflict / match scrutinee conflict);
  `E0403` is reported at the assignment target start.
* Because references cannot escape and every borrow target is a local variable
  whose mutation/move is blocked while borrowed, no dangling or
  use-after-free reference can arise in a well-typed program.

## §07.3 Ownership control flow and loop rules

Move state is checked in static source order per function with deterministic
conservative merge rules:

* **Blocks:** a block introduces new bindings (unmoved) and, on exit, discards
  its bindings; moves of outer bindings performed inside the block persist
  after the block.
* **`if`:** the condition is checked once (its moves persist); each branch
  starts from the move state after the condition, and after the `if` a
  pre-existing variable is moved if it was moved in either branch (or the
  absent else branch preserves the pre-state). New bindings declared inside a
  branch are out of scope after it.
* **`match`:** each arm starts from the move state at match entry (scrutinee
  is not moved); after the match, a pre-existing variable is moved if it was
  moved in any arm. Pattern bindings are fresh Copy locals in that arm's scope.
* **`while`:** a non-Copy variable declared before the loop (including
  parameters and locals visible at the loop condition) MUST NOT be moved in
  the condition or body; the move attempt reports `E0401` at the moving
  variable expression with detail that it cannot move an outer value inside a
  loop. Variables declared inside the loop body (including match bindings in
  the body) are fresh each iteration and may be moved. After the loop, the
  move state of outer variables is conservatively reset to the state before
  the loop (so assignments inside a loop that may execute zero times do not
  make a previously moved outer variable unmoved after the loop; moves are
  forbidden inside loops so no outer value becomes moved either).
* Temporary borrows never cross statement boundaries except the shared
  scrutinee borrow of a match (removed when the match statement finishes).

These rules are sound (no use-after-move at runtime) and deterministic; they
are intentionally conservative for loops and branches.

## §07.4 Cost model (M2)

Semantic costs (verified bytecode VM and the native C backend implement these
semantics; `lang build` emits plain C11, links `librt`, and relies on the
system C compiler for inlining/optimization; checked arithmetic helpers are
inline and only trap on defined conditions):

| Operation | M2 model |
|---|---|
| Copy scalar read/write/assign/pass (`bool`, integers) | O(1) value copy; no allocation |
| `str` copy/pass/print | O(1) descriptor copy; `print_str` O(byte length) |
| struct/enum construction (`struct_new`/`enum_new`) | O(number of fields/payload entries); value stored as one aggregate record; no per-field heap box |
| moving a struct/enum (assign/init/arg/return/discard) | O(1) ownership transfer; no deep copy, no clone, no hidden reference-count op |
| field access `base.field` | O(1) field lookup after optional O(1) auto-deref |
| enum tag test / payload extraction (match) | O(1) tag compare; O(1) per bound payload Copy value |
| borrow creation `&x` / `&mut x` | O(1), no allocation; reference is a pointer-sized view |
| dereference `*r` / field mutation through ref | O(1) |
| cast `as` | O(1) bit extend/truncate; no trap |
| function call | O(1) frame setup plus O(locals) zero-init; max 1024 active frames (`R0003`) |
| loop/branch move checks | compile-time O(1) per variable use; no runtime move checks in release semantics |
| memory reclamation | no tracing GC, no RC; the VM uses a per-run arena for aggregate values reclaimed on VM exit (unobservable, deterministic); native uses value layout/stack frames per §12.4; concurrency handles stay reachable until process exit |

There are no hidden allocations or copies on move/borrow/field access; the
only aggregate storage creation is constructing a new struct/enum value (or
an aggregate temporary), which is proportional to the number of fields and is
not repeated by moves. `spawn` is the only normal-path operation that allocates
a small argument record (explicit operation, freed by the thread trampoline),
and creating a `chan`/`mutex`/`atomic` allocates its runtime object.

## §07.5 Deferred memory features

Superseded for fixed arrays in M4: arrays of Copy scalars and string/buffer/
allocation primitives are accepted (§07.8, §03.1, §04.6, §14). Still not
accepted in this model: slices, raw pointers, reference locals/fields/returns,
reference containers, RC/Arc, language-level allocators, explicit heap
allocation, `defer`, interior mutability, generic payload handles,
pointer/string/callback FFI, and garbage collection (destructors/`drop` and
annotated `unchecked` blocks are now accepted: §07.9–§07.11) (never in the default model; an opt-in library
type would be named `Gc[T]` in a later milestone). M2 adds Copy/Send/Share
concurrency handles and value-only `extern "C"` declarations (§10, §11). See
`spec/00-overview.md` §00.6 and the `deferred` rows in `spec/features.toml`.

## §07.6 Send/Share and memory layout

Send types and Share semantics are defined in §10.1 and §03.13. The native
memory layout (LP64 sizes/alignment for scalars, `str`, structs, enums,
handles, and references) is normative in §12.4 and is asserted by generated C
`_Static_assert`s and host unit tests.

## §07.7 Heap, allocation, and runtime resources

M4 has no garbage collector and no language-level allocator syntax. Explicit
allocation exists only through these documented runtime operations:

* `str_concat` and `str_slice` allocate immutable string bytes tracked by the
  runtime for the process lifetime (or freed with the runtime arena on VM
  exit); allocation failure or a result longer than 65,535 bytes traps
  `R0013`.
* `buf_new`/`buf_reserve`/`buf_free` and `slot_load`/`slot_store` expose a
  Copy handle to runtime-owned slot storage (each slot reserves 16 bytes;
  scalar accesses use the scalar width as stride and `str` uses a 16-byte
  descriptor), used by `collections::vec`, `collections::map`, and
  `collections::set`. All accesses to a buffer must use one element type
  `T` (and width); mixing element types or widths is outside the supported
  contract.
  The buffer
  is not a reference-counted object: `buf_free` releases its backing storage
  idempotently and clears capacity while keeping the tracked handle valid, so
  Copy aliases will observe an empty (`cap == 0`) buffer and may reserve again;
  users must not access slots afterward without re-reserving (the stdlib
  provides `*_free` ownership conventions). Negative capacity/index bounds trap
  `R0010`; allocation/overflow traps `R0013`.
* `spawn` allocates a thread handle and argument record; runtime handles
  (`chan`, `mutex`, `atomic`, `buf`) and thread records are process-lifetime or
  explicitly freed (`buf_free`, channel close) as documented in
  `spec/concurrency.md` and `spec/stdlib.md`.
* All allocation sizes and indices are checked with overflow-safe arithmetic;
  no `size_t` overflow can produce an undersized allocation in well-typed
  programs. Allocation failure is a defined trap (`R0013`), never silent
  truncation or UB.

## §07.8 Nested aggregates and arrays

Struct fields and enum payloads may contain nested structs/enums and fixed
arrays of Copy scalars (§03.1, §03.15). Move semantics extend structurally:

* A struct/enum value containing nested aggregates is still one move-only
  value: moving it transfers all fields including nested values in O(1);
  field reads of nested values follow `.` chains with auto-deref through
  references and work on Copy scalar leaves or array elements.
* By-value recursive aggregate definitions (directly or indirectly containing
  themselves) have infinite size and are rejected (`E0328`); generic
  instantiation cycles are bounded (`E0343`).
* Fixed arrays of Copy scalars are Copy values and may live in locals,
  parameters, returns, and aggregate fields; copying an array copies its
  elements. Arrays of move-only user types are not in M4 (`E0343`).

## §07.9 Destructors (`drop`) and deterministic RAII

* **Declaration.** A top-level `drop Type { ... }` declares the destructor for
  a non-generic user struct `Type` (`drop_decl`; §07.9). At most one `drop`
  declaration per type exists; duplicates, non-struct targets, and generic
  targets are `E0349` at the target type token. The body is typechecked as a
  `void` function with one implicit value parameter `self: Type`; fields are
  read as `self.field`, staying within the function is allowed, and moving
  `self` (passing it by value or returning it) is `E0349`. Destructor bodies
  may call ordinary functions, builtins, and contract clauses; they may not be
  generic and cannot be called explicitly from source.
* **Drop-managed types.** A struct with a `drop` declaration is drop-managed.
  Drop-managed values may be locals, parameters, and return values, but are
  rejected directly or transitively (nested struct/enum/array fields and
  generic instantiations) as struct field/enum payload types (`E0349`) so no
  implicit recursive drop glue allocates or hides work. A moved-out field of a
  drop-managed value is likewise rejected (`E0349`).
* **Destruction points (source-level semantics).** Destruction is
  deterministic and happens exactly once for every still-live owned value:
  * on normal scope exit (block end, `unchecked` block end, function return,
    loop iteration end) in reverse declaration order, innermost scope first;
  * parameters are destroyed after the body's top-level locals, in reverse
    parameter order (the destructor's own `self` is exempt to avoid recursion);
  * on `return`, on `break`/`continue` leaving scopes, and on `?` early
    return, all active destructors are run after `ensures` checks and before
    the value is returned (in reverse declaration order); a trapping `ensures`
    aborts and therefore skips destructors;
  * reassigning a destination binding with `=` destroys its previously live
    value before storing the new value (self-assignment `x = x` moves first,
    so the old value is not destroyed twice and the binding stays live);
  * moving a value out of a binding clears its liveness: a moved binding is
    not destroyed at scope exit;
  * temporary values of a drop-managed type produced by a discarded
    expression statement are destroyed at the end of that statement;
  * a move into a parameter transfers ownership; the callee destroys the
    parameter, never the caller.
* **Implementation/cost model.** Lowering allocates one hidden `bool` drop
  flag local per drop-managed local/parameter (zero-initialized stack slot)
  and emits guarded destructor calls at the destruction points above using
  ordinary `CALL`/conditional-branch bytecode (no new opcode or bytecode
  format change). Each destruction is O(1) plus the destructor body; no
  allocation, boxing, reference counting, or tracing GC is introduced.
* **No field drop glue.** Because drop-managed values are excluded from
  aggregate fields/payloads, aggregate destruction never recurses; users
  release handle fields (`buf_free`, `mutex_unlock`, etc.) explicitly in their
  destructor body. `stdlib/sync`'s `MutexGuard` demonstrates RAII for a Copy
  mutex handle.

## §07.10 Move-out of aggregate fields

Reading a non-Copy struct field in a value-consuming context (`T x = p.f;`,
argument, return, assignment RHS, or discarded expression) moves the field
out of the aggregate. For soundness and deterministic drop semantics the
current model is intentionally conservative: moving out a field of a local
variable marks the whole root binding moved (so any later use of the root or
its fields is `E0401`, and it cannot be moved inside a loop per §07.3).
Moving a field out of a reference (`&T`/`&mut T`) is `E0407`; moving a field
out of a drop-managed struct is `E0349`; nested/indirect field roots other
than a local variable identifier are `E0407`. Copy-scalar fields (`bool`,
integers, `str`, handles, arrays of Copy scalars) never move the aggregate.
The reference interpreter applies the same compile-time checks.

## §07.11 Unchecked boundary, waivers, and audit

* `unchecked "annotation" { ... }` is the only explicit unsafe-boundary token
  (`unchecked_stmt`, §05.14). It is lexically scoped, requires a non-empty
  printable annotation (`E0350`), and does not silently disable checks: all
  bounds/overflow/contract/trap checks remain active. It marks a site for
  audit and documents why the code is justified.
* An annotation starting with `waiver:` names an approved waiver id in
  `spec/unchecked-waivers.toml` (`id`, `path`, `reason`, optional `owner`;
  schema 1). Inline `proof:`/`invariant:` annotations are self-contained
  proofs/invariants; `lang audit` reports every site with its location,
  annotation, classification (`annotation` vs `waiver` vs `missing-waiver`),
  and validity.
* `lang audit [paths...] [--json] [--waivers <path>]` scans `.agr` files or
  directories deterministically, reports all `unchecked` sites, and exits 1
  when any site has an empty/invalid annotation or a `waiver:` id missing
  from the registry or whose registered path does not match the file
  (`§17.9`). The repository registry is checked in gate/CI tests and records
  the stdlib single-owner buffer release boundaries: `stdlib-vec-free-001`
  for `stdlib/collections/vec.agr`, plus inline `unchecked` invariant sites
  in `stdlib/collections/map.agr` and `stdlib/collections/set.agr`.
* New/special code must not bypass this boundary with a second mechanism:
  raw pointer/FFI/allocator surfaces added later must require `unchecked`
  with an annotation or approved waiver.
