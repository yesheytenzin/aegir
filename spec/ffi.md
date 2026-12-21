# Aegir M2 — Foreign Function Interface

This section is normative for M2. The M2 FFI is a deliberately small,
value-only C boundary: no raw pointers, no C strings, no callbacks, and no
ownership transfer cross the boundary.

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
* `lang check` accepts valid `extern` declarations. The dev VM and reference
  interpreter cannot link host C symbols; if execution reaches a call to an
  `extern` function they trap `R0005` (`external call unavailable in VM`).
  `lang build` (and `lang run --release`) compiles and links native C and calls
  the host symbol. `lang build --link <obj-or-lib>` adds C objects/static
  libraries to the link in addition to `librt`.

## §11.2 Types, layout, and ABI safety

The signature of an `extern` function MUST use only C-compatible M2 types,
otherwise `E0330` at the offending return/parameter type:

* `void` is allowed only as the return type;
* `bool`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64` map directly to C `bool`,
  `int32_t`, `int64_t`, `uint32_t`, `uint64_t`, `float`, `double` (LP64);
* a user `struct` whose fields are all `bool`, `i32`, `i64`, `u32`, `u64`,
  `f32`, or `f64` is passed/returned by value using the C struct layout of
  §12.4; a struct containing `str` (or any other non-C type) is rejected with
  `E0330`;
* `str`, `chan`, `mutex`, `atomic`, `Thread`, reference types `&T`/`&mut T`,
  enum types, and `void` parameters are rejected with `E0330` in an `extern`
  signature;
* unknown type names in the signature remain `E0303`, and reference types are
  rejected as `E0330` for the FFI boundary (not `E0327`).

The emitted C declaration uses the exact declaration name, so the name MUST
also be a valid C identifier/symbol available from libc, the runtime, or a
linked object; collisions with C keywords or incompatible libc declarations
are reported by the host C compiler as a build failure (exit 1). Layout is
asserted by `_Static_assert` in the generated C and by C interop tests.

## §11.3 Ownership and safety

Because M2 allows only value parameters and value/void returns of scalar and
flat C structs, the FFI boundary transfers no ownership and cannot retain an
Aegir pointer or string: a call borrows argument values for the duration of
the call and returns a fresh value. `extern` calls are therefore allowed from
safe Aegir code without an `unchecked` block (the `extern` declaration itself
is the trusted FFI contract). Pointer parameters, length-delimited string
marshalling helpers, callbacks from C into Aegir, and raw ownership transfer
are explicitly deferred beyond M2; no such syntax is accepted.

`src/runtime/` never invokes a shell, `system`, or `popen`; `lang build`
spawns the host C compiler with `fork`/`execvp` and an explicit argument vector
(no shell interpolation). The generated program links only `librt`, libc, and
pthreads and contains no compiler/VM symbols.

## §11.4 Exported functions, `@repr(c)`, and generated C headers

* **Exports.** `extern "C" Ret name(params) { body }` is a defined Aegir
  function exported with the exact C symbol `name` (no Aegir name mangling).
  Its return/parameter types MUST satisfy §11.2; violations are `E0330` at the
  offending type (or return type), reference parameters are `E0330`, duplicate
  names/builtins are `E0302`; generic export declarations are syntactically
  rejected (`E0202` on `[`); `main` cannot be exported (`E0315`). Empty
  parameter lists use C `(void)`. Exported functions are ordinary callable
  Aegir functions inside the program and execute identically in VM,
  reference, and native execution; in native output they are emitted with
  external linkage under the exact C name while other functions remain
  `static ag_fn_N`. Exported calls still use value-only ownership: scalars and
  flat structs are copied by value, with no pointer/allocator ownership
  transfer in this model.
* **`@repr(c)`.** `@repr(c) struct Name { ... }` is the only accepted
  declaration attribute (`attribute` grammar; `@repr(c)` is spelled with
  identifier tokens `repr` and `c`). It is valid only on non-generic structs;
  invalid placement/name/arguments or a field type outside the C-compatible
  value predicate (`bool`, integer and `f32`/`f64` scalars, nested flat
  structs; array fields are not accepted) is `E0351`.
  Struct layout is already declaration-order LP64 C layout (§12.4); the
  attribute makes the C-layout promise explicit and the compiler emits
  `_Static_assert` checks for size, alignment, and field offsets in generated
  C (size, alignment, and every field offset). Layout assertions must hold
  for every `@repr(c)` struct and flat struct passed by value in FFI tests.
* **Generated headers.** `lang build <file.agr> --emit=header` prints a
  deterministic, include-guarded C/C++-compatible header to stdout containing:
  `stdbool.h`/`stdint.h`/`stddef.h`, typedefs for all `@repr(c)` structs and
  FFI-referenced flat structs (with `_Static_assert` size/alignment checks
  under C11), and one prototype per exported function using the exact C types
  and parameter names. `--emit=header` does not invoke the C compiler and
  cannot be combined with `-o`/`--json` (same rule as `--emit=c|ir|proof|cfg`). Compiled
  C interop tests (`tests/ffi/run-ffi-tests.sh`) generate the header, compile a
  C helper that includes it, link the helper with `--link`, and verify C
  calling into exported Aegir functions with `@repr(c)` structs by value.
* **Deferred FFI surface.** Raw pointer, slice, and string marshalling,
  function-pointer callbacks, and allocator/ownership transfer remain
  deferred (`deferred.ffi_pointers`). Language-level raw pointer types
  (`*T`/`*mut T`) and slices (`&[T]`/`&mut [T]`) exist for in-language use
  (§03.22, §07.12) but an `extern "C"` or exported signature with a pointer or
  slice type is rejected with `E0330`; when pointer/slice FFI is added its
  operations must require the `unchecked` boundary (§07.11).
