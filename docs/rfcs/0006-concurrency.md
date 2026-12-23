# 0006: Concurrency Payloads, Guards, and the Threading Model

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `types.concurrency_handles`, `concurrency.channels`, `concurrency.mutex`, `concurrency.atomic`, `concurrency.threads`, `concurrency.send_share`, `concurrency.send_share_markers`, `concurrency.thread_local`, `concurrency.stackful_timers`, `concurrency.raw_lockfree`, `concurrency.raii_guard`, `syntax.spawn_expr`, `concurrency.generic_payloads`, `concurrency.atomic_orderings`, `concurrency.channel_select`, `concurrency.scoped_threads`, `concurrency.async_tasks`, `concurrency.unsafe_lockfree`
- **Affects:** types / semantics / memory model / stdlib / runtime / internals

## Summary

Aegir's concurrency model is **1:1 OS threads** with explicit message passing
and locks: `spawn` creates a move-only `Thread` running a top-level `void`
function with moved `Send` arguments, `join`/`detach` consume it, and
`chan`/`mutex`/`atomic` are Copy Send/Share handles carrying `i64` values
(channels), enforcing mutual exclusion (mutex), or providing sequentially
consistent 64-bit atomics. `stdlib/sync` provides a move-only RAII
`MutexGuard` built on `drop`. There is no hidden scheduler, async runtime,
closure capture, or implicit synchronization in safe code. This RFC freezes
[`spec/concurrency.md`](../../spec/concurrency.md) §10,
[`spec/03-types.md`](../../spec/03-types.md) §03.13,
[`spec/stdlib.md`](../../spec/stdlib.md) §18.6, and the relevant
`spec/07-memory.md`/`spec/runtime.md` rules, including the accepted concurrency extension (generic payload handles,
explicit atomic orderings/fences, channel `select`, scoped threads, stackful
work-stealing async tasks/timers, unchecked-gated wait/wake, Send/Share marker
impls/opt-out, thread-local state/allocators, and raw-pointer lock-free
nodes).

## Motivation

Production programs need safe multithreading without data races in safe code.
The accepted model already provides OS-thread execution, recursive `Send`
eligibility, move-only handles that prevent double join/use-after-move, close/
drain channel semantics, sequentially consistent atomics, deterministic RAII
mutex unlocking, and process-wide trap behavior across VM/reference/native with
a TSan conformance gate. This RFC fixes the accepted threading/ownership
contract so the later accepted concurrency extension (generic payloads,
scoped threads, host-level wait/wake, and the explicit FIFO task pool) cannot
change the memory model or introduce a second synchronization mechanism.

## Guide-level explanation

Pass only `Send` values to `spawn`; `Thread` is move-only and must be
consumed once by `join` or `detach`. Handles are Copy and alias one
synchronized runtime object; user values are moved into a spawned thread.

```agr
import sync;

void bump(mutex m, atomic a) {
    MutexGuard _g = mutex_guard(m);
    i64 v = atomic_load(a);
    atomic_store(a, v + 1);
}

i32 main() {
    mutex m = mutex_create();
    atomic a = atomic_create(0);
    Thread t = spawn bump(m, a);
    join(t);
    print_i64(atomic_load(a)); print_nl(); // expect: 1
    return 0;
}
```

Expected output: `1` (the guard unlocks deterministically when `bump`
returns; `join` waits for the worker).

Rules a user must remember:

* `spawn f(args...)` requires `f` to be a top-level defined Aegir function
  returning `void` (`E0331` otherwise; unknown callee `E0318`). There are no
  closures; arguments are evaluated left-to-right, checked like a call, and
  moved into the new thread.
* `Thread` is move-only and not Send; using it after a move is `E0401`, a
  bare `Thread` expression statement is `E0331`, and `join`/`detach` consume
  the handle (double join/detach is `E0401`).
* Every `spawn` argument must be `Send`: `bool`, integers, `f32`/`f64`, `str`,
  `chan`, `mutex`, `atomic`, arrays of `Send` elements, and structs/enums whose
  fields/payloads are recursively `Send`. `Thread`, `buf`, references
  `&T`/`&mut T`, slices, and raw pointers are not Send (`E0332`); borrows never
  cross ordinary thread boundaries. User types can opt out with
  `impl !Send for T {}` / `impl !Share for T {}` or opt in a raw-pointer
  containing struct (`impl Send for Node {}` / `impl Share for Node {}`);
  positive opt-ins are rejected for types containing references/slices/`buf`/
  `Thread` (`E0439`), and conflicting marker impls are `E0440`.
* `chan` carries `i64` messages with bounded/unbounded buffers, blocking
  send/receive, and idempotent close with drain semantics. `mutex` is a
  non-reentrant OS lock; `atomic` provides sequentially consistent `i64`
  load/store/add/cas. No relaxed/acquire/release orderings, select, or generic
  payloads are accepted.
* Prefer `MutexGuard` (`mutex_guard(m)`) over manual `mutex_lock`/
  `mutex_unlock`: it is move-only and unlocks once on scope exit, early
  `return`/`?`, move into another binding, or discarded temporary end.
* A trap in any thread flushes stdout, writes one exact `runtime error[R####]`
  line and frames (when tracked) to stderr, and exits the process with 101.
  `join` has no panic/result; threads are not unwound across C frames.

## Reference-level specification

### Accepted current semantics

Normative rules: [`spec/concurrency.md`](../../spec/concurrency.md) §10.1–
§10.5, [`spec/03-types.md`](../../spec/03-types.md) §03.13,
[`spec/04-expressions.md`](../../spec/04-expressions.md) §04.1,
[`spec/07-memory.md`](../../spec/07-memory.md) §07.1/§07.4/§07.6,
[`spec/08-errors.md`](../../spec/08-errors.md) §08.2,
[`spec/runtime.md`](../../spec/runtime.md) §12.4, and
[`spec/stdlib.md`](../../spec/stdlib.md) §18.6. Grammar: `spawn_expr` in
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf). Diagnostics `E0331`/
`E0332` and trap `R0004`/`R0005` in
[`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2–§09.3 and
[`docs/reference/errors.md`](../reference/errors.md#E0332). `stdlib/os`
exposes `os_platform`/`os_path_separator` and wrappers mirroring the builtins;
`os_channel_*` is deprecated in favor of `chan_*` (`W0200`).

1. **Threads and `spawn`.** `spawn name(args...)` is an expression of type
   `Thread`. `name` must resolve to a top-level, body-defined Aegir function
   (not a builtin or `extern` declaration) returning `void`, otherwise `E0331`
   at the callee (unknown callee `E0318`). Arguments are typechecked
   (`E0305`/`E0306`) and evaluated left-to-right (moves apply at the spawn
   site); the target runs on a new OS thread as its own activation 1 with the
   §04.3 call-depth budget, and the spawn expression returns immediately. A
   failed `pthread_create` traps `R0004`. There is no implicit capture or
   closure; only evaluated arguments move into the thread.
2. **`Thread` handle.** `Thread` is a predeclared move-only type (not a
   keyword; user types may not be named `Thread`, `E0302`). It is moved by
   initialization/assignment/argument passing/return and is never Copy; use
   after move is `E0401`. `join(Thread)` blocks until completion and
   `detach(Thread)` lets the thread run independently; both consume/move the
   handle and return `void`, so double join/detach is `E0401`. A `Thread`
   expression statement is `E0331`; `Thread` is not storable in aggregate
   fields/payloads (`E0343`) and is not Send (`E0332`).
3. **Send/Share.** Send types are `bool`, `i32`, `i64`, `u32`, `u64`,
   `f32`, `f64`, `str`, `chan`, `mutex`, `atomic`, arrays of Send elements,
   and user structs/enums whose fields/payloads are recursively Send.
   References (`&T`/`&mut T`), `Thread`, and `buf` are not Send; a non-Send
   `spawn` argument or reference borrow passed to a reference parameter is
   `E0332` at the argument start (checked recursively over nested/generic
   aggregates). `chan`/`mutex`/`atomic` are Copy, Send, and Share handles:
   copying a handle aliases the same internally synchronized runtime object.
   Other values are moved, and `str` bytes are immutable, so safe code cannot
   create a data race on ordinary memory.
4. **Channels.** `chan` is a Copy handle carrying `i64` messages:
   `chan_create(capacity) -> chan` (`capacity <= 0` unbounded; `> 0` bounded
   buffer of that capacity); `chan_send(chan, i64) -> bool` blocks while a
   bounded channel is full and open, appends and returns `true` on an open
   channel, and returns `false` immediately without sending when closed;
   `chan_recv(chan, &mut i64) -> bool` blocks while empty and open, stores a
   message in the referenced `i64` and returns `true`, or returns `false` when
   closed and empty after draining all buffered messages; `chan_close(chan)`
   marks the channel closed idempotently, wakes all blocked senders/receivers,
   keeps buffered messages receivable, and makes subsequent sends fail.
   Generic payload handles, `chan_try_send`/`chan_try_recv`/`chan_is_closed`,
   `select`, and explicit atomic orderings are accepted (§10.6–§10.8).
5. **Mutexes and atomics.** `mutex` and `atomic` are Copy Send/Share handles.
   `mutex_create() -> mutex`; `mutex_lock(mutex)` blocks until acquired (locks
   are not reentrant); `mutex_unlock(mutex)` releases. `atomic_create(i64) ->
   atomic`; `atomic_load(atomic) -> i64` and `atomic_store(atomic, i64)` are
   sequentially consistent; `atomic_add(atomic, i64) -> i64` atomically adds
   and returns the previous value, wrapping modulo 2^64 without trapping
   `R0002`; `atomic_cas(atomic, expected, desired) -> i64` replaces when equal
   and returns the observed value. `*_ord` builtins expose relaxed/acquire/
   release/acq_rel/seq_cst orderings and fences (`E0373` validation); generic
   payload handles, select, scoped threads, stackful work-stealing async tasks
   with timers/timeouts and cancellation-aware sleeps, Send/Share marker
   impls/opt-out, thread-local state/allocators, unchecked-gated wait/wake,
   and raw-pointer lock-free nodes are accepted (§10.6–§10.12).
6. **RAII guard (`stdlib/sync`).** `stdlib/sync.agr` defines
   `struct MutexGuard { mutex m; }`, `drop MutexGuard` calling
   `mutex_unlock(self.m)`, and `MutexGuard mutex_guard(mutex m)` which locks
   and returns the guard. The guard is move-only and owns one held lock:
   unlock happens deterministically on binding scope exit, early `return`/`?`,
   move into another binding (which owns the unlock), or discarded guard
   temporary end; moving clears the source drop flag so unlock occurs exactly
   once; a guard moved into a spawned worker is destroyed at the worker's
   function exit. `mutex_guard` assumes the calling thread does not already
   hold `m` (non-reentrant). `sync` uses only builtins and `drop`, does not
   use `unchecked`, and is independent of the bootstrap dual-stdlib trio.
7. **Traps, runtime objects, and execution.** A trap in any thread uses the
   process-wide §08.2 behavior (flush stdout, one exact trap line, up to 32
   thread-local Aegir frames when tracking is active, exit 101); threads are
   never unwound across C frames, and `join` has no error result. Printing
   builtins are serialized per call. Native builds call `rt_thread_*`,
   `rt_chan_*`, `rt_mutex_*`, and `rt_atomic_*`; the VM and reference
   interpreter implement the same observable blocking/close/drain/trap
   behavior. Runtime resource objects remain live until process exit (no
   internal reference counting); user guards release locks deterministically
   while handles stay reachable. Conformance programs run under VM, reference,
   and native, and the concurrency subset runs under ThreadSanitizer via
   `make tsan-test`.

### Concurrency extension (accepted in the M6 production lane)

The extension extends [`spec/concurrency.md`](../../spec/concurrency.md)
§10.6–§10.11 and is implemented across the full host stack:

* **Generic payload handles (`concurrency.generic_payloads`):** `chan[T]`,
  `mutex[T]`, and `atomic[T]` with one payload type argument; bare `chan`/
  `atomic` are `chan[i64]`/`atomic[i64]`, bare `mutex` stays payload-less.
  `chan[T]`/`mutex[T]` require Send `T`, reject `Thread`/references/void
  (`E0332`) and drop-managed types (`E0349`); `atomic[T]` accepts only `bool`/
  `i32`/`i64`/`u32`/`u64` (`E0343`); `mutex_get` requires Copy (`E0343`).
  Handles remain Copy Send/Share; non-Copy Send payloads move with ordinary
  move checking; generic instances are interned by `(kind, payload TypeId)`
  in the type table and serialized into interfaces/artifact cache keys.
  Additive builtins cover payload channel create/send/recv, try/closed probes,
  payload mutex get/swap, and typed atomic create/load/store/add/cas.
* **Atomic memory orderings (`concurrency.atomic_orderings`):**
  `atomic_load_ord`/`atomic_store_ord`/`atomic_add_ord`/`atomic_cas_ord`/
  `atomic_fence_ord` take a final compile-time string literal `"relaxed"`,
  `"acquire"`, `"release"`, `"acq_rel"`, or `"seq_cst"` (`E0373` for
  non-literal/unknown/disallowed operation ordering; relaxed fences rejected).
  Codes lower in the builtin imm and map directly to C11 `__atomic_*`/
  `__atomic_thread_fence`; unsuffixed operations remain seq_cst; the Python
  reference models at-least-seq_cst visibility.
* **Channel `select` (`concurrency.channel_select`):** `select { arm... }`
  with `chan_recv(c, &mut v) => stmt`, `chan_send(c, value) => stmt`,
  `chan_closed(c) => stmt`, and at-most-one `default => stmt`, optionally
  comma-separated (`E0372` for empty/malformed/duplicate-default statements).
  Actions are evaluated once left-to-right before blocking; recv borrows end
  before the selected body runs. Readiness: recv iff buffered (a closed empty
  channel is not recv-ready), send iff open and capacity available,
  `chan_closed` iff closed, `default` only when nothing else is ready.
  Fairness uses a process-global atomic cursor modulo non-default arms with
  deterministic single-thread rotation and generation-condition wakeups
  without lost wakeups; no timeout arm is defined.
* **Scoped threads (`concurrency.scoped_threads`):** `scope { ... }`
  auto-joins `spawn` handles recorded in the innermost scope in spawn order on
  normal/early `return`/`break`/`continue`/`?` exit after body drops/`defer`s
  and before enclosing cleanups (max depth 64, `E0205`). Explicit `join` marks
  a handle joined; `detach` inside a scope is `E0331`. Scoped `spawn` may
  pass `&T`/`&mut T` for top-level reference parameters when borrowing an
  enclosing-local and `T` is Share; the parent's access/move/borrow is blocked
  for the scope duration, and inner-local/non-Share borrows are `E0331`/
  `E0332`. Async tasks are not scope-joined.
* **Async/M:N tasks (`concurrency.async_tasks`, `concurrency.stackful_timers`):**
  `async f(args...)` returns a move-only `Thread` scheduled as a stackful
  coroutine task on a work-stealing worker pool (`task_set_workers(1..64)`,
  default 1, deterministic FIFO with one worker). Blocking runtime operations
  inside a task suspend the task stack and release the worker; `thread_yield`
  cooperatively yields, and suspended tasks may resume on a different worker.
  `await(t)` joins/consumes, `task_cancel(&mut t)` skips pending tasks and sets
  cooperative cancellation on running tasks, `task_cancelled()` observes the
  flag, and `task_sleep_ms(ms)` uses the timer wheel (cancellable promptly).
  `clock_now_ms`, `timer_after`/`timer_expired`/`timer_remaining_ms`/
  `timer_wait`, and `task_await_timeout` expose clock/timer/timeout APIs;
  cancellation-aware sleeps/timer waits/timeout awaits wake promptly on
  cancellation. Traps keep process-wide exit 101 behavior; preemption is
  cooperative and timers wake through the wheel.
* **Unsafe lock-free primitives (`concurrency.unsafe_lockfree`):**
  `atomic_wait(a, expected, timeout_ms) -> bool`, `atomic_wake_one(a)`, and
  `atomic_wake_all(a)` are legal only inside `unchecked "annotation" { ... }`
  (`E0350` outside with the wait/wake detail; audit-reported); safe atomics/
  CAS/fences remain available. Wait checks value/generation under a condition
  with optional timeout (`0` nonblocking, `<0` indefinite); stores/adds/CAS do
  not implicitly wake; callers follow the publish-then-wake futex protocol.
  Bytecode remains v9 (new scope/select opcodes and async spawn flag);
  runtime ABI 6 adds the entry points. The concurrency-advanced slice adds
  no opcodes (global `BC_GLOBAL_TLS` flag) and bumps runtime ABI to 7.
* **Send/Share marker traits (`concurrency.send_share_markers`):** built-in
  `Send`/`Share` marker traits are predeclared and usable in generic bounds
  (`Share` implies `Send`). Empty `impl Send for T {}` / `impl Share for T {}`
  opt in (raw-pointer aggregates are permitted; targets containing
  references/slices/`buf`/`Thread` or nested negative marker impls are
  `E0439`), and `impl !Send for T {}` / `impl !Share for T {}` opt out.
  Coherence conflicts are `E0440`; negative impls of other traits are `E0366`.
  Spawn/scoped/async/generic-bound and `chan[T]`/`mutex[T]` payload checks all
  consult these rules.
* **Thread-local state and allocators (`concurrency.thread_local`):**
  `@thread_local global NAME: Type = const;` declares per-OS-thread mutable
  scalar (`bool`/integer) storage with template initialization (`E0441` for
  non-scalar/non-constant/non-global/alias-target misuse), independent per
  thread and released at thread exit/process exit. Runtime TLS slots
  (`rt_tls_create`/`get`/`free`) and per-thread allocator hooks
  (`rt_thread_allocator_set`/`get`/`reset` plus builtins
  `thread_alloc_setup`/`reset`/`active`/`count`/`bytes`) route runtime
  allocations on the calling thread with tracked-object free-hook capture.
* **Raw-pointer lock-free nodes (`concurrency.raw_lockfree`):**
  unchecked-gated `raw_alloc`/`raw_free`, `ptr_addr`/`ptr_from_addr`, and
  `ptr_atomic_load`/`store`/`cas`/`add` (seq_cst) back
  `stdlib/collections/lockfree` (`LfStack` Treiber stack and `LfQueue`
  Michael-Scott queue). Nodes are immutable while linked and never freed/reused
  until quiescent destroy (ABA-free); `LfStack`/`LfQueue` explicitly implement
  `Send`/`Share` for scoped borrows; all stdlib raw sites carry annotated
  `unchecked` blocks reported by `aegir audit`.

### Advanced concurrency policy decisions

The previously deferred `deferred.concurrency_advanced` surface is accepted
and removed from [`spec/features.toml`](../../spec/features.toml); normative
rules are in [`spec/concurrency.md`](../../spec/concurrency.md) §10.1,
§10.10–§10.12 and [`spec/03-types.md`](../../spec/03-types.md) §03.13/§03.22.
Accepted policy decisions:

* Send/Share opt-out/impl markers follow coherent sound-gating rules (no
  positive opt-in for references/slices/`buf`/`Thread`; raw-pointer aggregates
  may opt in) and interoperate with generic bounds and payload checks.
* Thread-local state is per-OS-thread scalar storage; async task fibers see
  the current worker thread's storage. Per-thread allocators are hooks/APIs
  with strict per-thread isolation and process-exit cleanup matching the
  allocating hook.
* Stackful tasks suspend at runtime blocking operations and migrate across a
  work-stealing worker pool; preemption is cooperative at yield/suspension/
  timer points (no forced unwinding of compute loops), and timers/timeouts use
  a runtime timer wheel with cancellation-aware sleeps/await-timeout.
* Raw-pointer lock-free nodes live inside audited `unchecked` blocks with
  immutable-node/retirement-list ownership and TSan-clean stress coverage;
  pointer/string/callback FFI remains deferred (RFC
  [0004](0004-ffi-contract.md)).

## Proof obligations and tests

Invariants: references/buf/Thread cannot cross an ordinary spawn boundary
(`E0332`; scoped borrows only under §10.9); moved handles/threads cannot be
reused (`E0401`); a guard unlocks exactly once across scope exit/return/`?`/
move/temporary; channel close wakes and drains without sending; generic
payloads obey Send/Copy/move/drop bounds; ordered atomics/CAS/fences map to
C11 orderings with supported operations validated (`E0373`); select chooses
only ready arms with deterministic single-thread rotation and no lost wakeup
(`E0372`); scoped threads join in spawn order on all exits; stackful async tasks follow
FIFO/worker semantics, suspend/resume correctly, and keep cooperative
cancellation; timer/timeout/cancellation-aware waits wake promptly; Send/Share
marker impls honor sound opt-in/opt-out coherence (`E0439`/`E0440`) and bounds;
thread-local state/templates are per-thread and allocator hooks route/free
consistently; raw-pointer lock-free nodes are ABA-free via immortal-until-
destroy nodes; wait/wake and raw-pointer builtins require `unchecked`
(`E0350`/`E0368`) and never disable runtime checks; no safe-code data race;
traps in threads preserve process-wide exit/output behavior.

* Conformance: `tests/conformance/concurrency/atomic_ops.agr`,
  `chan_basic.agr`, `chan_close_worker.agr`, `chan_multiple.agr`,
  `chan_producer.agr`, `copy_handles.agr`, `detach_basic.agr`,
  `guard_sync.agr`, `mutex_basic.agr`, `spawn_deep_send.agr`,
  `spawn_join_order.agr`, `spawn_move.agr`, `spawn_nested_send.agr`,
  `trap_in_thread.agr`, `tests/conformance/stdlib/os_channels.agr`.
* Extension conformance: `tests/conformance/concurrency/generic_payloads.agr`,
  `generic_mutex.agr`, `generic_atomic.agr`, `atomic_orderings.agr`,
  `chan_select.agr`, `select_closed_default.agr`, `scoped_threads.agr`,
  `async_tasks.agr`, `async_cancel.agr`, `unsafe_wait_wake.agr`,
  `send_share_opt_in.agr`, `thread_local_state.agr`, `thread_local_alloc.agr`,
  `stackful_tasks.agr`, `stackful_yield.agr`, `task_timers.agr`,
  `task_work_stealing.agr`, `raw_pointer_atomics.agr`, `lockfree_nodes.agr`,
  and `lockfree_stress.agr`.
* Negative diagnostics: `e0331_discard_thread.agr`, `e0331_spawn_builtin.agr`,
  `e0331_spawn_nonvoid.agr`, `e0332_spawn_buf_enum_payload.agr`,
  `e0332_spawn_buf_field.agr`, `e0332_spawn_generic_buf.agr`,
  `e0332_spawn_nested_buf.agr`, `e0332_spawn_ref.agr`,
  `e0332_spawn_thread_arg.agr`, `e0401_double_join.agr`,
  `e0401_thread_move.agr` under `tests/conformance/concurrency/`, plus
  `e0332_chan_payload_buf.agr`, `e0343_atomic_payload_str.agr`,
  `e0349_mutex_payload_drop.agr`, `e0350_atomic_wait_outside_unchecked.agr`,
  `e0351_*`, `e0331_detach_in_scope.agr`,
  `e0331_scoped_spawn_inner_local.agr`, `e0332_scoped_spawn_non_share.agr`,
  `e0361_select_*.agr`, `e0362_atomic_*.agr`,
  `e0363_send_opt_out_bound.agr`, `e0368_raw_alloc_outside_unchecked.agr`,
  `e0439_*.agr`, `e0440_send_conflict.agr`, and `e0441_*.agr` under
  `tests/conformance/diagnostics/`, plus `e0332_send_opt_out.agr` and
  `e0332_scoped_share_opt_out.agr` under `tests/conformance/concurrency/`.
* TSan and sanitizers: `make tsan-test` runs `tests/run-tests.sh --native
  -run 'concurrency/' build/tsan/aegir` under `-fsanitize=thread`;
  `make CONFIG=asan test` runs the full conformance/FFI/security suites under
  ASan/UBSan; `make property`/`make mutation`/`make fuzz` cover parity,
  diagnostics, traps, and bytecode/verifier paths. The coverage record is in
  [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety baseline".
* Benchmarks: `benchmarks/threads` and startup/runtime budgets are enforced
  by `make bench-strict` (`spec/budgets.toml`); lock/guard overhead must stay
  within the production C/Rust tolerances.

## Alternatives considered

* **Async/M:N or green threads by default** — rejected: hidden scheduler and
  stack management would violate the deterministic no-hidden-runtime model;
  the accepted stackful `async` work-stealing executor is explicit opt-in
  (`task_set_workers`, default one worker, cooperative yield/preemption points,
  deterministic FIFO in single-worker programs).
* **Closures capturing caller locals** — rejected: creates lifetime/escape and
  Send complexity; spawned functions receive only evaluated, moved arguments.
* **Unrestricted shared mutable state** — rejected: communication is through
  synchronized handles, moved values, or explicit module globals (§06.14)
  whose scalar atoms use sequentially consistent accesses and whose
  non-scalar cells copy under an internal runtime lock; borrowing globals,
  reference globals, and drop-managed globals are restricted to
  single-threaded programs so no implicit shared alias escapes synchronously.
* **Generic payloads now** — accepted conservatively: channels/mutexes take
  Send non-drop Copy or move-only payloads, atomics accept only scalar bool/
  integer payloads, payload drop types stay rejected (`E0349`), and generic
  instances reuse the interning type table/cache keys, keeping runtime
  representation explicit and bounds checkable.
* **Lock-free/unsafe structures in safe syntax** — rejected: raw allocation
  and pointer-level atomics live inside audited `unchecked` blocks with
  proofs/waivers and TSan coverage; `stdlib/collections/lockfree` wraps them
  behind annotated sites while ordinary safe code uses channels/mutexes/
  atomics.
* **Automatic RAII guard via language builtin** — rejected: `MutexGuard` is an
  ordinary `stdlib/sync` type built on the accepted `drop` semantics, keeping
  the language surface small.

## Compatibility and migration

The base model introduced no keywords: `chan`, `mutex`, `atomic` are builtin
type keywords and `Thread` is a predeclared identifier. The concurrency
extension reserves three keywords - `select`, `scope`, and `async` - so
existing identifiers with those names require renaming (see
[`docs/guide/migration/0.6.0-m6.md`](../guide/migration/0.6.0-m6.md));
`await`, `chan_recv`/`chan_send`/`default`, and the builtin names remain
contextual/builtin identifiers. `spawn`/`join`/`detach` and existing
`chan_*`/`mutex_*`/`atomic_*` builtins are unchanged (bare `chan`/`atomic`
remain `i64`; bare `mutex` stays payload-less). `stdlib/sync` (`MutexGuard`,
`mutex_guard`) is an additive stable module for plain `mutex`; generic
`mutex[T]` uses `mutex_get`/`mutex_swap`. `os_channel_*` remains deprecated
in favor of `chan_*` (`W0200`, `aegir fix --rule deprecated-item`).
`E0331`/`E0332`/`E0401` retain their codes; `E0372` (invalid select) and
`E0373` (invalid atomic ordering) append, and `E0350` also covers wait/wake
outside `unchecked`. Bytecode bumps to version 9 and runtime ABI to 6
(rebuild stale artifacts); the source model remains compatible with valid
M2–M5 concurrency programs aside from the three newly reserved identifiers.
Remaining deferred items (`deferred.concurrency_advanced`) require a future
RFC, spec/diagnostics/budget updates, and migration notes per
[`spec/compatibility.md`](../../spec/compatibility.md) §20 and
[`spec/version.md`](../../spec/version.md) §V.3.
