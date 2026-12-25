# Aegir M2 — Concurrency Model

This section is normative for M2. Aegir uses **1:1 OS threads** with explicit
message passing and locks; there is no hidden scheduler, async runtime, or
implicit synchronization in safe code.

## §10.1 Threads, spawn, and ownership

* `spawn name(args...)` is an expression of type `Thread` (`spawn_expr`,
  grammar `spawn_expr`). `name` MUST resolve to a top-level, body-defined
  Aegir function (not a builtin, not an `extern` declaration) whose return type
  is `void`; otherwise `E0331` at the callee name (unknown callee is `E0318`).
  The argument list is checked and evaluated left-to-right exactly like a call
  (`E0305` arity, `E0306` argument type). The spawned function runs on a new OS
  thread as its own activation 1 with the call-depth budget of §04.3; the
  spawn expression returns a `Thread` handle in the caller immediately.
* `Thread` is a **move-only** predeclared type (not a keyword; user types may
  not be named `Thread`, `E0302`). It is moved by initialization, assignment,
  argument passing, and return, and is never Copy. Using a moved `Thread` is
  `E0401`.
* `join(Thread t)` and `detach(Thread t)` consume (move) the handle and return
  `void`. Joining blocks until the thread completes; detaching leaves the
  thread to run independently. Calling `join`/`detach` twice on the same
  handle, or using a handle after a move, is a compile-time `E0401` because the
  first call consumes the move-only value. A `Thread` expression statement is
  rejected with `E0331` (bind the result and join/detach it, or nest it inside
  `join`/`detach`).
* There are no closures: a spawned function captures only its evaluated
  arguments, which are moved into the new thread. There is no implicit capture
  of caller locals.
* **Send rule:** every value argument to `spawn` MUST have a Send type,
  otherwise `E0332` at the argument. Send types are `bool`, `i32`, `i64`,
  `u32`, `u64`, `f32`, `f64`, `str`, `chan`, `mutex`, `atomic`, arrays of Send
  values, and user structs/enums whose fields/payloads are recursively Send.
  Reference types (`&T`/`&mut T`), slices, `Thread`, `buf`, and raw pointers
  (`*T`/`*mut T`) are **not Send** by default. Because references are not Send,
  a borrow can never cross an ordinary thread boundary.
* **Send/Share marker traits and opt-out/impl.** `Send` and `Share` are
  predeclared built-in marker traits usable in generic bounds (`T: Send`,
  `T: Share+Send`; `Share` implies `Send`). A declared struct/enum may opt out
  with an empty negative impl `impl !Send for T {}` / `impl !Share for T {}`
  (negative impls are accepted only for Send/Share; other traits report
  `E0366`), or opt in with an empty positive `impl Send for T {}` /
  `impl Share for T {}`. Marker impls cannot declare methods and their target
  must be a declared struct/enum (`E0439`). Positive opt-ins are sound-gated:
  a target whose fields/payloads transitively contain a reference, slice,
  `buf`, or `Thread` leaf (or a nested explicit negative marker impl) cannot be
  opted in (`E0439`), except that a sealed struct may opt in, in its own
  module, although it has an unmarked `buf` field (§03.9): no other code can
  reach that handle, so the buffer moves with its owner. `Vec[T]`, `Map[K, V]`
  and `Set[T]` are Send or Share when their elements are. Likewise structs containing raw pointers (the lock-free node
  handle pattern) may be opted in; generic positive impls require a matching
  Send/Share bound on their type parameters (`E0439`). Overlapping duplicate
  positive/negative or positive-vs-negative impls for the same trait/target
  report `E0440` at the second trait name. Spawn/async arguments, scoped
  Share borrows, generic `T: Send`/`T: Share` bounds, and `chan[T]`/`mutex[T]`
  payload checks all consult these declared/opt-out marker rules; a
  Send-opted-out type is also not Share.
* **Share rule:** `chan`, `mutex`, and `atomic` are Copy, Send, and Share
  handles: copying a handle aliases the same runtime object, which is
  synchronized internally. Explicit mutable module globals (§06.14) use
  synchronized cells: `bool`/integers/`f32`/`f64` are sequentially consistent
  atomic load/store cells (float bits use 32/64-bit atoms); `str`, handles,
  Copy arrays, structs, and enums copy complete values through a process-wide
  runtime mutex so direct loads/stores/field-index-assignment steps cannot data
  race, though compound/field steps are not atomic RMW operations (use `atomic`
  handles for RMW). Programs containing `spawn` reject reference globals,
  drop-managed globals (`E0358`), and global borrows (`E0405`), so static
  aliases and exit cleanup never race with worker threads; weaker-type
  synchronization is additive to `chan`/`mutex`/`atomic` handles. `str` bytes
  are immutable; structs/enums are values moved (not aliased) into a spawned
  thread. Consequently safe code cannot create a data race on ordinary memory:
  shared communication goes through channels, mutexes, sequentially consistent
  atomics, or explicit synchronized globals, and all other values transfer by
  move.
* A failed `pthread_create` traps `R0004` (`thread creation failed`). No thread
  is silently leaked by the language runtime (handles are joined/detached
  explicitly by safe code).

## §10.2 Channels

`chan` is a Copy handle type carrying `i64` messages; `chan[T]` carries `T`
messages (§10.6). Messages are delivered FIFO per channel; unbounded channels
never block senders, bounded channels block senders while full, and close is
idempotent and drains buffered messages to receivers. Non-blocking variants
`chan_try_send`/`chan_try_recv` probe readiness without blocking;
`chan_is_closed` reports closure. `chan_try_recv` returns `false` both when
empty and when closed+empty.

| Builtin | Signature | Semantics |
|---|---|---|
| `chan_create` | `(i32) -> chan` | Create a channel. `capacity <= 0` creates an unbounded channel; `capacity > 0` creates a bounded buffer holding at most `capacity` messages. |
| `chan_send` | `(chan, i64) -> bool` | Block while a bounded channel is full and open. On an open channel append the message and return `true`. If the channel is closed, return `false` immediately without sending. |
| `chan_recv` | `(chan, &mut i64) -> bool` | Block while the channel is empty and open. If a message is available, store it in the referenced `i64` and return `true`. If the channel is closed and empty, return `false` (after draining all buffered messages). |
| `chan_close` | `(chan) -> void` | Mark the channel closed (idempotent), wake all blocked senders/receivers; buffered messages remain receivable; subsequent sends fail. |

## §10.3 Mutexes and atomics

`mutex` and `atomic` are Copy/Send/Share handle types.

| Builtin | Signature | Semantics |
|---|---|---|
| `mutex_create` | `() -> mutex` | Create an unlocked OS mutex. |
| `mutex_lock` | `(mutex) -> void` | Block until the mutex is acquired; unlock with `mutex_unlock`. Locks are not reentrant. M2 had no RAII guard; §10.5 provides `stdlib/sync` `MutexGuard` built on `drop`. |
| `mutex_unlock` | `(mutex) -> void` | Release a held mutex. |
| `atomic_create` | `(i64) -> atomic` | Create a sequentially consistent 64-bit atomic initialized to the argument. |
| `atomic_load` | `(atomic) -> i64` | Sequentially consistent load. |
| `atomic_store` | `(atomic, i64) -> void` | Sequentially consistent store. |
| `atomic_add` | `(atomic, i64) -> i64` | Atomically add `delta` and return the **previous** value. Addition wraps modulo 2^64 (two's-complement); it never traps `R0002`. |
| `atomic_cas` | `(atomic, i64 expected, i64 desired) -> i64` | Sequentially consistent compare-and-swap. If the current value equals `expected`, replace it with `desired`; return the value observed (equal to `expected` on success, otherwise the current value). |

The unsuffixed atomic builtins are sequentially consistent; explicit
orderings are exposed through the `*_ord`/fence builtins (§10.7), and generic
payloads through `chan[T]`/`mutex[T]`/`atomic[T]` (§10.6). Mutable module
globals remain sequentially consistent (§06.14). RAII mutex guards are
provided by `stdlib/sync` (§10.5) for plain `mutex`; thread-local state,
per-thread allocators, and Send/Share marker impls are defined in §10.12 and
§10.1.

## §10.4 Traps and process behavior in threads

A trap in any thread (including a spawned worker) has the process-wide
behavior of §08.2: standard output is flushed, exactly one trap line is written
to standard error, and the process exits with code `101`. Threads are never
unwound across C frames; `join` has no error/panic result in M2. Printing
builtins are serialized per call so concurrent prints do not interleave inside
a single write.

`aegir build`/`aegir run --release` generate native calls to the runtime
(`rt_thread_*`, `rt_chan_*`, `rt_mutex_*`, `rt_atomic_*`); the dev VM and the
Python reference interpreter implement the same primitives with the same
observable behavior (including blocking, close/drain, and trap exit code).
Concurrency conformance programs are run under VM, reference interpreter, and
native backends and are exercised under ThreadSanitizer by `make tsan-test`.

Runtime resource objects (`chan`, `mutex`, `atomic`, `Thread`) remain live
until process exit (the runtime has no internal reference counting); user
RAII guards such as `sync::MutexGuard` release locks deterministically via
`drop` while the handle object stays reachable.

## §10.5 RAII synchronization guards (`stdlib/sync`)

`stdlib/sync` defines `struct MutexGuard { mutex m; }`, a `drop MutexGuard`
destructor that calls `mutex_unlock(self.m)`, and
`MutexGuard mutex_guard(mutex m) -> MutexGuard` which calls `mutex_lock(m)`
and returns the guard (§18.6). `MutexGuard` is a move-only value with a single
owned lock:

* the guard unlocks deterministically when its binding leaves scope, on an
  early `return` or `?` early return, when it is moved into another binding
  (which then owns the unlock), or when a discarded guard temporary ends;
* moving a guard clears the source drop flag, so unlocking happens exactly
  once (comparable to an explicit `mutex_unlock` paired with the lock);
* a guard is a move-only struct; if passed to a spawned worker, ownership
  moves into the thread's parameter and unlocking occurs at the worker's
  function exit;
* trap-in-thread and channel close/drain behavior is unchanged from §10.4;
  `MutexGuard` guards a plain `mutex`; payload `mutex[T]` values are accessed
  with `mutex_get`/`mutex_swap` (§10.6) and their explicit lock/unlock remains
  non-reentrant.

## §10.6 Generic payload handles

* **Type syntax and bounds.** `chan[T]`, `mutex[T]`, and `atomic[T]` accept
  exactly one payload type argument; bare `chan` and `atomic` are canonical
  `chan[i64]`/`atomic[i64]`, and bare `mutex` is a payload-less lock distinct
  from `mutex[T]`. Other builtin type keywords reject type arguments with
  `E0342`. `chan[T]` and `mutex[T]` require `T` to be Send (§03.13), reject
  `Thread`, references, and `void`, and reject any type containing a `drop`
  destructor (`E0349`); `atomic[T]` requires `T` in `{bool,i32,i64,u32,u64}`
  and rejects other payloads with `E0343`. `chan[i64]`/`atomic[i64]`
  canonicalize to the pre-existing handle types; other instances are interned
  in the type table by `(kind, payload TypeId)` and serialized in module/package
  interfaces for monomorphization-cache keys. Handles remain Copy, Send, and
  Share regardless of payload; copying a handle aliases one synchronized
  runtime object.
* **Runtime representation.** A handle is one runtime pointer; the payload is
  stored inside the synchronized object as an opaque value of the compile-time
  element size/width (the VM stores its tagged value representation; native
  code uses the C value layout; the Python reference interpreter stores values
  with copy semantics). No hidden allocation occurs for scalar/str payloads
  beyond existing channel/mutex/atomic objects; bounded channel storage is a
  single element-sized ring and unbounded channels are linked element slots.
* **Copy/move/drop behavior.** Sending/initializing with a Copy payload copies
  it; a non-Copy Send payload (struct/enum) is moved into the channel/mutex
  (the source is consumed by ordinary move checking, `E0401` on reuse) and
  moved out on receive/swap. Because drop-managed payload types are rejected
  (`E0349`), payloads have no destructor side effects: buffered values
  discarded when a channel is never drained, or overwritten by `mutex_swap`,
  are abandoned without user-visible destruction (runtime objects remain live
  until process exit). `chan_recv` writes a fresh payload through its `&mut T`
  borrow (overwriting the previous value without a destructor); `mutex_swap`
  atomically swaps the payload and returns the previous value; `mutex_get`
  copies the payload out and requires a Copy payload type (`E0343`).
* **Mutex payload locking.** `mutex_create[T](initial)` moves/copies `initial`
  into the guarded payload; `mutex_create()` remains the plain lock.
  `mutex_get(m, &mut out)` and `mutex_swap(m, value)` acquire the mutex
  internally unless the calling thread already holds it through
  `mutex_lock`, in which case they perform the access under that held lock (so
  a read-modify-write sequence under `mutex_lock`/`mutex_unlock` is atomic).
  `mutex_lock` remains non-reentrant; calling it while already held by the
  same thread is outside the supported contract (the OS lock blocks forever or
  traps in reference implementations).
* **Atomic payload arithmetic.** `atomic_add`/`atomic_add_ord` require an
  integer payload (`bool` is rejected with `E0343`), wrap modulo 2^width for
  `i32`/`u32`/`i64`/`u64`, and return the previous value; `bool` supports
  load/store/cas only (values remain `false`/`true`). `i32`/`u32` operations
  use 32-bit atomicity, `i64`/`u64` use 64-bit atomicity, and `bool` uses a
  1-bit value stored in an 8-bit-wide slot.

## §10.7 Atomic memory orderings

* **Order names and spelling.** Orderings are compile-time string literals
  passed as the final argument of `atomic_load_ord`, `atomic_store_ord`,
  `atomic_add_ord`, `atomic_cas_ord`, and the single argument of
  `atomic_fence_ord`: `"relaxed"`, `"acquire"`, `"release"`, `"acq_rel"`, and
  `"seq_cst"`. Any non-string-literal, unknown spelling, or disallowed ordering
  for the operation is `E0362` at that argument. Allowed sets:
  * load: `relaxed`, `acquire`, `seq_cst` (failure/plain load);
  * store: `relaxed`, `release`, `seq_cst`;
  * RMW `atomic_add_ord`/`atomic_cas_ord`: all five (`relaxed`, `acquire`,
    `release`, `acq_rel`, `seq_cst`);
  * fence: `acquire`, `release`, `acq_rel`, `seq_cst` (no `relaxed` fence).
* **Semantics.** Operations map directly to C11 `__atomic_*`/`__atomic_thread_
  fence` with the matching `memory_order_*`; RMW reads see the modification
  order and CAS failure ordering uses `relaxed` for relaxed/release and
  `acquire` for acquire/acq_rel/seq_cst (never release/acq_rel on failure).
  Unsuffixed `atomic_load`/`store`/`add`/`cas` are `seq_cst`. All orderings
  provide atomicity and modification-order consistency for their payload
  width; relaxed gives no synchronizes-with edges, acquire/release form
  release-sequence/happens-before pairs, acq_rel combines both on RMW, and
  seq_cst additionally participates in the single total order with other
  seq_cst operations. The VM and native backends execute the same runtime
  implementation; the Python reference interpreter implements each ordering
  as an atomic operation with at least seq_cst visibility (stronger ordering
  is permitted for the oracle; it never produces an outcome forbidden by the
  requested ordering).
* **Fences and validation.** `atomic_fence_ord` emits a thread fence with the
  requested ordering. Ordering arguments are checked by sema before lowering;
  bytecode verifier rejects invalid packed order codes (`E0362` at
  compile/link time; malformed modules fail bytecode verification/invalid
  builtin imm checks).

## §10.8 Channel select

`select { arm... }` is a statement form with arms written as `chan_recv(c,
&mut v) => statement`, `chan_send(c, value) => statement`, `chan_closed(c) =>
statement`, or `default => statement`, optionally separated by commas. Bare
invalid actions, zero arms, non-channel first arguments (type errors use
`E0306`), duplicate `default` arms, or `chan_closed` outside select are
`E0361`/`E0342`/`E0306` at the offending token. `chan_recv`'s output argument
must be an `&mut T` borrow for the channel's payload `T`; send values move
non-Copy payloads and must have payload type `T`.

* **Evaluation order.** Arm actions are processed in source order before
  blocking: each channel handle expression, each `chan_recv` `&mut` borrow
  target, and each `chan_send` value expression is evaluated exactly once
  left-to-right (send values may be moved at this point). The borrow of a
  `chan_recv` output ends once selection completes, before the selected arm
  body runs; thus multiple recv arms may name the same mutable target and arm
  bodies may use received values. A `chan_send` payload that is never selected
  is discarded without sending (no destructor; drop payloads are rejected).
* **Readiness.** A recv arm is ready iff the channel has at least one buffered
  message; if ready it pops that message and writes `T` into its target. A
  send arm is ready iff the channel is open and has capacity (unbounded, or
  bounded with `count < capacity`); if ready it appends the prepared value.
  A `chan_closed` arm is ready iff the channel is closed. A recv arm is **not**
  selected for a closed empty channel; use `chan_closed(c)` to observe closure
  (a closed channel with buffered messages is recv-ready until drained).
  A `default` arm is ready always but is selected only when no other arm is
  ready; at most one `default` is allowed.
* **Deterministic fairness.** All non-default arms are checked in a cyclic
  order starting at a runtime per-program atomic cursor modulo the number of
  non-default arms; each completed `select` advances the cursor by one. With
  all arms ready and a single thread, `select` therefore rotates through ready
  arms in source order (first select starts at arm 0, next at arm 1, ...),
  matching VM/native/reference output. Under concurrency the cursor is an
  atomic counter, so every arm gets repeated priority opportunities and no
  ready arm is permanently starved; ordering between threads is otherwise
  scheduler-dependent. If no non-default arm is ready and no `default` exists,
  the thread blocks until a channel state change wakes it (global select
  wakeup generation avoids lost wakeups); no timeout arm is defined (use
  explicit timer channels/`task_sleep_ms` or try ops when polling is needed).

## §10.9 Scoped threads

`scope { ... }` establishes a lexical thread scope. Every `spawn f(args...)`
statement/expression evaluated while the innermost scope is active is
*scoped*: its `Thread` handle is recorded in the scope's per-thread frame.
When control leaves the scope block normally, by `return`, `break`, `continue`,
or `?` cleanup, the generated cleanup runs body drops/`defer` statements in
reverse order, joins every still-unjoined scoped thread **in spawn order**, and
then continues enclosing cleanups. Explicit `join` inside the scope marks that
thread joined so scope exit skips it; `detach` is rejected inside any scope
(`E0331`). Scope nesting is limited to 64 frames (`E0205` on overflow).
Threads spawned inside a scope but detached is impossible; traps in scoped
workers retain process-wide exit 101 behavior (§10.4). `async` tasks are not
scoped and are not auto-joined by scope exit.

* **Scoped borrows.** A scoped `spawn` may pass `&T`/`&mut T` arguments for a
  top-level function's reference parameters when the argument is an explicit
  borrow of a local declared outside the scope and `T` is Share (§03.13:
  scalars, `str`, `f32`/`f64`, handles, arrays/structs/enums recursively of
  those; `buf`, `Thread`, and references are excluded). The compiler adds a
  lexical borrow for the entire remaining scope body: the parent cannot read,
  write, move, or re-borrow the target again inside the scope (`E0402`/`E0401`),
  while the scoped threads run concurrently. Both `&T` and `&mut T` borrows of
  the same local conflict with each other and with any other access for the
  scope duration; borrows are released when the scope block exits after joins.
  Attempting to borrow a local declared inside the scope or a non-Share type is
  rejected (`E0331`/`E0332`). Non-reference scoped arguments obey the ordinary
  Send rule; values are evaluated left-to-right and moved into the worker
  before the spawn returns. A scoped worker may return only via its normal
  `return`/trap; references never escape (reference returns still require a
  reference parameter, §03.14/§07.2).
* **Ordering with destructors.** Locals declared inside the scope body drop
  (and `defer`s execute) before the scope join; scoped threads cannot borrow
  those locals, only outer locals (whose drop flags remain live until after the
  join completes).

## §10.10 Stackful async tasks, work stealing, and timers

* **Syntax/API.** `async f(args...)` is a spawn expression with the same
  callee/argument rules as `spawn` (defined top-level Aegir function returning
  `void`, Send arguments, left-to-right evaluation/moves, `E0331`/`E0318`/
  `E0305`/`E0306`/`E0332`) that returns a move-only `Thread` handle representing
  a scheduled task instead of an OS thread. `await(t)` consumes `t` and blocks
  until completion (same ownership as `join`); `join`/`detach` also accept task
  handles. `task_cancel(&mut t) -> bool` requests cancellation without
  consuming the handle: a still-pending task is marked cancelled and skipped
  (its completion is signalled immediately, returning `true`); a running task
  has its per-task cancellation flag set (returning `true`; completion waits
  for the task to observe it); an already completed or non-task handle returns
  `false`. `task_cancelled() -> bool` reports whether the calling task's
  cancellation flag was set (false outside task workers).
  `task_sleep_ms(ms) -> bool` sleeps through the timer wheel: returns `true`
  after the full duration, or `false` promptly when the current task is
  cancelled (waking the task without waiting for the timer); outside a task it
  sleeps normally and returns `true`.
* **Timers, clock, and timeout-aware await.** `clock_now_ms() -> i64` returns
  nonnegative monotonic milliseconds since process start. `timer_after(ms)`
  returns an absolute monotonic deadline (`ms <= 0` yields now, saturating at
  `INT64_MAX`); `timer_expired(deadline)` tests `now >= deadline`;
  `timer_remaining_ms(deadline)` returns `max(0, deadline - now)`;
  `timer_wait(deadline)` suspends until the deadline through the timer wheel
  and returns `true`, or returns `false` promptly if the calling task is
  cancelled (same behaviour outside tasks minus cancellation).
  `task_await_timeout(&mut t, ms) -> bool` waits up to `ms` for a task handle
  to complete without consuming it: returns `true` if already/now done,
  `false` on timeout, non-task handle, or cancellation of the calling task;
  the caller still owns and must `await`/`join`/`detach` the handle. Awaiting a
  pending-cancelled task returns immediately; running cancellation remains
  cooperative.
* **Scheduler (stackful fibers and work stealing).** The runtime provides an
  explicit opt-in M:N executor with per-task stacks (ucontext fibers in the
  native/VM runtime; scheduler-gated threads with identical observable
  semantics in the reference interpreter) and a work-stealing worker pool
  (default 1 worker, `task_set_workers(n)` clamps to `1..64`). Each worker owns
  a run queue; idle workers steal runnable tasks from other workers' queue
  tails, and a suspended task's continuation may resume on any worker.
  Blocking runtime operations inside a task — `chan_send`/`chan_recv`,
  `select`, `mutex_lock`, `atomic_wait`, `await`/`join`, `task_await_timeout`,
  `timer_wait`/`task_sleep_ms`, and scoped joins — suspend the task on its
  stack and switch to the worker loop, so a blocked task does **not** occupy a
  worker and other tasks continue running (even with one worker). With one
  worker and non-blocking tasks, execution order is deterministic FIFO
  submission order; `thread_yield()` cooperatively yields the current task to
  the back of the run queue (safe anywhere). With N>1 tasks run concurrently
  on up to N workers, so synchronization must use channels/mutexes/atomics.
  Timer-driven wakeups advance a 256-slot timer wheel under the scheduler lock,
  and workers wait on a timed scheduler condition until the next deadline.
  Preemption is cooperative at yield/suspension/timer points; arbitrary pure
  compute loops are not forcibly interrupted (cancellation remains
  cooperative).
* **Wakeup integration.** Task submission signals the pool condition; task
  completion broadcasts the task handle condition and wakes waiting
  task/OS-thread joiners; channels, mutexes, select, and atomics wake parked
  task waiters through their per-object waiter lists in addition to OS-thread
  condition variables; `atomic_wait` remains usable inside unchecked blocks
  with timeout/wakeup. Traps in a task worker use the process-wide trap
  behavior (exit 101), like any other thread.
* **Cancellation semantics.** Pending cancellation is immediate and means the
  task body may never run; running cancellation is cooperative: the task
  observes `task_cancelled()` (or a cancelled `task_sleep_ms`/`timer_wait`/
  `task_await_timeout`/polling point) and should return promptly. The runtime
  never forcibly unwinds or kills a running task; a task that never polls
  completes normally even if cancelled. `await` after cancellation waits for
  completion (immediately for a skipped pending task). Cancellation does not
  interrupt blocked channel receives/sends, mutex/atomic waits, or plain
  `await`; use `task_await_timeout`, try ops, or wake protocols when
  cancellation is required while blocked. Scope auto-join semantics (§10.9)
  are preserved for OS-thread spawns; async tasks are not scope-joined.

## §10.11 Unsafe lock-free primitives and raw-pointer nodes

Safe code can build synchronization using atomics, CAS, fences, mutexes, and
channels (§10.2–§10.7). The raw futex-style wait/wake primitives
`atomic_wait(a, expected, timeout_ms) -> bool`, `atomic_wake_one(a)`, and
`atomic_wake_all(a)` are exposed **only inside `unchecked "annotation" { ... }`
blocks**: outside an unchecked boundary their call is `E0350` at the callee
with detail "atomic wait/wake is only allowed inside an unchecked boundary",
and the required non-empty printable invariant/proof annotation plus audit
reporting of §07.11 applies to those blocks. `thread_yield()` is a safe
scheduling hint.

* **Semantics.** `atomic_wait` compares the current atomic payload bits with
  `expected` using acquire visibility; if they differ it returns `true`
  immediately, if `timeout_ms == 0` it returns `false`, if `timeout_ms < 0` it
  blocks indefinitely, and for positive timeouts it blocks until timeout
  (`false`) or a wakeup/value change (`true`). `atomic_wake_one`/`wake_all`
  increment a per-atomic wake generation and signal/broadcast parked waiters;
  a waiter rechecks value and generation on every return to handle spurious
  wakeups. Stores/adds/CAS do not implicitly wake waiters: callers must publish
  the new value and call a wake primitive after updating (the classic
  futex protocol); the timeout path provides a liveness fallback. Wait/wake
  operations are atomic with respect to the same atomic word and never read or
  write non-atomic memory.
* **Raw allocation and pointer-level atomics (unchecked-gated).** Inside
  `unchecked`, `raw_alloc(bytes) -> *mut i64` returns zero-initialized,
  8-byte-aligned raw memory tracked for process-lifetime cleanup (negative/
  overflowing sizes or allocation failure trap `R0013`); `raw_free(ptr)` frees
  a raw allocation (null is a no-op; an unowned/double-freed pointer traps
  `R0000`). `ptr_addr(p) -> u64` and `ptr_from_addr(a) -> *mut i64` round-trip
  pointer tokens (`0` is null; non-allocated pointers have implementation-
  defined tokens; the VM uses addresses within live raw allocations).
  `ptr_atomic_load(p) -> i64`, `ptr_atomic_store(p, v)`, `ptr_atomic_cas(p,
  expected, desired) -> i64` (observed value), and `ptr_atomic_add(p, delta) ->
  i64` (previous value, wrapping) operate with sequentially consistent ordering
  on the 64-bit word at `p`; a null pointer traps `R0014`. All six raw
  builtins are `E0368` outside a lexical `unchecked` block. Dereference/store
  (`*p`, `*p = v`) and pointer arithmetic on raw allocation pointers use the
  ordinary `*mut i64` rules (`R0014` null traps; OOB/dangling is unchecked UB).
* **Lock-free node collections (`stdlib/collections/lockfree`).**
  `collections::lockfree` implements an `i64` Treiber stack (`LfStack`,
  `lf_stack_new/push/pop/destroy`) and Michael-Scott queue (`LfQueue`,
  `lf_queue_new/push/pop/destroy`) over `raw_alloc` nodes linked with the
  pointer atomics above. Nodes are immutable while linked and are never freed
  or reused before quiescent `lf_*_destroy` after all threads join, so ABA
  cannot occur; popped nodes remain in a retirement list until destroy.
  `LfStack`/`LfQueue` explicitly `impl Send`/`impl Share` so scoped borrows
  can share a handle with workers. All stdlib sites carry inline `unchecked`
  invariant annotations and are reported by `aegir audit`.
* **Safety boundary.** Lock-free algorithms using these primitives require a
  manual progress/ordering proof (ABA avoidance, no lost wakeup, no data-race
  on non-atomic state); the `unchecked` annotation records that obligation and
  `aegir audit` reports each site. Safe atomic/CAS/fence operations remain
  checked/typed as §10.6–§10.7.

## §10.12 Thread-local state and per-thread allocators

* **Thread-local globals (`@thread_local`).** `@thread_local global NAME:
  Type = expr;` declares mutable per-OS-thread scalar storage (type
  `bool`/`i32`/`i64`/`u32`/`u64`, compile-time constant initializer; invalid
  forms report `E0441` per §06.14). Each thread receives an independent copy
  of the template value at first access; modifications are visible only to
  that thread and concurrent threads do not race (no Send/reference/global
  borrow restrictions apply to these cells). On native builds the storage is
  C `_Thread_local`; the VM keeps per-thread value arrays and the reference
  interpreter per-thread dictionaries with identical observable behavior.
  Thread-local storage is released at thread exit/process exit; async task
  fibers observe the storage of the current OS worker thread (tasks may
  migrate between workers). Reference globals cannot alias thread-local
  globals (`E0441`).
* **Per-thread allocators.** The runtime routes `rt_alloc`/`rt_alloc_zeroed`/
  `rt_calloc`/`rt_free` and tracked box/buffer/slice/string/raw allocations
  through a calling-thread hook when installed. C API:
  `rt_thread_allocator_set(alloc_fn, free_fn, ctx)`,
  `rt_thread_allocator_get(&alloc_fn, &free_fn, &ctx)`, and
  `rt_thread_allocator_reset()` (also `rt_thread_allocator_enable/active/
  count/bytes`). Language builtins: `thread_alloc_setup()` enables the
  runtime's counted per-thread allocator and resets this thread's counters,
  `thread_alloc_reset()` removes hooks and zeroes the counters,
  `thread_alloc_active()` reports installation, and
  `thread_alloc_count()`/`thread_alloc_bytes()` report successful allocations
  and requested bytes routed through the current thread's allocator. Hooks are
  strictly per-thread and take precedence over process-wide
  `rt_set_allocator` hooks while active; tracked objects remember the free
  hook active at allocation time so process-exit cleanup frees them with the
  matching allocator. Allocations made while a per-thread allocator is active
  are released with that allocator; resetting a thread's hot spot does not
  affect other threads or process-wide hooks.
