# Aegir M2 — Foreign Function Interface

This section is normative for the C FFI. The accepted boundary covers value
types, raw pointers, references, slices, length-delimited strings with C
string helpers, C function-pointer callbacks, and explicit ownership/allocator
transfer. All pointer/slice/string/callback FFI operations are gated by the
`unchecked` boundary (§07.11), while value-only scalar/flat-struct calls stay
safe.

## §11.1 Extern declarations

```ebnf
extern_decl = "extern" , string_literal , type , identifier ,
              "(" , [ param_list ] , ")" , ( ";" | block ) ;
```

* `extern_decl` is a top-level declaration. A trailing `;` declares an
  external C function (no body); a trailing block defines a C-ABI-exported
  Aegir function (the same call syntax and ABI restrictions). The string
  literal MUST decode to exactly `C` (the C ABI); any other ABI string is
  `E0330` at the string.
* The declaration name shares the top-level function namespace with Aegir
  functions and builtins: a duplicate is `E0302`. `main` MUST be a defined
  Aegir function (not an `extern` declaration), otherwise `E0315`.
* An `extern` function has no body and is not a value; it is called with the
  normal `call_expr` syntax. Declarations may appear in any order and forward
  references are allowed like ordinary functions. Parameter count limit is 255
  (`E0205`) and duplicate parameter names are `E0313`.
* `aegir check` accepts valid `extern` declarations. The dev VM and reference
  interpreter cannot link host C symbols; if execution reaches a call to an
  `extern` function they trap `R0005` (`external call unavailable in VM`).
  `aegir build` (and `aegir run --release`) compiles and links native C and calls
  the host symbol. `aegir build --link <obj-or-lib>` adds C objects/static
  libraries to the link in addition to `librt`.
* A call to an `extern "C"` or exported function whose signature contains a
  pointer, reference, slice, `str`, or callback type MUST occur lexically
  inside an `unchecked "annotation" { ... }` block (`E0368` otherwise). A call
  whose signature is value-only (scalars/flat structs and `void` returns)
  requires no `unchecked` boundary.

## §11.2 Types, layout, and ABI safety

The signature of an `extern` function or exported definition MUST use only
C-compatible FFI types, otherwise `E0330` at the offending return/parameter
type:

* `void` is allowed only as the return type; `void` parameters are `E0330`.
* `bool`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64` map directly to C `bool`,
  `int32_t`, `int64_t`, `uint32_t`, `uint64_t`, `float`, `double` (LP64).
* `str` maps to the length-delimited C struct
  `typedef struct ag_str { const uint8_t *ptr; uint32_t len; } ag_str;`
  (size 16, alignment 8). Bytes are arbitrary, including embedded NUL bytes;
  encoding is opaque bytes (UTF-8 recommended). `str` values are immutable
  borrowed views: an Aegir->C argument is valid for the duration of the call
  (and Aegir string storage is process-lifetime tracked); a C->Aegir `ag_str`
  returned from an extern call is a borrowed view over the C-provided bytes
  and the caller's `unchecked` invariant must keep that storage live for the
  value's use (use `ag_str_from_cstr_copy` in C when an Aegir-owned
  process-lifetime copy is required). C-string conversion is explicit via the
  generated-header helpers in §11.3.
* `*T` maps to `const T *` and `*mut T` maps to `T *` (nullable, 8-byte
  pointer, 8-byte alignment). `*void`/`*mut void` map to `const void *`/
  `void *`. In FFI contexts `T` may be a scalar, `str`, `void`, or a user
  struct (including a pointer to a recursive struct); outside FFI contexts
  raw-pointer target types follow §07.12. Pointer-dependent layout assertions
  use pointer size/alignment (8/8).
* `&T` maps to `const T *` and `&mut T` maps to `T *` (non-owning borrowed
  views, 8/8); the callee must not retain them beyond the call. Reference
  fields in `@repr(c)` structs use the same pointer representation.
* `&[T]`/`&mut [T]` map to the fat-pointer C struct
  `typedef struct ag_slice { void *ptr; uint64_t len; } ag_slice;` (size 16,
  alignment 8; `ptr` points to the first element of `T`, `len` is the element
  count, not bytes). Slices are non-owning borrowed views; length and bounds
  checks remain active (`R0010`), and both shared/mutable slices use the same
  representation in C.
* A function-pointer type `fn(P1, ..., Pn) -> R` maps to the C function
  pointer `R (*)(C_P1, ..., C_Pn)` using the C ABI mapping recursively; it is
  nullable and 8/8. Generated headers emit deterministic typedefs
  `typedef R (*ag_cbtype_<TypeId>)(C_P...);` (or `(void)` for zero
  parameters) plus a layout assertion. Callback parameters cannot be `void`;
  `R` may be `void` or any FFI-safe value/pointer/slice/string/callback type.
* A user `struct` passed/returned by value uses declaration-order LP64 C
  layout (§12.4). Its fields MUST recursively be C-compatible: scalars, `str`,
  pointers, references, `@repr(c)` slice fields, callback function pointers,
  or nested C-compatible flat structs. A struct containing any non-FFI field
  is `E0330`.
* `chan`/`mutex`/`atomic` handles, `Thread`, `buf`, enum types, fixed array
  types, and `void` parameters are rejected with `E0330`. Unknown type names
  in the signature remain `E0303`. Generic extern/export declarations are
  syntactically rejected (`E0202`).
* `@repr(c)` structs accept pointer, reference, slice, `str`, callback, and
  nested flat-struct fields (recursive pointer fields are allowed); fixed
  arrays, non-C fields (handles/enums/etc.), and recursive value cycles remain
  `E0351`.

The emitted C declaration uses the exact declaration name, so the name MUST
also be a valid C identifier/symbol available from libc, the runtime, or a
linked object; collisions with C keywords or incompatible libc declarations
are reported by the host C compiler as a build failure (exit 1). Layout is
asserted by `_Static_assert` in the generated C and headers (size, alignment,
and every field offset) and by C interop tests.

## §11.3 Ownership, allocator transfer, and safety

* **Unchecked boundary.** Calling an `extern "C"`/exported function whose
  signature contains any pointer, reference, slice, `str`, or callback type is
  rejected with `E0368` outside a lexically enclosing `unchecked` block
  (§07.11). Calling a callback function pointer and taking a function pointer
  (`fn(...) = func_name`) also require `unchecked` (`E0368`); raw pointer
  creation/dereference/store/arithmetic keep their `E0368` rules. Value-only
  scalar/flat-struct extern calls remain allowed from safe code. Inside the
  boundary the caller MUST prove non-nullness, alignment, provenance/lifetime,
  callback validity, and allocator ownership matching as specified below.
* **Borrowed views vs owned allocations.** `str`, `&T`/`&mut T`, `&[T]`/
  `&mut [T]`, `*T`/`*mut T`, and function pointers crossing the boundary are
  borrowed views/machine pointers; the boundary transfers no hidden ownership
  or destructor. `str` bytes are immutable; Aegir string storage is
  process-lifetime tracked, while C-supplied strings/slices/pointers are valid
  only as long as the C contract says. Aegir never implicitly frees a C
  pointer.
* **C string helpers and NUL rules.** Generated headers declare and define
  (inline over `librt` symbols) these deterministic helpers:
  * `ag_str ag_str_from_cstr(const char *s)` — borrowed view over a
    NUL-terminated C byte string (`NULL` yields `{NULL, 0}`); no copy; caller
    keeps `s` alive while the view is used.
  * `ag_str ag_str_from_cstr_copy(const char *s)` — copies the NUL-terminated
    bytes into Aegir process-lifetime tracked storage (max 65,535 bytes;
    oversize/allocation failure traps `R0013`; `NULL` yields empty).
  * `char *ag_str_to_cstr(ag_str s)` — allocates a NUL-terminated caller-owned
    copy of length-delimited bytes; returns `NULL` if `s` contains an embedded
    NUL byte or allocation fails; release with `ag_free`.
  * `ag_slice ag_slice_from_parts(void *ptr, uint64_t len)` — constructs a
    borrowed slice view without allocation.
  Embedded NUL is fully representable in `str`/`ag_str`; C string conversions
  either stop at the first NUL (`from_cstr`) or return `NULL` (`to_cstr`).
* **Raw allocator/ownership helpers.** Generated headers declare
  `void *ag_alloc(uint64_t size)` (zeroed bytes; `NULL` on overflow/out of
  memory; caller owns and releases with `ag_free`) and `void ag_free(void *p)`
  (idempotent on `NULL`). They delegate to runtime ABI-6 additive symbols
  `rt_ffi_alloc`/`rt_ffi_free`; the runtime also exports `ag_alloc`/`ag_free`
  symbols under the same contract so Aegir can declare and call them directly
  through `extern "C"`; string helpers use `rt_ffi_strlen`,
  `rt_ffi_str_copy`, and `rt_ffi_str_to_cstr`. Allocated C buffers (e.g.
  `int32_t *` returned to Aegir) transfer ownership explicitly: the producer
  allocates with `ag_alloc`/`malloc`, passes the pointer (and optional slice),
  and the consumer releases exactly once with `ag_free`/`free` through an
  agreed helper or exported Aegir wrapper; no hidden free occurs. Aegir
  `str`/slice values never own external allocations.
* **Callbacks, user data, reentrancy, and threads.** Callback function
  pointers use the exact C ABI signature; there is NO hidden user-data slot.
  Pass context explicitly as a pointer/reference/callback parameter (for
  example `fn(*mut i32, i32) -> i32` and a matching `*mut i32` argument) and
  document its lifetime/ownership in the C contract. A callback may be
  re-entered synchronously (Aegir calling C which calls back into Aegir/C);
  generated trampolines and wrappers are reentrant and use no hidden global
  state. Callbacks invoked by C run on the invoking thread; callbacks invoked
  from a C-created pthread are supported (runtime TLS is initialized lazily;
  the callback MUST be thread-safe, MUST NOT rely on holding an Aegir `Thread`
  handle or Send conversion across threads, and MUST NOT retain borrowed Aegir
  stack views). Aegir exceptions cannot cross the C boundary: exported
  functions and callback targets that may throw are rejected (`E0369`), and
  native wrappers/trampolines defensively trap `R0015` if an exception is
  pending. Calling a `NULL` function pointer traps `R0014`.
* `src/runtime/` never invokes a shell, `system`, or `popen`; `aegir build`
  spawns the host C compiler with `fork`/`execvp` and an explicit argument
  vector (no shell interpolation). The generated program links only `librt`,
  libc, and pthreads and contains no compiler/VM symbols.

## §11.4 Exported functions, `@repr(c)`, and generated C headers

* **Exports.** `extern "C" Ret name(params) { body }` is a defined Aegir
  function exported with the exact C symbol `name` (no Aegir name mangling).
  Its return/parameter types MUST satisfy §11.2; violations are `E0330` at the
  offending type, duplicate names/builtins are `E0302`; generic export
  declarations are syntactically rejected (`E0202` on `[`); `main` cannot be
  exported (`E0315`); duplicate parameter names are `E0313`. Empty parameter
  lists use C `(void)`. Internally the body is compiled as a static Aegir
  function (`ag_fn_N`) with the same semantics in VM, reference, and native
  execution; native output also emits a thin C-ABI wrapper with the exact C
  name that converts C parameters/results to/from internal Aegir values. A
  function passed by Aegir as a callback uses a deterministic generated C
  trampoline (`ag_cb_trampoline_N`) with the C callback signature; exported
  functions can also be invoked directly from C through their header prototype.
  VM/reference execution of exported functions uses native Aegir value
  semantics and traps `R0005` if an extern call is reached.
* **`@repr(c)`.** `@repr(c) struct Name { ... }` is the only accepted
  declaration attribute (`attribute` grammar; `@repr(c)` is spelled with
  identifier tokens `repr` and `c`). It is valid only on non-generic structs;
  invalid placement/name/arguments or a field type outside the C-compatible
  predicate (scalars, `str`, pointers, references, slices, callback function
  pointers, nested flat structs; array fields and recursive value cycles are
  `E0351`) is `E0351` at the field type. Struct layout is declaration-order
  LP64 C layout (§12.4); `@repr(c)` makes that promise explicit and the
  compiler emits `_Static_assert` checks for size, alignment, and every field
  offset in generated C and headers. Layout assertions hold for every
  `@repr(c)` struct and FFI-referenced flat struct passed by value.
* **Generated headers.** `aegir build <file.agr> --emit=header` prints a
  deterministic, include-guarded C/C++-compatible header to stdout containing:
  `stdbool.h`/`stdint.h`/`stddef.h`; `ag_str`/`ag_slice` typedefs and layout
  assertions; runtime FFI helper declarations/`ag_alloc`/`ag_free`/C-string
  inline helpers (§11.3); forward typedefs for all FFI-referenced and
  `@repr(c)` structs; callback typedefs (`ag_cbtype_<TypeId>`) with layout
  assertions; full struct definitions with C11 `_Static_assert` size/align/
  offset checks; and one prototype per exported or `extern "C"`-declared
  function using exact C ABI types and parameter names. It does not invoke the
  C compiler and cannot combine with `-o`/`--json` (same rule as
  `--emit=c|ir|proof|cfg`). Compiled C interop tests
  (`tests/ffi/run-ffi-tests.sh`) generate headers, compile C helpers that
  include them under `-std=c11 -O2 -Wall -Wextra -Werror`, link via `--link`,
  and verify pointer/ref/slice/string/callback/allocator interop in both
  directions, layout assertions, callback trampolines/user-data/reentrancy/
  thread entry, and VM/ref/native parity.
* **Deferred surface.** No pointer, slice, string, callback, or
  ownership/allocator FFI mapping remains deferred (`deferred.ffi_pointers`
  is removed). Custom/non-C calling conventions and generic extern/export
  monomorphization remain rejected (`E0330`/`E0202`); first-class Aegir
  function values/lambdas/closures are accepted independently of the raw C
  function-pointer FFI surface and are not FFI-safe (`E0410`).
