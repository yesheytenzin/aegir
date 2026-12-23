# 0004: FFI Contract (C ABI, `@repr(c)`, Pointers, Slices, Strings, Callbacks, Exports, and Headers)

- **Status:** Accepted (extended)
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix rows:** `ffi.extern_c`, `ffi.repr_c`, `ffi.export_header`,
  `ffi.pointer_slice_ref_abi`, `ffi.string_cstr`, `ffi.callbacks`,
  `ffi.ownership_alloc`, `syntax.extern_decl`, `diag.E0330`, `diag.E0351`,
  `diag.E0368`
- **Affects:** syntax / types / ABI / memory model / stdlib / CLI / security

## Summary

The C boundary uses one deterministic, LP64 C ABI across VM-accepted
signatures, native execution, `@repr(c)` layout, and generated headers.
`extern "C" Ret name(params);` calls a C symbol and
`extern "C" Ret name(params) { ... }` exports an Aegir function under the exact
C symbol. Signatures accept scalars (`bool`, integers, `f32`/`f64`), flat
structs, `str` (length-delimited `ag_str`), raw pointers (`*T`/`*mut T`),
references (`&T`/`&mut T`), slices (`&[T]`/`&mut [T]` as `ag_slice`),
C function-pointer callbacks (`fn(...) -> ...`), and explicit
ownership/allocator transfer helpers. `@repr(c)` asserts size/alignment/field
offsets in generated C and headers, including pointer/slice/string/callback
fields. Pointer/slice/string/callback FFI operations are gated by the
`unchecked` boundary (§07.11); value-only calls remain safe. Generated headers
emit `ag_str`/`ag_slice`, C-string and allocator helpers, callback typedefs,
struct definitions with layout asserts, and exact export/extern prototypes.
This RFC updates and freezes [`spec/ffi.md`](../../spec/ffi.md) §11,
[`spec/runtime.md`](../../spec/runtime.md) §12.4, and
[`docs/internals/abi.md`](../internals/abi.md).

## Motivation

A production systems language must interoperate with C libraries and be
callable from C without giving up memory safety or ABI determinism. The
original value-only contract was extended only at one audited boundary:
value-only signatures remain callable from safe code, while any boundary that
can expose or retain a pointer, slice, `str`, or callback requires a lexical
`unchecked` block (`E0368`) documenting the lifetime/provenance/ownership
invariant. The ABI is uniform between the VM/ref semantics (which execute
exported Aegir functions) and native C (which links extern symbols and
generated wrappers/trampolines).

## Guide-level explanation

Declare a C function and call it like an ordinary Aegir function. In the VM or
Python reference interpreter a call to an external declaration traps `R0005`
(`external call unavailable in VM`); `aegir build`/`aegir run --release` link
the host symbol:

```agr
// no_run: requires native `aegir build --release` linking of the C library symbol
extern "C" i32 abs(i32 x);

i32 main() {
    print_i32(abs(0 - 7));
    print_nl();
    return 0;
}
```

Value-only calls need no `unchecked` block. Define a C-ABI export and a
layout-annotated struct:

```agr
@repr(c) struct Point {
    i32 x;
    i32 y;
}

extern "C" Point add_point(Point a, Point b) {
    return Point {
        x: a.x + b.x,
        y: a.y + b.y
    };
}

i32 main() {
    Point a = Point { x: 2, y: 3 };
    Point b = Point { x: 5, y: 7 };
    Point c = add_point(a, b);
    print_i32(c.x + c.y); print_nl(); // expect: 17
    return 0;
}
```

Pointers, slices, strings, and callbacks follow the same declaration syntax
and generated headers. Example Aegir export and calls in the unchecked
boundary:

```agr
@repr(c) struct Packet {
    i32 id;
    *mut i32 out;
    &[i32] data;
    str label;
    fn(i32) -> i32 cb;
}

extern "C" i32 sum_slice(&[i32] s) {
    i64 n = slice_len(s);
    i64 i = 0;
    i32 total = 0;
    while (i < n) {
        total = total + s[i];
        i = i + 1;
    }
    return total;
}

extern "C" i32 apply_cb(fn(i32) -> i32 cb, i32 x) {
    unchecked "proof: callback pointer supplied by C or Aegir" {
        return cb(x);
    }
}

i32 inc(i32 x) { return x + 1; }

i32 main() {
    i32[3] a = [1, 2, 3];
    unchecked "proof: bounded slice and callback registration are valid" {
        print_i32(sum_slice(&a)); print_nl();        // expect: 6
        print_i32(apply_cb(inc, 41)); print_nl();    // expect: 42
    }
    return 0;
}
```

Emit the matching header (no C compiler invoked) for a C caller:

```sh
aegir build export_tour.agr --emit=header > export_tour.h
```

The header is include-guarded, C/C++ compatible, includes `stdbool.h`,
`stdint.h`, and `stddef.h`, defines `ag_str`/`ag_slice` with C11 layout
assertions, provides deterministic allocator/C-string helpers
(`ag_alloc`, `ag_free`, `ag_str_from_cstr`, `ag_str_from_cstr_copy`,
`ag_str_to_cstr`, `ag_slice_from_parts`), forward-typedefs and defines
`@repr(c)`/FFI structs with `_Static_assert` size/alignment/field-offset
checks, emits callback typedefs (`ag_cbtype_<TypeId>`) with layout assertions,
and declares exported and `extern "C"`-declared prototypes with exact C types
and parameter names.

Ownership/allocator conventions:

* `ag_str`, `&T`/`&mut T`, `&[T]`/`&mut [T]`, raw pointers, and function
  pointers are borrowed/machine views; the FFI performs no hidden allocation,
  retain, or free.
* `str` is length-delimited arbitrary bytes (including NUL); `ag_str_from_cstr`
  borrows a NUL-terminated C string, `ag_str_from_cstr_copy` copies into
  Aegir process-lifetime tracked storage (max 65,535 bytes), and
  `ag_str_to_cstr` allocates a caller-owned NUL-terminated copy (returns NULL
  on embedded NUL/allocation failure; free with `ag_free`).
* `ag_alloc(size)` returns zeroed C-owned bytes (`NULL` on overflow/OOM);
  `ag_free` releases them idempotently; the runtime also exports matching
  `ag_alloc`/`ag_free` symbols for direct `extern "C"` declarations. C buffers
  transferred to Aegir have an
  explicit producer/consumer free contract; Aegir never frees a C pointer
  implicitly.
* Callbacks have no hidden user-data slot: pass context explicitly as a
  pointer/reference parameter. Callbacks may be re-entered synchronously, run
  on the invoking thread (including C-created pthreads, with lazy runtime TLS),
  and must be thread-safe without assuming Aegir `Thread`/Send transfer.
  Aegir exceptions cannot cross the C boundary: throwing exported/callback
  functions are `E0369`; wrappers/trampolines defensively trap `R0015`, and a
  NULL callback invocation traps `R0014`.

## Reference-level specification

Normative rules: [`spec/ffi.md`](../../spec/ffi.md) §11.1–§11.4,
[`spec/03-types.md`](../../spec/03-types.md) §03.1/§03.14/§03.18/§03.22,
[`spec/06-declarations.md`](../../spec/06-declarations.md) §06.11,
[`spec/07-memory.md`](../../spec/07-memory.md) §07.7/§07.11/§07.12,
[`spec/runtime.md`](../../spec/runtime.md) §12.1/§12.2/§12.4, and
[`docs/internals/abi.md`](../internals/abi.md). Grammar: `extern_decl`,
`attribute`, and `function_type` in
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf). Diagnostics `E0330`,
`E0351`, `E0368`, and `E0369` in
[`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2 and
[`docs/reference/errors.md`](../reference/errors.md#E0330) /
[`#E0351`](../reference/errors.md#E0351) /
[`#E0368`](../reference/errors.md#E0368) /
[`#E0369`](../reference/errors.md#E0369).

1. **Declarations and exports.** `extern_decl` is top-level; a trailing `;`
   declares an external C function with no body (forward references allowed),
   and a trailing block defines a C-ABI-exported Aegir function. The ABI string
   must decode to exactly `C` (`E0330` at the string). Names share the
   top-level function namespace/builtins (`E0302`); `main` cannot be
   `extern`/exported (`E0315`); parameter count is ≤255 (`E0205`); duplicate
   parameter names are `E0313`. Generic export/extern declarations are
   syntactically rejected (`E0202` on `[`). Empty parameter lists emit C
   `(void)`. Exported and extern declarations with raw C callback `fn(...)` type
   signatures are accepted in FFI contexts; ordinary function parameters with
   `fn(...)` are the first-class function value type (§03.22/§04.3), with
   invalid parameter/return types or signature mismatches reporting `E0370`.
   Local raw `fn(...)` pointer bindings are allowed in function bodies and must
   be initialized from callback parameters, fields, or function references
   inside `unchecked`.
2. **Types and ABI mapping.** `void` is return-only (`E0330` for parameters);
   scalars map to `bool`/`int32_t`/`int64_t`/`uint32_t`/`uint64_t`/`float`/
   `double`; `str` maps to `ag_str { const uint8_t *ptr; uint32_t len; }`
   (16/8); `*T`/`&T` map to `const T *`, `*mut T`/`&mut T` to `T *` (nullable
   or borrowed 8/8; `void` targets map to `const void *`/`void *`); slices map
   to `ag_slice { void *ptr; uint64_t len; }` (16/8, element count);
   `fn(P...) -> R` maps to `R (*)(C_P...)` (8/8, nullable, generated
   `ag_cbtype_<TypeId>` typedef); flat/`@repr(c)` structs use declaration-order
   LP64 C layout with fields recursively C-compatible. Handles
   (`chan`/`mutex`/`atomic`), `Thread`, `buf`, enums, fixed arrays, and `void`
   parameters are `E0330`; a struct containing any non-FFI field is `E0330`;
   unknown type names are `E0303`. `bool` is normalized at ABI boundaries;
   generated C and headers assert layout.
3. **`@repr(c)`.** `@repr(c)` is the only accepted attribute (`E0351` for any
   other spelling/argument/placement, non-struct or generic target). Fields
   may be scalars, `str`, pointers, references, slices, callbacks, or
   recursively C-compatible structs; fixed arrays, non-C types, and recursive
   value cycles are `E0351`. Generated C and headers emit `_Static_assert`
   size/alignment/every-field-offset checks; the compiler layout implementation
   is the source of truth and assertions must hold for every `@repr(c)`/FFI
   struct passed by value.
4. **Execution and linking.** `aegir check` accepts valid `extern`
   declarations. The dev VM and reference interpreter cannot link host C
   symbols: reaching an external declaration call traps `R0005`; exported
   definitions execute identically in VM/reference/native (internal Aegir
   function semantics). `aegir build` and `aegir run --release` compile and link
   native C; `aegir build --link <obj-or-lib>` (repeatable up to 16) adds
   objects/static libraries beyond `librt`; generated programs link only
   `librt`, libc, and pthreads plus explicit `--link` inputs. Host C
   compile/link failure reports compiler diagnostics and `aegir: error: C
   compiler failed`, exit 1; no shell is invoked (explicit argv `fork`/`execvp`).
   `--link` builds bypass the executable cache because link inputs are not in
   the cache key.
5. **Exported symbols, trampolines, and callbacks.** In native output, each
   exported function emits a non-static C-ABI wrapper under the exact C symbol
   name forwarding to a static internal Aegir function (`ag_fn_N`); other
   functions remain `static ag_fn_N`. Functions referenced by Aegir as
   callbacks emit deterministic C trampolines (`ag_cb_trampoline_N`) with the
   C callback ABI; C can call exported Aegir functions/callbacks directly via
   generated typedefs/prototypes, and Aegir can call C function pointers via
   generated invoke helpers. Null callback invocation traps `R0014`; throwing
   exported/callback functions are `E0369`; C-boundary wrappers trap `R0015` if
   an Aegir exception is pending. Callbacks run synchronously on the invoking
   thread (including C-created threads; runtime TLS initializes lazily) with
   no implicit user-data or Send conversion.
6. **Generated headers.** `aegir build <file.agr> --emit=header` prints a
   deterministic, include-guarded C/C++-compatible header to stdout containing
   `stdbool.h`/`stdint.h`/`stddef.h`, `ag_str`/`ag_slice` and layout asserts,
   runtime/allocator/C-string helper declarations, forward struct typedefs,
   callback typedefs with layout asserts, struct definitions with
   `_Static_assert` checks, and prototypes for exported and `extern "C"`
   functions. It does not invoke the C compiler and cannot combine with
   `-o`/`--json` (same rule as `--emit=c|ir|proof|cfg`); `--emit <mode>`
   spelling is accepted.
7. **Safety and waiver model.** Value-only signatures (scalars/flat structs)
   need no `unchecked`; any call to an extern/export signature containing
   pointer/reference/slice/`str`/callback types requires a lexically enclosing
   `unchecked` block (`E0368`), as do callback invocation and function-pointer
   references. Raw pointer operations keep their `E0368` rules. Linked C
   libraries are trusted once linked
   ([`trusted-core.md`](../internals/trusted-core.md)); `aegir verify` records
   every valid `extern` declaration as a waiver with its signature and rejects
   unjustified waivers
   ([`spec/contracts.md`](../../spec/contracts.md) §13.8).
8. **Runtime helpers (ABI 6 additive).** `rt_ffi_alloc(uint64_t)` zeroed
   allocation (`NULL` on failure/overflow), `rt_ffi_free(void *)`,
   `rt_ffi_strlen(void *)` (C-string length, `NULL`→0), `rt_ffi_str_copy`
   (NUL-terminated copy into tracked storage, max 65,535, `R0013` on
   oversize/OOM), and `rt_ffi_str_to_cstr` (length-delimited to NUL-terminated
   caller-owned copy, `NULL` on embedded NUL/OOM). ABI version remains 6;
   the symbols are additive.

## Proof obligations and tests

Invariants: every accepted FFI/export signature is FFI-safe (`E0330`);
`@repr(c)` fields are C-compatible and layout assertions hold at compile time;
generated headers match native symbols/layouts and compile as C11 and C++;
VM traps `R0005` on external calls; exported functions and callbacks behave
identically across VM/reference/native; pointer/slice/string/callback FFI
operations and callback invocations outside `unchecked` are `E0368`; throwing
exported/callback functions are `E0369`; ownership helpers follow documented
borrowed/owned/free contracts.

* Conformance positives: `tests/conformance/ffi/extern_declare.agr`,
  `export_define.agr`, `export_ffi_types.agr`, `repr_c.agr`,
  `repr_c_ffi_fields.agr`, `float_repr_c.agr`, `ffi_declarations.agr`;
  negatives: `e0330_bad_abi.agr`, `e0330_handle_param.agr`,
  `e0330_void_param.agr`, `e0330_enum_param.agr`,
  `e0330_struct_with_handle.agr`, `diagnostics/e0330_export_handle.agr`,
  `e0351_attr_enum.agr`, `e0351_repr_bad_field.agr`,
  `e0351_repr_array_field.agr`, `e0351_recursive_repr_c.agr`,
  `diagnostics/e0368_ffi_str_call.agr`, `e0368_ffi_pointer_call.agr`,
  `e0368_callback_call.agr`, `e0368_callback_ref.agr`,
  `e0368_pointer_*.agr`, and `e0369_export_throw.agr`.
* Compiled C interop: `tests/ffi/run-ffi-tests.sh` builds and links
  `helper.c`/`float_helper.c` (value-only ABI), `ffi_abi_helper.c`
  (pointers/refs/slices/`str`/allocator transfer, header layout assertions,
  both directions), and `callback_helper.c` (callbacks both directions,
  user-data, reentrancy, C-created thread entry, generated callback typedefs),
  checks native outputs and VM `R0005`, generates headers and compiles C
  helpers against them under `-std=c11 -O2 -Wall -Wextra -Werror`, and verifies
  exports.
* Verification/layout/unit: `tests/verify/run_verify_tests.py` covers extern
  waivers and unjustified-waiver rejection; host unit tests and generated C
  `_Static_assert` checks cover layout and FFI-safe type acceptance; security
  tests check emitted-C injection and FFI boundary behavior; ABI version
  (`AEGIR_RT_ABI_VERSION = 6`) is statically asserted and checked at runtime.
* Fuzzing/mutation/sanitizers: `fuzz_parser`, `fuzz_typecheck`,
  `fuzz_verify_ir`, and `fuzz_bytecode_load` exercise signatures/verifier
  checks; `make mutation`, `make property`, and `make CONFIG=asan test` cover
  negative/parity paths.

## Alternatives considered

* **Allow raw pointers/strings/callbacks from safe Aegir code** — rejected:
  pointer/slice/string/callback calls must require `unchecked` (`E0368`) so
  retention/lifetime/callback validity stays an audited contract; value-only
  calls remain safe.
* **Map `str` directly to `const char *`** — rejected: Aegir strings are
  length-delimited immutable byte sequences allowing embedded NUL and are
  16-byte values in structs; `ag_str` preserves layout consistency across
  signatures, `@repr(c)` fields, and headers while `ag_str_from_cstr`/
  `ag_str_to_cstr` provide explicit C-string conversion with clear NUL rules.
* **Box structs/opaque handles for every C struct** — rejected: by-value flat
  structs match LP64 C layout and need no allocation/lifetime transfer.
* **Hidden user-data slot in callback trampolines** — rejected: the C ABI is
  an exact `R (*)(C_P...)` function pointer; context is an explicit parameter
  with explicit ownership/lifetime.
* **Require `unchecked` around every value-only extern call** — rejected: a
  value-only declaration is a static, verifier-recorded contract with no
  retained pointer; keeping it safe avoids noisy annotations.
* **A generic/multi-ABI `extern` system** — rejected: only `"C"` is accepted;
  generic extern/export declarations are rejected (`E0202`).

## Compatibility and migration

`extern "C"` declarations, C-compatible value/layout rules, and `libc`
linking are unchanged; the additions accept previously rejected FFI types
(pointing/slice/str/callback fields and signatures), add `@repr(c)` field
support for those types, and add header typedefs/helpers/prototypes plus
additive runtime ABI-6 symbols. `@repr(c)` remains optional for value passing
and non-breaking. Bytecode remains version 9 with additive `TY_FN_PTR` type
metadata and `push_fn`/`call_indirect` opcodes; the value-type ABI and
`AEGIR_RT_ABI_VERSION = 6` are stable-tier surfaces
([`docs/reference/stability.md`](../reference/stability.md),
[`spec/compatibility.md`](../../spec/compatibility.md) §20.1). Rebuild native
artifacts after compiler/runtime updates and see `CHANGELOG.md`,
`docs/guide/migration/0.6.0-m6.md`, and
[`spec/version.md`](../../spec/version.md) §V.3.
