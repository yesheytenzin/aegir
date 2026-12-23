# Aegir runtime and FFI ABI (M5)

This page describes the M5 native ABI. Normative rules are in
[`spec/ffi.md`](../../spec/ffi.md) §11 and
[`spec/runtime.md`](../../spec/runtime.md) §12.

`AEGIR_RT_ABI_VERSION` is `7` (ABI 7 adds stackful task/timer, raw-pointer
allocation/atomic, runtime TLS-slot, and per-thread allocator entry points;
ABI 6 added typed/generic concurrency runtime entry points: generic channel
payload bytes/try/select, payload mutex get/swap, ordered atomics/fence/wait/wake,
scope frames, the FIFO M:N task scheduler, and additive typed-exception
frame/thread-exception helpers (`rt_exc_frames`, `rt_thread_*` exception
transfer); ABI 5 added the float runtime/formatting helpers and canonical
`print_f32`/`print_f64` output; ABI 4 added the M5 file/argument runtime entry
points for strings/buffers/arrays/allocator hooks and expanded trap codes).
The ABI version is compiled into `librt.a` and emitted C; mismatches
are rejected at link time by a static assertion in generated C and at runtime
by `rt_abi_check`.

## Value layout

| Aegir type | C representation | Alignment / size |
|---|---|---|
| `void` | `void` (return only) | n/a |
| `bool` | `uint8_t` holding `0`/`1` | 1 |
| `i32`/`u32` | `int32_t`/`uint32_t` | 4 |
| `i64`/`u64` | `int64_t`/`uint64_t` | 8 |
| `f32` | `float` (IEEE-754 binary32) | 4 |
| `f64` | `double` (IEEE-754 binary64) | 8 |
| `str` | `ag_str { const uint8_t *ptr; uint32_t len; }` | 16 (8-align) |
| `chan`, `chan[T]`, `mutex`, `mutex[T]`, `atomic`, `atomic[T]`, `buf` | pointer/handle-sized `RtChan *`/`RtMutex *`/`RtAtomic *`/`RtBuf *`; payload stored in runtime object (opaque bytes/VM value) | 8 |
| `T[N]` | C array member `T f[N]` | element alignment |
| struct | fields in source order with C padding | C-compatible |
| enum | `int32_t` tag + anonymous union of payload structs | C-compatible |
| recursive aggregate (inhabited cycle) | pointer-sized owned box to the aggregate body (`typedef struct ag_ty_N *ag_ty_N`) | 8 (body laid out with recursive fields as 8-byte pointers) |
| generic instances | monomorphized concrete layouts | as concrete types |
| `&T`/`&mut T` | pointer to value (parameters only) | 8 |
| `&[T]`/`&mut [T]` | `ag_slice { void *ptr; uint64_t len; }` fat pointer | 16 (8-align) |
| `*T`/`*mut T` | nullable `void*`/typed machine pointer (represented in the `ptr` slot) | 8 (8-align) |
| `fn(T...) -> R` | `ag_fn { void (*invoke)(void *env, const void *const *args, void *ret); void *env; }`; closure env is a tracked process-lifetime allocation (null for named functions) | 16 (8-align) |

String bytes are stored in a process-lifetime/allocated buffer with explicit
length; `str` values are immutable views. Arbitrary string bytes (including
NUL) are valid; `rt_str_eq` compares lengths+bytes; `rt_str_cmp` compares
unsigned bytes lexicographically (shorter prefix first); `rt_str_byte`/`s[i]`
return `0..255` at a byte offset (out-of-range traps `R0011`). Interpolated
string literals `$"..."` lower to `str_from` (canonical or packed-spec
formatting into one exact-length fresh buffer) plus `str_concat` calls, with
total length bounded at 65,535 bytes (`R0013` otherwise). The `str_from`
imm carries the packed `FormatSpec` (0 = canonical default); the format helpers
below are additive (introduced in ABI 5; current ABI is 7).

## Runtime symbols (ABI 7)

Stable exported `librt` entry points include checked arithmetic helpers
(`rt_add_i32`, `rt_div_i64`, ...), FFI ownership/string helpers (`rt_ffi_alloc`/`rt_ffi_free`/`rt_ffi_strlen`/`rt_ffi_str_copy`/`rt_ffi_str_to_cstr`, additive symbols introduced in ABI 6 and present in ABI 7), inline shift helpers
(`rt_shl_i32`/`rt_shr_i64`, ...; out-of-range counts trap `R0002`), inline
IEEE float helpers (`rt_add_f32`/`rt_div_f64`/`rt_neg_f32`, bit constructors,
and total `rt_f32_to_i32`/`rt_f64_to_i32`/`rt_f32_from_f64` cast helpers;
never trap, canonical NaN results), casts,
traps (`rt_trap`, `rt_trap_at`),
trap frame/location registration (`rt_frame_enter`, `rt_frame_exit`,
`rt_set_loc`, `rt_set_trap_report_frames`), typed exception state/frame
snapshots and cross-thread delivery (`rt_exc_throw_str`, `rt_exc_throw_i64`,
`rt_exc_take`, `rt_exc_clear`, `rt_exc_pending`, `rt_exc_capture_frames`,
`rt_exc_set_frames`, `rt_exc_trap_uncaught`, `rt_thread_*` exception
transfer; additive ABI 6 surface), printing (`rt_print_i32`, `rt_print_f32`, `rt_print_f64`
with the shared `rt_format_bool`/`rt_format_i32`/`rt_format_i64`/
`rt_format_u32`/`rt_format_u64`/`rt_format_f32`/`rt_format_f64` helpers,
`rt_print_str`, `rt_print_nl`, `rt_eprint_*`), allocation/strings/buffers
(`rt_str_concat`, `rt_str_slice`, `rt_str_cmp`, `rt_str_eq`,
`rt_str_byte_fast`, `rt_str_from_i64`, `rt_str_from_bool`/`_i32`/`_i64`/
`_u32`/`_u64`/`_f32`/`_f64` canonical interpolation conversions,
`rt_str_fmt_bool`/`_i32`/`_i64`/`_u32`/`_u64`/`_f32`/`_f64`/`_str` format-spec
conversions and `rt_format_spec_*` non-allocating helpers, `rt_buf_new`,
`rt_buf_reserve`, `rt_buf_free`, `rt_slot_load`, `rt_slot_store`, `rt_alloc`,
`rt_box_alloc` (zeroed tracked box for recursive aggregate bodies, freed at
process exit; additive ABI surface, current ABI 7), `rt_slice_alloc`,
`rt_ptr_add`, `rt_ptr_check`),
concurrency (`rt_chan_*`, `rt_chan_create_typed`, `rt_chan_*_bytes`,
`rt_chan_try_*`, `rt_chan_is_closed`, `rt_select_*`, `rt_mutex_*`,
`rt_mutex_create_payload`, `rt_mutex_get`/`rt_mutex_swap`, `rt_atomic_*`,
`rt_atomic_create_typed`, `rt_atomic_*_ord`/`rt_atomic_fence_ord`,
`rt_atomic_wait`/`wake_one`/`wake_all`, `rt_scope_enter`/`track`/`exit`,
`rt_task_spawn`/`set_workers`/`cancel`/`cancelled`/`sleep_ms`, stackful task
timers/clock (`rt_clock_now_ms`, `rt_timer_after`/`expired`/`remaining_ms`/
`wait`, `rt_task_await_timeout`), raw allocation/pointer atomics
(`rt_raw_alloc`/`rt_raw_free`, `rt_ptr_addr`/`rt_ptr_from_addr`,
`rt_ptr_atomic_load`/`store`/`cas`/`add`), runtime TLS slots
(`rt_tls_create`/`get`/`free`), per-thread allocator hooks
(`rt_thread_allocator_set`/`get`/`reset`/`enable`/`active`/`count`/`bytes`),
`rt_thread_*`, `rt_thread_spawn`/`join`/`detach`/`yield`), global synchronization
(`rt_global_lock`/`rt_global_unlock`, `rt_atomic_load_f32`/`_store_f32`,
`rt_atomic_load_f64`/`_store_f64` for non-scalar cell locks and float-bit
atomic atoms; additive symbols introduced in ABI 6), and FFI argument/return bridging
helpers. `rt_abi_check(int version)` aborts/reports on mismatch. Allocator hooks and
counters stay ABI-compatible: the default no-hook fast path uses lock-free
C11 atomic counters; installing hooks serializes hook calls with the runtime
allocator mutex while preserving NULL/size/counter behavior.

## FFI (`extern "C"`)

C-compatible scalar, flat-struct, pointer, reference, slice, `str`, and
callback signatures are accepted (`E0330` otherwise). Rejected types are
`chan`/`mutex`/`atomic` handles, `Thread`, `buf`, enums, fixed arrays, `void`
parameters, and structs containing any non-FFI field; unknown names are
`E0303`; generic extern/export declarations are `E0202`. Aegir first-class
function values (`fn(T...) -> R`) are internal two-word `ag_fn { invoke, env }`
values and are not FFI-safe; `extern`/exported/generic functions are not Aegir
function values (`E0410`), and only raw C callback `fn(...) -> ...` types in
FFI/`@repr(c)`/local callback positions map to C function pointers.

| Aegir FFI type | C ABI representation | Layout |
|---|---|---|
| `bool` | `bool` (normalized `0`/`1`) | 1/1 |
| `i32`/`u32` | `int32_t`/`uint32_t` | 4/4 |
| `i64`/`u64` | `int64_t`/`uint64_t` | 8/8 |
| `f32`/`f64` | `float`/`double` | 4/4, 8/8 |
| `str` | `ag_str { const uint8_t *ptr; uint32_t len; }` (length-delimited borrowed bytes, arbitrary NULs) | 16/8 |
| `&T` / `*T` | `const T *` (nullable for `*T`; borrowed for `&T`) | 8/8 |
| `&mut T` / `*mut T` | `T *` | 8/8 |
| `&[T]` / `&mut [T]` | `ag_slice { void *ptr; uint64_t len; }` (element count, borrowed) | 16/8 |
| `fn(P...) -> R` | `R (*)(C_P...)` (nullable; `ag_cbtype_<TypeId>` typedef in headers) | 8/8 |
| flat/`@repr(c)` struct | fields in source order with C padding; recursive pointer fields allowed | C-compatible |

`*void`/`*mut void` map to `const void *`/`void *`. `@repr(c)` structure
fields may be scalars, `str`, pointers, references, slices, callbacks, or
nested flat structs; fixed arrays, non-C fields, and recursive value cycles
are `E0351`. Layout is asserted by `_Static_assert` in generated C and
headers. Pointers/slices/`str`/callbacks are borrowed/machine views with no
hidden ownership; allocator transfer is explicit through generated-header
helpers `ag_alloc`/`ag_free` and `ag_str_from_cstr`/`ag_str_from_cstr_copy`/
`ag_str_to_cstr` (backed by additive runtime helpers `rt_ffi_alloc`,
`rt_ffi_free`, `rt_ffi_strlen`, `rt_ffi_str_copy`, `rt_ffi_str_to_cstr`
introduced in ABI 6 and present in current ABI 7; `ag_alloc`/`ag_free` are
also exported by the runtime for direct Aegir `extern "C"` use).
C string rules: `ag_str` is arbitrary length-delimited bytes; `from_cstr`
borrows NUL-terminated C bytes; `from_cstr_copy` copies into process-lifetime
tracked storage (max 65,535 bytes; `R0013` on oversize/OOM); `to_cstr`
allocates a caller-owned NUL-terminated copy (`NULL` on embedded NUL/OOM;
release with `ag_free`).

Calls to extern/export signatures containing pointer/reference/slice/`str`/
callback types require a lexical `unchecked` block (`E0368`); value-only
scalar/flat-struct calls remain safe. Callback invocation and function-pointer
references also require `unchecked`. Native exports are emitted as C-ABI
wrappers under the exact C symbol forwarding to static internal Aegir
functions; Aegir callback function references use deterministic generated C
trampolines; C callback pointers are called through generated invoke helpers.
Callbacks use the exact C signature with no hidden user-data slot (pass
context explicitly), are synchronous/reentrant, run on the invoking thread
(including C-created pthreads with lazy runtime TLS), and cannot carry Aegir
exceptions (throwing exported/callback functions are `E0369`; wrappers trap
`R0015` defensively; null callback invocation traps `R0014`).

`extern` functions are called directly in native builds; in the VM they trap
`R0005` unless implemented as builtins. Host C links via
`aegir build --link <obj-or-lib>` passed to the C compiler driver without a
shell. `aegir verify` records every valid `extern` as a waiver with its
signature (and rejects unjustified waivers).

## Machine-level conventions

Generated C is pure C11 with no GNU extensions required. Aegir `main` returns
`i32`; the runtime `main` wrapper returns `(int)(value & 0xFF)`. The direct
native backend emits the same wrapper in machine code (calling
`rt_set_program_args`, hidden `__ag_init`/`__ag_fini`, checking pending
exceptions, and returning `value & 0xFF`). Evaluation is
strict left-to-right; short-circuit `&&`/`||` preserve side effects. Arrays
store elements inline; indexing computes `base + index * sizeof(T)` with a
bounds check. Struct copies are by-value C assignment; move-only values are
never copied by generated code. Trap paths flush stdout and write stderr
unbuffered before exiting 101.

## Direct native backend ABI (x86-64 and ARM64 Linux)

`--backend=native` emits SysV AMD64 or AAPCS64 machine code directly from the
verified bytecode v9 module and links with system `ld`, the system CRT objects
(`crt1.o`/`Scrt1.o`, `crti.o`, `crtn.o`), the dynamic linker, `libc`, and
optional `libpthread`, without invoking a C compiler or LLVM. Parameter and
return classification follows the C ABI for every Aegir value. On x86-64, scalar
`bool`/integers/pointers/references/handles use INTEGER registers, `f32`/`f64`
use SSE registers, `str`/slices use two INTEGER eightbytes, aggregates up to
16 bytes classify each eightbyte as INTEGER/SSE (INTEGER wins on merge), and
aggregates larger than 16 bytes use hidden `sret` pointers. This preserves
interop with `extern "C"` declarations, `@repr(c)` exported structs/functions,
and linked host objects (`--link`). Recursive aggregate values are
pointer-sized boxed handles as in the C layout above; globals use `.data` for
static scalar initializers and `.bss` for runtime-initialized values.

On ARM64, homogeneous aggregates of one to four `f32` or `f64` leaves use
consecutive SIMD registers, other aggregates up to 16 bytes use consecutive
general registers, and larger ones are passed as a pointer to a caller-made
copy and returned through `X8`. An aggregate that does not fit in the remaining
registers of its class goes to the stack whole and closes that class. `X18` is
never used. Thread-local runtime state is reached with initial-exec TLS.

Stackful tasks may resume on another OS thread. ARM64 C compilers cache the
thread pointer across calls, so runtime code that touches thread-local state
after a task switch lives in functions that are never inlined
(`RT_NOINLINE` in `rt.c`, `AEGIR_RT_TLS_INLINE` in `rt.h`). Exception, select,
scope, and trap-frame state belongs to the task and moves with it.

The runtime ABI version is 7. Additive out-of-line wrappers exist for the
direct emitter (the C emitter inlines the header helpers):
`rt_native_frame_enter(func, file)`, `rt_native_frame_leave()`,
`rt_native_set_loc(line, col)` (equivalent to `rt_frame_enter`/`leave`/
`rt_set_loc`), and `rt_exc_pending_any()` (returns the per-thread pending
exception flag). Native objects also provide a weak hidden `__dso_handle`
symbol so `libc_nonshared.a`'s `atexit` resolves without `crtbegin.o` from a C
compiler toolchain. Emitted trap/contract/overflow/bounds/division behavior
uses the same `rt_trap` codes and exact runtime trap messages as the C backend;
checked arithmetic is emitted inline with overflow/division guards and calls
the shared `rt_*` string/format/buffer/channel/mutex/atomic/point/global
helpers and concurrency entry points. `--emit=obj` emits the deterministic
ELF64 relocatable object; `--emit=asm` emits its deterministic
section/symbol/relocation listing.

## Unresolved/deferred

Custom/non-C calling conventions remain rejected (`E0330`), and generic
extern/export declarations remain syntactically rejected (`E0202`). All
pointer/slice/string/callback/ownership C FFI mappings are accepted under the
audited `unchecked` boundary above (`spec/ffi.md` §11). Direct
x86-64/ARM64 machine-code codegen and direct bytecode→LLVM IR lowering are
accepted, while the default C backend remains the portability/DWARF/debugger path.
