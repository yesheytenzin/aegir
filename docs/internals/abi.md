# Aegir runtime and FFI ABI (M3)

This page documents the `librt` public ABI, the layout contract, and the C FFI
boundary. Normative details are in [`spec/runtime.md` §12.4](../../spec/runtime.md),
[`spec/ffi.md`](../../spec/ffi.md), and [`spec/concurrency.md`](../../spec/concurrency.md).
The public header is [`src/runtime/rt.h`](../../src/runtime/rt.h).

## Versioning

`AEGIR_RT_ABI_VERSION` is `2` in M3 (bumped from 1 in M2 for the trap-report
and frame API). Generated C asserts `_Static_assert(AEGIR_RT_ABI_VERSION ==
2u, ...)`; compiler and runtime ship as one unit. Runtime code includes only
libc/pthread/C11 standard headers and never compiler headers; generated code
links `librt.a` (or compiles `rt.c`) and does not include VM/compiler symbols.

## Startup, exit, and traps

* Generated C defines `int main(int argc, char **argv)`; it discards args (no
  language `argv` yet), calls the generated `i32 main` function, masks its
  result with `0xFF`, and returns. There is no VM/interpreter init, no GC, and
  no global scheduler.
* Generated functions call `rt_frame_enter(name, file)` at entry and
  `rt_frame_leave()` before returns (including early returns), and call
  `rt_set_loc(file, line, col)` before source-located instructions. Frames live
  in a fixed `_Thread_local` array (cap 32 preserved frames; overflow reported
  as `... N more frames`) and depth is bounded at 1024 (`R0003`). `main` and
  spawned workers are activation 1; builtins and `extern` calls are not user
  activations. `#line <line> "<file>"` directives precede generated statements
  and `cc` is invoked with `-g` for debugger mapping.
* Traps call `rt_trap(RtTrap)` / `rt_trap_detail` / `rt_trap_report`: flush
  stdout, acquire the I/O mutex, write `runtime error[R####]: <message>\n`
  followed by `  at <file>:<line>:<col> in <func>\n` frames
  innermost→outermost (capped), then `_Exit(101)`. `R0001` distinguishes
  division vs modulo; `R0004` is thread creation failure; `R0005` is the
  VM-only extern-call trap; `R0006`–`R0009` are contract failures. Reports use
  a fixed buffer (no heap allocation on the unwind path).

## Printing and output

`rt_print_i32/i64/u32/u64/str/bool/nl` format exactly per `spec/04.4` and call
`rt_write_stdout`, which retries `EINTR`/short writes and serializes each write
under one mutex. `rt_write_stderr` uses the same mutex. Print calls never
allocate. `str` output is length-delimited and preserves embedded NUL bytes.

## Arithmetic helpers

`rt.h` provides `static inline` helpers emitted by codegen:

| Helper family | Semantics |
|---|---|
| `rt_add/sub/mul/neg_i32/i64` | exact signed arithmetic; trap `R0002` on overflow / `min` negation |
| `rt_div/mod_i32/i64` | truncating division/remainder; trap `R0001` on zero, `R0002` on `min / -1` and `min % -1` |
| `rt_div/mod_u32/u64` | unsigned division/remainder; trap `R0001` on zero; never `R0002` |
| `rt_bits_i32/i64` | bit-preserving cast helper (`memcpy` via `uint*` bits) |

Unsigned `+ - *` are emitted as C unsigned wrapping operations. All helpers
are inline so the system C compiler optimizes hot paths while preserving trap
semantics.

## Allocator hooks and counters

`rt_set_allocator(alloc_fn, free_fn, ctx)` installs custom hooks under a mutex
(default malloc/free wrapper). `rt_alloc(0)` returns a non-NULL 0-byte
allocation; `rt_calloc` rejects multiplication overflow; `rt_alloc_checked`
traps `R0000` on failure. `rt_alloc_count`, `rt_free_count`, and
`rt_alloc_bytes` are thread-safe counters for tests/benchmarks. Runtime
concurrency objects use direct internal allocation and are kept reachable from
a static registry until process exit so ASan/LSan sees no unreachable leaks
and no use-after-free is possible without destructors.

## String/slice helpers

`rt_slice_checked(lo, hi, len, out_lo, out_hi)` validates `0 <= lo <= hi <=
len` without overflow; `rt_cstr(dst, cap, src, len)` copies length-delimited
bytes and NUL-terminates only when `cap >= len + 1` (never assumes NUL
termination; no hidden allocation). These helpers are unit-tested and part of
the public runtime ABI even though M3 source syntax has no slices/pointers.

## Concurrency primitives

* `RtChan *rt_chan_create(int32_t capacity)` (`<=0` unbounded, `>0` bounded
  ring), `rt_chan_send/recv/close` implement blocking semantics with
  `pthread_mutex_t` + two condition variables, predicate loops, close
  broadcast, and drain-before-false. Unbounded queue nodes are freed on pop;
  channel structs/rings stay reachable.
* `RtMutex` wraps `pthread_mutex_t` (non-recursive); `rt_mutex_lock/unlock`
  check pthread return codes and trap R0000 on impossible corruption.
* `RtAtomic` is `_Atomic uint64_t` with `memory_order_seq_cst`; signed values
  convert bit-preservingly via `memcpy`, so `atomic_add` wraps modulo 2^64
  without signed C overflow UB. `rt_atomic_cas` returns the observed value.
* `RtThread` wraps `pthread_t` with state checks; `rt_thread_spawn(entry,arg)`
  creates a 1:1 OS thread and traps `R0004` on failure; `rt_thread_join/detach`
  validate single-use state. Runtime resources are registered in a reachable
  static list for process lifetime (no destructors in M3).

## Memory layout (LP64)

| Type | Size | Align | Notes |
|---|---|---|---|
| `bool` | 1 | 1 | C `bool` |
| `i32`/`u32` | 4 | 4 | C `int32_t`/`uint32_t` |
| `i64`/`u64` | 8 | 8 | C `int64_t`/`uint64_t` |
| `str` | 16 | 8 | `const uint8_t *ptr` at 0, `uint32_t len` at 8, 4 pad |
| `chan`/`mutex`/`atomic`/`Thread`/ref | 8 | 8 | opaque pointer |
| `struct` | padded | max field | fields in declaration order, natural alignment |
| `enum` | padded | max(4, max payload field) | `uint32_t tag` at 0; union of variant payload structs at `align_up(4, union_align)`; empty variant payload struct has 1-byte dummy |

`ir/layout.c` computes these values; the C emitter emits matching typedefs and
`_Static_assert(sizeof/offsetof)` checks (for `sizeof`, struct field offsets,
enum size and tag offset). Unit tests assert the layout formulas and FFI C
interop tests use `_Static_assert` on the C helper's struct layout.

## FFI contract

`extern "C" Type name(Type param, ...);` declarations are emitted as C
`extern` prototypes with the exact symbol name. Allowed M3 types: `void`
(return only), `bool`, `i32`, `i64`, `u32`, `u64`, and flat structs composed
only of `bool`/integers. Passing/returning is by value (System V LP64 C ABI
handled by the host compiler). No pointers, `str`, references, handles,
`Thread`, enums, varargs, callbacks, or ownership transfer are accepted
(`E0330`); therefore calls transfer no ownership and are safe from safe code.
Native code links host symbols via `lang build --link`; the VM/reference
interpreter trap `R0005` when executing an extern call. C-to-Aegir exports and
callbacks remain deferred beyond M3. M3 `lang verify` records every `extern "C"` declaration as a waiver (rejecting unjustified/non-value-only waivers).
