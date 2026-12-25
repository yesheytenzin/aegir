# Aegir M5 — Types and Type Checking

This section defines the type universe, typing rules, literal contextual
typing, scopes, and name resolution. All types are **explicit** in
declarations; there is no type inference for bindings and no implicit numeric
conversion anywhere.

## §03.1 Type universe

M6 types are built-in scalar/string/handle types, predeclared `buf`, user
defined struct and enum types (including generic definitions and the prelude's
`Option[T]`/`Result[T, E]`), fixed-length arrays, reference types, fat-pointer
slice views, and nullable raw pointer types. Every
type has one identity (structural after declaration collection; two
declarations with the same name in the type namespace collide with `E0302`).

| Type | Kind | Values / rules |
|---|---|---|
| `void` | no-value return type | none; valid only as a function return type; other positions are `E0319` |
| `bool` | boolean scalar | `true`, `false`; Copy |
| `i32` | signed 32-bit integer | −2,147,483,648 .. 2,147,483,647; Copy |
| `i64` | signed 64-bit integer | −9,223,372,036,854,775,808 .. 9,223,372,036,854,775,807; Copy |
| `u32` | unsigned 32-bit integer | 0 .. 4,294,967,295; Copy |
| `u64` | unsigned 64-bit integer | 0 .. 18,446,744,073,709,551,615; Copy |
| `f32` | IEEE-754 binary32 float | finite/subnormal/±0/±infinity/NaN; round-to-nearest-even; Copy; §03.20, §04.6 |
| `f64` | IEEE-754 binary64 float | finite/subnormal/±0/±infinity/NaN; round-to-nearest-even; Copy; §03.20, §04.6 |
| `str` | immutable byte string | byte sequence of length 0 .. 65,535; Copy; allocates only via `str_concat`/`str_slice` |
| `chan[T]` | channel handle | Copy Send/Share handle carrying `T` messages (§10.2, §10.6); bare `chan` is `chan[i64]` |
| `mutex[T]` | mutex handle | Copy Send/Share OS mutex handle; bare `mutex` has no payload, `mutex[T]` guards a `T` payload (§10.3, §10.6) |
| `atomic[T]` | atomic handle | Copy Send/Share atomic of `bool`/integer `T` (§10.3, §10.6); bare `atomic` is `atomic[i64]` |
| `Thread` | thread join handle | predeclared type name (not a keyword); move-only, not Send, consumed by `join`/`detach` (§10.1) |
| `buf` | runtime slot buffer handle | predeclared type name (not a keyword); Copy handle (not Send, not Share) created by `buf_new`; its slots are reachable only in `unchecked` blocks (§03.17, §07.7) |
| `T[N]` | fixed-length array | N in 1..65,536; element type may be a Copy scalar (`bool`/integers/`f32`/`f64`/`str`) or a reference type (`&T`/`&mut T`, lexed as `&T[N]`/`&mut T[N]`); never `void`, arrays, `Thread`, or user aggregates (`E0343`); Copy for scalar/str elements, move-only for reference elements; §03.15 |
| `struct Name { ... }` | user-defined product type | fields may be Copy scalars, nested structs/enums, fixed arrays of those, references (`&T`/`&mut T`, with §07.2 lexical-origin rules; drop-managed types cannot contain references, `E0349`), and inhabited recursive aggregate types (boxed pointer-sized values, §03.1/§07.8); move-only (§07.1); generic definitions §03.16 |
| `enum Name { ... }` | user-defined sum type | variants with zero or more payload entries of any non-void value type except `Thread`, including references (with §07.2 lexical-origin rules) and inhabited recursive aggregate types; move-only (§07.1); generic definitions §03.16 |
| `Option[T]`, `Result[T, E]` | prelude generic enums | defined in `stdlib/prelude.agr` and auto-imported (§14.2, §18.1) |
| `&T` | shared reference | read-only view of a local or caller target; allowed as a parameter, local, return, struct field, enum payload, array element (`&T[N]`), or generic type argument; Copy non-owning view subject to §07.2 lexical-origin rules |
| `&mut T` | unique mutable reference | read-write view of a local or caller target; allowed in the same positions; Copy view that cannot be copied from a reference place (`E0402`) and is consumed/reborrowed under §07.2 |
| `&[T]` | shared slice view | fat pointer `(ptr, len)` over contiguous `T` elements (`T` Copy scalar or `str`); read-only; bounds-checked indexing/slicing; allowed as parameter/local/return; Copy view, not storable in fields/payloads/generic args (§03.22) |
| `&mut [T]` | unique mutable slice view | fat pointer `(ptr, len)` permitting element writes; same placement and borrow rules as `&[T]`; cannot be copied into a local (§03.22) |
| `*T` | shared raw pointer | nullable Copy machine pointer to `T` (Copy scalar/`str`, or FFI structs/`void` in FFI contexts); creation/dereference/arithmetic require `unchecked`; allowed in locals/params/returns/fields/payloads; FFI-safe as `const T *` with `unchecked` (§11) |
| `*mut T` | mutable raw pointer | nullable Copy machine pointer permitting writes through `*p = v`; same rules as `*T`; FFI-safe as `T *` with `unchecked` (§11) |
| `fn(T1, ..., Tn) -> R` | first-class function value | Copy Send/Share callable value carrying a concrete function target and (for closures) an immutable captured Copy-value environment; parameters must be valid non-`void` value types (no reference, slice, raw pointer, or `Thread`; `fn` nests recursively), and `R` is `void` or a valid value type; defined top-level functions and lambdas produce values; called indirectly with `f(args...)`; not storable in fixed arrays (`E0343`) or usable as an FFI type (§03.22, §04.3) |
| module `global` storage | explicitly synchronized scalar cell (§06.14) | `global NAME: Type = expr;` where `Type` is `bool`, `i32`, `i64`, `u32`, or `u64`; each access is a sequentially consistent atomic load/store; no address/borrow; flat cross-module value namespace |

* All four integer types have two's-complement representation when stored and
  when passed to functions. Arithmetic semantics are defined in §04.6 (signed
  overflow traps; unsigned arithmetic wraps modulo `2^N`); bitwise and shift
  semantics are defined in §04.20. `f32`/`f64` are IEEE-754 binary32/binary64
  values whose operations never trap; semantics are in §03.20 and §04.6.
* **Field and payload types:** allow nested structs/enums, arrays, generic
  instantiations, references (`&T`/`&mut T`), and recursive aggregate
  definitions. A by-value recursive cycle (direct or indirect through struct
  fields/enum payloads, including generic instantiations) is accepted only
  when its strongly connected aggregate component is **inhabited**: it has a
  finite construction path, which requires an enum in the cycle with at least
  one terminating variant (nullary, or whose payloads do not lead back into
  the cycle), such as prelude `Option[T]::None`. Accepted recursive aggregate
  types use **boxed indirection**: every value of a recursive aggregate type
  (any concrete struct/enum whose field/payload graph reaches itself) is a
  pointer-sized owned box to its aggregate body; fields/payloads of such a
  type are pointer-sized (LP64 8/8). Cycles with no finite construction path
  (struct-only cycles, enums whose every variant is recursive, and generic
  instantiations thereof) have infinite size/construction depth and are
  rejected with `E0328` at the offending field/payload type token. `Thread`
  is rejected with `E0343`; `void` with `E0319`; references remain rejected
  only in cast targets, constants/globals, and explicit slot builtin type
  arguments other than those of `slot_load` (`E0327`), while struct fields, enum payloads, reference arrays
  (`&T[N]`/`&mut T[N]`), and generic type arguments accept references under
  the lexical-origin rules of §07.2. Arrays may only have Copy scalar/`str`
  or reference element types (§03.15); reference arrays are move-only. A
  struct or enum that stores a drop-managed value in a field or payload is
  itself drop-managed (§07.9). A drop-managed type cannot be recursive and
  cannot contain references, directly or transitively (`E0349`).
* **Copy vs move types:** `bool`, all integer types, `f32`, `f64`, `str`,
  `chan`, `mutex`, `atomic`, `buf`, fixed arrays of Copy scalars/`str`, and
  reference view types are Copy for ownership purposes; `Thread`, fixed arrays
  of references (`&T[N]`/`&mut T[N]`), and structs and enums are move-only
  regardless of field types. A `str` copy shares immutable bytes; a reference
  view may be bound to a lexically scoped local, passed to a reference
  parameter, returned under the non-escaping rules of §07.2, or stored in
  struct fields, enum payloads, arrays, and generic type arguments under the
  lexical-origin/borrow rules of §07.2. A mutable reference variable or
  reference place cannot be copied (`E0402`); mutable-reference capabilities
  can be consumed into stored reference positions instead. Raw pointers are
  Copy values that may be stored in fields/payloads; FFI pointer/slice/reference/
  string/callback signatures are accepted with the `unchecked` boundary
  (§11.2, §11.3).
* **Production safety typing (M6):** a non-Copy struct may declare one
  `drop Type { ... }` destructor (the type becomes drop-managed, §07.9); the
  destructor body treats `self` as the moved-in value of `Type` (fields read
  through `self.field`, moving `self` is `E0349`). A value of a drop-managed
  type may be used as a local, parameter, or return type and as a struct field
  or enum payload type, which makes the containing type drop-managed too. `@repr(c)`
  applies only to non-generic structs whose fields are C-compatible (`E0351`,
  §11.4).
* **No implicit conversions** between any types, including integer
  widths/signedness, `f32`/`f64`, integers/floats, `bool`/numbers, `str`,
  references, and user types. Explicit `as` casts are defined for
  bool/integer/float scalar sources to integer/float targets (§03.10). There
  is no truthiness: only `bool` is accepted where a condition or logical
  operand is required.
* Unknown type names in any type position are `E0303` at the type token.
  Reference types outside parameters, local declarations, function returns,
  struct fields, enum payloads, array element types, and generic type
  arguments (cast targets, constant/global types, explicit slot builtin type
  arguments) are `E0327` at the `&` token (or type start). `void` in a
  local/parameter/field/payload position is `E0319`. Wrong generic argument
  count/kind is `E0342`; array type/length violations are `E0343`.
  Escaping/dangling reference returns, out-of-scope reference storage, or
  unprovable reference-local initializers are `E0408` (§07.2).

## §03.2 Built-in function signatures

Eighty-two builtin functions are predeclared in the function namespace
(§06.6):

| Name | Parameters | Return |
|---|---|---|
| `print_i32` | `i32` | `void` |
| `print_i64` | `i64` | `void` |
| `print_u32` | `u32` | `void` |
| `print_u64` | `u64` | `void` |
| `print_f32` | `f32` | `void` |
| `print_f64` | `f64` | `void` |
| `print_str` | `str` | `void` |
| `print_bool` | `bool` | `void` |
| `print_nl` | none | `void` |
| `chan_create` | `i32` (plus optional explicit type argument `[T]`) | `chan[T]` (default `T = i64`) |
| `chan_send` | `chan[T]`, `T` | `bool` |
| `chan_recv` | `chan[T]`, `&mut T` | `bool` |
| `chan_close` | `chan[T]` | `void` |
| `chan_try_send` | `chan[T]`, `T` | `bool` |
| `chan_try_recv` | `chan[T]`, `&mut T` | `bool` |
| `chan_is_closed` | `chan[T]` | `bool` |
| `mutex_create` | none, or explicit `[T]` with one `T` initializer | `mutex` (plain) or `mutex[T]` |
| `mutex_lock` | `mutex` or `mutex[T]` | `void` |
| `mutex_unlock` | `mutex` or `mutex[T]` | `void` |
| `mutex_get` | `mutex[T]`, `&mut T` (`T` Copy) | `void` |
| `mutex_swap` | `mutex[T]`, `T` | `T` (previous payload) |
| `atomic_create` | `T` (plus optional explicit type argument `[T]`) | `atomic[T]` (default `T = i64`) |
| `atomic_load` | `atomic[T]` | `T` |
| `atomic_store` | `atomic[T]`, `T` | `void` |
| `atomic_add` | `atomic[T]`, `T` (integer `T`) | `T` (previous value) |
| `atomic_cas` | `atomic[T]`, `T`, `T` | `T` (observed value) |
| `atomic_load_ord` | `atomic[T]`, `str` ordering (`relaxed`/`acquire`/`seq_cst`) | `T` |
| `atomic_store_ord` | `atomic[T]`, `T`, `str` ordering (`relaxed`/`release`/`seq_cst`) | `void` |
| `atomic_add_ord` | `atomic[T]`, `T` (integer), `str` ordering (any) | `T` |
| `atomic_cas_ord` | `atomic[T]`, `T`, `T`, `str` ordering (any) | `T` |
| `atomic_fence_ord` | `str` ordering (`acquire`/`release`/`acq_rel`/`seq_cst`) | `void` |
| `atomic_wait` | `atomic[T]`, `T` expected, `i64` timeout ms (unchecked only) | `bool` |
| `atomic_wake_one` | `atomic[T]` (unchecked only) | `void` |
| `atomic_wake_all` | `atomic[T]` (unchecked only) | `void` |
| `join` | `Thread` | `void` |
| `detach` | `Thread` | `void` (rejected inside `scope`, `E0331`) |
| `await` | `Thread` (async task handle; same join semantics) | `void` |
| `task_cancel` | `&mut Thread` | `bool` |
| `task_cancelled` | none | `bool` |
| `task_sleep_ms` | `i64` | `bool` |
| `task_set_workers` | `i32` | `void` |
| `thread_yield` | none | `void` (cooperative task yield inside async tasks) |
| `clock_now_ms` | none | `i64` (monotonic milliseconds since process start) |
| `timer_after` | `i64` ms | `i64` absolute monotonic deadline (saturating; `ms <= 0` is now) |
| `timer_expired` | `i64` deadline | `bool` |
| `timer_remaining_ms` | `i64` deadline | `i64` (clamped to `>= 0`) |
| `timer_wait` | `i64` deadline | `bool` (cancellable sleep until deadline; false if the calling task is cancelled) |
| `task_await_timeout` | `&mut Thread`, `i64` ms | `bool` (true when task done within timeout; cancellation-aware) |
| `raw_alloc` | `i64` bytes (unchecked only) | `*mut i64` zeroed raw allocation |
| `raw_free` | `*mut i64` (unchecked only) | `void` (null is a no-op; invalid pointer traps `R0000`) |
| `ptr_addr` | `*mut i64` (unchecked only) | `u64` (null is 0) |
| `ptr_from_addr` | `u64` (unchecked only) | `*mut i64` (0 is null) |
| `ptr_atomic_load` | `*mut i64` (unchecked only) | `i64` (seq_cst) |
| `ptr_atomic_store` | `*mut i64`, `i64` (unchecked only) | `void` (seq_cst) |
| `ptr_atomic_cas` | `*mut i64`, `i64` expected, `i64` desired (unchecked only) | `i64` observed value (seq_cst) |
| `ptr_atomic_add` | `*mut i64`, `i64` delta (unchecked only) | `i64` previous value (seq_cst, wrapping) |
| `thread_alloc_setup` | none | `void` (install/enable counted per-thread allocator, reset counters) |
| `thread_alloc_reset` | none | `void` (uninstall hooks, zero counters) |
| `thread_alloc_active` | none | `bool` |
| `thread_alloc_count` | none | `i64` (successful routed allocations on this thread) |
| `thread_alloc_bytes` | none | `i64` (requested bytes routed on this thread) |
| `str_len` | `str` | `i64` |
| `str_byte` | `str`, `i64` | `i32` |
| `str_slice` | `str`, `i64`, `i64` | `str` |
| `str_concat` | `str`, `str` | `str` |
| `str_eq` | `str`, `str` | `bool` |
| `assert` | `bool` | `void` |
| `buf_new` | none | `buf` |
| `buf_reserve` | `buf`, `i64` (plus optional type argument `[T]`) | `void`; `unchecked` only |
| `buf_free` | `buf`, or `buf`, `i64` low, `i64` high (the latter needs `[T]`, the former allows it) | `void`; `unchecked` only |
| `slot_load` | `buf`, `i64` (plus explicit type argument `[T]`) | `T`, any slot type, or a reference when the type argument is `&T`/`&mut T`; `unchecked` only |
| `slot_store` | `buf`, `i64`, `T` (plus explicit type argument `[T]`) | `void`; `unchecked` only |
| `slot_get_opt` | `buf`, `i64` index, `i64` length (plus explicit `[T]`) | `Option[T]` (`None` if index is outside `0..min(length, capacity)`), T Copy; `unchecked` only |
| `slot_try_push` | `buf`, `i64` index, `i64` cap, `T` (plus explicit `[T]`) | `i64` (`index + 1` after storing when `index < min(cap, capacity)`, else `-1`), T Copy; `unchecked` only |
| `eprint_str` | `str` | `void` |
| `eprint_nl` | none | `void` |
| `fs_read_file` | `str`, `&mut str` | `bool` |
| `fs_write_file` | `str`, `str` | `bool` |
| `fs_exists` | `str` | `bool` |
| `arg_count` | none | `i32` |
| `arg_at` | `i32` | `str` |
| `slice_len` | `&[T]` or `&mut [T]` | `i64` (dynamic element count; `E0306` for non-slice) |

Their observable behavior is in §04.4, §04.10, §04.18, §03.17,
`spec/concurrency.md`, and `spec/stdlib.md`; `join`/`detach`/`await` consume
(move) their `Thread` argument and `chan_recv`/`chan_try_recv`/`mutex_get`
borrow their `&mut T` argument for the call (so `&mut` rules of §07.2 apply).
Generic handle builtins infer `T` from the handle argument (`chan[T]`,
`mutex[T]`, `atomic[T]`); create builtins accept an optional explicit `[T]`
type argument and reject it on other builtins (`E0342`). Builtins are functions, not values:
they cannot be assigned, passed, or used as expressions except as the callee
of a `call_expr`.

## §03.3 Typing rules and untyped literals

An integer or floating-point literal token has no intrinsic width or
signedness. During type checking, expressions are typed by two mutually
recursive functions:

* `synth(e)` returns either a real type, the pseudo-type **`IntLit(n)`** for an
  untyped integer literal expression with mathematical value `n`,
  **`FloatLit(lexeme, sign)`** for an untyped floating-point literal expression
  with normalized decimal lexeme and folded sign, **`Untyped`** for a
  composite expression made only of untyped integer literals (such as
  `1 + 2`), or **`UntypedFloat`** for a composite expression made only of
  untyped float literals (such as `1.5 + 2.25`), or reports the indicated
  diagnostic.
* `check(e, T, C)` checks `e` against an expected real type `T`, reporting
  diagnostic `C` (supplied by the context) for a non-numeric type mismatch,
  `E0317` for an integer literal value outside `T`'s integer range, and `E0353`
  for a floating-point literal that overflows to infinity or a nonzero value
  that underflows to zero in `T`.

`IntLit(n)`, `FloatLit`, `Untyped`, and `UntypedFloat` are **not** real types:
they MUST NOT appear as the type of a variable, parameter, return value, or
argument after checking. Every expression that reaches an observable position
(initializer, assignment, argument, return, condition, expression statement)
is resolved to a real type by `synth`/`check`; an `Untyped` expression in an
expression statement defaults to `i32`, and an `UntypedFloat` expression in an
expression statement defaults to `f64` (§03.4).

### Literal and unary rules

1. **Integer literal token** with decoded value `n` (`0 ≤ n ≤ 2^64−1`):
   `synth = IntLit(n)`. **Floating-point literal token** (§01.11) with
   normalized decimal lexeme: `synth = FloatLit(lexeme, +)`.
2. **Parenthesized** `( e )`: same `synth`/`check` as `e` (parentheses only
   group).
3. **Unary `-`**:
   * If `synth(operand)` is `IntLit(n)`, the result is `IntLit(-n)`
     (mathematically, no wrapping; `- -1` is `IntLit(1)` and
     `-9223372036854775808` is `IntLit(-9223372036854775808)`).
   * If `synth(operand)` is `FloatLit(lexeme, sign)`, the result is
     `FloatLit(lexeme, !sign)`; the folded sign is applied after rounding to the
     contextual float type, so `-0.0` yields negative zero and a folded range
     diagnostic `E0353` is reported at the leading `-` token.
   * If `synth(operand)` is `Untyped`, the result is `Untyped`; if it is
     `UntypedFloat`, the result is `UntypedFloat`.
   * If `synth(operand)` is `i32` or `i64`, the result is that same type. If it
     is `f32` or `f64`, the result is that same type and the operation negates
     the IEEE value (flipping the sign bit, including for `-0.0` and NaN).
   * Otherwise (including `u32`, `u64`, `bool`, `str`, `void`) the rule fails
     at the `-` token with `E0314` (invalid operand type for operator).
4. **Unary `!`**: `check(operand, bool, E0314)`; result `bool`.
   **Unary `~`**: if `synth(operand)` is `IntLit(n)` or `Untyped`, the result
   is `Untyped` (the width-dependent complement is applied after context type
   resolution, §04.20); if `synth(operand)` is a real integer type `T`
   (`i32`, `i64`, `u32`, `u64`), the result is `T`; otherwise `E0314` at the
   `~` token.
5. **Variable reference** `identifier`: resolve to the innermost visible local
   or parameter (§03.6). If not found:
   * if the name is a top-level function or builtin, report `E0316` at the
     identifier (function name cannot be used as a variable/value);
   * otherwise report `E0301` at the identifier (unknown identifier).
   If found, the variable must not already have been moved (`E0401`) and must
   not be currently mutably borrowed (`E0402`); its `synth` type is its
   declared type. Using a non-Copy (struct/enum) variable as a value in a
   consuming context (initializer, argument, return, assignment RHS,
   expression statement discard) moves it (§07.1); a Copy variable is copied.
   Reading fields and borrowing do not move the base variable (§03.9, §07.2).
6. **Call** `identifier ( arguments )`: resolve the callee name in the
   function namespace (user functions + builtins). If not found, `E0318` at
   the callee identifier. Check the argument count against the signature; a
   mismatch is `E0305` at the callee identifier. For each argument in source
   order, `check(arg, parameter_type, E0306)` at that argument (an integer
   literal outside the parameter type's range yields `E0317` at the literal
   instead of `E0306`). Non-Copy struct/enum arguments are moved from
   variables; a reference parameter expects a borrow expression `&x`/`&mut x`
   of the matching base type and mutability (type mismatch is `E0306` at the
   argument, i.e. the `&` token) or a reference parameter variable (a
   reborrow). A reference variable or place of type `&mut T` also satisfies a
   `&T` parameter, and a `&mut [T]` variable a `&[T]` parameter: the view is
   reborrowed as shared for the call (§07.2). Temporary argument borrows live until the call expression
   completes (§07.2). `synth` of the call is the declared return type, which
   may be `void`.

### Binary operator rules

For every binary operator, operands are typed left-to-right (the diagnostics
for the left operand are reported before the right operand's). Let `A` and `B`
be `synth(lhs)` and `synth(rhs)` after recursing into them.

**Integer unification** `unify_int(A, B)` is used by arithmetic, bitwise,
shift, relational, and equality operators on integer operands:

| `A` | `B` | Result |
|---|---|---|
| real integer `T` | real integer `T` | `T` |
| real integer `T` | real integer `U`, `T ≠ U` | error `E0314` at the operator |
| real integer `T` | `IntLit(n)` | check `n ∈ range(T)`; `E0317` at the literal if out of range; result `T` |
| `IntLit(n)` | real integer `T` | check `n ∈ range(T)`; `E0317` at the literal if out of range; result `T` |
| real integer `T` | `Untyped` | check(rhs, T, E0314); result `T` |
| `Untyped` | real integer `T` | check(lhs, T, E0314); result `T` |
| `IntLit(n)` | `IntLit(m)` or either `Untyped` and the other `IntLit`/`Untyped` | `Untyped` (value information is not needed beyond literal range checking; if the value is later needed, it is checked in context) |
| anything else (bool, str, void, non-integer) | any | error `E0314` at the operator |

**Floating-point unification** `unify_float(A, B)` is used by arithmetic,
relational, and equality operators on floating-point operands:

| `A` | `B` | Result |
|---|---|---|
| real float `T` | real float `T` | `T` |
| real float `T` | real float `U`, `T ≠ U` | error `E0314` at the operator |
| real float `T` | `FloatLit`/`UntypedFloat` | check against `T` (`E0353` on range); result `T` |
| `FloatLit`/`UntypedFloat` | real float `T` | check against `T` (`E0353` on range); result `T` |
| `FloatLit`/`UntypedFloat` | `FloatLit`/`UntypedFloat` | `UntypedFloat` |
| floats mixed with integers or any non-float type | any | error `E0314` at the operator |

**Arithmetic `+ - * / %` and bitwise/shift `& | ^ << >>`**:
For integer operands, `unify_int(synth(lhs), synth(rhs))`; if it succeeds with
real type `T`, the result is `T`; if both operands are untyped
(`IntLit`/`Untyped`), the result is `Untyped`. For floating-point operands,
only `+`, `-`, `*`, and `/` are allowed: `unify_float` resolves the operands,
giving real type `T` (`f32`/`f64`) or `UntypedFloat`; `%`, `&`, `|`, `^`, `<<`,
and `>>` on any float operand (or mixing integers and floats) are `E0314` at
the operator. Both operands MUST have the same type after resolution (so a
shift count must have the same type as the shifted operand); anything else is
`E0314` at the operator. Float semantics are in §04.6; bitwise and shift
result semantics are in §04.20.

**Relational `< <= > >=`**:
For integer operands, `unify_int(synth(lhs), synth(rhs))`; both operands MUST
be integers of one type (not bool). For floating-point operands,
`unify_float`; both operands MUST be floats of one type. If the unified result
is `Untyped`, both operands are additionally checked as `i32` (a literal
outside `i32` range reports `E0317` at that literal); if it is `UntypedFloat`,
both operands are checked as `f64` (`E0353` on range). For string operands,
both operands MUST be `str` (`str` ordering is bytewise lexicographic per
§04.7). Mixing integers and floats, mixing `str` with any non-`str` type, or
comparing `bool`/aggregates is `E0314` at the operator. Result: `bool`.

**Equality `== !=`**:
* `bool == bool`, `bool != bool`: result `bool`.
* Integer operands: `unify_int(synth(lhs), synth(rhs))`; if both are untyped,
  both are checked as `i32` (`E0317` if out of range); result `bool`.
* Floating-point operands: `unify_float(synth(lhs), synth(rhs))`; if both are
  untyped, both are checked as `f64` (`E0353` if out of range); result `bool`.
  NaN is unequal to every value including itself (`==` false, `!=` true);
  `-0.0 == 0.0` is true.
* `str == str`, `str != str`: byte-wise equality (`str_eq` semantics); result
  `bool`.
* `bool` vs integer/float (or any other mixed pair), integer vs float, `str`
  vs a non-`str` type, `void` vs anything, or any pair not listed: `E0314` at
  the operator.

**Logical `&& ||`**:
`check(lhs, bool, E0314)`; `check(rhs, bool, E0314)`; result `bool`. Evaluation
short-circuits per §04.8.

### `check(e, T, C)` rule

1. If `synth(e)` is `IntLit(n)`:
   * if `T` is an integer type: succeed iff `min(T) ≤ n ≤ max(T)`, else
     `E0317` at the start of `e`;
   * otherwise (T is `bool`, `str`, `void`, or a float type): report `C` at
     the start of `e`.
   If `synth(e)` is `FloatLit(lexeme, sign)`:
   * if `T` is `f32` or `f64`: round the decimal lexeme to `T` with
     round-to-nearest-even and apply the folded sign; if the rounded magnitude
     is infinite or a nonzero decimal rounds to zero, report `E0353` at the
     literal start (`-` token for a folded leading minus); otherwise the
     expression has type `T`;
   * otherwise report `C` at the start of `e`.
2. If `synth(e)` is `Untyped`:
   * if `T` is an integer type: recursively push `T` down into the untyped
     expression:
     * `( inner )`: `check(inner, T, C)`;
     * binary arithmetic/bitwise/shift `a op b`: `check(a, T, C)` then
       `check(b, T, C)`;
     * unary `-`: `T` MUST be `i32` or `i64` (else `E0314` at `-`), then
       `check(operand, T, C)`;
     * unary `~`: `check(operand, T, C)` (all four integer types are valid);
     * any other untyped form cannot occur (literals are `IntLit`).
     On success the expression has type `T`.
   * otherwise report `C` at the start of `e`.
   If `synth(e)` is `UntypedFloat`:
   * if `T` is `f32` or `f64`: push `T` down through parenthesized/folded
     expressions and the binary `+ - * /` and unary `-` nodes of the
     expression, checking every constituent literal against `T` (`E0353` on
     range); on success the expression has type `T`;
   * otherwise report `C` at the start of `e`.
3. If `synth(e)` is a real type `S`: succeed iff `S = T`, else report `C` at
   the start of `e`. In particular a `void` call used where a value of type `T`
   is required reports `C` (or `E0306`/`E0308`/`E0311`/`E0304`/`E0307` as
   supplied by the context; `E0314` as an operator operand).
4. `C` is never used for range errors: integer-literal range errors are always
   `E0317` and floating-point-literal range/precision errors are always
   `E0353`, at the literal token.

Examples (all valid): `f32 x = 1.5;` checks the literal against `f32`;
`f64 y = (1.0 + 2.0) * 3.0;` pushes `f64` into the untyped float expression;
`f32 z = 1.0e40;` is `E0353` (overflow); `f64 w = 1;` is `E0304` (no implicit
integer-to-float conversion); `i32 x = 1 + 2;` checks `1+2` against `i32`;
`i64 y = 3; u64 z = 18446744073709551615;` literals check against their
declared types; `i32 a = 1; i64 b = a + 2;` is **invalid** (`a + 2` types to
`i32`, then initializer `i64` vs `i32` reports `E0304` at `a + 2`);
`-2147483648` is a valid `i32`, `2147483648` as `i32` is `E0317`;
`u32 m = -1;` is `E0317`.

## §03.4 Statement and declaration typing

The following contexts supply the expected type and the mismatch code:

| Construct | Requirement | Diagnostic |
|---|---|---|
| local declaration `T x = e;` | `T` must resolve to a built-in non-`void` value type (including `f32`/`f64`), a user struct/enum, a fixed array, or a reference type; `check(e, T, E0304)`; reference initializers must be a borrow expression or shared reference place of provable origin; reference-containing aggregates track local/external origin and lexical borrows (§07.2) | `E0303` unknown type (at type), `E0327` reference in disallowed type position, `E0319` void type (at type), `E0304` initializer mismatch, `E0317`/`E0353` literal range, `E0402` copying a mutable reference, `E0408` unprovable reference initializer; duplicate name `E0302` at `x` |
| module or block constant `const NAME: T = e;` | top-level or direct `block_item`; `T` must resolve to `bool`, `i32`, `i64`, `u32`, `u64`, or `str`; `check(e, T, E0304)`; `e` must be a constant expression (§04.21, §06.13) | `E0303` unknown type, `E0319` void, `E0327` reference, `E0352` unsupported type/non-constant/cycle/trap, `E0304` initializer mismatch, `E0317` literal range, `E0302` same-scope/module duplicate (module constants also conflict with function/builtin names) |
| assignment `lvalue = e;` | lvalue must be a local, a field path rooted at a local struct or mutable reference place (including reference-typed field paths), an array element of a local array, or a dereference of a mutable-reference place; `check(e, type(lvalue), E0311)`; reference-containing RHS values follow origin/scope rules and cannot be stored through reference-typed bases (§07.2) | `E0310` undeclared target, `E0316` function name target, `E0311` mismatch, `E0317` literal range, `E0403` assignment to borrowed value, `E0404` mutation through shared reference, `E0406` assignment to reference binding, `E0408` reference escape through reference, `E0322` field on non-struct, `E0329` deref non-reference |
| compound assignment `lvalue op= e;` | `op=` is one of `+= -= *= /= %= &= \|= ^= <<= >>=`; target must be the same lvalue forms and have an integer or float type; float targets allow only `+ - * /`; `check(e, type(lvalue), E0314)` | `E0314` non-numeric target, float `%`/bitwise/shift, or mismatch at operator; `E0317`/`E0353` literal range; target validation errors as for assignment |
| `return;` | allowed only in a `void` function | in a non-void function: `E0308` at `return` |
| `return e;` | allowed only in a non-void function; `check(e, return_type, E0308)`; if the return type is a reference, `e` must be an externally-originated reference place; if the return type is an aggregate containing references, `e` must have no local-origin references (§07.2) | in a `void` function: `E0308` at `return`; mismatch `E0308`; literal range `E0317`; escaping reference `E0408` at the expression start |
| `if (e)` / `while (e)` | `check(e, bool, E0307)` | `E0307` at the condition expression |
| match guard `pattern if e` | `check(e, bool, E0307)` | `E0307` at the guard expression start |
| match expression arm value | each arm value has the match result type; when an expected type is supplied it becomes the result type, otherwise the first concrete arm type; untyped literal arms are checked against that type (§03.9) | `E0356` at the offending arm expression start |
| expression statement `e;` | `synth(e)`; if result is `IntLit(n)` or `Untyped`, `check(e, i32, E0304)` (so `1 + 2;` is valid `i32`, and a literal > 2147483647 reports `E0317`); if result is `FloatLit` or `UntypedFloat`, `check(e, f64, E0304)` (so `1.5;` is valid `f64`, and an out-of-range float reports `E0353`); any real type or `void` is allowed and discarded | mismatch `E0304`; literal range `E0317`/`E0353` |
| binary arithmetic / bitwise / shift / relational / equality / logical | operand rules in §03.3, §04.6, §04.20 | `E0314` at operator; literal range `E0317`/`E0353` |
| call argument | `check(arg, param_type, E0306)` | `E0306`, or `E0317`/`E0353` for literal range |
| condition / logical operand / `!` operand | must be `bool` | `E0307` for conditions; `E0314` for `!`, `&&`, `||` operands |

A `void`-typed call may appear only as the whole expression of an expression
statement (e.g. `print_nl();`). Using a `void` expression in any other context
reports the context's mismatch code as described above.

## §03.5 Function signature rules

For each `function_decl` in source order:

1. Validate the return type: resolve built-in or user struct/enum type or a
   reference type `&T`/`&mut T` with non-`void` base; an unknown name reports
   `E0303` at the type token, a reference to `void` is `E0319`. Reference
   return types are accepted for ordinary defined functions under the
   non-escaping rules of §07.2 (`E0408` for escaping returns); `extern "C"` and
   exported functions reject them with `E0330`. `void` is allowed as a return
   type for every function except `main` (§06.5); returning a struct/enum
   value by value is allowed and moves the returned value (§07.1).
2. Check the function name for duplicates against earlier top-level function
   declarations and against the builtin names. A duplicate is `E0302` at
   the second function's name token.
3. For each parameter left-to-right:
   * validate the parameter type: unknown type `E0303` at the type token;
     `void` parameter `E0319` at the type token; reference parameter `&T`/
     `&mut T` is allowed where the base type is a non-void value type (a
     reference to `void` is `E0319` at the `void` token);
   * check the parameter name against earlier parameter names in the same
     function: duplicate is `E0313` at the second parameter's identifier.
   * (Parameter count > 255 was already rejected at parse time with `E0205`.)
4. A function's return type `void` permits no value return; non-`void` requires
   a guaranteed return (§05.10) and `E0312` at the closing `}` of its body if
   missing.

Top-level function order is irrelevant: all signatures are collected and
validated before any body is checked, so a function may call any function
declared later in the same file (§06.3). Overloading does not exist: two
functions with the same name are always `E0302`, even with different parameter
lists.

## §03.6 Scopes, visibility, and shadowing

1. **Scopes** are introduced only by blocks `{ ... }`. The function body block
   is a scope that also contains the function's parameters. Parameters are
   considered declared, in parameter order, at the start of the body block.
   There is no function-outer scope for locals.
2. **Local declarations and block constants** appear only as `block_item`s
   directly inside a block. A local variable's scope begins **after its
   declaration statement finishes** (i.e., at the next statement in the same
   block), not inside its own initializer. Therefore `i32 x = x + 1;` in a
   block where an outer `x` exists reads the outer `x`; with no outer `x` the
   initializer reports `E0301` (self-reference does not see the new binding).
   This guarantees no uninitialized local read. A block constant
   (`const NAME: T = e;`, §06.13) is also declared at its statement and is
   visible after it, but its own name is in scope in its initializer so
   self-reference is a constant cycle `E0352` (unlike a local initializer).
3. **Duplicate declarations in the same scope are forbidden:** declaring a
   local or block constant with the same name as a parameter (at the top level
   of the body block), as an earlier local, or as an earlier block constant in
   the same block is `E0302` at the second declaration's identifier. Duplicate
   parameters are `E0313` (§03.5).
4. **Shadowing in an inner scope is allowed:** a nested block may declare a
   local or block constant with the same name as a local, block constant, or
   parameter in an enclosing scope. All references after the inner declaration
   resolve to the inner binding; after the inner block exits, the outer binding
   is visible again. A block constant may also shadow a module constant; the
   shadowing binding's initializer sees the new (self) name, not the shadowed
   binding (§06.13).
5. **Name resolution for value references** searches the innermost enclosing
   block scope outward to the function body scope. Parameters, locals, and
   block constants share this one value namespace (within a scope a duplicate
   binding is `E0302`; inner scopes shadow outer ones). If no block binding is
   found, a top-level module constant name resolves to its immutable typed
   value (§06.13), then a mutable module `global` name resolves to its
   synchronized scalar storage (§06.14); a local or block constant with the
   same name shadows either. Top-level functions and builtins live in a
   separate **function namespace**
   and are **not** found by value lookup; a bare function name used where a
   value is required is `E0316` (unless a local, block constant, or module
   constant with that name shadows it, in which case the value binding is
   found; a block constant may reuse a function/builtin name in value
   position).
6. **Name resolution for calls** (`identifier (...)`) searches only the
   function namespace (builtins + top-level functions including prototypes),
   never locals or globals. A local
   variable named `print_nl` or `add` does not change what `print_nl(...)` or
   `add(...)` calls. A name that is not in the function namespace is `E0318`
   even if a local with that name exists.
7. **Types** live in a separate type namespace containing the built-in
   type keywords plus top-level `struct` and `enum` declarations (which share
   one user-type namespace; duplicate type names report `E0302` at the second
   declaration, §03.9). Local variables/functions cannot shadow type names in
   type position. An unknown identifier in type position is `E0303`.
8. There are no block-level type or function declarations; nested functions
   and nested `struct`/`enum` declarations are `E0204`. Block-scope constants
   are allowed as `block_item`s (§06.13) and are declarations, not statements:
   `const` as an unbraced body or in a `for` initializer is rejected (`E0204`/
   `E0202`). Constants (module or block) cannot be reassigned (`E0352`),
   borrowed (`E0405`), or dereferenced (`E0329`), and using one as a call
   callee is `E0318` when no function of that name exists.
9. Each variable binding has its own move state and borrow records (§07). A
   shadowing declaration in an inner block creates a fresh binding whose move
   state starts unmoved; after the inner block exits the outer binding's move
   state is unchanged except for moves performed on it while visible.

Example of legal shadowing:

```agr
i32 main() {
    i32 x = 1;
    {
        i32 x = 2;
        print_i32(x);
    }
    print_i32(x);
    return 0;
}
```

Scope and duplicate diagnostics in evaluation order: declaration checks occur
in source order (type token, then name token duplicate check, then
initializer). Parameter scope entries are added before body statements are
checked.

## §03.7 Semantic pass order and determinism

A conforming implementation reports **at most one semantic diagnostic** — the
first in the fixed order below — and stops. This makes error positions and
codes deterministic for tests and agents.

0. **Type declaration pass:** (a) traverse top-level `struct`/`enum`
   declarations in source order and reject duplicate type names (`E0302` at
   the second name). (b) traverse type declarations in source order and
   validate every struct field / enum variant and payload left-to-right:
   resolve the type (`E0303` unknown; `E0319` void field/payload; references
   are accepted with §07.2 stored-reference rules), reject an uninhabited
   recursive aggregate cycle (`E0328`), reject duplicate field/variant names
   (`E0302`) and drop/reference restrictions (`E0349`). Enum duplicate variant
   names are checked at the variant name before resolving that variant's
   payload types; struct field types are validated before that field's
   duplicate-name check.
1. **Signature pass:** for each top-level function/prototype in source order:
   a)
   resolve return type (`E0303` unknown, `E0319` reference-to-void; reference
   returns are accepted for defined functions, `E0330` for extern/export); b)
   duplicate function name (`E0302`); c) for each parameter left-to-right:
   resolve type (`E0303` unknown, `E0319` void / reference-to-void), then
   duplicate parameter (`E0313`). Token order is return type, function name,
   parameter types/names.
1b. **Prototype matching pass:** match each non-extern prototype to its
   unique body-defined function (generic template for generic prototypes)
   comparing resolved or positionally alpha-equivalent generic signatures and
   matching prototype contract clauses against definition clauses (`E0359` at
   the prototype name, §06.15).
2. **Constant pass:** check top-level module constants only. (a) Traverse
   them in source order, resolve each declared type (`E0303` unknown, `E0319`
   void, `E0327` reference, `E0352` unsupported constant type), and check
   duplicate names against builtins, functions, and earlier constants
   (`E0302`); (b) evaluate each initializer in source order:
   `check(init, T, E0304)` restricted to constant expressions (§04.21,
   §06.13), with on-demand evaluation of referenced module constants (any
   order), cycle detection (`E0352` at the referencing identifier), and
   compile-time trap errors (`E0352` at the operator/`-`/`~` token). Function
   signatures are already collected so const/function name conflicts report at
   the second declaration. Block constants are checked in the body pass below.
2b. **Global passes:** validate top-level `global` declarations in source
   order: resolve the mandatory type (`E0303`/`E0319`/`E0327`; unsupported
   storage types or thread-restricted reference/drop globals `E0358`), check
   names/duplicates (`E0302`), validate reference-global aliases against
   earlier globals (`E0358`), then for scalar `bool`/integer pure constants
   fold compile-time initializers (`E0304`/`E0317`/`E0358`) or type-check
   runtime initializers in an empty scope (`check(init, T, E0304)`, `E0353`,
   direct `spawn`/self/cycle `E0358`). After the body pass, a global
   dependency pass collects direct/transitive mutable-global references from
   initializers and transitively called functions, rejects reachable `spawn`
   and cycles (`E0358`), orders runtime initialization topologically (ties by
   combined declaration order), and appends hidden init/fini functions
   (§06.14). Runtime global reductions/traps occur before `main`.
3. **Main check:** after all signatures, constants, and globals are collected, require a
   function named `main` with return type `i32` and zero parameters (`E0315`;
   §06.5). Missing `main` is reported at line 1, column 1; a wrong signature is
   reported at the `main` identifier.
4. **Body pass:** for each function body in top-level source order, check the
   body block's statements top to bottom. Non-Copy move state and borrow
   records are per function and per binding. Within a statement:
   * `Block`: check items in order.
   * `LocalDecl`: validate declared type (`E0303`/`E0319`), check duplicate
     name in the current block scope (`E0302`), then check the initializer with
     the variable not yet in scope (recursive expression checks), then
     `check(init, T, E0304)`, then insert the variable into the current scope.
   * `ConstDecl` (block constant): validate declared type (`E0303`/`E0319`/
     `E0327`/`E0352`), check duplicate name in the current block scope
     (`E0302`), insert the constant into the current scope in the unvisited
     state, then check/evaluate its initializer under constant-expression
     rules (`E0304`/`E0317`/`E0352`; self-reference is a cycle `E0352`, a
     later block constant is not in scope, and local/parameter references are
     `E0352`). The constant is then immutable and folded at all uses (§06.13).
   * `AssignStmt`: resolve the target identifier in the value namespace
     (`E0310` if not found; `E0316` if it is a function/builtin name and not
     shadowed by a local), then check the RHS with `check(rhs, type(x),
     E0311)` for `=` or `check(rhs, type(x), E0314)` for a compound operator
     (whose target must be an integer type), then (no new errors) mark
     assignment valid. The target is checked before the RHS.
   * `ExprStmt`: check the expression per §03.4 (left-to-right inside
     expressions: call arguments left-to-right; binary operands left-to-right;
     unary operand; condition before branch bodies).
   * `IfStmt`: check condition, then then-statement, then else-statement (if
     present).
   * `WhileStmt`: check condition, then body statement.
   * `ReturnStmt`: check per §03.4.
   * `BreakStmt`/`ContinueStmt`: if not lexically inside a `while` body,
     report `E0309` at the keyword; otherwise valid.
   * `EmptyStmt`: valid.
   * Function calls inside expressions: check arguments left-to-right; report
     callee resolution (`E0318`) before checking arguments? The callee
     identifier appears before the arguments in source, so resolve callee and
     check argument count (`E0318`, `E0305`) before typing arguments
     left-to-right.
   * After the body statements are checked without error, the guaranteed-return
     rule is applied for non-`void` functions; failure reports `E0312` at the
     body's closing `}`.

If a function body contains a semantic error, checking stops there (no later
body errors are reported).

## §03.8 Type diagnostics summary

| Code | Meaning | Where |
|---|---|---|
| `E0301` | unknown identifier in value position | identifier |
| `E0302` | duplicate declaration in same scope / top-level function name duplicate | second declaration's name |
| `E0303` | unknown type name | type token |
| `E0304` | initializer type mismatch (or untyped expression statement mismatch) | expression start |
| `E0305` | wrong number of call arguments | callee identifier |
| `E0306` | wrong argument type | argument start |
| `E0307` | condition is not `bool` | condition expression start |
| `E0308` | invalid return form or return type mismatch | `return` keyword (form) or returned expression start (type) |
| `E0309` | `break`/`continue` outside a `while` body | keyword |
| `E0310` | assignment target not declared | target identifier |
| `E0311` | assignment RHS type mismatch | RHS start |
| `E0312` | non-`void` function may finish without returning | function body closing `}` |
| `E0313` | duplicate parameter name | second parameter identifier |
| `E0314` | invalid operand type(s) for an operator | operator token |
| `E0315` | missing or invalid `main` | 1:1 (missing) or `main` identifier (wrong signature) |
| `E0316` | function/builtin name used as value or assignment target | identifier |
| `E0317` | integer literal value out of range for its contextual type | literal start |
| `E0318` | unknown function (call target not in function namespace) | callee identifier |
| `E0319` | `void` used as a local/parameter type | `void` token |

Detailed spans for context mismatch codes: `E0304`, `E0311`, `E0306`, `E0308`
(type case), and `E0307` are reported at the first token of the offending
expression. `E0317` is always at the first token of the integer literal
(including the `-` token of a negated literal). `E0314` is always at the
operator token (`-`, `!`, `+`, `*`, `/`, `%`, `==`, `<`, `&&`, etc.).

## §03.9 User-defined types (`struct`, `enum`)

### Struct declarations and values

* `struct Name { Type f; ... }` declares a product type with 1..16 fields.
  Every field type MUST be a Copy scalar (`bool`, `i32`, `i64`, `u32`, `u64`,
  `f32`, `f64`, `str`), nested struct, enum, fixed array of those, references
  (`&T`/`&mut T`), reference arrays (`&T[N]`), generic instantiations, or an
  accepted recursive aggregate type (§03.1); recursive definitions require a
  terminating enum base case and use boxed values, while uninhabited cycles
  are `E0328`. `void` is `E0319`; references remain rejected only in cast
  targets, constants/globals, and explicit slot builtin type arguments
  (`E0327`). A drop-managed struct cannot contain references or be recursive
  (`E0349`); reference fields follow §07.2. Duplicate field
  names are `E0302` at the second field name. Duplicate type names in the
  type namespace are `E0302` at the second type declaration.
* **Sealed structs.** A field may be marked `pub`. A struct with at least one
  marked field is *sealed*: its fields depend on each other, and only its own
  module may change them. In every other module
  * an unmarked field cannot be named in any expression (`E0371` at the field
    name);
  * a marked field can be read and borrowed with `&`; assigning it, compound
    assignment to it, and `&mut` borrows of it or of anything inside it are
    `E0371` at the field name;
  * the struct cannot be built with a struct literal (`E0371` at the struct
    name) and cannot be given a destructor (`E0371`).

  Type arguments, generic instantiation and inlining do not widen access: the
  module that contains the source text of the access decides. `unchecked`
  does not lift these rules. A struct with no marked field is unchanged.
* Struct literal `Name { f: e, ... }`:
  * `Name` must resolve to a struct in the type namespace; unknown is `E0303`
    at the name token, and an enum or non-type is `E0322` at the name token.
  * Every initializer field name must be a declared field (`E0320` at the
    field name), must not repeat a field (`E0302` at the duplicate field
    name), and every declared field MUST be initialized exactly once
    (`E0321` missing field at the struct name token). Fields may be written in
    any order; expressions are evaluated in **source order**, then stored into
    the struct value so the resulting field order follows the declaration.
  * Each field expression is checked against that field's declared type
    (`E0304` initializer mismatch, `E0317`/`E0353` literal range). Copy scalar
    fields (including `f32`/`f64`) are copied, so reading a field expression
    never moves its source variable.
  * Result type is the struct type. A struct value is move-only (§07.1).
    Reference fields follow the stored-reference origin rules of §07.2; a
    `&mut T` field initializer must be a fresh borrow expression or consume a
    mutable-reference place.
* Field access `base.field`:
  * `base` is evaluated as a place for a variable/struct or a value for a
    temporary. If `base` has a reference type `&S`/`&mut S`, it is
    automatically dereferenced to `S` (no explicit `*` needed).
  * The base type must be a struct (or a reference to one) after auto-deref,
    otherwise `E0322` at the field token. The field must exist (`E0320` at the
    field token). The result has the declared field type (including reference
    types and reference-containing aggregates).
  * Field read does not move the struct; it requires the base variable not
    moved (`E0401`) and not currently mutably borrowed (`E0402`). A shared
    borrow of the base permits reading its fields, except that reading a field
    whose type contains `&mut` through a shared `&` base is `E0404` and while
    the base holder has any active borrow is `E0402` (§07.2).
* Field assignment `base.field = rhs;` and compound field assignment
  `base.field op= rhs;` are assignment statements (§05.3).
  The base must be a local struct variable, an auto-dereferenced `&mut`
  reference, or a `&mut`-reference-typed field/element/deref place (shared `&`
  reference is `E0404`; assignment through a returned call reference is
  `E0408`). The base variable must not be moved (`E0401`); a direct local base
  must not have any active borrow (`E0403`); a reference base must not have a
  conflicting active borrow on its binding (`E0402`). Storing a
  reference-containing RHS through a reference-typed base is `E0408`
  (§07.2). Unknown field/non-struct/deref errors as above; the RHS is checked
  with `E0311`.

### Enum declarations and constructors

* `enum Name { V, V2(Type, ...), ... }` declares a sum type with 1..64
  variants and 0..16 payload entries per variant (Copy scalars including
  `f32`/`f64`, nested structs/enums, fixed arrays, references, reference
  arrays, generic instantiations, or accepted recursive aggregate types;
  `E0319`/`E0328`). Recursive enum definitions are accepted when at least one
  variant provides a finite terminating base case (for example a nullary
  variant such as `Nil`/`None`); an enum whose every variant leads recursively
  back into an uninhabited cycle is `E0328`; `void` is `E0319`, `Thread`
  `E0343`, and reference payloads follow §07.2, with generic instantiation
  depth > 32 `E0343`. Duplicate variant names are `E0302` at the second
  variant name; duplicate type names are `E0302` at the second type
  declaration.
* Constructor `Name::V` (zero payload) or `Name::V(arg, ...)`:
  * `Name` must resolve to an enum in the type namespace; unknown type is
    `E0303` at the name token; a struct/non-enum is `E0323` at the name token.
  * Variant `V` must belong to that enum (`E0323` at the variant token).
  * Argument count must equal the variant payload count (`E0305` at the
    variant token); each argument is checked against the corresponding
    payload type (`E0306` argument mismatch, `E0317`/`E0353` literal range).
  * Arguments are evaluated left-to-right and the resulting enum value has the
    enum type. It is move-only (§07.1). Reference payloads follow §07.2;
    `&mut T` payloads require fresh borrow expressions or consumed mutable
    reference places.

### Match typing (statements and expressions)

`match (scrutinee) { pattern [if guard] => statement ... }` (match statement)
and `match (scrutinee) { pattern [if guard] => expression, ... }` (match
expression):

* **Scrutinee:** MUST be an expression of enum, `bool`, or integer type
  (`i32`/`i64`/`u32`/`u64`). Any other type (`str`, float, struct, array,
  reference, `void`) reports `E0326` at the scrutinee expression start;
  undeclared names use `E0301`/`E0316`; a moved scrutinee reports `E0401` at
  the scrutinee identifier; an active mutable borrow reports `E0402`. When the
  scrutinee is directly a local variable identifier, matching **does not
  move** it: it is shared-borrowed for the duration of the match arms (so
  assignment to it inside an arm is `E0403` and further `&mut` borrow is
  `E0402`), and it remains usable after the match. Any other scrutinee
  expression is evaluated once using normal expression move/borrow rules.
* **Patterns:** A pattern MUST match the scrutinee type:
  * `_` is the wildcard pattern and matches every value of the scrutinee type
    without binding a variable.
  * `true` / `false` are bool literal patterns and require a `bool` scrutinee.
  * `[ "-" ] int_literal` is an integer literal pattern and requires an integer
    scrutinee; the literal (including a folded leading `-`) MUST fit the
    scrutinee integer type (`E0317` at the pattern start token). Matching
    compares the value in the scrutinee integer type.
  * `Enum::Variant` or `Enum::Variant(b1, ..., bn)` is an enum pattern and
    requires an enum scrutinee. `Enum` MUST name the same enum as the
    scrutinee (`E0323` at the pattern's enum token if not); `Variant` MUST
    exist in that enum (`E0323` at the variant token); the number of bindings
    MUST equal the variant payload count (`E0326` at the variant token);
    duplicate binding names in one arm are `E0302` at the second binding
    token. If there are bindings, each is a fresh local variable of the
    corresponding payload type (reference/aggregate payload bindings inherit
    the scrutinee origin; a binding whose type contains `&mut` is `E0402`),
    scoped to that arm's guard and body
    (after the arm ends, earlier bindings are visible again).
  * A pattern whose kind is incompatible with the scrutinee type reports
    `E0326` at the pattern start token (enum name token for enum patterns).
* **Guards:** an arm MAY include `if guard` before `=>`. The guard expression
  is checked with expected type `bool` (`E0307` at the guard expression start)
  and is evaluated after the pattern matches and after any payload bindings
  are bound, before the arm body/value executes. A false guard causes matching
  to continue with the next arm; bindings from a failed guard are not visible
  outside that arm.
* **Duplicate and unreachable arms:** an arm whose pattern is already covered
  by an earlier unguarded arm (the same enum variant, bool value, or integer
  value, any pattern after an unguarded `_`, or any arm after all enum variants
  or both bool values are already covered) is `E0326` at the duplicate or
  unreachable pattern token (the variant token for enum patterns, preserving
  existing duplicate-arm behavior; otherwise the pattern start token). Arm
  guards affect coverage: a guarded arm is not considered to cover its case,
  so multiple guarded arms with the same pattern are allowed and a later
  unguarded arm for that pattern is allowed.
* **Exhaustiveness:** every runtime value of the scrutinee type MUST be
  matched by at least one **unguarded** arm. For an enum scrutinee, every
  variant MUST be covered by an unguarded enum arm or an unguarded `_`; for a
  bool scrutinee, both `true` and `false` MUST be covered or an unguarded `_`
  present; for an integer scrutinee, an unguarded `_` is required. If
  coverage is incomplete after all arms, report `E0325` at the `match` keyword
  (zero arms always fail this check). Guarded arms never contribute to
  exhaustiveness.
* **Statement arm bodies:** each arm body is checked in source order in its
  own scope with its bindings visible; arm bodies may contain `break`/
  `continue` if the match is inside a loop, and match does not create a loop.
  Move-state merge across arms follows §07.3. Match statements are
  exhaustive, guarantee a return only if every arm body guarantees a return
  (§05.10), and produce no value.
* **Match expression result typing:** every arm body is an expression that
  MUST produce a value (a `void` arm is `E0356` at the arm expression start).
  All arm expressions MUST have the same result type. When the surrounding
  context supplies an expected type (for example a local initializer,
  assignment RHS, return expression, call argument, or struct field value),
  each arm is checked against that expected type. Otherwise the first arm
  whose expression has a concrete type establishes the result type; untyped
  literal arms are checked against it. If all arm expressions are untyped
  integer literals the result defaults to `i32`; if all are untyped float
  literals it defaults to `f64`. An arm expression whose type differs from the
  result type (or a `void` arm) reports `E0356` at the offending arm
  expression start; mixed untyped integer/float arms with no concrete type
  report `E0356` at the first arm of the second kind. Move-state merge across
  arms matches statement matches; the match result value is consumed by its
  enclosing expression normally. Exhaustiveness guarantees exactly one arm is
  selected at runtime.
* Match expressions are not compile-time constants (`E0352` in constant
  initializers) and contract clauses reject them (`E0333`).

## §03.10 Casts

`expression as Type` is an explicit total conversion:

* The operand is typed first. An untyped integer literal/expression operand
  defaults to `i32` (with `E0317` range check against `i32`) unless the target
  is an integer type and the literal fits it (existing integer-literal rule).
  An untyped floating-point literal/expression operand is checked directly
  against the target type when the target is `f32`/`f64` (with `E0353` range
  check), and defaults to `f64` when the target is an integer type. A real
  operand MUST have an integer type (`i32`/`i64`/`u32`/`u64`), a float type
  (`f32`/`f64`), or `bool`; any other source type (`str`, struct, enum,
  reference, `void`) is `E0324` at the `as` token.
* The target type is then resolved: unknown names are `E0303`; reference
  targets are `E0327`; any resolved target whose kind is not an integer or
  float type (including `bool`, `str`, `void`, structs/enums) is `E0324` at
  the `as` token.
* Allowed conversions: any integer/`bool`/`f32`/`f64` scalar source to any
  integer/`f32`/`f64` target. `bool` converts to `0`/`1`; integer conversions
  follow the exact bit/truncation rule in §04.12; integer-to-float and
  float-to-float conversions use IEEE round-to-nearest-even; float-to-integer
  conversions truncate toward zero and saturate to the target range with NaN
  mapping to zero (§04.12). Casts never trap and adjust the static type to the
  target.
* The result is a Copy scalar integer or float; casting to `bool` is not
  allowed.

## §03.11 Typing summary for new expressions and statements

| Construct | Requirement | Diagnostics |
|---|---|---|
| struct declaration | fields scalar/nested/recursive-aggregate/reference, unique field/type names, 1..16; recursive cycles need a terminating enum base case | `E0303`, `E0319`, `E0327`, `E0328`, `E0302`, `E0205` |
| enum declaration | variants 1..64, payloads scalar/nested/recursive-aggregate/reference ≤16, unique names; uninhabited recursive cycles rejected | `E0303`, `E0319`, `E0327`, `E0328`, `E0302`, `E0205` |
| struct literal | struct type, all fields once, field types | `E0303`, `E0322`, `E0320`, `E0321`, `E0302`, `E0304`, `E0317` |
| field access/assign | struct or `&`/`&mut` to struct, field exists, mutable where needed | `E0322`, `E0320`, `E0401`, `E0402`, `E0403`, `E0404`, `E0329` |
| enum constructor | enum type, variant exists, arg count/types | `E0303`, `E0323`, `E0305`, `E0306`, `E0317` |
| match statement/expression | enum/bool/integer scrutinee, compatible valid unique exhaustive arms, bool guards, consistent non-void expression arm types | `E0326`, `E0323`, `E0325`, `E0302`, `E0307`, `E0317`, `E0356`, `E0401`, `E0402` |
| cast | bool/integer/float source, integer/float target | `E0303`, `E0324`, `E0327`, `E0317`, `E0353` |
| borrow `&`/`&mut` | operand local identifier, not ref/moved, borrow conflicts | `E0405`, `E0401`, `E0402`, `E0301`, `E0316` |
| deref `*` | operand any expression of reference type (local/parameter/field/element/returned call); Copy pointee for value read | `E0329`, `E0402`, `E0407`, `E0301`, `E0316` |
| reference type | allowed as parameter, local, return, field, payload, array element (`&T[N]`), or generic type argument; non-void base; cast/constant/global/slot-type-arg uses `E0327` | `E0327`, `E0319`, `E0303`, `E0408` |
| reference local / return / storage lifetime | lexical borrow to scope end; returned ref/aggregate must have external origin; mutable refs not copyable; stored references tracked by local/external origins | `E0402`, `E0408` |

## §03.12 Semantic diagnostics summary (M1 additions)

M0 codes `E0301`–`E0319` retain their meaning with these extensions:
`E0302` duplicate declaration now also covers duplicate type names, struct
fields, enum variants, duplicate struct-literal fields, and duplicate match
pattern bindings; `E0303` unknown type includes unknown user type names;
`E0314` invalid operand type for operators still rejects struct/enum/ref
operands and invalid `str` operand combinations (while `==`/`!=` and
`< <= > >=` on two `str` operands are accepted); `E0319` void outside return
positions includes void fields and void enum payloads and references to
`void`.

M1 adds:

| Code | Meaning | Where |
|---|---|---|
| `E0320` | unknown field (struct access or struct literal) | field identifier |
| `E0321` | missing field in struct literal | struct type name |
| `E0322` | not a struct (field access/literal on non-struct) | field token or type name |
| `E0323` | invalid enum variant (unknown/wrong enum in constructor, pattern, or non-enum constructor type) | variant or enum name token |
| `E0324` | invalid cast (source/target type) | `as` token |
| `E0325` | non-exhaustive match | `match` keyword |
| `E0326` | invalid match (unsupported scrutinee type, duplicate/unreachable arm, incompatible pattern kind, binding arity) | scrutinee start, pattern token, or variant token |
| `E0327` | reference type in a disallowed type position (cast target, constant/global type, explicit slot builtin type argument) | `&`/type start |
| `E0328` | invalid field or payload type (uninhabited recursive aggregate cycle / infinite size) | type token |
| `E0329` | invalid dereference (non-reference/non-identifier operand) | `*` token |
| `E0401` | use of moved value (including outer value moved inside loop) | variable/field/pattern use |
| `E0402` | borrow conflict | `&` token or conflicting use |
| `E0403` | assignment to borrowed value | assignment target start |
| `E0404` | mutation through immutable reference | assignment target start |
| `E0405` | invalid borrow target (non-identifier/non-local or reference variable) | `&` token (or target for ref-to-ref as defined in §07) |
| `E0406` | cannot assign to reference binding | target identifier |
| `E0407` | cannot move out of borrowed content (deref of non-Copy value) | `*` token |
| `E0408` | reference may outlive its target (escaping return, escaping stored reference/aggregate, storing through reference, or unprovable local initializer) | return/initializer/assignment RHS start |
| `E0353` | floating-point literal overflows to infinity or nonzero underflows to zero in its contextual `f32`/`f64` type | literal start (including folded `-`) |
| `E0356` | match arm type mismatch (void arm, inconsistent arm expression type, or mismatch with expected result type) | arm expression start |
| `E0358` | invalid global declaration or use (unsupported/thread-restricted type or alias, compile-time trap, invalid spawn/cycle in initializer) | type token, offending initializer/alias/call/identifier |
| `E0359` | invalid non-extern function prototype (missing/mismatched definition or contract clause) | prototype name identifier |

Exact positions and messages are normative in `spec/diagnostics.md`.

## §03.13 M2 handle types, Send/Share, and thread typing

* `chan`, `mutex`, and `atomic` are built-in type keywords and Copy value
  handles; `chan[T]` / `atomic[T]` default to `T = i64` when written bare and
  `mutex[T]` adds a payload to the plain payload-less `mutex`. Copying a handle
  shares the underlying runtime object; operations on the object are
  synchronized. They are allowed as locals, parameters, returns, and Copy
  scalar fields/payloads like `str` (subject to field scalar restrictions),
  and as `spawn` arguments. They have no user-visible layout or
  arithmetic/equality operators.
* **Generic payload bounds (§10.6):** `chan[T]` and `mutex[T]` require `T` to
  be Send and reject `Thread`, references, `void`, and any type containing a
  `drop` destructor (`E0332`/`E0343`/`E0327`/`E0319`/`E0349`). `atomic[T]`
  requires `T` to be `bool`, `i32`, `i64`, `u32`, or `u64` (`E0343`). Payload
  type arguments are cached/interned with the type table (no new syntax
  beyond the existing `type_args` after a type); `chan[i64]` and `atomic[i64]`
  are canonical with their bare forms.
* `Thread` is a predeclared type name in the type namespace. It is move-only,
  may be used as a local, parameter, or return type (not a struct field/enum
  payload, `E0343`), is consumed by `join`/`detach`, cannot be copied, cannot
  be discarded as an expression statement (`E0331`), and is not Send.
* **`Copy` marker.** `Copy` is a predeclared trait usable in bounds
  (`T: Copy`). It holds exactly for the Copy types of §07.1 and for a type
  parameter whose own bounds include it. It has no methods; implementing it,
  negatively or positively, is `E0366`, and declaring a trait named `Copy` is
  `E0302`. An unmet bound is `E0363`.
* **Send/Share rules:** `Send` and `Share` are built-in marker traits
  predeclared in the trait namespace (usable in generic bounds such as
  `T: Send` or `T: Share+Send`, with `Share` implying `Send`). Send types are
  `bool`, integers, `f32`/`f64`, `str`, `chan[T]`, `mutex[T]`, `atomic[T]`,
  arrays of Send elements, and structs/enums whose fields/payloads are
  recursively Send (coinductive for recursive aggregate cycles: a recursive
  aggregate is Send iff every field/payload reachable in its cycle is Send, so
  `List`/`Node` with only scalar/`str` payloads are Send while a recursive
  aggregate containing `buf`, `Thread`, or a reference is not). `Thread`,
  `buf`, references `&T`/`&mut T`, slices, and raw pointers `*T`/`*mut T` are
  not Send (raw pointers are also not Share; a struct containing operators on
  raw pointers remains move-only/Copy-field rules unchanged and must opt in via
  an explicit marker impl). A named struct/enum may opt out with an empty
  negative impl `impl !Send for T {}` or `impl !Share for T {}` (negative
  impls are only valid for Send/Share), or opt in with `impl Send for T {}` /
  `impl Share for T {}`; positive impls must be well-formed: no methods,
  declared struct/enum target, and the target's fields/payloads may not
  transitively contain references, slices, `buf`, or `Thread` (raw pointers are
  permitted for lock-free node handles; so is an unmarked `buf` field of a
  sealed struct when the impl is in the struct's own module, because no other
  code can reach the handle; nested explicit negative impls reject
  the opt-in); generic positive impls require the matching Send/Share bound on
  their type parameters (`E0439`). Overlapping/duplicate or positive/negative
  conflicting marker impls are `E0440` at the second trait name. `Share`
  implies `Send`; a type opted out of `Send` is not Share, and a type opted
  into `Send` alone is not Share. `chan`/`chan[T]`,
  `mutex`/`mutex[T]`, and `atomic`/`atomic[T]` are Share; mutable module
  `global` cells (§06.14) are safe to
  access from any thread: scalar atoms (`bool`/integers/`f32`/`f64`) use
  sequentially consistent loads/stores, non-scalar values copy under a
  process-wide runtime lock (compound/field steps are not atomic RMW), and
  spawning programs reject global borrows, reference globals, and
  drop-managed globals (`E0405`/`E0358`); immutable scalars/`str` and moved
  values are safe to transfer. A `spawn` argument whose parameter type is not
  Send (or a borrow
  expression passed to a reference parameter) is `E0332` at the argument
  start; sema checks each argument left-to-right after arity (`E0305`) and the
  callee must be a defined Aegir function returning `void` (`E0331` at the
  callee otherwise, `E0318` unknown).
* `spawn f(args...)` evaluates arguments left-to-right exactly like a call
  (each by-value non-Copy argument moves at the spawn site), checks `E0306`
  for mismatch, and produces a move-only `Thread` value. Calling `join` or
  `detach` on a moved handle is the ordinary `E0401` move diagnostic.
* Builtins with a `&mut` parameter (`chan_recv`) use the §07.2 borrow rules
  and `E0306`/`E0402`/`E0405` diagnostics exactly like user reference
  parameters; the borrow ends when the call completes.
* Async tasks use the same `Thread` handle type: `async f(args...)` returns a
  move-only `Thread` scheduled on the M:N task executor (§10.10); `await`
  blocks/consumes it like `join`; `task_cancel(&mut t)` requests cooperative
  cancellation (pending tasks are skipped; running tasks observe
  `task_cancelled()` or cancellation-aware `task_sleep_ms`). Bare `Thread`
  expression statements remain `E0331`.
* Channel select (`select { ... }`) actions require `chan_recv(c, &mut v)`,
  `chan_send(c, v)`, `chan_closed(c)`, or `default`; at most one `default`
  (`E0372` otherwise). `chan_closed` is only valid as a select action.
  `select`/`scope` are statements; `scope` (`E0331` on `detach` inside it)
  auto-joins scoped `spawn` handles on scope exit and permits
  `&T`/`&mut T` arguments to enclosing locals when `T` is Share and the
  borrow targets a local declared outside the scope (`E0332`/`E0331`).
* Atomic ordering strings are compile-time string literals validated per
  operation (§10.7): invalid/unknown or disallowed orderings are `E0373` at
  the string literal. `atomic_wait`/`atomic_wake_*` are allowed only inside
  `unchecked` (`E0350`).
* Trying to use `Thread` as a `extern` signature type is `E0330` (§11.2).

## §03.14 M2 FFI signature typing

An `extern_decl` (declaration or exported definition) is checked in the
signature pass after type declarations:

1. ABI string must be exactly `"C"`, else `E0330` at the string token.
2. Duplicate function/builtin name is `E0302` at the name.
3. Return type: unknown names are `E0303`; `void` is allowed; any non-`void`
   type must be FFI-safe: `bool`, integers, `f32`/`f64`, `str`, raw pointers
   (`*T`/`*mut T`, including `*void`/`*mut void`), references
   (`&T`/`&mut T`), slices (`&[T]`/`&mut [T]`), C function pointers
   (`fn(...) -> ...`), or a struct whose fields recursively satisfy this
   predicate; otherwise `E0330` at the type token.
4. Parameters left-to-right: unknown names `E0303`; `void`/non-FFI-safe types
   (handles `chan`/`mutex`/`atomic`, `Thread`, `buf`, enums, arrays, and
   structs containing any non-FFI field) `E0330` at the type token; duplicate
   parameter name `E0313`; more than 255 parameters `E0205` at parse time.
5. `fn(...) -> ...` types are accepted in FFI signatures and `@repr(c)` fields
   (and local declarations), with `void` parameters rejected (`E0330`) and
   callback invocation/references gated by `unchecked`; in ordinary function
   signatures, `fn(T...) -> R` is the first-class function value type
   (§03.22/§04.3), with invalid parameter/return types or signature mismatches
   reporting `E0370`.
6. A call to an extern/export signature containing any pointer, reference,
   slice, `str`, or callback type requires a lexical `unchecked` block
   (`E0368` outside); value-only signatures remain callable from safe code.

An `extern` function is callable with normal `call_expr` typing (arity
`E0305`, argument types `E0306`, literal ranges `E0317`); its result type is
its declared return type. `main` may not be `extern` (`E0315`). Detailed
semantics and ABI mapping are in `spec/ffi.md`.

## §03.15 Arrays

M4 adds fixed-length arrays `T[N]` where `N` is a decimal integer literal in
`1..65,536` and `T` is a Copy scalar type (`bool`, `i32`, `i64`, `u32`,
`u64`, `f32`, `f64`, or `str`) or a reference type (`&T`/`&mut T`, written
`&T[N]`/`&mut T[N]`). An array value stores exactly `N` elements contiguously.

* Array types may appear as local/parameter/return/field/payload types and
  as the element type's array suffix (`i32[4]`, `Inner[2]`, `&i32[2]`).
  Arrays of arrays, arrays of non-reference aggregates, arrays of `Thread`,
  and arrays of `void` are rejected with `E0343` at the type token; `N = 0` or
  `N > 65536` is `E0343` at the `[` token (parsed in `parse_type`).
* Arrays of Copy scalars/`str` are Copy: assignment, argument passing, and
  return copy all elements in order. `&T[N]`/`&mut T[N]` denotes a fixed
  array of `N` references to `T` (references to arrays are not constructible)
  and is move-only: moving transfers the reference views and source use is
  `E0401`; element reads yield a reference value and element stores follow
  the `&mut` storage/consumption rules of §07.2. Slice types are specified
  in §03.22.
* The array literal `[e0, e1, ...]` requires an expected array type of the
  same length (`E0344` at `[` otherwise) and each element is checked against
  the element type in source order.
* Indexing `base[index]` requires an array or `str` `base` (`E0344` at `[`
  otherwise) and an `i64`-typed index (`E0344` at the index expression
  otherwise). For an array base, the result is the element type and a negative
  index or index `>= N` traps `R0010` in VM, reference, and native execution.
  For a `str` base, the result is `i32` (`0..255`) and a negative index or
  index `>= str_len(base)` traps `R0011`; `str` indexing is immutable
  (§03.17). Indexed assignment `base[index] = value` requires an array base
  (`E0344` for a `str` base) and the same types and mutability as a field
  assignment; out-of-bounds is `R0010` before any store.
* Element evaluation/read order is left-to-right: `base` is evaluated before
  `index` (base is usually a simple local/field chain); the index is
  evaluated once, then the bounds check and load/store occur.
* `i64` is the only index type; other integer widths must be explicitly cast
  with `as i64`.

## §03.16 Generics (structs, enums, functions)

M4 supports generic type and function definitions with **cached
monomorphization**:

* A `struct` or `enum` name may carry at most 8 type parameters (`E0205` at
  the 9th), declared as `struct Box[T] { T value; }` or
  `enum Option[T] { None, Some(T) }`. Type parameters are identifiers in scope
  for that declaration's field/payload types only and shadow top-level types
  within the definition. Duplicate type parameters are `E0302`.
* A function may carry at most 8 type parameters (`T f[T](T x) { ... }`);
  they are in scope for parameter types, return type, contracts, and the body.
  Generic `extern` declarations are rejected at parse time (`E0202`).
* A generic definition is a template; it is instantiated only through
  explicit type arguments in a type position (`Option[i32]`), call
  (`option_unwrap_or[i32](...)`), variant constructor (`Option[i32]::Some(v)`),
  struct literal (`Box[i32] { ... }`), or generic argument of another
  instantiation. Using a generic type without arguments, supplying the wrong
  number of arguments, or supplying arguments to a non-generic type/function
  is `E0342` at the type/callee name.
* `Thread` and `buf` take no type arguments (`E0342` if given); `chan[T]`,
  `mutex[T]`, and `atomic[T]` take exactly one payload type argument and any
  other builtin type rejects type arguments (`E0342`). Generic handle
  instances are interned in the type table by `(kind, payload TypeId)` and
  monomorphized as part of the type table/interface descriptor. Type
  parameter names in a generic definition are ordinary identifiers in type
  positions; an unmatched identifier is `E0303`.
* Instantiation recursively substitutes type arguments and interns a unique
  concrete `StructDecl`/`EnumDecl`/`FunctionDecl` per argument tuple.
  Instances are cached by (template, resolved argument TypeIds) so repeated
  uses share one definition. Recursive generic instantiation deeper than 32
  is rejected (`E0343` generic depth). Recursive generic aggregate
  definitions are accepted under the same inhabited/base-case rule as
  non-generic aggregates (§03.1): `Node[T]` containing `Option[Node[T]]` or
  `List[T] = Nil | Cons(T, List[T])` instantiate with boxed recursive layout,
  while an uninhabited concrete instantiation (for example `Bad[T]` with a
  direct `Bad[T]` field used as `Bad[i32]`) is `E0328` at the template field
  token.
* Type arguments may themselves be arrays, references (e.g. `Box[&i32]`,
  `Option[&i32]`, including stored-reference aggregates), or instantiated
  user types, subject to the same field/payload/array and stored-reference
  rules; substitutions are checked after monomorphization and inherit §07.2
  origin/lifetime rules. `Option[i32]` and `Result[i32, str]` are ordinary
  prelude generic enums (§14.2).
* Generic function bodies are typechecked once per concrete instance;
  diagnostics inside a template are reported against the originating source
  span. Generic monomorphization is deterministic and does not allocate
  runtime metadata.

## §03.17 String, assertion, builder, and stderr primitives

The M4 builtin functions added in §03.2 have the following typing:

* `str_len(str) -> i64`: byte length of the string (0..65,535).
* `str_byte(str, i64) -> i32`: byte value `0..255` at the index; a negative
  index or index `>= str_len` traps `R0011`.
* `str_slice(str, i64, i64) -> str`: substring of `count` bytes starting at
  byte offset `start` (i.e. `s[start .. start+count)`); `start < 0 ||
  count < 0 || start > len || count > len - start` traps `R0011`. The result
  is a view into the same immutable string bytes (no allocation).
* `str_concat(str, str) -> str`: concatenation of two strings; if the total
  byte length exceeds 65,535 or allocation fails, traps `R0013` (no silent
  truncation).
* `str_eq(str, str) -> bool`: byte-wise equality (equivalent to `==`/`!=` on
  `str`).
* `s[i]` (string indexing operator): `s` MUST be `str` and `i` MUST be `i64`
  (`E0344` at `[` for a non-array/non-`str` base, `E0344` at the index
  expression for a non-`i64` index); the result is `i32` (`0..255`), the
  unsigned byte at byte offset `i`. Indexing is byte-oriented (UTF-8 encoded
  bytes, consistent with `str_byte`/`str_slice`), evaluated left-to-right
  (`s` then `i`), and traps `R0011` when `i < 0` or `i >= str_len(s)`.
  Strings are immutable, so `s[i] = v` and `s[i] += v` are `E0344` at `[`.
* Ordering `< <= > >=` on two `str` operands yields `bool` and compares the
  decoded byte sequences lexicographically as unsigned bytes with a shorter
  proper prefix ordered before a longer string (§04.7); any mixed
  `str`/non-`str` or non-`str`/non-integer operand pair is `E0314` at the
  operator. Equality `==`/`!=` remains byte-wise equality (`str_eq`).
* `assert(bool) -> void`: if false, traps `R0012`; true has no effect.
* `eprint_str(str)` / `eprint_nl()`: write bytes plus optional newline to
  standard error; deterministic relative to `print_*` ordering within one
  thread (both unbuffered).
* `buf_new() -> buf`, `buf_reserve[T](buf, i64) -> void`,
  `buf_free[T](buf, i64, i64) -> void`, `buf_free[T](buf) -> void`,
  `slot_load[T](buf, i64) -> T`, `slot_store[T](buf, i64, T) -> void`,
  `slot_get_opt[T](buf, i64, i64) -> Option[T]`, and
  `slot_try_push[T](buf, i64, i64, T) -> i64`: the raw slot buffer that
  in-language collections are built on. Slots are untyped storage, so every
  one of these except `buf_new` is `E0368` at the callee outside a lexically
  enclosing `unchecked` block; a lambda body does not inherit the block around
  it. `buf_new` is safe because no safe operation can use the empty handle it
  returns. None of them can be used as a function value (`E0316`). The author
  of the block promises that a buffer is used with one element type, that a
  value moved out of a slot is not used through that slot again, and that a
  slot reference does not outlive the storage (§07.7, §07.11).
  * `buf_reserve[T]` reserves slots of `sizeof(T)` bytes; without a type
    argument a slot has 16 bytes, which fits every Copy scalar and `str`.
  * `slot_store[T]` moves the value in without destroying what was there;
    `slot_load[T]` moves it out (a copy when `T` is Copy).
  * `slot_load[&T]` and `slot_load[&mut T]` yield a reference to the value in
    the slot, whose origin is external (§07.2).
  * `buf_free[T](b, lo, hi)` destroys the values in slots `lo..hi`, last
    first, and keeps the storage; it does nothing when `T` is not
    drop-managed. `buf_free(b)` releases the storage and leaves an empty handle
    that can be reserved again. `buf_free[T](b)` releases the storage and the
    handle itself, which must not be used afterwards.

  `T` may be any value type that contains no reference, slice or `Thread`
  (`E0343`; a reference written directly is `E0327` everywhere except in
  `slot_load`); `slot_get_opt` and `slot_try_push` need a Copy `T` (`E0343`).
  The `slot_get_opt` helper returns `None`
  when `index < 0`, `length <= 0`, `index >= length`, or `index` is beyond the
  runtime buffer capacity; otherwise it returns `Some(slot_load[T](buf, index))`.
  The `slot_try_push` helper stores `value` at `index` and returns `index + 1`
  only when `0 <= index < cap` and `0 <= index < buffer capacity`; otherwise it
  changes nothing and returns `-1`. The four `slot_*` builtins and
  the three-argument `buf_free` MUST be called with exactly one explicit type
  argument (`E0342` at the callee). `buf_reserve` accepts a non-negative capacity (negative capacity
  traps `R0010`; integer overflow/OOM traps `R0013`); `slot_load`/`slot_store`
  trap `R0010` when the slot index is out of range; `buf_free(b)` releases
  storage idempotently and leaves all Copy aliases observing an empty
  (`cap == 0`) handle that may be reserved again.

## §03.18 Production safety typing (`?`, `drop`, attributes, exports)

* **Error propagation (`?`).** In expression position `operand?` requires
  `operand` to have a result-like enum type: prelude `Result[T, E]`, prelude
  `Option[T]`, or a custom enum with exactly two variants where variant 0 is
  the success payload (one field) and variant 1 is the error payload (one
  field); prelude `Error` is excluded. For an `Option[T]` operand the enclosing
  function MUST return `Option[T]` with the same payload type; `None` returns
  `None` from the enclosing function. For a `Result[T, E]` or custom
  result-like operand the enclosing function MUST return a non-Option
  result-like enum with the same success payload type; `Ok`/success unwraps.
  If the error payload type differs from the enclosing return error type, the
  compiler resolves a static `From[SourceError] for TargetError` conversion
  from the prelude generic trait `From[E]` (§03.22, §06.16): exactly one
  visible impl must match the return error type and operand error type (with
  generic impl parameters bound), its instantiated `from` method must map
  `SourceError` to `TargetError`, and any missing, ambiguous, or ill-formed
  conversion is `E0409` at the `?` token. Success-type mismatch, an
  Option/non-Option return mismatch, a non-result-like operand/return, or `?`
  in a void function is `E0348` at the `?` token. The expression result type
  is the success payload `T`. Evaluating `operand?` consumes/moves `operand`
  (moves apply the `E0401`/`E0402` rules and clear any drop flag); success
  yields the payload; error/None constructs the enclosing return enum's error
  variant (converted via `From` when needed) and returns it after running
  `ensures` clauses and destructor drops (§07.9, §04.19). `?` is rejected in
  contract clauses (`E0333`) and deferred bodies (`E0357`).
* **`drop` declarations.** Top-level `drop Type { ... }` resolves `Type` to a
  struct declaration and declares its destructor; `drop[T] Type[T] { ... }`
  declares it for every instance of a generic struct, and must list exactly
  the struct's type parameters, in order and without bounds (`E0349`); the synthetic
  function has one parameter `self: Type` (accessed as `self.field`), return
  `void`, and is not callable from source. Non-struct targets, a
  non-generic `drop` naming a generic struct, and duplicate `drop`
  declarations are `E0349` at the target type token.
  `drop` targets are associated before any type is checked, so the rules do
  not depend on declaration order; `drop` bodies are typechecked like ordinary
  functions (once per instance for a generic `drop`), except that moving
  `self`, and replacing `self` as a whole when its fields own destructors, are
  `E0349`.
* **`@repr(c)`.** `@name(arg)` is accepted only as exactly `@repr(c)` before
  a non-generic `struct` declaration; any other spelling/placement is `E0351`.
  Every field of a `@repr(c)` struct must satisfy the C-compatible field
  predicate (`bool`/integer/`f32`/`f64`/`str` scalars, pointers, references,
  slices, callback function pointers, or a struct whose fields recursively
  satisfy it); array fields, non-C types, and recursive value cycles are not
  accepted (`E0351` at the field type). All structs in the native backend
  already use declaration-order LP64 C layout; `@repr(c)` additionally
  promises that layout to C consumers and is emitted in generated headers
  (§11.4).
* **Exports.** An `extern "C"` declaration with a body is a defined Aegir
  function exported with its exact C symbol name. Its signature is checked by
  the same §11.2 FFI restrictions as an external declaration (`E0330`);
  `main` cannot be exported (`E0315`); generic exports are syntactically
  rejected. Inside Aegir an exported function is callable like any defined
  function; in generated C it is emitted as a C-ABI wrapper under the exact
  name forwarding to a static internal Aegir function. Signals/callbacks
  crossing the C boundary require `unchecked` at calls/invocations, and
  throwing exported/callback functions are rejected (`E0369`).

## §03.19 Module and block constant typing

Constants (`const NAME: T = e;`, module-scope or block-scope, §06.13) have
explicit scalar types `bool`, `i32`, `i64`, `u32`, `u64`, or `str` (never
inferred, never `void`, never a reference/array/aggregate/handle). Their
initializer is checked against `T` with `check(e, T, E0304)` and must be a
constant expression (§04.21): integer/bool/str literals, constant names
(module constants in any order; block constants visible lexically), parentheses,
unary `-`/`!`/`~`, binary arithmetic/bitwise/shift/comparison/equality/logical
operators, and integer/bool casts `as`. Constant references synthesize as real
values of the referenced constant's declared type; no untyped/literal
pseudo-type survives a constant reference. A constant reference in value
position is a Copy value that never moves or borrows; locals and block
constants shadow module constants. Module constants are visible in all contract
clauses when `bool`/integer; block constants are visible in loop clauses inside
their enclosing block, not in function contract clauses (`str` constants in
contracts are `E0333`). All constant evaluation diagnostics are in §06.13 and
the registry (§09.2): `E0352` for non-constant initializers (including
local/parameter references), cycles, unsupported constant types, compile-time
arithmetic/shift traps, and immutable-use violations; `E0302`/`E0303`/`E0304`/
`E0317`/`E0319`/`E0327` reuse the existing declaration/typing codes. Block
constants are strictly ordered (no forward references; later names are not in
scope) and are not exported across modules; module constants allow forward and
imported references and participate in package interface descriptors.

Mutable module globals (`global NAME: Type = expr;`, §06.14) accept atomic
scalar storage (`bool`/integers/`f32`/`f64`) and synchronized non-scalar value
storage (`str`, handles, Copy arrays, Send structs/enums, and restricted
references). Pure `bool`/integer constant initializers fold statically; all
other initializers execute before `main` in deterministic dependency order
(§06.14). Non-Copy aggregate globals cannot be moved out by value (`E0401`);
whole/field/index assignments and Copy reads are supported. Global borrows
and reference globals are restricted to single-threaded programs; globals
remain invisible in contract clauses (`E0333`).

## §03.20 Floating-point types (`f32`/`f64`)

`f32` and `f64` denote IEEE-754 binary32 and binary64 values (§04.6). Their
typing and representation rules are:

* **Copy/Send/value model:** both are Copy scalars and Send/Share values;
  assignment, parameter passing, returns, and aggregate copies copy the
  IEEE bit pattern (including `-0.0`, infinities, and NaN payloads as
  values; NaN payload/sign is not observable). They may be locals, parameters,
  returns, struct fields, enum payloads, fixed-array element types
  (`f32[N]`/`f64[N]`), reference bases (`&f32`, `&mut f64`), generic type
  arguments, and slot element types. They are never
  `void`, `Thread`, or drop-managed.
* **Layout:** `f32` is 4 bytes with 4-byte alignment; `f64` is 8 bytes with
  8-byte alignment (LP64/C ABI, §12.4). `@repr(c)` structs and `extern "C"`
  signatures accept `f32` (C `float`) and `f64` (C `double`); `@repr(c)`
  layout checks and generated C headers use those C types.
* **No implicit conversion:** `f32` and `f64` are distinct types; there is no
  implicit widening, narrowing, or integer/float conversion. Use `as` (§03.10,
  §04.12). Literals are untyped and resolved contextually (§01.11, §03.3).
* **Operators:** `+ - * /`, unary `-`, and `== != < <= > >=` are defined for
  both types; `%`, bitwise/shift, unary `~`, and logical `!`/`&&`/`||` reject
  floats (`E0314`). Compound assignment supports `+= -= *= /=` on float
  lvalues; `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=` reject float targets.
* **Contracts/verification:** contract expressions remain restricted to `bool`
  and integer values (`E0333`); float literals, variables, parameters, and
  results are not accepted in `requires`/`ensures`/`invariant`/`decreases` or
  static verification. Floats are supported in the host compiler's VM,
  reference interpreter, and native C backend; the bootstrap subset excludes
  them (§19.1).
* **No implicit traps/diagnostics:** all well-typed float operations are total
  IEEE operations; division by zero yields IEEE infinities/NaN (§04.6).
  Only literal range/precision failures (`E0353`) and operand/cast type errors
  (`E0314`/`E0324`) diagnose at compile time.


## §03.21 Interpolated string typing

The type of an interpolated string literal `$"..."` (§01.12) is `str`
(Copy scalar, immutable byte string). Each placeholder expression is
synthesized independently with **no expected contextual type** and checked in
source order:

* An untyped integer literal expression (including folded `-`, `~`, and
  arithmetic/bitwise chains of untyped literals) defaults to `i32` and is
  range-checked with `E0317` at the literal.
* An untyped floating-point literal expression (including folded `-` and
  float arithmetic chains) defaults to `f64` with `E0353` on overflow or
  nonzero underflow.
* A concretely typed expression MUST have type `str`, `bool`, `i32`, `i64`,
  `u32`, `u64`, `f32`, or `f64`. Any other result type — `void`, arrays,
  structs, enums, references, `chan`/`mutex`/`atomic`/`Thread`/`buf` — is
  `E0306` (`wrong argument type`) at the first token of that expression's
  span, with detail `interpolation requires a str, bool, integer, or float
  value`. There is no implicit conversion or formatting call inserted;
  convert explicitly with `as` or use a string-returning helper.
* **Format specifiers.** A placeholder may carry an optional `:format_spec`
  after the expression (§01.12, §02.16). After the placeholder value type is
  resolved, the specifier is validated against that type; incompatibilities
  are `E0360` (`invalid format specifier`) at the exact offending specifier
  byte (sign, zero flag, `.`, or type letter; malformed syntax/range errors
  are also `E0360` at the offending byte):
  * `str` and `bool`: no sign flag, no zero flag, no precision; type must be
    absent or `s`. Width and alignment are allowed. `s` is the canonical text
    (`str` bytes or `true`/`false`).
  * signed/unsigned integers (`i32`/`i64`/`u32`/`u64`): precision is rejected;
    type must be absent or one of `d`, `x`, `X`, `o`, `b` (default `d`).
    Sign, zero padding, width, and alignment are allowed.
  * floats (`f32`/`f64`): type must be absent or one of `f`, `e`, `E`, `g`,
    `G`; sign, zero padding, width, alignment, and precision are allowed.
    Width is `1..65535`; precision is `0..64`; both digit strings are parsed
    in place with `E0360` at the first digit when out of range.
  * The zero flag requires a width and cannot combine with an explicit
    alignment (`E0360` at the zero flag). An empty specifier is `E0360` at
    the closing `}`. Lexical bytes outside the specifier alphabet are
    `E0101` (§01.12).
  * Unsupported placeholder value types report `E0306` at the expression
    start before specifier type validation; specifier syntax errors are
    reported by parsing before sema.
  The placeholder remains typed `str`; a format specifier never changes the
  value's type or inserts an implicit conversion. Formatting semantics and
  bounds are in §04.22.
* Expression checking otherwise follows ordinary scope, move, borrow, and
  trap rules (§03.3–§03.6, §07); every allowed value type is Copy, so
  interpolation reads without moving, and an expression that fails its own
  semantic check reports its existing `E03xx`/`E04xx` diagnostic.
* The result is a `str`, usable anywhere `str` is accepted (including nested
  interpolation, `print_str`, `str_concat`, indexing, ordering, and
  assignment). Interpolated literals are not compile-time constant
  expressions: a `const` initializer using one reports `E0352` at `$`
  (§04.21, §06.13). Contract clauses support only `bool`/integer values and
  reject interpolation with `E0333` at `$` (§13.5).

## §03.22 Traits, implementations, and generic bounds

Aegir accepts a static-dispatch trait/constraint system with generic traits,
associated types, a practical higher-kinded type-constructor subset, inherent
methods, explicit implementations, and bounds (§06.16):

* **Traits.** `trait Name[P...] [: Super1 + Super2] { type Item; Ret m(Self x, ...); ... }`
  declares trait type parameters (optional `generic_params` with bounds on
  ordinary parameters), associated type declarations, and required methods
  (§06.16). Method declarations are signature-only (body or contract clauses
  are `E0362` at the method name), the first parameter MUST be exactly the
  named type `Self` by value or the shared reference `&Self`, method and parameter names are unique within the
  trait (`E0302`/`E0313`), and method type parameters use the explicit
  `[P: Bound + ...]` form. Trait type parameters and `Self` are in scope in
  method signatures and may appear as bare named types or nested in type
  arguments/references (`Option[Self]`, `T`). `Self::Item`/`T::Item` projections
  are types (§03.22 projections). Applying type arguments directly to `Self`
  or an ordinary type parameter is `E0422`. Supertraits must name declared
  traits (`E0362`), have the trait's argument count (`E0421`), are unique
  within a list (`E0362`), and may not form a cycle (`E0367` at the supertrait
  identifier closing the cycle). Trait generic parameters may carry bounds;
  bounds on higher-kinded constructor parameters are `E0422`.
* **Generic traits and trait arguments.** A bound has the form
  `T: Trait[Arg...]` and an implementation `impl[G] Trait[Arg...] for Type
  { ... }`. Trait argument counts must match the declaration (`E0421` at the
  bound/trait token). Arguments are resolved under the enclosing generic scope
  (including projections and type constructors), and the trait's own parameter
  bounds must hold for each trait argument (`E0363`/`E0367` through the same
  resolution rules). Traits with different arguments are distinct
  implementation identities: `impl Convert[i64] for i32` and `impl
  Convert[bool] for i32` are coherent, whereas two implementations whose
  target and trait-argument patterns unify are `E0364` at the second trait
  token. Method dispatch selects a unique visible implementation whose target
  and bounds match the receiver's concrete type and whose method name exists;
  if more than one implementation of a generic trait applies to the same
  receiver and method name (different trait arguments cannot be inferred),
  the call is ambiguous `E0364`.
* **Associated types.** A trait declares associated types with `type Item;`
  and every trait implementation supplies exactly one `type Item = Type;`
  binding for each declared associated type. Missing bindings, extra bindings,
  bindings in trait declarations, generic associated types (`type Item[U];`),
  inherent associated types, and malformed forms report `E0419` at the
  offending token; duplicate names are `E0302`. Binding types are validated by
  ordinary type rules with `Self` and implementation parameters in scope.
  `Self::Item`, `T::Item` (generic parameter bound to a trait declaring
  `Item`, or a constructor application), and concrete `Base::Item` projections
  resolve to the unique implementation's binding; an unknown/undeclared
  associated type, a projection with no applicable implementation, or a
  projection matching multiple traits/implementations is `E0420` at `::`.
  Recursive associated type bindings beyond depth 32 are `E0419`. Projections
  may appear in trait/impl method signatures, impl bodies/locals, generic
  function signatures/returns/parameters/fields, bounds (`T: Convert[U::Item]`),
  and nested type arguments; resolution is static after monomorphization, so
  concrete instances use the resolved binding type and distinct resolved types
  produce distinct cached instances.
* **Implementations and coherence.** `impl[G: B...] Trait[Args] for Type { ... }`
  supplies trait methods for a target type. The trait must be declared and
  visible (`E0365`/`E0371`). The target is validated by ordinary type rules
  (unknown types `E0303`, wrong generic arity `E0342`, reference type arguments
  `E0327`, bad arrays `E0343`, voids `E0319`), and every implementation type
  parameter must occur in the target or trait arguments (`E0365` at the
  parameter name); generic impls such as `impl[T] From[Option[T]] for Target`
  bind parameters from the target or trait arguments, and an impl whose
  parameter appears solely in a trait argument is reachable through `?`
  conversion or a uniquely determined trait context. A
  blanket implementation whose target is a bare type parameter is rejected
  (`E0366` at the target); reference and array targets are permitted. All
  trait methods must be implemented exactly once with matching parameter count,
  return/parameter types after replacing `Self`/trait parameters and resolving
  `Self::Assoc` projections, and matching method type-parameter bounds;
  missing, extra, duplicate, or mismatched methods are `E0365` (duplicate names
  `E0302`, duplicate parameters `E0313`). Bounds written on the target's type
  arguments must be implied by the implementation's own parameter bounds
  (using supertraits) or hold for concrete arguments (`E0363` at the offending
  type argument). Coherence compares both implementation targets and trait
  argument patterns by first-order unification with occurs checks; any two
  implementations of the same trait whose target and trait arguments can
  unify are `E0364` at the second trait name.
* **Inherent methods.** `impl[G: B...] Type { methods... }` (no `for` clause)
  declares traitless inherent methods on a target type. The target follows the
  same type/parameter rules (all impl type parameters occur in the target);
  a bare type-parameter target is `E0424`, and higher-kinded impl type
  parameters are `E0422`. Each method is a normal function definition (a
  prototype is `E0424`) whose first parameter is exactly `Self` or the
  resolved target by value (otherwise `E0424`); a missing receiver is `E0424`.
  Method names are unique within an impl (`E0302`); two overlapping inherent
  implementations that declare the same method name conflict with `E0423` at
  the later method name, while overlapping impls with distinct method names
  are allowed. Inherent methods take precedence over trait methods with the
  same name for matching receivers; if no inherent method applies, dispatch
  falls back to trait implementations. Visibility follows the `impl`
  declaration (`pub impl` exports across modules; otherwise `E0371` on
  cross-module calls). Inherent implementations cannot declare associated
  types (`E0419`).
* **Higher-kinded generics (practical subset).** A type parameter declared
  `F[_]` (or `F[_, _]`, up to 8 holes) has constructor kind `* -> * -> ... -> *`
  of that arity. A type argument for such a parameter must be a bare generic
  type constructor with the same arity (`Option` for arity 1, `Result` or a
  user generic struct/enum for arity 2) or another constructor parameter of
  the same arity; applying a constructor parameter `F[T,...]` in a type
  position instantiates the supplied template with the resolved arguments and
  checks the template parameter bounds/restrictions at that point. Applying a
  value-kind parameter (`T[U]`), using a constructor parameter without
  arguments as a value type, passing a non-constructor or wrong-arity
  constructor as a constructor argument, malformed kind holes, bounds on
  constructor parameters, constructor parameters in impl declarations,
  chained applications (`Box[T][U]`/`F[T][U]`), or partial application/currying
  report `E0422`. Higher-order parameters whose arguments themselves have
  constructor kind are outside this subset. Constructor arguments participate
  in concrete type identity and monomorphization cache keys (the type table
  records an opaque constructor descriptor with a stable template-name hash
  and arity; no runtime value ever has constructor kind).
* **Bounds.** Type parameters of structs, enums, functions, implementations,
  trait methods, and implementation methods accept `P: Trait1[Args...] + Trait2`
  (`bound_list`; at most 16 bounds per parameter, `E0205` on the 17th).
  Unknown or duplicate bounds are `E0362` at the bound identifier; duplicate
  parameters remain `E0302`. At every concrete instantiation — a generic type
  use `Box[Arg]`, struct literal/variant constructor, generic function call
  `f[Arg]`, generic implementation instantiation, or method type argument
  `x.m[Arg]` — each type argument must satisfy every bound of the corresponding
  parameter, checked recursively through supertraits and generic trait
  arguments. A missing implementation reports `E0363` at the offending type
  argument start token (or at the instantiation site when no argument token
  exists). Bound resolution deeper than 64 or a recursive constraint cycle
  reports `E0367`. Generic implementation bounds are checked when the
  implementation is matched (`impl[T: Show] Show for Box[T]` requires
  `T: Show`); their bodies and method signatures are typechecked once per
  concrete instance like generic functions, with diagnostics against the
  originating template span.
* **Built-in Send/Share marker traits.** `Send` and `Share` are predeclared
  built-in marker traits (no user declaration is required; user traits and
  types may not reuse the names, `E0302`) and follow the §03.13 opt-in/opt-out
  and generic-bound rules. Empty `impl Send for T {}` / `impl Share for T {}`
  and `impl !Send for T {}` / `impl !Share for T {}` declarations participate
  in coherence checks with `E0439`/`E0440`; negative impls for any other trait
  are `E0366`.
* **Static dispatch and move rules.** A method call `receiver.method(args)`
  resolves inherent implementations first, then the unique applicable trait
  implementation for the receiver's concrete resolved type (§04.23); there are
  no trait objects, vtables, dynamic dispatch, or hidden runtime metadata.
  The receiver is passed as the method's first parameter: a `Self` receiver
  copies when it is Copy and moves otherwise under the ordinary
  `E0401`/`E0402` rules; a method that takes `&Self` is called on an expression
  of type `&T` (or a `&mut T` view, §07.2) and does not consume the value. No
  implicit borrow or dereference is inserted, so `x.m()` on a value of type `T`
  does not find a `&Self` method (`E0365`); write `(&x).m()`. `&mut Self` as a method's first parameter is
  not accepted (`E0362` in the trait declaration; `E0365`/`E0424` mismatch in
  an implementation). Method arguments follow ordinary call argument and
  reference-reborrow rules.
* **Supported vs unsupported forms.** Accepted: generic trait declarations,
  trait arguments, generic impls including the prelude conversion trait
  `From[E]` (impl parameters may bind from the target and trait arguments, for
  example `impl[T] From[Option[T]] for Target`), associated type
  declarations/bindings/projections, higher-kinded type-constructor parameters
  of the practical subset above, inherent methods, first-class function
  values/lambdas/closures, and static bounds. Explicitly rejected: traits used
  as value types (trait objects/dynamic dispatch), blanket implementations
  whose target is a bare type parameter, operator overloading, negative impls
  for traits other than `Send`/`Share`, and the HKT limitations listed above
  (trait objects/blankets remain `E0366`). Method-call dispatch selects only
  implementations whose parameters bind from the receiver target; an
  implementation whose parameter appears solely in a trait argument is
  reachable through `?` conversion or a uniquely determined trait context.
* **Monomorphization/caching and artifacts.** Each implementation method is a
  template instantiated with the combined concrete arguments `(Self, impl
  type args..., method type args...)` and cached by `(template, arguments)`
  just like generic functions, under the same instantiation-depth cap
  (`E0343`). Projections resolve before instantiation keys are formed, and
  constructor type arguments are represented in type-table keys by their
  template hash/arity. Trait and implementation declarations (including
  generic parameters, bounds, associated types/bindings, supertraits, trait
  arguments, targets, and method signatures) participate in package interface
  descriptors so changes invalidate dependents; concrete instance IR keys
  include the concrete combined arguments in the monomorphization cache.
  Lowering emits ordinary direct calls (no new bytecode opcode, VM/native
  semantic change, or runtime metadata). Contracts and constant initializers
  reject method calls (`E0333`/`E0352`). Generic traits, associated types,
  HKT forms, and inherent methods are outside the bootstrap subset
  (`spec/bootstrap.md` §19.1).


### Slices, raw pointers, and unsafe pointer operations

### Slice types (`&[T]`, `&mut [T]`)

* A slice type is written `&[T]` (shared, read-only view) or `&mut [T]`
  (unique mutable view), where `T` is a Copy scalar type (`bool`, `i32`,
  `i64`, `u32`, `u64`, `f32`, `f64`, or `str`). `&[void]` is `E0319` at `void`;
  any other element type (`struct`, `enum`, array, handle, reference, slice,
  or pointer) is `E0343` at the element type token. Slice types are allowed as
  parameter, local declaration, and function return types; a slice in a
  struct field, enum payload, cast target, or generic type argument is `E0327`
  at the `&` token (same reference-type placement as §07.2). Slice locals have
  immutable bindings (`E0406` on assignment).
* Layout is a 16-byte fat pointer, 8-byte aligned: `{ pointer, i64 length }` with
  the invariant `length >= 0`; an empty slice has length 0 and null/unspecified
  data pointer. Shared slices are Copy views; mutable slices are unique views
  under the same borrow rules as `&mut T` (§07.2, §07.12).
* Slice creation:
  * Borrowing a local fixed array `arr: T[N]` with `&arr`/`&mut arr` yields a
    slice over all `N` elements; borrowing `&arr[lo..hi]`/`&mut arr[lo..hi]`
    (where `lo`/`hi` are `i64` expressions) yields a slice over the subrange
    after checking `0 <= lo <= hi <= N` (trap `R0010` on failure). The borrow
    follows the same lexical/temporary borrow rules and conflicts as reference
    borrows (§07.2); the array is frozen (mutable borrow blocks all direct
    access; shared borrow blocks writes/moves/`&mut`) while the borrow lives.
  * Slicing an existing slice value `s[lo..hi]` (with `lo`/`hi` `i64`, same
    `0 <= lo <= hi <= slice_len(s)` check trapping `R0010`) yields a view with
    the same element type and mutability sharing the same backing storage.
    Slicing a shared slice is read-only and freely repeatable; slicing a
    mutable slice local reborrows the slice binding (temporary borrow for the
    enclosing statement, or lexical borrow when used to initialize a slice
    local) so conflicting uses are `E0402`.
  * A slice-context array literal `[e0, ...]` with an expected slice type
    creates a fresh process-lifetime backing allocation (§04.23, §07.12).
    Empty `[]` is valid for slice types and yields a zero-length slice. A bare
    fixed array in slice position requires an explicit `&`/`&mut` (`E0344` on
    the bare array range expression).
* Slice operations:
  * `s[i]` requires `s` slice type and `i` `i64`, checks
    `0 <= i < slice_len(s)` (trap `R0010`), and evaluates to the element `T`.
  * `s[i] = v` is a lvalue only when `s` is a `&mut [T]` local/parameter
    slice binding (base must be a variable), the index is `i64`, and `v` has
    type `T`; shared-slice or shared-slice-range writes are `E0404`, and an
    active borrow on the slice binding is `E0403`.
  * `slice_len(s)` is the builtin length query (`&[T]`/`&mut [T]` -> `i64`);
    a non-slice argument is `E0306`. It performs no allocation and cannot trap.
  * Slice locals: a slice local must be initialized by a borrow of a local
    fixed array (`&arr` or `&mut arr[lo..hi]`; local origin), a slice literal
    (process-lifetime static origin), a slice-range expression over a slice
    variable (origin inherited from the base variable), or a shared-slice
    variable copy (`&[T]` from a `&[T]` variable; mutable slice copies are
    `E0402`). Any other initializer (including a call result) is `E0408` at the
    initializer start. Slice parameters have external origin.
  * Returning `&[T]`/`&mut [T]` requires an external-origin slice variable, a
    slice parameter-derived range `s[lo..hi]`, or a slice literal; returning a
    local array borrow (`&arr`, `&arr[lo..hi]`), a local-origin slice local,
    or a call result is `E0408` at the return expression. Slice-returning calls
    keep argument borrows active until the end of the enclosing statement like
    reference-returning calls (§07.2).

### Raw pointer types (`*T`, `*mut T`)

* A raw pointer type is written `*T` (read-only through the pointer) or
  `*mut T` (read-write), where `T` is a Copy scalar type (`bool`, integers,
  `f32`, `f64`, `str`), `void` (opaque C pointer), or a user struct inside an
  FFI/`unchecked` context; any other target type is `E0343` at the target type
  token. Raw pointers are allowed in locals, parameters, returns, struct
  fields, enum payloads, and FFI `extern "C"`/export signatures
  (§11.2; pointer/slice/string/callback FFI is accepted with `unchecked`).
* Raw pointers are nullable Copy machine pointers (8-byte value, 8-byte
  alignment). A null pointer is produced by casting the integer literal `0`
  (`0 as *T`/`0 as *mut T`) or casting an empty slice to a pointer. Copying,
  assigning, passing/returning, and storing pointers in aggregate fields copy
  the pointer value without reading pointee memory; these operations do not
  require `unchecked`.
* **Unchecked boundary:** every raw pointer creation, dereference, write, or
  arithmetic operation MUST occur lexically inside an
  `unchecked "annotation" { ... }` block; outside any enclosing `unchecked`
  block it is `E0368` at the `as`, `*`, or arithmetic operator token. The
  annotation documents the non-null/valid-provenance/alignment invariant (or
  approved waiver) just like other `unchecked` sites (§05.14, §07.11).
* **Creation casts:** `expr as *T` / `expr as *mut T` (only inside `unchecked`)
  accepts:
  * a reference `&U`/`&mut U` or slice `&[U]`/`&mut [U]` with `U == T`:
    producing a pointer to the referenced/first element target. A shared
    `&U`/`&[U]` may cast only to `*T` (not `*mut T`); a mutable view may cast
    to `*T` or `*mut T`. Empty slices cast to a null pointer. Mismatched
    pointee types or shared-to-`*mut` casts are `E0324` at `as`.
  * the untyped integer literal `0` to `*T`/`*mut T` (null pointer); any other
    integer literal/value cast to a pointer is `E0324` at `as`.
  * no pointer-to-pointer, pointer-to-integer, or integer-to-nonzero-pointer
    casts exist (`E0324`).
* **Dereference:** rvalue `*p` requires a pointer-typed expression `p`
  (variables or expressions such as `*(p + i)`), is `E0368` outside
  `unchecked`, and evaluates to `T` after checking non-null (null traps
  `R0014`). The parser/lvalue check `*p = v` requires a `*mut T` pointer
  expression and `v: T`, is `E0368` outside `unchecked`, rejects writes through
  `*T` with `E0404`, and traps `R0014` if the pointer is null. Pointer values
  are not references: `&x`/`&mut x` are still the only borrow expressions, and
  dereferencing a non-pointer/non-reference is `E0329`.
* **Pointer arithmetic:** `p + n` and `p - n` (and compound `p += n`,
  `p -= n`) require pointer `p` (`*T` or `*mut T`), integer offset `n` of exact
  type `i64` (any other RHS type is `E0314`), and an enclosing `unchecked`
  block (`E0368` outside). The result has the same pointer type and is offset
  by `n` elements (`n * sizeof(T)` bytes) with checked offset arithmetic
  (overflow traps `R0002`); null `p` traps `R0014`. No pointer-pointer
  subtraction or pointer comparisons/ordering are defined (`E0314`).
* **Raw allocation, ownership, and pointer-level atomics (unchecked only).**
  `raw_alloc(bytes)` returns a zero-initialized, naturally aligned allocation
  tracked for process-lifetime cleanup and reclaimed explicitly by
  `raw_free(ptr)` (null is a no-op; freeing an invalid/double-freed pointer
  traps `R0000`; negative/overflowing sizes and allocation failure trap
  `R0013`). `ptr_addr(p)`/`ptr_from_addr(a)` round-trip pointer addresses as
  `u64` for opaque storage (0 is null), and `ptr_atomic_load/store/cas/add`
  perform sequentially consistent 64-bit operations on the word at a
  `*mut i64` (null traps `R0014`; alignment/validity is the caller's
  `unchecked` obligation). All of these builtins are `E0368` outside an
  enclosing `unchecked` block.
* **Null, alignment, bounds, and UB boundary:** a null pointer dereference or
  null pointer arithmetic deterministically traps `R0014` in VM, reference,
  and native execution. Typed construction preserves natural alignment for
  `T` (no well-typed operation can produce a misaligned pointer). Slices keep
  their length and bounds checks remain active even inside `unchecked`.
  Dereferencing or offsetting a non-null raw pointer outside its live backing
  object (dangling, out-of-bounds, or after its storage ends) is **undefined
  behavior within the `unchecked` boundary** and is the caller's documented
  proof obligation; the runtime does not guarantee bounds/use-after-free
  detection for raw pointers. Pointee `T` is Copy, so pointer reads/writes do
  not move values or run destructors.

### Diagnostics

Slice/pointer misuse reuses `E0303` unknown type, `E0319` void type,
`E0324` invalid cast, `E0327` reference/slice placement, `E0329` invalid
dereference, `E0343` invalid slice/pointer element type, `E0344` invalid
index/range or bare array slicing, `E0306` wrong builtin argument,
`E0314` invalid pointer arithmetic operand, `E0402`/`E0403`/`E0404`/`E0406`/
`E0408` slice/pointer borrow/mutation/lifetime rules, `E0330` FFI signature
restriction, and `E0368` operation or FFI call/invocation outside `unchecked`. Runtime traps are
`R0010` (slice index/range out of bounds), `R0013` (slice literal allocation),
`R0002` (pointer arithmetic offset overflow), and `R0014` (null raw pointer
dereference/arithmetic).

### Function values, typed exceptions, and error conversion

#### First-class function values, lambdas, and closures

A `fn(T1, ..., Tn) -> R` type (§02.18) is a first-class Copy value type
(§03.2). Function values may be stored in locals, parameters, returns, module
globals, struct fields, enum payloads, and generic type arguments, and passed
to or returned from functions and prelude combinators.

* **Function type validity.** Parameters of a function type must be non-`void`
  value types: Copy scalars/`str`, handles, aggregates, or nested function
  types; reference, slice, raw-pointer, and `Thread` parameter types are
  rejected (`E0370`). The return type is `void` or any valid value type
  (`E0370` otherwise). Fixed arrays of function values remain rejected by the
  ordinary array element rule (`E0343`). Function values are Copy, Send, and
  Share; copying copies the target and closure environment reference without
  allocating, and an immutable closure environment may be shared across
  threads. Function values are not FFI-safe; raw C callback function-pointer
  types `fn(...) -> ...` in `extern "C"`/export signatures, `@repr(c)` fields,
  and local declarations remain the separate C callback surface (§11.2–§11.4).
* **Named function values.** Evaluating the bare name of a concrete defined
  top-level function that is non-generic, non-extern, non-export, non-drop,
  and not a prototype produces a function value with that function's signature.
  `extern`, exported, `drop`, prototype, and generic/template functions cannot
  be used as values (`E0410`); builtin names remain `E0316`. Function values
  are Copy: assigning or passing a named function value creates no allocation.
* **Lambdas.** `fn(T1 p1, ..., Tn pn) -> R { block }` (ordinary `type name`
  parameter order, matching function declarations) evaluates to a function
  value of type `fn(T1, ..., Tn) -> R`. Parameter
  types and the required return type follow the function-type validity rules
  (`E0370`, duplicate parameter names `E0313`); the body is typechecked as a
  separate function body, with parameters in scope, `return` returning from
  the lambda, and loops/labels/`goto` labels fresh to that body. A lambda is
  not a compile-time constant expression (constant initializers report
  `E0352`/`E0358` through the constant path).
* **Captures.** Free local variables referenced in a lambda body are captured
  by value when the lambda expression is evaluated. Capture types must be
  Copy value types: `bool`, integer, `f32`/`f64`, `str`, Copy handles
  (`chan`/`mutex`/`atomic`), or a nested function value; aggregates
  (struct/enum), references, slices, raw pointers, `buf` (a function value is
  Send, a buffer is not), fixed arrays, and
  block-scoped constants cannot be captured (`E0411` at the captured
  identifier for the first two; block constants report `E0411`). Module
  constants and module globals referenced in the body are not captures; they
  are resolved at call time. Capturing snapshots the value at creation, so
  later writes to the outer local do not change the closure's environment.
  Captures are deduplicated and ordered by first occurrence in the lambda
  body traversal; the hidden lambda function takes the explicit parameters
  followed by one capture parameter per captured variable.
* **Indirect calls.** `f(args...)` where `f` resolves to a local, parameter,
  or global of function type is an indirect call: the argument expressions are
  evaluated left-to-right and checked against `f`'s parameter types (`E0305`/
  `E0306`), the call uses `f`'s return type, and the target function receives
  the explicit arguments followed by the closure captures. Type arguments on
  a function value are `E0342`. Assigning, initializing, returning, or passing
  a function value with a different signature is `E0370`; calling a name that
  is not a function value/function is resolved by the ordinary call rules
  (`E0318` for unknown functions). Static top-level function calls and
  indirect calls follow the same argument evaluation, move, borrow, Send, and
  exception-propagation rules; an indirect call can throw because its target
  is only known at runtime (conservative `may_throw`). FFI callback invocation
  remains `unchecked`-gated per §11.
* **Representation and cost.** A function value is a two-word
  `{invoke, env}` value (`ag_fn` in generated C); a named function value has a
  null environment and allocates nothing. A closure allocates one small
  immutable environment record only when it has one or more captures (via the
  runtime's tracked box allocation, reclaimed at process exit); capture-free
  lambdas allocate nothing. Bytecode v9 appends `make_closure` and `call_fn`;
  the verifier validates targets, signatures, capture types, and stack types,
  and the VM/native/reference engines share these semantics. Scalar optimizer
  passes conservatively skip functions containing closure or exception
  opcodes.
* **Prelude combinators.** The 13 prelude Option/Result combinators
  (`option_map`, `option_and_then`, `option_or_else`,
  `option_unwrap_or_else`, `option_ok_or`, `option_ok_or_else`, `result_map`,
  `result_map_err`, `result_and_then`, `result_or_else`,
  `result_unwrap_or_else`, `result_ok`, `result_err`; §18.2) are ordinary
  generic source functions whose callback parameters have function-value
  types. They accept named top-level functions and lambdas/closures
  interchangeably; combinator bodies allocate nothing, callback capture
  environments are allocated only when the closure is created, and input
  payload moves/short-circuit rules follow ordinary `match` semantics.

#### Typed catchable exceptions (`Error`, `throw`, `try`/`catch`)

Traps (`R0001`–`R0015`) remain process-aborting and are never catchable.
Recoverable failures normally use `Result[T, E]`/`?` (§03.18, §04.19); the
language additionally provides one explicit, typed exception mechanism for
situations that unwind to an enclosing lexical `try`:

* **Exception type.** The auto-imported prelude declares
  `enum Error { Message(str), Code(i64) }` (§18.1/§18.2). This exact
  non-generic enum is the only throwable type: `Error::Message(str)` and
  `Error::Code(i64)` are constructed, matched, moved, and copied-as-message
  exactly like any other enum value (it contains only Copy payloads and has no
  destructor). Shadowing/replacing `Error` with a different shape is rejected
  as `E0369` at throw/catch or prelude validation.
* **`throw e;`** (`ST_THROW`, §05.18) requires `e` to have type `Error`; a
  non-`Error` operand is `E0369` at the `throw` expression token. `throw`
  consumes/moves `e` under ordinary move rules (a moved local is cleared;
  `E0401`/`E0402` still apply). A `throw` statement has type `void`, always
  transfers control (it is a `guarantees_return` terminator), and is
  prohibited in a destructor body (`E0369`) or deferred body (`E0357`).
* **`try { ... } catch (e) { ... }`** (`ST_TRY`) requires both bodies to be
  blocks; `e` is a fresh mutable binding of type `Error` scoped to the catch
  block (`E0302` if redeclared in that immediate scope). The catch binding is
  moved/borrow-checked like any other non-Copy local. The try body and catch
  body are typechecked with lexical scopes; move state after the statement is
  the conservative union of moves on both paths (a value moved on either path
  is considered moved afterward). `try` is prohibited in destructor bodies
  (`E0369`) and deferred bodies (`E0357`).
* **Cleanup-free failures.** Functions that contain a `throw` (directly or
  via a call chain) are `may_throw`. A `defer` body or destructor body MUST
  NOT call a `may_throw` function (`E0369` at the callee); this keeps unwind
  cleanup itself total/non-throwing. Contract clauses already reject calls.
* **Borrow/move interaction.** `Error` carries only Copy payloads; throwing
  discards the moved `Error` value into pending exception state without
  invoking a destructor. All ordinary locals/parameters with drop-managed
  types in unwound scopes run destructors; active references are lexically
  scoped and become invalid as their scopes unwind (no dangling reference can
  reach catch), while references borrowed from outer scopes remain valid in
  catch if their target scope survives.
* **Cross-thread propagation.** Each OS thread and async task has independent
  pending-exception state. When a spawned or async target exits with a pending
  exception, the runtime stores the `Error` payload plus a structured
  throw-site frame snapshot on its thread handle instead of trapping in the
  child. `join(handle)` / `await(handle)` waits for completion and then
  re-raises that stored exception in the joining/awaiting thread (preserving
  the payload and frame snapshot), where an enclosing `try`/`catch` may catch
  it or it continues unwinding toward `main`. A `scope { ... }` joins every
  still-unjoined tracked thread at scope exit (including early `return`/
  `break`/`continue`/`?` exits) in spawn order and raises the first stored
  exception after all tracked threads are joined; if the scope body is already
  unwinding with an exception, child exceptions are not allowed to replace it.
  `detach(handle)` leaves the thread unjoined; if a detached thread ends with
  an uncaught exception, it traps `R0015` from that child thread (with its
  preserved backtrace).
* **Structured exception backtraces.** Throwing captures the active Aegir
  frame stack at the throw point (innermost first, up to 32 frames, plus the
  true activation total). The snapshot survives cross-function and
  cross-thread propagation (join/await/scope) and is reported when an
  exception becomes uncaught: the exact first line
  `runtime error[R0015]: uncaught exception` is followed by
  `  at <file>:<line>:<col> in <func>` frame lines (capped at 32) and, when
  deeper, `  ... <N> more frames` (§08.2). A caught exception discards the
  snapshot when its catch binding is taken; rethrowing a new `throw` captures
  a fresh snapshot. Native generated code tracks frames for throw-bearing
  modules independently of the ordinary trap-frame `--trap-frames` flag so
  exception backtraces are identical across VM, reference, and optimized
  native builds.
