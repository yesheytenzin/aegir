# 0006: Concurrency Payloads, Guards, and the Threading Model

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `types.concurrency_handles`, `concurrency.channels`, `concurrency.mutex`, `concurrency.atomic`, `concurrency.threads`, `concurrency.send_share`, `concurrency.raii_guard`, `syntax.spawn_expr`; deferred row `deferred.concurrency_ext`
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
`spec/07-memory.md`/`spec/runtime.md` rules, and records deferred generic
payloads, scoped threads, and async/M:N scheduling.

## Motivation

Production programs need safe multithreading without data races in safe code.
The accepted model already provides OS-thread execution, recursive `Send`
eligibility, move-only handles that prevent double join/use-after-move, close/
drain channel semantics, sequentially consistent atomics, deterministic RAII
mutex unlocking, and process-wide trap behavior across VM/reference/native with
a TSan conformance gate. This RFC fixes the accepted threading/ownership
contract so future generic payloads, scoped threads, or async runtimes cannot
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
  fields/payloads are recursively `Send`. `Thread`, `buf`, and references
  `&T`/`&mut T` are not Send (`E0332`); borrows never cross threads.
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
   Generic payloads, select, and explicit ordering extensions are deferred.
5. **Mutexes and atomics.** `mutex` and `atomic` are Copy Send/Share handles.
   `mutex_create() -> mutex`; `mutex_lock(mutex)` blocks until acquired (locks
   are not reentrant); `mutex_unlock(mutex)` releases. `atomic_create(i64) ->
   atomic`; `atomic_load(atomic) -> i64` and `atomic_store(atomic, i64)` are
   sequentially consistent; `atomic_add(atomic, i64) -> i64` atomically adds
   and returns the previous value, wrapping modulo 2^64 without trapping
   `R0002`; `atomic_cas(atomic, expected, desired) -> i64` replaces when equal
   and returns the observed value. Sequential consistency is the only exposed
   ordering; relaxed/acquire/release, generic payloads, and a thread-local
   allocator remain deferred.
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

### Deferred items and open policy decisions

Explicitly **not accepted** today (`deferred.concurrency_ext` in
[`spec/features.toml`](../../spec/features.toml); §00.6; production-plan
Phase 1 item 7): generic `chan[T]`/`mutex[T]`/`atomic[T]` payloads,
non-`seq_cst` atomic orderings, channel select, scoped threads, Send/Share
opt-out/implementation traits, unsafe lock-free data structures, thread-local
state, a thread-local allocator, and async/M:N scheduling. Async/M:N remains
an opt-in library/feature (never default core syntax); tracing GC/macros/
async core syntax are post-1.0 deferrals in the production scope. Policy
decisions requiring maintainer sign-off before future RFCs:

* Generic payload design: type-parameter count/forms, whether payloads are
  Copy-only or move/drop-managed, blocking/close semantics on generic
  channels, and caching/monomorphization interaction (RFC
  [0005](0005-generics-traits.md)).
* Scoped threads: borrow lifetimes across thread boundaries, stack-join
  semantics, and interaction with the lexical borrow model in RFC
  [0001](0001-ownership-lifetimes-drop.md).
* Channel ordering/select: an explicit ordering guarantee (for example FIFO
  beyond buffered delivery) and select/close rules should be stated
  normatively when payload/select work is designed; current normative text
  specifies blocking, buffer, close, and drain behavior.
* Atomic ordering set (acquire/release/relaxed naming and guarantees), Send/
  Share opt-out rules/traits, and the unsafe lock-free boundary (must use
  `unchecked` with audit/waiver, RFC [0002](0002-slices-pointers-unchecked.md)).
* Async/M:N runtime/API shape, executor/allocator placement, and FFI callback
  thread-entry rules (RFC [0004](0004-ffi-contract.md)).

## Proof obligations and tests

Invariants: references/buf/Thread cannot cross a spawn boundary (`E0332`);
moved handles/threads cannot be reused (`E0401`); a guard unlocks exactly once
across scope exit/return/`?`/move/temporary; channel close wakes and drains
without sending; atomics are sequentially consistent; no safe-code data race;
traps in threads preserve process-wide exit/output behavior.

* Conformance: `tests/conformance/concurrency/atomic_ops.agr`,
  `chan_basic.agr`, `chan_close_worker.agr`, `chan_multiple.agr`,
  `chan_producer.agr`, `copy_handles.agr`, `detach_basic.agr`,
  `guard_sync.agr`, `mutex_basic.agr`, `spawn_deep_send.agr`,
  `spawn_join_order.agr`, `spawn_move.agr`, `spawn_nested_send.agr`,
  `trap_in_thread.agr`, `tests/conformance/stdlib/os_channels.agr`.
* Negative diagnostics: `e0331_discard_thread.agr`, `e0331_spawn_builtin.agr`,
  `e0331_spawn_nonvoid.agr`, `e0332_spawn_buf_enum_payload.agr`,
  `e0332_spawn_buf_field.agr`, `e0332_spawn_generic_buf.agr`,
  `e0332_spawn_nested_buf.agr`, `e0332_spawn_ref.agr`,
  `e0332_spawn_thread_arg.agr`, `e0401_double_join.agr`,
  `e0401_thread_move.agr` under `tests/conformance/concurrency/`.
* TSan and sanitizers: `make tsan-test` runs `tests/run-tests.sh --native
  -run 'concurrency/' build/tsan/lang` under `-fsanitize=thread`;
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
  async/M:N remains an opt-in library/feature.
* **Closures capturing caller locals** — rejected: creates lifetime/escape and
  Send complexity; spawned functions receive only evaluated, moved arguments.
* **Unrestricted shared mutable state** — rejected: communication is through
  synchronized handles, moved values, or explicit module globals (§06.14)
  whose scalar atoms use sequentially consistent accesses and whose
  non-scalar cells copy under an internal runtime lock; borrowing globals,
  reference globals, and drop-managed globals are restricted to
  single-threaded programs so no implicit shared alias escapes synchronously.
* **Generic payloads now** — deferred: `i64`-only channels/atomics and raw
  mutexes are simple and cover the current stdlib; generic payloads need
  Copy/move/drop and monomorphization-interface decisions.
* **Lock-free/unsafe structures in safe syntax** — rejected: any such future
  surface belongs inside `unchecked` with proofs/waivers and TSan coverage.
* **Automatic RAII guard via language builtin** — rejected: `MutexGuard` is an
  ordinary `stdlib/sync` type built on the accepted `drop` semantics, keeping
  the language surface small.

## Compatibility and migration

No new keywords are introduced: `chan`, `mutex`, `atomic` are existing
builtin type keywords; `Thread` is a predeclared type identifier (not a
keyword). `spawn`/`join`/`detach` and builtins are unchanged. `stdlib/sync`
(`MutexGuard`, `mutex_guard`) is an additive stable module; `os_channel_*`
remains deprecated in favor of `chan_*` (`W0200`, `lang fix --rule
deprecated-item`). `E0331`/`E0332`/`E0401` retain their codes; no new
diagnostics or traps are added by the guard. The model is source-compatible
with prior M2–M5 concurrency programs and preserves the compatibility corpus.
Deferred generic payloads/scoped threads/async remain rejected, and adding
them later requires a new RFC, spec/diagnostics/budget updates, and migration
notes per [`spec/compatibility.md`](../../spec/compatibility.md) §20 and
[`spec/version.md`](../../spec/version.md) §V.3.
