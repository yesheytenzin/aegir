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
  `rt_alloc_checked`, while the VM stores aggregates as `Agg*` records
  (per-VM arena, or process-global shared nodes when crossing a thread
  boundary) and the reference interpreter uses Python objects. Uninhabited
  cycles (pure struct cycles or all-recursive enums) are rejected `E0328`
  before layout/lowering; generic instantiation depth > 32 is `E0343`.
  Moving a recursive aggregate is a pointer copy/ownership transfer.

## Destructors (`drop`) and moves (production safety)

* `drop Type { ... }` declares one deterministic destructor per struct, and
  `drop[T] Type[T] { ... }` one per generic struct (instantiated with the
  type). Structs and enums that store a drop-managed value are drop-managed
  too. Recursive drop-managed types are `E0349`, so destruction depth is fixed
  at compile time.
* A struct's destructor destroys its own droppable fields through a cleanup
  entry that reads the live `self`, so a field replaced in the body is not
  destroyed twice. Structs without `drop` and enums that own droppable values
  get a hidden `__ag_drop` function, appended by sema
  (`sema_append_drop_glue`) and lowered by `lower_drop_glue`; programs without
  `drop` get none.
* A `match` whose arms bind droppable payloads owns its scrutinee: it has its
  own drop flag, cleared when an arm takes the payloads.
* Lowering allocates a hidden `bool` flag local per drop-managed local/param;
  moves clear it, reassignment drops the old live value first, and scope
  exit/return/`break`/`continue`/`?` emit guarded `CALL` to the destructor in
  reverse declaration order (innermost scope first, parameters after body
  locals). No new opcode or bytecode format is introduced; cost is O(1) plus
  the destructor body and no allocation.
* Non-Copy field move-out marks the root local moved conservatively (`E0401`
  on reuse); moving out of a drop-managed type is `E0349`. Copy-scalar fields never
  move the aggregate.
* `unchecked "annotation" { ... }` is lexical and annotation-gated; it does
  not disable runtime checks. `aegir audit` reports every site and validates
  `waiver: <id>` entries in `spec/unchecked-waivers.toml`.

## Concurrency handles and shared memory (M6 extension)

* **Generic payload handles.** `chan[T]`, `mutex[T]`, and `atomic[T]` remain
  8-byte Copy Send/Share handles whose runtime object is allocated once and
  kept live until process exit (shared by aliases). The payload type is stored
  in the interning type table as `(kind, payload TypeId)`; `chan[i64]`/
  `atomic[i64]` canonicalize to the pre-existing handle TypeIds, while other
  payload instances carry the payload TypeId in the type table's existing
  `base` field and serialize into package/interface keys as kind+payload.
  Non-`i64` payloads store opaque bytes equal to the compile-time payload
  layout size (the VM stores tagged values in its own slots; native C uses C
  value copies; the reference interpreter stores Python values with copy
  semantics): bounded channels use one element-sized ring (`capacity *
  elem_size` bytes), unbounded channels allocate linked element nodes, and
  `mutex[T]` stores one width-sized payload word/bytes guarded by the mutex.
* **Bounds and copy/move/drop.** `chan[T]`/`mutex[T]` require Send `T` and
  reject `Thread`, references, `void`, and drop-managed payload types
  (`E0332`/`E0349`); `atomic[T]` accepts only `bool`/`i32`/`i64`/`u32`/`u64`
  (`E0343`). Copy payloads copy on send/init/swap/get; non-Copy Send payloads
  move in/out with ordinary move-state checking (`E0401`); no payload
  destructor runs because drop payload types are rejected. Buffered/overwritten
  payload values are abandoned inside the process-lifetime runtime object.
  `mutex_get` requires a Copy payload; `mutex_swap` exchanges by value under
  the mutex (or under an already held `mutex_lock`).
* **Atomic memory orderings.** `*_ord` builtins pack the validated ordering
  code (0 relaxed, 1 acquire, 2 release, 3 acq_rel, 4 seq_cst) beside the
  handle TypeId in the bytecode builtin immediate. Native/VM runtime maps
  codes to C11 `__atomic_*`/`__atomic_thread_fence` operations on the payload
  width (1 byte for bool, 4 for i32/u32, 8 for i64/u64); unsuffixed atomics are
  seq_cst. The Python reference interpreter performs atomic operations with
  seq_cst-strength visibility as a stronger oracle.
* **Select/scope/task runtime state.** Select uses a process-global atomic
  fairness cursor and a global mutex/condition/generation for blocked select
  wakeups; each thread holds a TLS select descriptor stack. Scoped spawns
  record per-thread TLS scope frames (max 64) and join in spawn order on scope
  exit/early control transfer. Async tasks use a process-global FIFO queue
  served by 1..64 worker pthreads (default 1, opt-in), with per-task mutex/
  condition/completion/cancel flags; each task sleeps via bounded timed waits
  polling cancellation. Runtime objects/tasks remain live until process exit.
* **VM cross-thread aggregates.** Values moved/copied into a spawned or
  async worker are deep-cloned into process-global shared VM `Agg` nodes
  (`shared` flag linked on a process-global list freed at `atexit`) instead
  of the parent VM arena, so worker VMs can tear down without dangling
  pointers; Copy arrays are cloned member-wise and non-Copy structs/enums are
  moved as shared nodes. `mutex_swap`/`mutex_get` likewise transfer shared
  clones across threads.
* **Unchecked wait/wake.** `atomic_wait`/`atomic_wake_one`/`atomic_wake_all`
  are compiled only inside `unchecked` blocks (`E0350` otherwise) and use a
  per-atomic mutex/condition plus wake generation and monotonic-clock timed
  waits; stores/adds/CAS never implicitly wake waiters (callers publish then
  wake), and waiters recheck expected value/generation after each return.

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
