---
name: runtime-and-ffi
description: Implement the language runtime library and C FFI contract — startup/exit, traps and panics, allocator hooks, string/slice/collection primitives, librt ABI, @repr(c) FFI types, ownership across the boundary, and runtime tests. Use when writing runtime support code linked into compiled programs, defining ABI layouts, or exposing/consuming C APIs.
license: MIT
---

# Runtime and FFI

The runtime is the small host-language library linked into every compiled program (`src/runtime/`), plus the contract for calling C and being called from C. It must be lean, allocation-explicit, and dependency-free beyond libc/pthreads (or documented platform libs).

## Runtime design

- **Split:** `src/runtime/` (linked into generated programs, no compiler headers) vs `stdlib/` (written in the language). Runtime exposes only primitives the language cannot express: startup, traps/panics, allocator, slicing/string helpers, atomics/thread/channel primitives, and ABI glue. Everything expressible in the language belongs in `stdlib/`.
- **Startup/exit:** `rt_start(argc, argv, envp, main_fn)` converts args to language values, calls `main`, flushes panic output, returns the exit code. No runtime init loops, no GC, no global locks. `--release` startup measured against C hello-world baseline.
- **Traps and panics:** deterministic, documented behavior. Bounds/overflow/divide-by-zero/`unreachable` call `rt_trap(code, span)` → message with diagnostic code, source location (if debug info present), stack trace via runtime symbolization (`debug-info-and-tooling`), exit code per spec; optional backtrace on env var/flag. Never `abort()` without a message; never continue after a trap. Contracts (`contracts-and-proofs`) use runtime checks in debug via the same trap path with distinct codes.
- **Allocator hooks:** default malloc/free wrapper checked for NULL and overflow (`c-best-practices`); `set_allocator` for embedding/tests; debug counters (allocs/frees/bytes) for tests and benchmarks; no hidden allocation in sliced/string borrow operations. `malloc(0)` handled. Thread-safe default allocator.
- **Strings/slices/values:** shared layout constants from `ir-and-bytecode` (`Slice {ptr,len}`, `String {ptr,len,cap}` or immutable string per spec); helpers check lengths with overflow checks (`rt_concat`, `rt_slice_check(lo, hi, len)` returns trap/report on OOB). UTF-8 operations validate bounds; never assume NUL termination on untrusted strings; `rt_cstr` helper only where FFI requires it with explicit copy.
- **Concurrency primitives:** OS-thread spawn/join, mutex/condvar, atomic wrappers, channel queue primitive (bounded/unbounded per `spec/concurrency`); no global scheduler lock in default path; single-threaded programs link/initialize nothing heavy (lazy or no init).
- **No undefined behavior**, no signed overflow in runtime code, all sizes use `size_t` with checked math. Runtime code follows `c-best-practices` and is covered by ASan/UBSan tests.

## ABI and FFI contract

- **`librt` ABI is public and versioned** (`rt.h` plus ABI version constant); generated code and runtime ships as one unit. Document calling convention, struct layouts, error/trap convention, and ownership transfer in `docs/internals/abi.md` / `spec/ffi.md`.
- **FFI declarations:** `extern "C"`/`@extern(c)` functions with explicit `@repr(c)` structs, pointer types, and C type mapping table (`int` ↔ `i32`/`i64` by platform-size rule, `size_t`, `char*` ↔ `*u8`, strings passed explicitly as ptr+len or via NUL-terminated helper with documented copy). No implicit conversion that hides allocation.
- **Ownership across the boundary is explicit:** documented per function whether the callee takes ownership (and with which allocator/free), borrows for the call only, or returns owned memory; safe wrappers in stdlib/FFI modules required; raw `extern` calls require an `unchecked` context or proof/invariant (`ownership-and-memory-model`).
- **Callbacks/threads:** C calling back into language requires the exact calling convention and unwind/trap behavior (a trap in a callback crossing C frames: document whether it aborts or unwinds; default abort/exit with message). Foreign threads entering language code must use documented entry shim; no thread-local assumptions without per-thread init.
- **No varargs/struct-by-value surprises:** restrict FFI signatures to a documented subset; verify with C interop tests compiled by `cc` using the same headers and struct `_Static_assert`s.
- **Security:** no `system`/`popen`/shell from runtime, validate lengths/pointers before dereference in runtime helpers, limits on stack traces, safe formatting.

## Tests

- Unit tests for every `rt_*` helper (empty, max, overflow, OOB slice, UTF-8 invalid, allocator NULL injection). Fuzz the untrusted-input helpers. ASan/UBSan clean.
- ABI tests: a small C test program includes generated header + `rt.h` and calls language exports / supplies callbacks; layout `_Static_assert`s compare C `sizeof/offsetof` with language `@repr(c)` and runtime structs.
- Weak-symbol check: release language binary must not reference dev-VM or compiler symbols; `nm`/link test in CI.
- Startup/exit and trap output golden tests across debug/release; benchmarks for hello-world startup/footprint vs C baseline; allocator counters asserted in tests that hot paths do zero allocations.

## Checklist

- [ ] Runtime only contains language-unexpressible primitives; stdlib stays in `stdlib/`.
- [ ] Every runtime helper validates lengths/pointers; overflow-checked; ASan/UBSan clean; fuzzed where input-facing.
- [ ] Trap path prints code+span and uses spec exit code; stack trace works with debug info.
- [ ] `rt.h` ABI documented + versioned; `docs/internals/abi.md` matches implementation.
- [ ] FFI types/ownership documented, safe wrappers required, `unchecked`/proof for raw calls, C interop tests compile and pass.
- [ ] No hidden allocation/locks/GC in release startup path; startup benchmark within C baseline tolerance.
