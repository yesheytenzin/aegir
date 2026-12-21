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
  `u32`, `u64`, `str`, `chan`, `mutex`, `atomic`, and user structs/enums whose
  fields/payloads are recursively Send. Reference types (`&T`/`&mut T`),
  `Thread`, and `buf` are **not Send**. Because references are not Send, a borrow can
  never cross a thread boundary.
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

`chan` is a Copy handle type carrying `i64` messages.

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

Sequential consistency is the only atomic ordering exposed (both for the
`atomic` handle builtins and for mutable module globals, §06.14); relaxed/
acquire/release orderings, generic payloads, channel select, and a thread-local
allocator remain deferred. RAII mutex guards are provided by `stdlib/sync`
(§10.5).

## §10.4 Traps and process behavior in threads

A trap in any thread (including a spawned worker) has the process-wide
behavior of §08.2: standard output is flushed, exactly one trap line is written
to standard error, and the process exits with code `101`. Threads are never
unwound across C frames; `join` has no error/panic result in M2. Printing
builtins are serialized per call so concurrent prints do not interleave inside
a single write.

`lang build`/`lang run --release` generate native calls to the runtime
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
  generic channel/mutex/atomic payloads and scoped threads remain deferred.
