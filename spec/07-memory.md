# Aegir M2 — Ownership, Moves, References, and Memory Model

This section is normative. M1 keeps M0's value model for scalars/strings and
adds move-only struct/enum values, explicit shared/mutable references accepted
as parameters, lexically scoped locals, non-escaping returns, and references
stored in struct fields, enum payloads, fixed arrays, and generic aggregates,
and statically checked move and borrow rules. There is no garbage collector,
no reference counting, no hidden clone, and no escape of references to
callee-local storage.

## §07.1 Value semantics, Copy types, and moves

* **Copy types:** `bool`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64`, `str`,
  `chan`, `mutex`, `atomic`, `buf`, and first-class function values
  `fn(T...) -> R`. Copying a scalar copies its value; copying a `str`
  copies/shares the immutable length-delimited byte sequence (sharing is
  unobservable because strings are immutable). `chan`/`mutex`/`atomic` are
  Copy Send/Share handles: copying the handle aliases one synchronized runtime
  object. A function value is a Copy Send/Share `{invoke, env}` pair; copying
  copies the two-word value and shares its immutable closure environment (or
  null env for a named function). A closure's captured environment contains
  only Copy values and is allocated once at lambda creation when non-empty
  (tracked process-lifetime storage, freed at process exit); no move, copy, or
  indirect call copies or frees the environment.
  Reference view types (`&T`, `&mut T`) are non-owning Copy views; they may be
  passed to reference parameters, bound to lexically scoped reference locals,
  returned under the non-escaping rules of §07.2, and stored in struct fields,
  enum payloads, fixed reference arrays, and generic aggregates under the
  lexical origin/borrow rules of §07.2. They cannot be assigned as reference
  locals, copied when mutable (`E0402`), or placed in casts, constants,
  globals, or explicit slot builtin type arguments (`E0327`). Module-scope
  mutable globals (§06.14) hold explicit synchronized scalar atoms
  (`bool`/integers/`f32`/`f64`, seq-cst load/store) or synchronized non-scalar
  values (`str`, handles, Copy arrays, Send aggregates, and single-thread
  reference aliases). Non-Copy aggregate globals are owned static cells:
  reading one by value is `E0401`; field/index reads and assignments, whole
  replacement, borrowing in no-`spawn` programs, and reverse-order drop
  cleanup on normal exit are supported.
* **Move-only (non-Copy) types:** every user `struct` and `enum` value, the
  `Thread` join handle, and fixed arrays whose element type is a reference
  (`&T[N]`/`&mut T[N]`). Fixed arrays of Copy scalars/`str` remain Copy.
  `Thread` moves behave like aggregate moves; it is not Send and is consumed
  by `join`/`detach` (§10.1). Values of recursive aggregate types (any
  struct/enum participating in an inhabited recursive cycle, §03.1, §07.8)
  are owned pointer-sized boxes: construction allocates one boxed body,
  moving or reassigning transfers the box pointer in O(1), and no clone/deep
  copy is inserted. A
  value is **moved** when used by value in a consuming context:
  * a local declaration initializer (`T x = v;` where `v` is a variable
    expression of non-Copy type),
  * assignment right-hand side (`x = v;` / `p.x = v;` / `*r = v;`),
  * a call argument whose parameter type is the non-Copy type,
  * a `return v;` expression,
  * an expression statement evaluating/discarding a non-Copy variable value.
  After a whole-value move, the source variable's binding is in the **moved**
  state and MUST NOT be used as a value, read through a field access,
  borrowed, or matched (`E0401` at the use). Moving a non-Copy field out of a
  local struct marks only that field moved (field-level partial move, §07.10);
  sibling unmoved fields remain readable and movable, while reading or moving
  the moved field, or using/borrowing/matching the whole struct while any
  field is moved, is `E0401`. Reading a Copy field (`p.x`) does **not** move
  `p`. Passing/reading a Copy scalar never moves.
* **Reinitialization:** assigning a new value to a moved variable (with a
  compatible type) is valid and resets the binding (and all field-move bits)
  to the unmoved state. Assigning to a moved field `p.f = v;` is valid when
  `p` itself is not whole-moved and clears only field `f`'s moved bit (once
  all moved fields are reinitialized, the whole struct is unmoved again). The
  target of an assignment may be moved before assignment; the move check
  applies to the RHS and to reading the target as an lvalue place (a direct
  local target is not read; a field target requires the base not whole-moved,
  `E0401`).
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
* **No implicit cleanup without `drop`:** without a `drop` declaration, moving
  or dropping values has no observable cleanup action. Production-track Phase 1
  adds explicit `drop Type { ... }` destructors (§07.9) and the `defer`
  statement for lexical block-exit actions (§05.17).

## §07.2 Mutability and references

M1 preserved M0's rule that local variables and parameters are mutable
bindings; there is no `mut` declaration modifier. Production-track Phase 1
adds deterministic destructors/RAII (§07.9), move-out of aggregate fields
(§07.10), and the explicit `unchecked` boundary (§07.11). The keyword `mut` appears
only in mutable reference types `&mut T` and mutable borrow expressions
`&mut x`.

### Reference types and where they are allowed

* A reference type is `&T` (shared, read-only view) or `&mut T` (unique,
  read-write view), where `T` is any non-`void` value type (built-in scalar
  including `f32`/`f64`, `str`, struct, or enum). A reference to `void` is `E0319`; nested references
  are not syntactically constructible in a single `type` production (an `&&`
  lexes as logical AND and is a syntax error in type position).
* Reference types are allowed as **function parameter types** (§06.4),
  **local declaration types** (§05.2), **function return types** (§06.2),
  **struct field types** (§03.9), **enum payload types** (§03.9), **fixed
  array element types** (`&T[N]`/`&mut T[N]` denotes a fixed array of `N`
  references to `T`; §03.15), and **generic type arguments** (§03.16). A
  reference to `void` is `E0319`; a reference type in a cast target, constant
  or global type, or explicit slot builtin type argument other than that of
  `slot_load` (§03.17) is rejected with
  `E0327` at the reference type start (`&`/type token). `extern "C"` and
  exported functions reject reference parameter/return types, including
  reference-containing aggregates, with `E0330` (§11). Arrays containing
  reference elements are move-only as values (§07.1).
* Functions taking `&T` can read the pointee (scalar `*r` or fields `r.x`);
  functions taking `&mut T` can also write `*r = v` and `r.x = v`. Local
  reference bindings `&T r = ...`/`&mut T r = ...` have the same read/mutate
  rules. Writing through a shared `&T` is `E0404` at the assignment target
  start.
* Reference parameter and reference local bindings themselves cannot be
  assigned (`r = ...` is `E0406`). A mutable reference variable cannot be
  copied into a local declaration (`&mut T r = p;` is `E0402`: borrow directly
  with `&mut x` or pass `p` as a call reborrow). A shared reference variable
  may be copied into a local of the same shared reference type; the copy
  inherits the source's origin.
* **Reference locals:** a local declaration of type `&T`/`&mut T` MUST be
  initialized by either:
  * a borrow expression `&x`/`&mut x` whose operand is a non-reference local
    variable of type `T`, or a field path `x.f.g` of type `T` (the reference
    aliases that place; its
    borrow is a **lexical borrow** released after the binding's last use in
    the enclosing block under the non-lexical lifetime rules below, or at
    block exit when unused or pinned), or
  * a shared reference place expression of the exact same type `&T` — a
    shared reference variable, shared-reference field `s.r`, array element
    `a[i]`, or dereference of a shared-reference-typed place — provided its
    origin can be proved and its type is not `&mut T`; the copy inherits the
    source's origin and lifetime bounds.
  Any other initializer (a call result returning a reference, `&mut T` copy,
  etc.) has no provable local lifetime and is rejected with `E0408` at the
  initializer start. A reference local bound to a local borrow or local-origin
  place is **local origin**; a reference parameter or reference field/element
  of external origin is **external origin** (its target is caller storage) and
  a copy of an external reference keeps external origin.
* **Stored references (fields, payloads, arrays, generics):** values whose
  type contains a reference (`type_contains_ref`) carry the union of their
  contained reference origins.
  * A **local-origin** reference value is valid only while its target local
    binding is lexically borrowed; storing it in an aggregate or reference
    local promotes every fresh borrow expression `&x`/`&mut x` reachable in the
    stored expression to a **lexical borrow** lasting until the end of the
    enclosing lexical scope (or longer when a mutable-holder capability is
    consumed, below). A `&mut T` stored in a struct field, enum payload,
    array element, or local reference binding must be produced by a fresh
    borrow expression `&mut x` or consumed from a mutable-reference place;
    existing mutable-reference values cannot be copied (`E0402`).
  * **Storing into a local binding or local aggregate:** a local-origin value
    may be assigned or moved only to a target whose declaration scope is at
    least as long-lived as the shortest target borrow (scope-containment
    check); storing a fresh local borrow into an outer binding from an inner
    block, or returning an aggregate containing a local-origin reference, is
    `E0408`. Copying/moving an aggregate containing only external-origin
    references is allowed. A derived aggregate value has **external origin**
    only when all contained references have external origin; a struct literal,
    enum payload, array literal, match-expression result, call result, or
    assignment inherits the union of local origins of its operands.
  * **Consuming mutable capabilities:** initializing a `&mut T` field/element
    or passing a mutable-reference place expression (`p.m`, `m.r`, `a[i]`) to
    a call that produces a stored reference consumes the holder's capability
    by adding a lexical mutable borrow on the holder binding for the remainder
    of its scope. Reusing the holder (reading, writing, moving, or passing it
    again) is `E0402`. A fresh call result stored into an aggregate promotes
    reachable `&mut`/`&` argument borrows and holder capabilities exactly as a
    directly constructed aggregate.
  * **Access rules:** reading a field/element whose type contains `&mut`
    through a shared reference (`&S`/`&T`) is `E0404`; reading it while the
    owning holder has any active borrow is `E0402`. A `&mut T` field passed
    directly for a `&T` parameter is only a shared view: it may be read
    through a shared holder and conflicts only with active mutable borrows, so
    `g(s.a, g(s.b, 0))` is valid for `&S s` when both parameters are shared.
    Reading or reborrowing a shared reference field is allowed under shared borrows. Field assignment
    and compound assignment accept reference-typed base paths (`p.a.x = ...`,
    `b.p.x += ...`, `*s.r = ...`) as mutable-reference places, but storing a
    reference-containing value through any reference-typed base or pointee
    (`*p = S { r: ... }`, `p.r = ...` where `p` is a reference) is `E0408`,
    because the target storage is outside the current frame. Moving a
    non-Copy field out of a local aggregate tracks that field's move state
    individually (§07.10) while still rejecting whole-binding use/borrow while
    any field is moved (`E0401`); moving out of a reference is `E0407`.
  * **Match:** matching a local enum containing references borrows it shared
    for the arm duration; a temporary scrutinee keeps the borrows it was built
    from for the whole match (§05.12). Payload bindings of reference/aggregate type inherit
    the scrutinee origin and lifetime bounds; binding a payload whose type
    contains a mutable reference is `E0402` because the scrutinee is
    shared-borrowed.
  * **Drops, `defer`, FFI, and Send/Share:** a drop-managed type (§07.9)
    cannot contain references directly or transitively (`E0349`),
    so no destructor can observe a dead referent. Plain (non-drop) aggregates
    containing references have no destructor and require no drop glue.
    `defer` bodies cannot reference non-Copy outer aggregates (including
    reference-containing structs/enums and reference arrays) (`E0357`).
    Types containing references are **not Send**, so they cannot cross
    `spawn` (`E0332`); in FFI contexts references map to borrowed C pointers
    (`const T *`/`T *`) and require `unchecked` (§11).
* **Reference returns:** a function may declare a reference return type
  `&T`/`&mut T` (non-`void`, non-`extern`/export). A `return e;` expression in
  such a function MUST be a reference place expression with **external
  origin**: a reference parameter, a reference local copied from an external
  reference parameter, or a field/element/deref place whose contained origin
  is external. It may also be a borrow `&r.f`/`&mut r.f` of a field path rooted
  at an external reference, or a call or method call whose reference arguments
  all have external origin, because the result can only come from them.
  Returning a borrow expression `&x`, a local-origin reference
  local, or any other reference-valued expression is
  rejected with `E0408` at the return expression start, because its target is
  callee-local and would dangle after return. Returning a reference to a
  by-value parameter's local binding is likewise local origin and rejected.
  A function whose return type is an aggregate containing references may
  return a value only when the expression has no local-origin references
  (external origin or no references actually held); otherwise `E0408` at the
  return expression start.
* **Reference return uses and temporary borrows:** a call expression whose
  result type is a reference keeps all borrows created while evaluating its
  reference arguments active until the end of the enclosing statement (rather
  than only until the inner call completes). The returned reference may be
  dereferenced (`*f(&x)`), field-accessed (`f(&s).x`), or passed directly as an
  argument to another call in the same statement/expression, and nested
  reference-returning calls are allowed. It cannot be bound to a reference
  local (`E0408`); returning it follows the rule above, and a `match` can bind
  a payload of a returned `Option[&T]` (§05.12). After the enclosing statement completes,
  the temporary reference is no longer live and the borrow records end.
  Assignment through a returned reference (`*f(&mut x) = v` or
  `f(&mut s).x = v`) is not a valid lvalue form in this subset.

### Borrow expressions and targets

* `&x` creates a shared borrow of local variable `x`; `&mut x` creates a unique
  mutable borrow. The operand of `&`/`&mut` MUST be exactly a local variable
  identifier or a field path (not a parenthesized expression, literal, element,
  call, or reference variable). Otherwise report `E0405` at the `&` token. The target
  variable must be in scope (`E0301`/`E0316`), must have a non-reference
  non-void type (`E0405` for a reference variable), and must not be moved
  (`E0401` at the target identifier). Constants and mutable module globals are
  not borrowable (`E0405` at the `&` token); copy them into a local first.
* **Field paths.** `&x.f.g` and `&mut x.f.g` borrow a field in place. The path
  starts at a local variable, a reference variable, or a call that returns a
  reference, and goes through struct fields only. The whole root is borrowed:
  `&mut x.a` and `&mut x.b` conflict (`E0402`), and `x` cannot be assigned or
  moved while either lives. `&mut` through a shared reference is `E0404`, a
  moved field is `E0401`, and a field that is itself a reference, slice, or
  array, a value returned by a call, and a global are `E0405`. The reference
  inherits the root's origin.
* The result type is the interned reference type `&T` or `&mut T` for the
  target's declared type `T`. A borrow expression is well-typed as a call
  argument expecting the exact reference type or as the initializer of a
  reference local declaration; in other contexts the normal mismatch
  diagnostics apply (and the borrow is still checked).

### Borrow conflicts and lifetimes

Borrows are tracked statically in source/evaluation order with deterministic
temporary lifetimes:

* A borrow expression passed as a call argument is active while evaluating all
  arguments of that call (left-to-right) and during the call, and ends when the
  call expression completes, except that a call returning a reference retains
  its argument borrows until the end of the enclosing statement (above). A
  borrow expression in any other expression context is active until the end of
  its enclosing statement. A borrow used as the condition of `if`/`while` ends
  before the branch/body executes. A match scrutinee shared borrow (below)
  lasts for the arm checking/body of that match.
* A borrow expression used to initialize a reference local (or promoted into
  a local aggregate/slice/consumed mutable capability owned by that local)
  creates a **lexical borrow** of its target subject to **non-lexical
  lifetime (NLL) release**:
  * Before checking a block's statements, the checker scans subsequent
    statements in that block (respecting inner shadowing) to find the last
    statement index `j > d` that references each borrow-capable local declared
    at statement `d`. If the local is used inside a loop statement at index
    `j`, `last_use[d]` is that loop statement, so the borrow remains active
    for the entire loop and is released only after the loop completes.
  * Transitive initialization propagates bottom-up: if local `d` is referenced
    in the initializer of a later local `d2` whose type can hold references
    (reference, slice, named aggregate, or projection), `last_use[d]` extends
    to at least `last_use[d2]`, and pinning `d2` pins `d`. Assigning a
    reference-containing RHS to another binding pins borrows owned by
    reference-containing locals in the RHS.
  * After statement `i` finishes (and after temporary borrows are cleared),
    any lexical borrow owned by a local declared in the current block whose
    `release_after_stmt <= i` is released.
  * **Pinned (full-scope) borrows:** a borrow stays active until the end of
    its enclosing lexical block when:
    * the owning local has **no uses** after its declaration (`last_use[d] == d`),
      preserving lexical rejection of unused conflicting bindings;
    * the owning local is referenced inside a `defer` body;
    * the enclosing function contains any `goto` or label statement;
    * the borrow has no single owning local (such as scoped `spawn` borrows,
      `for`-initializer bindings, match scrutinee borrows, or promotion
      during assignment).
  * Nested blocks always release their remaining lexical borrows before the
    enclosing scope continues. All shared/mutable conflict rules below apply
    while a borrow is active: a shared reference local allows direct reads of
    its target but blocks assignment, move, and `&mut`; a mutable reference
    local blocks all direct reads, assignments, moves, and borrows of its
    target while active. Access through the reference local itself (`*r`,
    `r.x`, passing `r` as a reborrow) remains allowed. Multiple shared
    borrows of the same target may coexist; any mutable borrow requires no
    other active borrow of the target.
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
  conflicts with an active mutable borrow. When `r` has type `&mut T` (or
  `&mut [T]`) and the parameter type is `&T` (`&[T]`), the reborrow is shared:
  the callee gets a read-only view and `r` is only shared-borrowed for the
  call, so `g(r, r)` with two `&T` parameters is valid while mixing `&mut T`
  and `&T` views of the same `r` is `E0402`. Therefore `f(r, r)` where `r` is
  `&mut T` and `f` takes two `&mut T` parameters is `E0402` at the second
  argument. Passing a borrow expression `&mut x` twice in the same call
  (`f(&mut x, &mut x)`) is likewise `E0402` at the second `&`.
* A match borrows its local enum scrutinee **shared** for the duration of
  checking all arms, unless an arm binds a drop-managed payload, in which case
  it moves the scrutinee (§05.12). While borrowed: assignment to the scrutinee in any arm is
  `E0403`; a `&mut` borrow or conflicting mutable view is `E0402`; reading the
  scrutinee and matching it again after the match are allowed.
* Borrow conflict positions: `E0402` is reported at the offending `&` token
  for borrow expressions (or at the variable identifier for a direct read of a
  mutably borrowed variable / reborrow conflict / match scrutinee conflict);
  `E0403` is reported at the assignment target start.
* **Loops.** A reference stored in a variable that outlives a loop iteration,
  or a backward `goto`, is `E0408` when its target is borrowed inside that
  iteration: the borrow would have to stay active while the next iteration
  runs the statements before it. Copying a reference whose origin is external
  or whose borrow was made before the loop is allowed.
* A variable assigned an external reference on only some paths keeps the
  shortest lifetime of all values it may hold (`E0408` when it escapes).
* Because reference locals are lexically scoped, mutable reference values are
  not copyable into locals, returned references must originate from reference
  parameters (or external reference-containing parameters), stored references
  are promoted to lexical borrows or consumed capabilities, and every borrow
  target is a local variable whose mutation/move is blocked while borrowed, no
  dangling or use-after-free reference can arise in a well-typed program.
  Reference fields, payloads, reference arrays, and generic reference storage
  follow these same conservative lexical rules; unsupported escape forms are
  rejected `E0408`.

## §07.3 Ownership control flow and loop rules

Move state is checked in static source order per function with deterministic
conservative merge rules:

* **Blocks:** a block introduces new bindings (unmoved) and, on exit, discards
  its bindings, including any lexical borrows created by reference locals
  declared in the block; moves of outer bindings performed inside the block
  persist after the block.
* **`if`:** the condition is checked once (its moves persist); each branch
  starts from the move state after the condition, and after the `if` a
  pre-existing variable is moved if it was moved in either branch (or the
  absent else branch preserves the pre-state). New bindings declared inside a
  branch are out of scope after it.
* **`match`:** each arm starts from the move state at match entry plus any
  moves made by the guards of earlier arms (the scrutinee is moved only when
  an arm binds a drop-managed payload, §05.12); after the match, a
  pre-existing variable is moved if it was moved in any arm or guard. Pattern
  bindings are fresh locals in that arm's scope and cannot be moved by the
  arm's guard (`E0401`).
* **`while` / `for` / `loop` / `do ... while`:** a non-Copy variable declared
  before the loop (including parameters and locals visible at the loop
  condition; for `for`, also the initializer-declared variables' outer
  bindings) MUST NOT be moved in a loop condition, body, or `for` step; the
  move attempt reports `E0401` at the moving variable expression with detail
  that it cannot move an outer value inside a loop. Variables declared inside
  the loop body (including match bindings in the body, and `for` initializer
  variables) are fresh each iteration/entry and may be moved. After the loop,
  the move state of outer variables is conservatively reset to the state
  before the loop (so assignments inside a loop that may execute zero times,
  or may repeat, do not make a previously moved outer variable unmoved after
  the loop; moves are forbidden inside loops so no outer value becomes moved
  either).
* Temporary borrows never cross statement boundaries except the shared
  scrutinee borrow of a match (removed when the match statement finishes).

These rules are sound (no use-after-move at runtime) and deterministic; they
are intentionally conservative for loops and branches.

## §07.4 Cost model (M2)

Semantic costs (verified bytecode VM and the native C backend implement these
semantics; `aegir build` emits plain C11, links `librt`, and relies on the
system C compiler for inlining/optimization; checked arithmetic helpers are
inline and only trap on defined conditions):

| Operation | M2 model |
|---|---|
| Copy scalar read/write/assign/pass (`bool`, integers, `f32`/`f64`) | O(1) value copy; no allocation |
| `str` copy/pass/print | O(1) descriptor copy; `print_str` O(byte length) |
| struct/enum construction (`struct_new`/`enum_new`) | O(number of fields/payload entries); non-recursive value stored inline as one aggregate record; no per-field heap box |
| recursive aggregate construction (inhabited cycle, §07.8) | one pointer-sized owned box allocated for the aggregate body plus O(number of fields) initialization; `Option[T]`/enums remain inline tagged values unless `T`/payloads are recursive; box storage is reclaimed by the VM arena at VM exit, by the Python reference interpreter's GC, and by process exit for native tracked allocations |
| moving a struct/enum (assign/init/arg/return/discard) | O(1) ownership transfer (pointer-sized box copy for recursive aggregates); no deep copy, no clone, no hidden reference-count op |
| field access `base.field` | O(1) field lookup after optional O(1) auto-deref |
| enum tag test / payload extraction (match) | O(1) tag compare; O(1) per bound payload Copy value |
| borrow creation `&x` / `&mut x` | O(1), no allocation; reference is a pointer-sized view |
| reference field/payload/element read or store | O(1) pointer-sized value copy; no allocation |
| dereference `*r` / field mutation through ref | O(1) |
| cast `as` | O(1) bit extend/truncate or IEEE numeric conversion; no trap |
| module global read/write/compound (`global_*`) | O(1) sequentially consistent atomic load/store; no allocation, lock, or hidden copy |
| function call | O(1) frame setup plus O(locals) zero-init; max 1024 active frames (`R0003`) |
| named function value / capture-free lambda | O(1) two-word `{invoke, env}` value with null env; no allocation |
| closure creation with captures | O(number of captured Copy values) value copies + one tracked environment allocation; capture-free closure and named function values allocate nothing |
| indirect call through function value | O(1) target dispatch plus ordinary call frame setup/arguments; no allocation or vtable |
| exception throw/propagation | O(depth) frame snapshot copy (max 32 retained frames) at throw time; no allocation; caught exceptions discard the snapshot |
| loop/branch move checks | compile-time O(1) per variable use; no runtime move checks in release semantics |
| memory reclamation | no tracing GC, no RC; the VM uses a per-run arena for aggregate values reclaimed on VM exit (unobservable, deterministic); native uses value layout/stack frames per §12.4; concurrency handles stay reachable until process exit |

There are no hidden allocations or copies on move/borrow/field access; the
only aggregate storage creation is constructing a new struct/enum value (or
an aggregate temporary), which is proportional to the number of fields and is
not repeated by moves. `spawn` allocates a small argument record (explicit
operation, freed by the thread trampoline); `async` task handles allocate their
runtime object; a closure allocates one small environment record only when it
captures at least one value; creating a `chan`/`mutex`/`atomic` allocates its
runtime object. Static function values, capture-free lambdas, and indirect
calls perform no allocation.

## §07.5 Deferred memory features

Superseded for fixed arrays in M4: fixed arrays of Copy scalars/`str` and
fixed arrays of references (`&T[N]`/`&mut T[N]`, move-only), string/buffer/
allocation primitives are accepted (§07.8, §03.1, §04.6, §14). Reference
locals and non-escaping reference returns from reference parameters are
accepted (§07.2), and reference storage in struct fields, enum payloads,
fixed reference arrays, and generic aggregates is accepted with the lexical
scope/origin rules of §07.2. Binding a call result returning a reference to
a reference local, returning a call result reference, copying a mutable
reference into a local, and assigning through a returned reference remain
rejected (`E0408` / `E0402` / lvalue grammar). Still not accepted in this
model: reference-counted containers, RC/Arc, language-level allocators,
explicit heap allocation, interior mutability, generic payload handles,
garbage collection (fixed arrays, slices,
dynamic-array literals, and unchecked-gated raw pointers are accepted, §03.22,
§07.12) (destructors/`drop`, `defer`, and annotated `unchecked` blocks are
now accepted: §05.17, §07.9–§07.11) (never in the default model; an opt-in
library type would be named `Gc[T]` in a later milestone). Mutable module
thread-local globals (§06.14) hold independent unsynchronized scalar cells per
OS thread; ordinary shared mutable globals follow the explicit synchronized cell model of §06.14: atomic scalar
atoms, runtime initializers in deterministic dependency order before `main`,
non-scalar values guarded by an internal copy lock, single-thread-only
borrows/reference aliases, and drop cleanup in reverse initialization order.
M2 adds Copy/Send/Share
concurrency handles, value-only `extern "C"` declarations, and the
`unchecked`-gated pointer/slice/string/callback/ownership C FFI contract (§10,
§11). See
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
  `R0013`. Interpolated string literals (`$"..."`, §04.22) follow the same
  bound and retention: literal-only interpolation allocates nothing, each
  non-`str` placeholder converts into one exact-length fresh buffer, and each
  left-to-right append allocates one fresh combined buffer; exceeding 65,535
  bytes or allocation failure traps `R0013`.
* **Slot buffers.** `buf_new`/`buf_reserve`/`buf_free` and the `slot_*` builtins
  expose a Copy handle to runtime-owned slot storage. A slot is untyped memory
  with the stride `sizeof(T)` of the type it is accessed with, so safe code
  cannot use it: every operation except `buf_new` needs `unchecked` (§03.17).
  Inside, bounds stay checked (`R0010`), allocation failure traps `R0013`, and
  the author of the block is responsible for the rest:
  * a buffer is used with one element type from `buf_reserve` to `buf_free`;
  * a slot is read only after it was written, and a value that was moved out
    with `slot_load` is not read, borrowed, or destroyed through that slot
    again;
  * a slot that holds a value with a destructor is emptied before it is
    overwritten, and `buf_free[T](b, lo, hi)` destroys what is left;
  * a slot reference is not used after its buffer grew or was freed. The
    checker treats it as external, so a function that hands one out must tie it
    to the owner: a parameter `&Vec[T]` makes the caller's borrow of the vector
    last as long as the returned `&T`;
  * a handle is not used after `buf_free[T](b)`.

  The buffer is not a reference-counted object: `buf_free(b)` releases the
  storage and keeps the handle valid and empty, so Copy aliases observe
  `cap == 0` and may reserve again. A type that owns a buffer keeps the handle
  in an unmarked field of a sealed struct (§03.9) and releases it in its
  `drop`; that is what makes its operations safe to call. `Vec`, `Map`, `Set`,
  and `Arena` are written this way (§18.3).
* FFI ownership/allocator transfer is explicit and additive: generated C
  headers expose `ag_alloc(uint64_t)` (zeroed, `NULL` on overflow/OOM) and
  `ag_free(void *)` (idempotent `NULL`), backed by `rt_ffi_alloc`/
  `rt_ffi_free`; `ag_str_from_cstr`/`ag_str_from_cstr_copy`/`ag_str_to_cstr`
  provide C-string marshalling with clear NUL/lifetime rules (`str` itself is
  length-delimited arbitrary bytes). Borrowed views (`str`, references,
  slices, raw pointers, function pointers) never transfer ownership; C
  allocations passed to Aegir follow the caller's explicit free contract
  (§11.3).
* `spawn` allocates a thread handle and argument record; runtime handles
  (`chan`, `mutex`, `atomic`, `buf`) and thread records are process-lifetime or
  explicitly freed (`buf_free`, a collection's `drop`, channel close) as documented in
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
* **Recursive aggregates:** a direct or indirect by-value cycle among
  concrete struct/enum definitions (including generic instantiations) is
  accepted when the strongly connected component is inhabited — that is, it
  has a finite construction path through an enum variant with no recursive
  payload (for example `Option[T]::None` or a nullary `Nil` variant). Accepted
  recursive aggregate types use **boxed indirection**: every value of a
  recursive aggregate type is one pointer-sized owned box (LP64 8-byte pointer,
  align 8) to its aggregate body; a field or payload of a recursive aggregate
  type is also pointer-sized, so the body layout is finite (`i32` + pointer =
  16 bytes, enum tag + pointer union = 16 bytes, etc.). Boxes are allocated at
  construction, move in O(1) with normal move rules, and are not shared;
  reference semantics are unchanged (no hidden clone or RC).
* A cycle with no finite construction base (struct-only cycles such as
  `struct A { B b; } struct B { A a; }`, enums whose every variant recursively
  contains the enum, generic instantiations thereof) has infinite
  size/construction depth and is rejected with `E0328` at the field/payload
  type token that closes the cycle. Generic instantiation depth beyond 32
  remains `E0343`.
* A recursive aggregate cannot be drop-managed: declaring `drop` on a type of
  the cycle, or storing a drop-managed value anywhere in it, is `E0349` at the
  field or payload type that closes the cycle. Destruction therefore has a
  depth fixed at compile time.
* Recursive aggregates obey the same conservative field-move rule as nested
  non-Copy fields: reading a recursive aggregate field in a consuming context
  moves the field and marks the root binding moved (`E0401`); Copy scalar
  leaves remain non-moving. `Send` derivation remains recursive over fields/
  payloads with cycle coinduction, so recursive aggregates without `buf`/
  `Thread`/reference leaves are `Send` (§03.13, §10.1).
* Fixed arrays of Copy scalars are Copy values and may live in locals,
  parameters, returns, and aggregate fields; copying an array copies its
  elements. Fixed arrays of references (`&T[N]`/`&mut T[N]`) are move-only
  aggregate values; indexing yields a reference value and the array element
  type participates in the stored-reference origin/borrow rules of §07.2.
  Arrays of user aggregates, `Thread`, and nested arrays remain rejected
  (`E0343`).

## §07.9 Destructors (`drop`) and deterministic RAII

* **Declaration.** A top-level `drop Type { ... }` declares the destructor for
  a user struct `Type` (`drop_decl`; §07.9). `drop[T] Type[T] { ... }` declares
  it for every instance of a generic struct: the header names each type
  parameter of the struct once, in order, with no bounds (`E0349` otherwise),
  and specialised destructors do not exist. At most one `drop` declaration per
  type exists; duplicates, non-struct targets, and a non-generic `drop` naming
  a generic struct are `E0349` at the target type token. The body is typechecked as a
  `void` function with one implicit value parameter `self: Type`; fields are
  read as `self.field`, staying within the function is allowed, and moving
  `self` (passing it by value or returning it) is `E0349`. Destructor bodies
  may call ordinary functions, builtins, and contract clauses, and cannot be
  called explicitly from source. A body may replace a field (`self.f = v`
  destroys the old field value first), but replacing `self` as a whole is
  `E0349` when the struct's fields own destructors.
* **Drop-managed types.** A struct with a `drop` declaration is drop-managed,
  and so is every struct or enum that stores a drop-managed value in a field or
  payload, directly or transitively, including generic instantiations such as
  `Option[Res]`. Drop-managed values may be locals, parameters, return values,
  fields, and payloads; they remain rejected as `chan`/`mutex` payloads
  (`E0349`) and array elements (`E0343`). A drop-managed type cannot contain
  references directly or transitively (`E0349`), so a destructor cannot observe
  a referent destroyed earlier in reverse declaration order, and cannot be
  recursive (`E0349`, §07.8). Moving a field out of a drop-managed value is
  likewise rejected (`E0349`).
* **Destruction points (source-level semantics).** Destruction is
  deterministic and happens exactly once for every still-live owned value:
  * on normal scope exit (block end, `unchecked` block end, function return,
    loop iteration end) in reverse registration/declaration order, innermost
    scope first, interleaved with `defer` bodies in that same reverse order
    (§05.17);
  * parameters are destroyed after the body's top-level locals, in reverse
    parameter order (the destructor's own `self` is exempt to avoid recursion);
  * on `return`, on `break`/`continue` leaving scopes, on `?` early return,
    and on `throw` exception unwinding to a `catch` or function boundary, all
    active deferred bodies and destructors run after `ensures` checks (for
    normal `return`/`?` returns only; exceptional `throw` exit does NOT run
    `ensures`) and in reverse registration order, innermost scope first; a
    trapping `ensures`, normal body trap, or trap inside a deferred body
    aborts and therefore skips remaining deferred bodies and destructors; an
    uncaught `throw` runs all remaining scoped cleanup before trapping
    `R0014` (§05.18). Destructor bodies and `defer` bodies cannot throw or
    call `may_throw` functions (`E0360`/`E0357`);
  * reassigning a destination binding with `=` destroys its previously live
    value before storing the new value (self-assignment `x = x` moves first,
    so the old value is not destroyed twice and the binding stays live);
  * moving a value out of a binding clears its liveness: a moved binding is
    not destroyed at scope exit;
  * temporary values of a drop-managed type produced by a discarded
    expression statement are destroyed at the end of that statement;
  * a move into a parameter transfers ownership; the callee destroys the
    parameter, never the caller;
  * assigning a drop-managed field (`x.f = v`, through a local, a `&mut`
    reference, or a global) evaluates `v`, destroys the old field value, then
    stores the new one;
  * a `match` that owns its scrutinee (§05.12) destroys the payloads its arm
    bound, last binding first, at the end of the arm, or the whole scrutinee
    if the arm bound none of them.
* **Order within a value.** A struct's own `drop` body runs first, then its
  drop-managed fields are destroyed in reverse declaration order, on every exit
  from the body. An enum destroys the drop-managed payloads of its active
  variant in reverse order.
* **Implementation/cost model.** Lowering allocates one hidden `bool` drop
  flag local per drop-managed local/parameter (zero-initialized stack slot)
  and emits guarded destructor calls at the destruction points above using
  ordinary `CALL`/conditional-branch bytecode (no new opcode or bytecode
  format change). Each destruction is O(1) plus the destructor body; no
  allocation, boxing, reference counting, or tracing GC is introduced.
* **Field and payload destruction.** A struct's destructor destroys its own
  drop-managed fields. For a struct without a `drop` declaration, and for an
  enum, that owns drop-managed values, the compiler appends one hidden function
  that destroys them; programs without `drop` declarations contain none.
  Handle fields without a destructor (`buf`, `mutex`, ...) are still released
  explicitly in a destructor body (`buf_free`, `mutex_unlock`, etc.); values
  stored in slots are destroyed there with `buf_free[T](b, lo, hi)`. `stdlib/sync`'s `MutexGuard` demonstrates RAII for a Copy
  mutex handle.

## §07.10 Move-out of aggregate fields

Reading a non-Copy struct field in a value-consuming context (`T x = p.f;`,
argument, return, assignment RHS, or discarded expression) moves only that
field out of the aggregate (**field-level partial move**). Each local struct
binding tracks a per-field move bitmask (`1u << field_index` for up to 16
fields, plus a whole-binding bit `1u << 16`):

* Moving field `f` sets bit `1u << f`. Sibling fields whose bits remain `0`
  may still be read, moved, or reassigned.
* Reading or moving a field whose bit is set, or accessing any field of a
  whole-moved struct, reports `E0401`.
* Using the struct binding as a whole (value move, borrow `&p`/`&mut p`,
  `match`, or deref lvalue) while **any** field bit or the whole-binding bit
  is set reports `E0401`.
* Assigning to a moved field (`p.f = val;`) is allowed as long as `p` is not
  whole-moved and clears bit `1u << f`; once all moved field bits are cleared,
  the whole binding is unmoved again. Assigning to the whole binding
  (`p = val;`) clears the entire bitmask.
* Control-flow merges (`if`, `match`, `select`, `try`/`catch`) combine move
  bitmasks with bitwise OR so a field moved on any path is treated as moved
  after the merge. Moving a field out of an outer binding inside a loop or
  across a backward `goto` remains `E0401` (§07.3); moving while the root is
  borrowed remains `E0402`.

Moving a field out of a reference (`&T`/`&mut T`) is `E0407`; moving a field
out of a drop-managed struct is `E0349`; nested/indirect field roots other
than a local variable identifier are `E0407`. Copy-scalar fields (`bool`,
integers, `f32`/`f64`, `str`, handles, arrays of Copy scalars) never move the
aggregate.
The reference interpreter applies the same compile-time checks in lockstep.

## §07.11 Unchecked boundary, waivers, and audit

* `unchecked "annotation" { ... }` is the only explicit unsafe-boundary token
  (`unchecked_stmt`, §05.14). It is lexically scoped, requires a non-empty
  printable annotation (`E0350`), and does not silently disable checks: all
  bounds/overflow/contract/trap checks remain active. It marks a site for
  audit and documents why the code is justified.
* An annotation starting with `waiver:` names an approved waiver id in
  `spec/unchecked-waivers.toml` (`id`, `path`, `reason`, optional `owner`;
  schema 1). Inline `proof:`/`invariant:` annotations are self-contained
  proofs/invariants; `aegir audit` reports every site with its location,
  annotation, classification (`annotation` vs `waiver` vs `missing-waiver`),
  and validity.
* `aegir audit [paths...] [--json] [--waivers <path>]` scans `.agr` files or
  directories deterministically, reports all `unchecked` sites, and exits 1
  when any site has an empty/invalid annotation or a `waiver:` id missing
  from the registry or whose registered path does not match the file
  (`§17.9`). The repository registry is checked in gate/CI tests and records
  `stdlib-vec-free-001` for the early release in `stdlib/collections/vec.agr`;
  every other slot access in `stdlib/collections/{vec,key,map,arena}.agr`
  carries an inline `invariant:` annotation. `collections::set` has none: it is
  written in safe code over `collections::key`.
* Raw slot operations (`buf_reserve`, `buf_free`, `slot_load`, `slot_store`,
  `slot_get_opt`, `slot_try_push`) require a lexically enclosing `unchecked`
  block (`E0368` outside).
* New/special code must not bypass this boundary with a second mechanism:
  raw pointer creation, dereference, stores, and arithmetic require a
  lexically enclosing `unchecked` block (`E0368` outside) with an annotation
  or approved waiver (§03.22, §07.12). FFI calls with pointer, reference,
  slice, `str`, or callback types, callback invocation, and taking a function
  pointer also require a lexically enclosing `unchecked` block (`E0368`
  outside); value-only scalar/flat-struct extern calls remain safe (§11.3).
  The generated-header allocator/C-string helpers (`ag_alloc`/`ag_free`,
  `ag_str_from_cstr`/`ag_str_from_cstr_copy`/`ag_str_to_cstr`) and the
  additive runtime symbols they wrap are the only ownership/allocator
  transfer helpers; no hidden ownership or GC exists.


## §07.12 Slices, raw pointers, and dynamic-array storage

* **Array and slice storage.** Fixed arrays `T[N]` are inline Copy values.
  Slices `&[T]`/`&mut [T]` are non-owning 16-byte fat-pointer views
  `{ptr, len}` referencing either a live local fixed array (borrow origin) or
  runtime-owned slice-literal storage. Slice views do not own or free backing
  storage and have no hidden clones.
* **Slice literal ownership.** Each evaluation of a slice-context literal
  `[e0, ...]` allocates one fresh contiguous backing buffer (`len * sizeof(T)`
  bytes, `len <= 65,536`) from the runtime's tracked process-lifetime storage
  pool (the same tracked allocation class as `str_concat`/`str_slice` buffers,
  freed deterministically at VM/process exit; there is no source-level free
  for slice literals). Allocation size overflow or allocation failure traps
  `R0013`; no partial buffer is observable after a trap. Empty literals
  allocate nothing and yield `{null, 0}`. Storage is never reused while a
  slice view can alias it, so safe slice reads/writes cannot dangle or
  use-after-free; all indexing and range operations bounds-check against the
  view length (`R0010`).
* **Slice borrow semantics.** Slice borrows from local fixed arrays use the
  §07.2 borrow machinery: `&arr` is a shared borrow (allows direct array reads,
  blocks writes/moves/`&mut arr`), `&mut arr` is a unique mutable borrow
  (blocks all direct access to `arr` except through the slice view). A slice
  local bound to `&arr`/`&mut arr` or to a slice-local range holds that borrow
  lexically until the end of its enclosing block; a temporary borrow lasts
  until the end of its statement/call (or enclosing statement for a
  slice-returning call). Shared slice copies are allowed; mutable slice copies
  into a local are `E0402`; conflicting borrows are `E0402`/`E0403`/`E0404`;
  escaping local-array/slice borrows are `E0408`. Mutable slice ranges
  (`s[lo..hi]`) reborrow the slice binding like a reference reborrow.
* **Raw pointer creation and provenance.** `*T`/`*mut T` are nullable Copy
  machine pointers (8 bytes, 8-byte aligned) with no ownership or destructor.
  A pointer cast from a reference/slice captures the target address; the
  source borrow expression itself is subject to §07.2 borrow tracking for its
  statement, while the resulting raw pointer carries no tracked lifetime.
  Therefore the caller's `unchecked` invariant MUST prove that any raw pointer
  used by a dereference/store/arithmetic remains non-null, naturally aligned
  for `T`, and within a live backing object (or one-past-the-end for
  arithmetic) for the entire use.
* **Null/alignment/bounds behavior and UB boundary.**
  * Null pointers arise only from `0 as *T`/`*mut T` or casting an empty
    slice. Dereferencing a null pointer or performing pointer arithmetic on it
    deterministically traps `R0014` in VM, reference, and native backends.
  * Typed pointer construction and element-stride arithmetic always preserve
    `alignof(T)`; misaligned pointers are not constructible by well-typed
    operations.
  * Slices retain length and bounds checks inside `unchecked`; out-of-range
    slice index/range traps `R0010` and allocation failure traps `R0013`.
  * A non-null raw pointer that is dangling (its backing local/allocation
    ended), out-of-bounds, or outside its provenance object and is then
    dereferenced or offset is **undefined behavior inside the `unchecked`
    boundary**; no trap is guaranteed for such accesses. Programs must keep
    raw pointer uses inside checked/proof-backed bounds; ASan/UBSan runs catch
    memory errors in native execution.
* **Raw allocation and lock-free ownership.** `raw_alloc(bytes)` (inside
  `unchecked`) returns zeroed, 8-byte-aligned raw memory tracked by the
  runtime and freed either explicitly with `raw_free(ptr)` or at process exit;
  `raw_free` traps `R0000` on a non-null pointer not owned by raw allocation,
  and size/overflow/OOM traps `R0013`. Raw allocation is the ownership
  primitive used by `stdlib/collections/lockfree` nodes; nodes are never
  freed/reused while the collection is live (avoiding ABA), and destruction is
  quiescent after all using threads join. `ptr_atomic_load`/`store`/`cas`/
  `add` perform sequentially consistent word operations on `*mut i64`
  locations (null traps `R0014`); `ptr_addr`/`ptr_from_addr` round-trip
  addresses as `u64`. All raw allocation/address/atomic builtins require a
  lexical `unchecked` block (`E0368` outside) and are reported by `aegir audit`.
* **Cost model.** Slice indexing/range/len and `slice_len` are O(1) checked
  operations (one bounds compare, no allocation/copy); borrowing `&arr` is O(1)
  (no copy of elements); a slice literal is O(count) element stores plus one
  tracked allocation of `count * sizeof(T)` bytes; mutable/immutable slice
  assignment copies one element; raw pointer cast/arithmetic/dereference/store
  is O(1) plus explicit null/offset checks (no allocation, borrow-count, or
  hidden copy); all pointer operations remain confined to audited `unchecked`
  blocks (`aegir audit` reports every site; the checked-in stdlib has the slot
  accesses of its collections and the `collections::lockfree`
  raw-node sites, all with inline invariant annotations/waivers).
* **Heap-allocated `str` ownership.** String literals and slices of static
  literals carry no heap header (bit 31 of `len` is `0`) and are never freed.
  Heap-allocated strings produced by `str_concat`, interpolation, `str_slice`
  on owned strings, `fs_read_file`, and FFI C-string copies prepend a 16-byte
  `RtStrHeader` carrying an atomic reference count and set bit 31
  (`RT_STR_OWNED_BIT`) of `len`; consumers mask `len & RT_STR_LEN_MASK`.
  Copies of `str` (and `Copy` composites containing `str`) retain atomically
  (`memory_order_relaxed`); scope exits, overwrites, discards, container frees,
  and cleared exceptions release atomically (`memory_order_acq_rel` with an
  acquire fence before `rt_free`). Read-only string builtins borrow literal and
  local `str` arguments without retaining or releasing.
