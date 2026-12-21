# Internals: memory, heap, and layout (M5 + production safety)

Normative rules are in `spec/07-memory.md` (§07) and `spec/03-types.md`
(§03.15–§03.17). There is no tracing GC or RC; value semantics, explicit moves,
deterministic `drop` destructors (production safety), and explicit runtime
primitives define the cost model.

## Value layout

* Built-in scalars are LP64-sized (`bool` 1 byte, `i32`/`u32` 4, `i64`/`u64` 8);
  `str` is a `(ptr,len)` descriptor with immutable bytes (length ≤ 65,535);
  handles (`chan`/`mutex`/`atomic`/`buf`) are pointer-sized Copy handles;
  `Thread` is a move-only pointer-sized handle.
* Fixed arrays `T[N]` are inline `N` elements; structs lay out fields in
  declaration order with alignment; enums are tag + max-size payload storage.
  Generated C asserts layout sizes/alignments (`layout.c` is the single source
  of truth) and host unit tests verify them.
* Nested non-recursive aggregates are stored inline; moves are O(1)
  ownership transfers (no deep copies). Recursive aggregates (inhabited SCCs
  with a terminating enum base case such as `Option[T]::None`/`Nil`) use
  pointer-sized owned boxes: `layout.c` reports 8/8 for recursive aggregate
  values and finite body layouts (fields of recursive aggregate type are
  8-byte pointers); native `struct_new`/`enum_new` allocate one boxed body via
  `rt_alloc_checked`, while the VM already stores aggregates as arena `Agg*`
  records and the reference interpreter uses Python objects. Uninhabited
  cycles (pure struct cycles or all-recursive enums) are rejected `E0328`
  before layout/lowering; generic instantiation depth > 32 is `E0343`.
  Moving a recursive aggregate is a pointer copy/ownership transfer.

## Destructors (`drop`) and moves (production safety)

* `drop Type { ... }` declares one deterministic destructor per non-generic
  struct. Drop-managed values live in locals, parameters, and returns, not in
  aggregate fields/payloads (`E0349`), so no recursive drop glue is generated.
* Lowering allocates a hidden `bool` flag local per drop-managed local/param;
  moves clear it, reassignment drops the old live value first, and scope
  exit/return/`break`/`continue`/`?` emit guarded `CALL` to the destructor in
  reverse declaration order (innermost scope first, parameters after body
  locals). No new opcode or bytecode format is introduced; cost is O(1) plus
  the destructor body and no allocation.
* Non-Copy field move-out marks the root local moved conservatively (`E0401`
  on reuse); moving out of a Drop type is `E0349`. Copy-scalar fields never
  move the aggregate.
* `unchecked "annotation" { ... }` is lexical and annotation-gated; it does
  not disable runtime checks. `lang audit` reports every site and validates
  `waiver: <id>` entries in `spec/unchecked-waivers.toml`.

## Runtime heap (`librt`, VM, reference)

* `str_concat` allocates immutable string bytes tracked for the process/VM
  arena lifetime; result length > 65,535 or allocation failure traps `R0013`.
  `str_slice` returns a bounds-checked view (no allocation).
* `buf_new`/`buf_reserve`/`buf_free` expose process-owned slot storage used by
  `Vec`/`Map`/`Set`; capacity reserves 16 bytes per slot while scalar slot
  accesses use the scalar width as stride (`8` bytes for `i64`, etc.) and
  `str` uses a 16-byte descriptor. Negative capacities and out-of-range slot
  indices trap `R0010`, overflow/OOM traps `R0013`. `buf_free` is idempotent;
  the stdlib treats buffers as single-owner values and requires `*_free`.
* Runtime allocation wrappers (`rt_alloc_checked`, `rt_calloc`,
  `rt_track_alloc`) check size overflow; the runtime tracks allocations for
  host unit tests and VM cleanup. No hidden allocation occurs on variable
  copy/move/field/indexing of scalars.
* Arena/sandboxing boundary: generated native binaries link only `librt`
  (`src/runtime/rt.c`) plus libc/pthread; the VM uses Val/Calloc structures
  for array/value slots and frees buffers on exit.

## Untrusted input safety

All bounds/length arithmetic in the compiler and runtime uses overflow-safe
helpers (`util_add_overflow`/`util_mul_overflow`, checked casts); ASan/UBSan
and the security suite exercise limit files, deep nesting, array/string traps,
manifest limits, and invalid bytecode.
