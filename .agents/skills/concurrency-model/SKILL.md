---
name: concurrency-model
description: Design and implement the concurrency model of a new language — OS-thread spawn/join, ownsership-checked Send/Share, channels, mutex/RwLock/atomics, race freedom by construction, and TSan-tested runtime/channel primitives. Use when adding or changing concurrency syntax, thread primitives, shared-state rules, channel semantics, or race-freedom checks.
license: MIT
---

# Concurrency Model

Goal: race-free by construction in safe code, C/Rust-level performance, no hidden global scheduler. Default model is **1:1 OS threads** with message passing and lock-free atomics; anything else (M:N, async) is an explicit opt-in library/feature and spec change.

## Semantics (spec first — `spec/concurrency.md`)

- **Threads:** `spawn(func() { ... })` returns a `JoinHandle[T]`; `join()` consumes the handle and returns `Result[T, ...]`/`T` per spec; detached threads explicit (`detach`). Closure capture follows ownership: `move` transfers ownership into the thread; borrows of caller locals are rejected unless scoped threads (`thread.scope(|s| ...)` joins before returning) are in the spec. No thread leaks from the language's own runtime; OS thread creation failure returns an error, not abort.
- **Send/Share rules:** types are `Send` (safe to transfer) and `Share` (safe to alias across threads: `Sync` equivalent) derived structurally: primitives/immutable values/`Mutex[T]`/`Atomic[T]` are Share; `RefCell`-like/raw pointers/`unchecked` types are not; `Rc`/non-atomic refs are never Send/Share; `Arc`/atomics are. Auto-derive + explicit opt-out/unsafe impl in `unchecked` with proof. Compiler rejects spawning a non-Send capture and sharing non-Share data with dual spans ("captured here", "requires Share").
- **Channels:** `chan T` (or `Sender[T]`/`Receiver[T]`); semantics specified for capacity (unbounded/bounded(n)), `send`/`recv` blocking rules, closed-channel behavior (send→error, recv drains then end marker), and select/multiplexing if in spec. Prefer copy/move of `T` on send (`T: Send`); sending shared data requires `Arc`/`Share`; no hidden buffering. `Drop` closes channel deterministically.
- **Mutex/RwLock/Atomic:** RAII guards (`lock()` returns `MutexGuard[T]`, deref-mut; no manual unlock) — poisoning policy specified (recommend: lock returns `LockResult`; no silent poison propagation in release; debug asserts). `Atomic[T]` with explicit memory ordering (`SeqCst` default? spec must pick default and require explicit orderings on relaxed ops; banned unsafe patterns documented). No implicit locking anywhere; compiler inserts no synchronization in safe code except through these types.
- **Memory ordering contract:** if atomics expose explicit orderings, define each (acquire/release/seq_cst/relaxed) in spec and test with litmus-style concurrency tests; default API should encourage safe patterns (message passing, mutex) over raw atomics. `unchecked` needed for lock-free custom algorithms, with proof/invariant and TSan/litmus tests.
- **No data races** in safe code: this is enforced by ownership (`&mut` exclusivity across threads via Send/Share) + the type system, not by runtime checks (runtime has no race detector in release; debug TSan build is the gate). Unchecked blocks crossing threads require waiver per `ownership-and-memory-model`.

## Runtime implementation (`src/runtime/`)

- Wrappers over `pthread` (POSIX first): `rt_thread_spawn/join/detach`, mutex/condvar (`PTHREAD_MUTEX_NORMAL` with checked lock result, init once, no hidden global init), atomics via C11 `<stdatomic.h>` (or compiler intrinsics with `_Static_assert` sizes/alignment), channel queue with mutex+condvar initially (correctness first), tuned lock-free only with proof/litmus tests.
- Thread handle/join state machine: join twice = compile error via move semantics; runtime asserts on debug if state corrupt. Panic/trap in a thread: unwind policy specified (recommend: unwind to thread boundary, capture payload in `JoinHandle` result, thread prints nothing by default; process aborts only on main thread policy/flag). C unwind across generated C frames must work or be explicitly disabled — align with `runtime-and-ffi` ABI.
- No thread-local GC, no global scheduler mutex on the hot path. Channel/mutex allocation sizes and alignment asserted against language layouts. Single-threaded program: no runtime thread init.
- Stack sizes: default per spec, builder API explicit; avoid large stack captures (compiler warns/lowers large captures to heap explicitly, not hidden).

## Tests and gates

- `tests/conformance/concurrency/`: spawn/join results, move capture, scoped threads, channel cases (bounded blocking, close behavior, multiple producers/consumers), mutex guard drop-unlock, RwLock, atomics each ordering behavior where testable, panic-in-thread result, double-join rejected at compile time with diagnostic golden, non-Send capture rejected, `Rc` across threads rejected.
- **TSan concurrency suite** (`make tsan-test`, plus TSAN in CI): hammer channel/mutex/atomic primitives and conformance programs; zero reports. TSan builds are separate from ASan (`makefile` skill).
- Litmus/relaxed-memory tests for any exposed ordering beyond seq_cst; lock-free structures require model-checked/litmus tests and a documented proof/invariant.
- Stress tests with thread-count scaling (producers/consumers, close races, join/detach), timeouts bounded; benchmark throughput and latency vs C pthread baseline (`lang bench`, channel/thread benchmark).
- Fuzz/deadlock checks: channel tests with randomized schedules where feasible; guard against lost wakeups (condvar predicate loops tested).

## Checklist

- [ ] `spec/concurrency.md` defines Send/Share derivation, capture rules, channel close/blocking, mutex poisoning, atomic orderings, trap-in-thread policy.
- [ ] Compiler rejects non-Send/Share operations with dual-span registered diagnostics + goldens.
- [ ] Runtime primitives correct on error paths (thread create fail, channel closed, poisoned lock); ASan/UBSan/TSan clean.
- [ ] No hidden global lock/init in single-thread path; benchmark vs pthread baseline within tolerance.
- [ ] Panic/trap-in-thread path specified + tested; no unwinding into C without documented support.
- [ ] Any lock-free/unchecked concurrency has proof/invariant + litmus/stress tests.
