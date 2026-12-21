# 0004: FFI Contract (Value-Only C ABI, `@repr(c)`, Exports, and Headers)

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `ffi.extern_c`, `ffi.repr_c`, `ffi.export_header`, `syntax.extern_decl`, `diag.E0330`, `diag.E0351`; deferred row `deferred.ffi_pointers`
- **Affects:** syntax / types / ABI / memory model / stdlib / CLI / security

## Summary

The accepted C boundary is deliberately small and value-only:
`extern "C" Ret name(params);` calls a C symbol and
`extern "C" Ret name(params) { ... }` exports an Aegir function under the exact
C symbol. Signatures accept only `void` (return), `bool`, `i32`/`i64`/`u32`/
`u64`, `f32`/`f64`, and flat structs composed of those by value.
`@repr(c) struct` makes the declaration-order LP64 C layout explicit and emits
`_Static_assert` size/alignment/field-offset checks; `lang build --emit=header`
generates deterministic C/C++-compatible declarations for exports and
`@repr(c)`/FFI-referenced flat structs. No pointer, string, slice, callback,
or ownership/allocator transfer crosses the boundary; those remain deferred.
This RFC freezes [`spec/ffi.md`](../../spec/ffi.md) §11,
[`spec/runtime.md`](../../spec/runtime.md) §12.4, and
[`docs/internals/abi.md`](../internals/abi.md).

## Motivation

A production systems language must interoperate with C libraries and be
callable from C without giving up memory safety or ABI determinism. The
value-only model is already implemented end-to-end (VM acceptance, native
linking, C→Aegir exports, generated headers, layout assertions, and compiled C
interop tests) and provides a safe boundary: a call borrows argument values
only for the duration of the call and returns a fresh value, so no Aegir
pointer or allocator ownership escapes. This RFC records the exact accepted
contract and keeps pointer/string/callback/ownership transfer out of the
accepted surface until its unsafe boundary, lifetime, and allocator rules have
their own RFC.

## Guide-level explanation

Declare a C function and call it like an ordinary Aegir function. In the VM or
Python reference interpreter a call to an external declaration traps `R0005`
(`external call unavailable in VM`); `lang build`/`lang run --release` link
the host symbol:

```agr
// no_run: requires native `lang build --release` linking of the C library symbol
extern "C" i32 abs(i32 x);

i32 main() {
    print_i32(abs(0 - 7));
    print_nl();
    return 0;
}
```

Build and run natively (with `--release` or by linking the host C library):

```sh
lang build file.agr -o file
./file
```

Expected output: `7`.

Define a C-ABI export and a layout-annotated struct. Exports are ordinary
Aegir functions inside the program and use the exact C symbol externally:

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

Expected output: `17`.

Emit the matching header (no C compiler invoked) for a C caller:

```sh
lang build export_tour.agr --emit=header > export_tour.h
```

The header is include-guarded, C/C++ compatible, includes `stdbool.h`,
`stdint.h`, and `stddef.h`, typedefs `@repr(c)` structs and FFI-referenced
flat structs with C11 `_Static_assert` layout checks, and declares each
exported prototype with exact C types and parameter names. A C helper includes
the header, is compiled with the host C compiler, and is linked with
`lang build --link helper.o`.

Rules a user must remember:

* Only `"C"` ABI is accepted (`E0330` otherwise); generic `extern` is
  rejected at parse time (`E0202`) and `main` cannot be `extern` or exported
  (`E0315`).
* Use only `bool`, integers, `f32`/`f64`, flat C structs, and `void` returns.
  `str`, handles, `Thread`, enums, references, and `void` parameters are
  `E0330`; unknown type names are `E0303`.
* `@repr(c)` is the only accepted attribute, only on non-generic structs with
  `bool`/integer/`f32`/`f64`/nested-flat-struct fields; array fields are
  rejected (`E0351`). All structs already use LP64 declaration-order layout,
  so `@repr(c)` is an explicit C-layout promise plus header/assert emission.
* The boundary transfers values only. It performs no allocation and retains no
  Aegir pointer/string; linked C libraries are trusted once linked and every
  `extern "C"` declaration is recorded by `lang verify` as a waiver.
* Raw pointers, C string/`str` marshalling, slices, callbacks, and
  ownership/allocator transfer are not accepted syntax; when added they must
  require `unchecked` and explicit ownership/thread-entry rules.

## Reference-level specification

### Accepted current semantics

Normative rules: [`spec/ffi.md`](../../spec/ffi.md) §11.1–§11.4,
[`spec/03-types.md`](../../spec/03-types.md) §03.14/§03.18,
[`spec/06-declarations.md`](../../spec/06-declarations.md) §06.11,
[`spec/runtime.md`](../../spec/runtime.md) §12.1/§12.4, and
[`docs/internals/abi.md`](../internals/abi.md). Grammar:
`extern_decl` and `attribute` in
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf). Diagnostics `E0330` and
`E0351` in [`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2 and
[`docs/reference/errors.md`](../reference/errors.md#E0330) /
[`#E0351`](../reference/errors.md#E0351).

1. **Declarations and exports.** `extern_decl` is top-level; a trailing `;`
   declares an external C function with no body (not a value, forward
   references allowed), and a trailing block defines a C-ABI-exported Aegir
   function. The ABI string must decode to exactly `C` (`E0330` at the
   string). Names share the top-level function namespace/builtins (`E0302`);
   `main` cannot be `extern`/exported (`E0315`); parameter count is ≤255
   (`E0205`); duplicate parameter names are `E0313`. Generic export
   declarations are syntactically rejected (`E0202` on `[`). Empty parameter
   lists emit C `(void)`.
2. **Types and layout.** `void` is return-only; `bool`, `i32`, `i64`, `u32`,
   `u64`, `f32`, `f64` map to C `bool`/`int32_t`/`int64_t`/`uint32_t`/
   `uint64_t`/`float`/`double` (LP64); structs whose fields are all
   `bool`/integers/`f32`/`f64` (nested flat structs allowed) pass/return by
   value with declaration-order LP64 C layout. `str`, `chan`, `mutex`,
   `atomic`, `Thread`, `&T`/`&mut T`, enum types, and `void` parameters are
   `E0330`; a struct containing any non-FFI field is `E0330`; unknown type
   names are `E0303`; reference types in an `extern` signature are `E0330`
   (not `E0327`). `bool` is normalized at ABI boundaries; generated C and host
   tests assert layout.
3. **`@repr(c)`.** `@repr(c)` is the only accepted attribute (`E0351` for any
   other spelling/argument/placement, non-struct or generic target). Fields
   must be `bool`, integer/`f32`/`f64`, or recursively C-compatible flat
   structs; array fields and other types are `E0351`. Generated C and headers
   emit `_Static_assert` checks for size, alignment, and every field offset;
   the layout source of truth is the compiler layout implementation and these
   assertions must hold for every `@repr(c)` struct and flat struct passed by
   value.
4. **Execution and linking.** `lang check` accepts valid `extern`
   declarations. The dev VM and reference interpreter cannot link host C
   symbols: reaching an external declaration call traps `R0005`; exported
   definitions execute identically in VM/reference/native. `lang build` and
   `lang run --release` compile and link native C; `lang build --link
   <obj-or-lib>` (repeatable up to 16) adds objects/static libraries beyond
   `librt`; generated programs link only `librt`, libc, and pthreads plus
   explicit `--link` inputs. Host C compile/link failure reports compiler
   diagnostics and `lang: error: C compiler failed`, exit 1; no shell is
   invoked (explicit argv `fork`/`execvp`). `--link` builds bypass the
   executable cache because link inputs are not in the cache key.
5. **Exported symbols.** In native output, exported functions are emitted with
   external linkage under the exact C symbol name; other functions remain
   `static ag_fn_N`. `BC_FUNC_EXPORT` affects only C emission; VM/reference
   execution ignores it. Exported calls still transfer values only: scalars and
   flat structs are copied by value, with no pointer/allocator ownership
   transfer.
6. **Generated headers.** `lang build <file.agr> --emit=header` prints a
   deterministic, include-guarded C/C++-compatible header to stdout containing
   `stdbool.h`/`stdint.h`/`stddef.h`, typedefs with `_Static_assert` checks
   for `@repr(c)` and FFI-referenced flat structs, and one prototype per
   exported function using exact C types/parameter names. It does not invoke
   the C compiler and cannot combine with `-o`/`--json` (same rule as
   `--emit=c|ir|proof`); `--emit <mode>` spelling is accepted.
7. **Safety and waiver model.** Because only value parameters/returns cross
   the boundary, a call borrows argument values for its duration and returns a
   fresh value; no Aegir pointer/string can be retained. External calls are
   therefore allowed from safe Aegir code without `unchecked` (the `extern`
   declaration itself is the trusted FFI contract). Linked C libraries are
   trusted once linked ([`trusted-core.md`](../internals/trusted-core.md));
   `lang verify` records every valid `extern` declaration as a waiver with its
   signature and rejects unjustified waivers
   ([`spec/contracts.md`](../../spec/contracts.md) §13.8).

### Deferred items and open policy decisions

Explicitly **not accepted** today (`deferred.ffi_pointers` in
[`spec/features.toml`](../../spec/features.toml); §00.6; `spec/ffi.md`
§11.4): pointer types, C string/`str` marshalling helpers, slices,
function-pointer callbacks from C into Aegir, raw ownership/allocator transfer,
custom calling conventions, and C-driven thread entry/callback thread rules.
All future pointer/string/slice/callback FFI must require the `unchecked`
boundary ([`spec/07-memory.md`](../../spec/07-memory.md) §07.11, RFC
[0002](0002-slices-pointers-unchecked.md)) and explicit ownership/allocator
rules (production-plan Phase 1 item 6). Policy decisions still needing
maintainer sign-off before that future RFC:

* Representation and ownership of borrowed vs owned C strings/byte slices,
  length conventions, nullability, and whether safe stdlib wrappers exist.
* Callback function-pointer types, calling convention, user-data passing,
  reentrancy, and which thread a callback runs on (Send/Share/thread-entry
  rules interacting with RFC [0006](0006-concurrency.md)).
* Explicit ownership/allocator transfer conventions (who allocates/frees,
  failure behavior, allocator interface) interacting with RFC
  [0001](0001-ownership-lifetimes-drop.md).
* Header generation coverage and layout assertions for any new pointer/slice
  types; struct-by-value remains the accepted layout model.

## Proof obligations and tests

Invariants: every accepted FFI/export signature is value-only and FFI-safe
(`E0330`); `@repr(c)` fields are C-compatible and layout assertions hold at
compile time; generated headers match native symbols and layouts; VM traps
`R0005` on external calls; exported functions behave identically across
VM/reference/native; no Aegir pointer/ownership escapes.

* Conformance: `tests/conformance/ffi/extern_declare.agr`, `repr_c.agr`,
  `export_define.agr`, `float_repr_c.agr`; diagnostics
  `e0330_bad_abi.agr`, `e0330_ref_param.agr`, `e0330_str_param.agr`,
  `e0330_struct_with_str.agr`, `e0330_export_str.agr`,
  `e0351_attr_enum.agr`, `e0351_repr_bad_field.agr`,
  `e0351_repr_array_field.agr`.
* Compiled C interop: `tests/ffi/run-ffi-tests.sh` builds `helper.c` and
  links with `--link`, checks native call output, checks the VM `R0005` trap
  and frames, checks `lang run --release` with a libc symbol (`libc_tour.agr`),
  generates `export_tour.h`, compiles `export_helper.c` against it under
  `-std=c11 -O2 -Wall -Wextra -Werror`, and verifies C→Aegir calls and
  `@repr(c)` struct by-value ABI (`export_tour.agr`); the float ABI suite
  (`float_ffi_tour.agr`, `float_helper.c`) checks `float`/`double` prototypes
  and struct layout.
* Verification/layout/unit: `tests/verify/run_verify_tests.py` covers extern
  waivers and unjustified-waiver rejection; host unit tests and generated C
  `_Static_assert` checks cover layout; `tests/security/run_security_tests.py`
  checks emitted-C injection and FFI boundary behavior; the ABI version
  (`AEGIR_RT_ABI_VERSION = 5`) is statically asserted and checked at runtime.
* Fuzzing/mutation/sanitizers: `fuzz_parser`, `fuzz_typecheck`,
  `fuzz_verify_ir`, and `fuzz_bytecode_load` exercise signatures/verifier
  checks; `make mutation`, `make property`, `make CONFIG=asan test` cover
  negative/parity paths. Coverage is recorded in
  [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety baseline".
* Benchmarks: value-only FFI calls add no marshalling allocation; FFI is in
  the production benchmark corpus scope (production-plan Phase 2 item 6) and
  must respect [`spec/budgets.toml`](../../spec/budgets.toml) compile/runtime
  targets.

## Alternatives considered

* **Allow raw pointers/strings immediately** — rejected for this RFC: requires
  the lifetime, allocator, and `unchecked` boundary design first; pointers/
  callbacks are deferred and must be auditable.
* **Box structs/opaque handles for every C struct** — rejected: by-value flat
  structs match the LP64 C layout already used by the backend and need no
  allocation or lifetime transfer.
* **Require `unchecked` around every value-only extern call** — rejected: a
  value-only declaration is a static, verifier-recorded contract with no
  retained pointer; keeping it safe avoids noisy annotations while linked C
  remains explicitly in the TCB/waiver list.
* **A generic/multi-ABI `extern` system** — rejected: only `"C"` is accepted;
  generic exports are syntactically rejected (`E0202`) to avoid monomorphized
  ABI/symbol explosion.
* **Compiler-generated C++ or language-specific bindings** — rejected: the
  header is plain deterministic C/C++-compatible C11 with layout asserts and
  exact symbol names; no build scripts or code generation tools are added.

## Compatibility and migration

`extern "C"` declarations, C-compatible type/layout rules, and `libc`
linking are unchanged; the additions are `extern "C"` definitions/exports,
`@repr(c)` (`@` becomes a punctuation token), `--emit=header`, and `E0351`
(appended; no code reuse). Existing code using `@`/attributes was invalid
before. `@repr(c)` is optional for value passing but required for the explicit
header/layout promise; adding it is non-breaking. The value-only FFI ABI and
`AEGIR_RT_ABI_VERSION` are stable-tier surfaces
([`docs/reference/stability.md`](../reference/stability.md),
[`spec/compatibility.md`](../../spec/compatibility.md) §20.1); ABI version
changes require rebuild and are documented in `CHANGELOG.md`. See
`docs/guide/migration/0.6.0-m6.md` and
[`spec/version.md`](../../spec/version.md) §V.3 for the pre-1.0 lane.
