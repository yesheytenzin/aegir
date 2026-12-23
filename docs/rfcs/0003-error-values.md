# 0003: Error Values, Typed Exceptions, and `Result`/`Option` `?` Propagation

- **Status:** Accepted (extended by the M5 production-track error-value slice and the error-values completion slice)
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-22
- **Feature matrix rows:** `errors.try_propagation`, `errors.try_option_custom`, `errors.error_conversion`, `types.function_values`, `types.static_fn_parameters`, `types.prelude`, `types.prelude_combinators`, `errors.exceptions`, `errors.cross_thread_exceptions`, `errors.exception_backtraces`, `memory.drop_raii`, `syntax.traits_impls`, `semantics.traits`, `diag.E0348`, `diag.E0369`, `diag.E0370`, `diag.E0409`, `diag.E0410`, `diag.E0411`, `diag.R0014`, `diag.R0015`; deferred rows `deferred.generic_constraints` (narrowed)
- **Affects:** syntax / types / semantics / stdlib / runtime / verification

## Summary

Fallible production code uses ordinary values: the prelude generic enums
`Option[T]` and `Result[T, E]`, their combinators, and the postfix `?`
operator. `operand?` accepts three result-like shapes: prelude
`Result[T, E]`, prelude `Option[T]`, and custom two-variant enums whose first
variant carries the success payload and whose second variant carries the
error payload (excluding prelude `Error`). Success unwraps; an error/`None`
constructs the enclosing function's return value, runs `ensures`, drops active
destructors, and returns. When the operand error type differs from the
enclosing return error type, `?` performs static conversion through the prelude
generic conversion trait `From[E]` and a matching `impl From[S] for T`
implementation; missing/ambiguous/ill-formed conversions report `E0409`.

The language also accepts an explicit typed exception mechanism for unwinding
to a lexical `try`: the prelude non-generic `enum Error { Message(str),
Code(i64) }`, statement forms `throw expr;` and `try { ... } catch (e) { ... }`,
and cross-function propagation. Exceptions thrown in spawned/async threads are
stored on the thread handle and propagate deterministically through
`join`/`await` or thread-scope exit (first child exception in spawn order);
detached-thread uncaught exceptions trap from the child. Throwing captures a
structured throw-site frame snapshot (up to 32 frames plus true total) that is
preserved across propagation and printed as `  at <file>:<line>:<col> in
<func>` lines (with a `... N more frames` marker) after the `R0015` uncaught
exception first line. Cleanup bodies (`defer`, destructors) remain total and
cannot throw. Traps (`R0001`–`R0013`) remain process-aborting and uncatchable.

Functions are first-class: `fn(T...) -> R` values are Copy and may be named by
a concrete defined top-level function or produced by a lambda expression
`fn(T1 p1, ...) -> R { block }`. Lambdas capture Copy outer locals by value
(scalar, `str`, Copy handles, or nested function values; block-scoped
constants and non-Copy values are rejected with `E0411`), can be nested, and
are invoked with ordinary `f(args...)` call syntax. Function values may be
stored in locals/globals/aggregates/generic arguments and passed to the prelude
combinators, which accept both named functions and closures. Named function
values and capture-free lambdas allocate nothing; a closure with captures
allocates one small immutable environment record at creation.

This RFC freezes the accepted rules in
[`spec/03-types.md`](../../spec/03-types.md) §03.18 and §03.22,
[`spec/04-expressions.md`](../../spec/04-expressions.md) §04.2–§04.3 and
§04.19/§04.23, [`spec/05-statements.md`](../../spec/05-statements.md)
§05.17–§05.18/§05.20, [`spec/07-memory.md`](../../spec/07-memory.md) §07.1 and
§07.4, [`spec/08-errors.md`](../../spec/08-errors.md) §08.2,
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2, and
[`spec/runtime.md`](../../spec/runtime.md) §12.2/§12.4/§12.10.

## Motivation

Production libraries and applications need deterministic, type-checked failure
handling without hidden exceptions or runtime reflection. Traps (`R####`) are
bugs/contracts; ordinary recoverable failures are values (`Option`/`Result`/`?`
and combinators), and typed `throw`/`try`/`catch` handles non-local recovery
with explicit lexical cleanup. Supporting closures and first-class function
values lets callers pass both existing named functions and context-capturing
callbacks to combinators/stdlib without duplicating helper functions. Static
`From` error conversion makes `?` usable across layered error types without
implicit runtime dispatch. Propagating child-thread exceptions through
`join`/`await`/scope and preserving throw-site frames gives deterministic
multi-threaded failure semantics and useful diagnostics, while keeping cleanup
total and traps distinct.

## Guide-level explanation

### `?` on Result, Option, and custom result-like enums

`Result[T, E]` has variants `Ok(T)` and `Err(E)`. `?` is postfix, at the same
precedence level as field access and indexing:

```agr
Result[i32, str] half(i32 x) {
    if (x % 2 != 0) {
        return Result[i32, str]::Err("odd");
    }
    return Result[i32, str]::Ok(x / 2);
}

Result[i32, str] twice_plus(i32 x) {
    i32 a = half(x)?;
    i32 b = half(a)?;
    return Result[i32, str]::Ok(b + 1);
}

i32 show(Result[i32, str] r) {
    match (r) {
        Result::Ok(v) => { return v; }
        Result::Err(_e) => { return 0 - 1; }
    }
}

i32 main() {
    print_i32(show(twice_plus(32))); print_nl(); // expect: 9
    print_i32(show(twice_plus(7))); print_nl(); // expect: -1
    return 0;
}
```

Expected output: `9` then `-1`.

`Option[T]` uses the same syntax in an `Option`-returning function (`None`
returns `None` early), and custom enums with exactly two single-payload
variants use variant 0 as success and variant 1 as error:

```agr
Option[i32] opt_inc(Option[i32] o) {
    i32 v = o?;
    return Option[i32]::Some(v + 1);
}

enum Step { Good(i32), Bad(str) }
Step step(Step s) {
    i32 v = s?;
    if (v < 0) { return Step::Bad("neg"); }
    return Step::Good(v + 1);
}

i32 main() {
    print_i32(option_unwrap_or[i32](opt_inc(Option[i32]::Some(4)), 0)); print_nl(); // expect: 5
    Step s = step(Step::Good(10));
    match (s) {
        Step::Good(v) => { print_i32(v); print_nl(); } // expect: 11
        Step::Bad(_e) => { print_str("bad"); print_nl(); }
    }
    return 0;
}
```

Expected output: `5` then `11`.

### Error conversion with `From[E]`

The prelude declares `pub trait From[E] { Self from(E value); }`. Implement
`From[SourceError] for TargetError` so `?` can convert a differing error type
statically:

```agr
enum LowErr { Code(i32) }
enum HighErr { Level(i32) }
impl From[LowErr] for HighErr {
    HighErr from(LowErr e) {
        match (e) {
            LowErr::Code(c) => { return HighErr::Level(c + 100); }
        }
        // lint: allow(W0102): exhaustive match fallback
        return HighErr::Level(0);
    }
}
Result[i32, HighErr] up(Result[i32, LowErr] r) {
    i32 v = r?;
    return Result[i32, HighErr]::Ok(v + 5);
}
i32 main() {
    Result[i32, HighErr] r = up(Result[i32, LowErr]::Ok(10));
    print_bool(result_is_ok[i32, HighErr](r)); print_nl(); // expect: true
    return 0;
}
```

Expected output: `true`. Generic impls such as
`impl[T] From[Option[T]] for HighErr { ... }` bind `T` from the operand error
type during conversion resolution.

### Function values, lambdas, and combinators

```agr
i32 inc(i32 x) { return x + 1; }

fn(i32) -> i32 make_adder(i32 n) {
    return fn(i32 x) -> i32 { return x + n; };
}

i32 apply(fn(i32) -> i32 f, i32 x) { return f(x); }

i32 main() {
    fn(i32) -> i32 add5 = make_adder(5);
    print_i32(apply(add5, 10)); print_nl(); // expect: 15
    print_i32(apply(inc, 10)); print_nl(); // expect: 11
    Option[i32] o = Option[i32]::Some(4);
    Option[i32] m = option_map[i32, i32](o, fn(i32 v) -> i32 { return v * 2; });
    print_i32(option_unwrap_or[i32](m, 0)); print_nl(); // expect: 8
    return 0;
}
```

Expected output: `15`, `11`, `8`. Named top-level functions produce function
values with no allocation; a closure captures Copy values by snapshot (copying
at creation) and allocates one small environment record only when it has
captures.

### Typed exceptions and cross-thread propagation

```agr
struct Res { i32 id; } // expect: defer
drop Res { print_str("drop "); print_i32(self.id); print_nl(); } // expect: drop 4

void fail(i32 n) {
    Res _r = Res { id: n };
    defer { print_str("defer"); print_nl(); }
    throw Error::Code(7);
}

void worker() { fail(4); }

i32 main() {
    Thread t = spawn worker();
    try {
        join(t);
    } catch (e) {
        match (e) {
            Error::Message(_m) => { print_str("message"); print_nl(); }
            Error::Code(c) => { print_str("code "); print_i64(c); print_nl(); } // expect: code 7
        }
    }
    return 0;
}
```

Expected output: `defer`, `drop 4`, `code 7` (the child thread unwinds its
lexical cleanup, stores the `Error` and throw-site frame snapshot on its
handle, and `join` re-raises it in the parent where `catch` handles it). If the
parent did not catch it at `main`, the process would exit 101 with
`runtime error[R0015]: uncaught exception` followed by the preserved frame
lines from `fail`, `worker` (capped at 32, with a `... N more frames` marker
when deeper).

Rules a user must remember:

* `?` requires a result-like operand and compatible result-like enclosing
  return: `Option[T]` requires an `Option[T]` return with the same payload;
  `Result[T, E]` or a custom two-variant enum (variant 0 success, variant 1
  error) requires a non-`Option` result-like return with the same success
  payload type. Mismatches report `E0348`; missing/invalid error conversions
  report `E0409`.
* `?` consumes/moves its operand like any other move; use-after-move and
  borrow rules (`E0401`/`E0402`) still apply. On error/`None`, the function's
  `ensures` clauses run with the constructed result, then live destructors run
  in reverse declaration order, and the constructed value returns. A trapping
  `ensures` aborts and skips destructors.
* `?` is not allowed in contract clauses (`E0333`) or `defer` bodies
  (`E0357`).
* `fn(T...) -> R` is a first-class Copy value type. Parameters/returns must be
  valid value types (`E0370` for void/ref/slice/pointer/`Thread` parameters and
  invalid returns; fixed arrays of function values remain `E0343`). A concrete
  defined top-level function name (non-generic, non-extern, non-export,
  non-drop, non-prototype) or a lambda produces a value; other function
  namespace entries report `E0410` and builtins remain `E0316`.
* Lambdas capture only Copy outer locals by value (scalars, `str`, Copy
  handles, nested function values); capturing an aggregate/reference/slice/
  pointer or a block-scoped constant reports `E0411`. Module constants/globals
  are read at call time, not captured. A lambda body is its own function scope:
  `return` returns from the lambda; outer loop labels/`break`/`continue`/`goto`
  labels are not in scope.
* Indirect calls use ordinary `f(args...)` syntax when `f` is a local,
  parameter, or global of function type; arguments/moves/borrows follow normal
  call rules (`E0305`/`E0306`), type arguments on a function value are `E0342`,
  and signature mismatches report `E0370`.
* `throw e;` requires `e: Error` (`E0369`). `try { ... } catch (e) { ... }`
  catches explicit `throw` values from its body or callees. Traps
  (`R0001`–`R0015`, including `assert`, bounds, overflow, allocation, contract
  failures, and uncaught exceptions) are never caught and abort without
  running pending cleanup.
* Unwinding runs scoped locals/parameters destructors and `defer` bodies in
  reverse order; `ensures` of functions exited by `throw` are NOT run. `defer`
  and destructor bodies cannot throw or call a function that may throw
  (`E0357`/`E0369`), keeping cleanup total. Indirect calls are conservatively
  treated as potentially throwing.
* Child-thread/async exceptions are stored on their handles and re-raised by
  `join`/`await`; `scope` exits join tracked threads in spawn order and raise
  the first stored child exception (an exception already unwinding from the
  scope body takes precedence). `detach`ed threads trap `R0015` from the child
  if their exception is uncaught.
* The throw-site backtrace snapshot is captured at `throw`, preserved across
  join/await/scope, discarded by a catch, and replaced by a new snapshot on
  rethrow. Uncaught `R0015` reports it in VM, reference, and optimized native
  builds.
* Known limitation: expression temporaries already evaluated onto the operand
  stack when a later call throws (for example a drop-managed argument) are
  discarded without running their destructor; scoped locals, parameters,
  `defer` blocks, and drops run normally.

## Reference-level specification

The normative rules are [`spec/03-types.md`](../../spec/03-types.md) §03.18 and
§03.22, [`spec/04-expressions.md`](../../spec/04-expressions.md) §04.1–§04.3,
§04.19, and §04.23, [`spec/05-statements.md`](../../spec/05-statements.md)
§05.10, §05.17–§05.18, and §05.20, [`spec/07-memory.md`](../../spec/07-memory.md)
§07.1 and §07.4, [`spec/08-errors.md`](../../spec/08-errors.md) §08.2,
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2, and
[`spec/runtime.md`](../../spec/runtime.md) §12.2/§12.4/§12.10. Grammar:
`?` extends `postfix_expr`; `function_type`, `lambda_expr`, `throw_stmt`, and
`try_stmt` are defined in [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf)
and §02.18; generic trait parameters/trait args extend `trait_decl`/`impl_decl`
in §02.17. Diagnostics are `E0348`, `E0369`, `E0370`, `E0409`,
`E0410`, `E0411`, and `R0015` in
[`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2–§09.3 and
[`docs/reference/errors.md`](../reference/errors.md).

1. **Prelude types and helpers.** The auto-imported prelude declares generic
   move-only enums `Option[T]` (`None`, `Some(T)`) and `Result[T, E]`
   (`Ok(T)`, `Err(E)`), the non-generic `enum Error { Message(str),
   Code(i64) }`, the generic conversion trait `pub trait From[E] { Self
   from(E value); }`, predicates/unwrap helpers, and the 13 combinators
   `option_map`, `option_and_then`, `option_or_else`,
   `option_unwrap_or_else`, `option_ok_or`, `option_ok_or_else`,
   `result_map`, `result_map_err`, `result_and_then`, `result_or_else`,
   `result_unwrap_or_else`, `result_ok`, and `result_err` (§14.2, §18.2).
   `Result` origin for `?` is the prelude `Result` with exactly two type
   arguments and variants `Ok`, `Err` in that order.
2. **Result-like typing and `?`.** A result-like enum is prelude
   `Result[T, E]`, prelude `Option[T]`, or any enum with exactly two variants
   where variant 0 has one payload (success) and variant 1 has one payload
   (error), excluding the non-generic prelude `Error`. `operand?` yields the
   success payload type `T`. For `Option[T]`, the enclosing function must
   return `Option[T]` with the same `T`; `None` propagates as `None`. For
   `Result`/custom operands, the enclosing return must be a non-`Option`
   result-like enum with the same success type `T`; its error type `R` may
   equal the operand error type `E` or differ, in which case static conversion
   `From[E] for R` is resolved. Non-result-like operand/return, Option return
   mismatch, non-Option return for a Result/custom operand, or success-type
   mismatch is `E0348` at the `?` token. `?` is excluded from contract
   expressions (`E0333`) and `defer` bodies (`E0357`).
3. **Error conversion (`From[E]`).** The prelude trait must have one type
   parameter and method `Self from(E value)` (no method type parameters). For
   `S != T`, the compiler scans visible impls of `From` whose target matches
   `T` and whose trait argument matches `S` (binding generic impl parameters
   from the target then the trait argument and checking bounds). Exactly one
   impl must match; instantiate its `from` method with `(Self=T, trait
   args..., impl args...)`, verify it takes exactly `S` and returns `T`, and
   lower `?` to a call of that method on the error payload. Zero matches,
   multiple matches, unavailable/malformed trait, or invalid method signature
   report `E0409` at the `?` token. Conversion runs as an ordinary call (it
   may throw); its result constructs the enclosing error variant.
4. **`?` evaluation.** Evaluate `operand` once left-to-right with ordinary
   move/borrow rules (a moved local is cleared; `E0401`/`E0402` apply). On
   success, yield the payload. On error/`None`, construct the enclosing return
   value (directly, via conversion for differing error types, or as `None` for
   Option), run `ensures` with that result, run active local/parameter
   destructors in reverse declaration order (innermost scope outward), and
   return. No hidden exception or allocation is introduced.
5. **Function values and function type rules.** `fn(T1, ..., Tn) -> R` is a
   Copy Send/Share value type usable in parameters, returns, locals, module
   globals, struct fields, enum payloads, and generic arguments (fixed arrays
   of function values are rejected `E0343`). Parameter types must be non-void
   value types without references, slices, raw pointers, or `Thread`; return
   type is `void` or a valid value type; nested function types are validated
   recursively (`E0370`). A concrete defined top-level function name
   (non-generic, non-extern, non-export, non-drop, non-prototype) evaluates to
   a function value with its signature; other function namespace entries are
   `E0410` and builtin names `E0316`. A lambda `fn(T1 p1, ..., Tn pn) -> R {
   block }` evaluates to a function value; its body is checked as a separate
   function scope, duplicate parameters are `E0313`, invalid parameter/return
   types are `E0370`, and constant initializers reject lambdas through the
   constant diagnostic (`E0352`/`E0358`).
6. **Captures and closure representation.** Free outer locals referenced in a
   lambda body are captured by value. Capture types must be Copy value types
   (bool/integer/float/`str`, Copy handle `chan`/`mutex`/`atomic`/`buf`, or a
   nested function value); aggregates, references, slices, raw pointers, fixed
   arrays, and block-scoped constants are rejected with `E0411` at the captured
   identifier. Module constants/globals are not captures. Captures are
   deduplicated in first-occurrence AST traversal order and snapshotted when
   the lambda value is created. The hidden lambda target takes explicit
   parameters followed by capture parameters; `make_closure` pops captures
   (last on top) and builds the value. A named function value has null env and
   allocates nothing; a closure with captures allocates one immutable
   environment record via `rt_box_alloc` (tracked process-lifetime). Function
   values are `{invoke, env}` (16 bytes) in C, `VmClosure` in the VM, and
   `FnVal` in the reference interpreter.
7. **Indirect calls and combinators.** A call `f(args...)` where `f` is a
   local/parameter/global of function type is an indirect call checked against
   `f`'s parameter types (`E0305`/`E0306`), with type arguments rejected
   (`E0342`) and result type `f`'s return type. The explicit arguments evaluate
   left-to-right and are passed followed by closure captures to the target;
   calls follow ordinary move/borrow/Send/exception rules and are treated as
   potentially throwing. Binding/initializing/returning/passing a function
   value with a mismatched signature is `E0370`. The 13 prelude combinators are
   ordinary generic Aegir functions with `fn` parameters, so they accept named
   functions and closures interchangeably without combinator-body allocation;
   input moves and short-circuit callback behavior follow `match` semantics.
8. **Exception typing.** `Error` is the fixed prelude non-generic two-variant
   enum with Copy payloads (`Message(str)`, `Code(i64)`); replacing it with a
   different shape or missing it is `E0369` at the throw/try keyword.
   `throw e;` requires `e: Error` (`E0369` at the expression otherwise),
   consumes/moves `e`, has type `void`, and always transfers control (a
   `guarantees_return` terminator). `try { B } catch (e) { C }` requires block
   bodies; `e` is a fresh mutable `Error` local scoped to `C` (`E0302` on
   duplicate in that immediate scope), moved/borrow-checked like any non-Copy
   local, and move state after the statement is conservatively merged. `throw`
   directly in a `defer` body and `try` in a destructor/defer body are rejected
   (`E0357`/`E0369`).
9. **Exceptions, evaluation, and cleanup.** `throw e;` evaluates `e` once
   left-to-right, captures the active Aegir frame stack at the throw point
   (innermost first, up to 32 retained frames plus the true activation total),
   and stores the `Error` and snapshot in thread-local pending state. A
   function is statically `may_throw` if its body contains `throw` or calls a
   `may_throw` function (including indirect calls) or `join`/`await`; fixed-
   point over the call graph. Lowering emits `BC_EXC_CHECK` after such calls; a
   pending exception branches to an inline cleanup handler that runs active
   drops and `defer`s in reverse scope order to the innermost enclosing `try`
   or function exit, skipping `ensures` on exceptional function exit, then
   transfers the `Error` into the catch binding (`BC_EXC_TAKE`, clearing
   pending state/snapshot) or returns a zero placeholder (`BC_ZERO`) with the
   pending exception still set. `try` catches only `throw` values; `return`/
   `break`/`continue`/`?` transfers run normal cleanup and are not caught; a
   throw in a catch body targets the next enclosing `try`.
10. **Boundaries, cross-thread propagation, and backtraces.** Each thread and
    async task has independent pending-exception state. A spawned/async target
    that ends with a pending exception stores the `Error`, payload, and frame
    snapshot on its handle (`RtThread`); `join`/`await` waits for completion
    and re-raises them in the parent without overwriting an already-pending
    parent exception. `scope` exit joins every tracked thread in spawn order
    and raises the first stored child exception after all joins; an exception
    already unwinding from the scope body takes precedence and discards child
    exceptions. `detach`ed threads with uncaught exceptions trap `R0015` from
    the child. If an exception is uncaught at `main`, the runtime emits
    `runtime error[R0015]: uncaught exception` (exit 101) followed by the
    preserved structured frame lines (`  at <file>:<line>:<col> in <func>`,
    innermost first, capped at 32, then `  ... <N> more frames`). Native
    generated code enables exception frame capture for throw-bearing modules
    independently of `--trap-frames` so backtraces match VM/reference in
    optimized builds. Traps `R0000`–`R0014` remain process-aborting,
    uncatchable, and do not run pending cleanup.
11. **Lowering, verification, and parity.** `?` and `drop` reuse existing
    opcodes; `From` conversion lowers to an ordinary `BC_CALL`; function values
    append `BC_MAKE_CLOSURE`/`BC_CALL_FN` and type kind `TY_FN` to bytecode v9
    (additive, no version bump). The verifier validates `TY_FN` definitions,
    closure targets/signatures/capture types, indirect-call stack types, and
    exception handler targets/stack consistency. Functions containing
    exception or closure/indirect-call opcodes are conservatively skipped by
    scalar optimizer passes. VM, native C, and Python reference execution agree
    on values, function values/closures, conversions, cleanup ordering,
    cross-thread propagation, backtraces, traps, and exit codes.
12. **Diagnostics and JSON.** `E0348` (`invalid error propagation`), `E0369`
    (`invalid exception operation`), `E0370` (`invalid function type parameter`), `E0409` (`invalid error
    conversion`), `E0410` (`invalid function value`), `E0411` (`invalid lambda
    expression`), and `R0015` (`uncaught exception`) are registered in
    `spec/diagnostics.md` with fix examples at
    [`docs/reference/errors.md`](../reference/errors.md); human/JSON diagnostic
    rendering and exit codes follow [`spec/08-errors.md`](../../spec/08-errors.md)
    §08.3–§08.4. Lint warning `W0103` flags ignored `Option`/`Result`
    expression statements (`spec/tooling.md` §17.2); direct/indirect function
    value calls and lambda captures participate in lint usage/unused analysis.

### Deferred items and open policy decisions

The following remain **not accepted** and require a future RFC and maintainer
sign-off:

* User-defined or generic exception types remain out of scope: `Error` is the
  fixed non-generic prelude enum with Copy `Message(str)`/`Code(i64)` payloads.
* Passing Aegir function values or closures to/from C remains out of scope:
  function values are internal `ag_fn { invoke, env }` values and are not
  FFI-safe, and extern functions are not Aegir function values (`E0410`); C
  function-pointer callbacks are accepted by the extended FFI RFC
  [0004](0004-ffi-contract.md) under `unchecked`.
* Trait objects/dynamic dispatch, blanket implementations over bare type
  parameters, operator overloading/where clauses, and unsupported
  higher-order/curried higher-kinded forms remain deferred
  (`deferred.generic_constraints`); associated types/projections, generic
  trait declarations/arguments and generic impls needed for `From[E]`,
  practical higher-kinded constructor parameters, inherent methods, and
  matching static-dispatch forms are accepted.
* Expression temporaries already present on the operand stack when a later
  call throws are not destructed on unwinding (documented limitation in
  §04.23/§03.22); fully scoped temporary-cleanup state across exceptional
  calls remains future work.
* `Result`-specific formatting macros and refinement/range error types are
  not accepted (`spec/00-overview.md` §00.6).
* Spawning a closure value directly (`spawn f(...)` where `f` is a closure
  local) is not accepted; `spawn` targets a named top-level function, though a
  function value may be passed as an argument.

## Proof obligations and tests

Error-value rules are enforced by type checking, effect scanning, and
verifier checks, and are exercised by cross-engine/differential tests:

* Conformance: `tests/conformance/errors/try_operator.agr` (Result Ok/Err,
  chained `?`, variable operands); `tests/conformance/errors/try_option_custom.agr`
  (Option and custom result-like `?`); `tests/conformance/errors/try_from_conversion.agr`
  (`From[LowErr] for HighErr`, custom result-like enums, generic
  `impl[T] From[Option[T]]`); `tests/conformance/m5/function_values.agr`
  (named function values, lambdas/captures, snapshots, nested closures, struct
  fields/globals, generic apply); `tests/conformance/m5/combinators.agr` and
  `combinators_closures.agr` (all 13 combinators with static functions and
  closures, short-circuit/move semantics); `tests/conformance/semantics/generic_traits.agr`
  (generic trait declarations/arguments/impls);
  `tests/conformance/errors/throw_try.agr`, `throw_skips_ensures.agr`,
  `trap_uncaught_exception.agr`, `throw_try_thread.agr`,
  `throw_return_in_try.agr`, `trap_not_catchable.agr`;
  `tests/conformance/errors/thread_exception_join.agr`,
  `thread_exception_scope.agr`, `trap_uncaught_exception_thread.agr`,
  `trap_uncaught_exception_backtrace.agr`,
  `trap_uncaught_exception_detached.agr` (join/await/scope propagation,
  detached trap, backtrace frame lines and 32-frame truncation);
  `tests/conformance/memory/drop_raii.agr` and `ensures_*_drop*.agr`.
* Diagnostics: `tests/conformance/diagnostics/e0348_try_non_result.agr`,
  `e0348_try_return_mismatch.agr`, `e0348_try_void.agr`,
  `e0348_try_option_return.agr`, `e0348_try_option_payload.agr`,
  `e0333_contract_call.agr`, `e0369_throw_non_error.agr`,
  `e0369_try_in_drop.agr`, `e0369_throw_call_cleanup.agr`,
  `e0409_missing_conversion.agr`, `e0409_from_wrong_source.agr`,
  `e0370_fn_not_function.agr`, `e0370_fn_signature.agr`,
  `e0370_fn_param_value.agr`, `e0370_fn_mismatch.agr`,
  `e0410_extern_value.agr`, `e0410_generic_value.agr`,
  `e0411_capture_block_const.agr`, `e0411_capture_noncopy.agr`,
  `e0401_combinator_move.agr`, `tests/conformance/migration/e0347_fn_keyword.agr`,
  and `tests/conformance/lint/w0103_ignored_result.agr`.
* Verification/tooling: `tests/run-tests.sh --ref --native` runs all
  conformance programs on VM, reference interpreter, and native;
  `tests/tools/run_tool_tests.sh`, `tests/lsp/run_lsp_tests.py`,
  grammar/tree-sitter corpus (`check_corpus.py`), `aegir doc --check`/
  `aegir test --docs`, `aegir fmt`, `aegir lint`, and `spec-check --docs` cover
  formatting/LSP/tooling/docs/grammar. `tests/verify/run_verify_tests.py`
  includes a `?` early-return path fragment in its mutation corpus.
* Cost: `?` adds a tag test, optional `From` call, and early-return branch;
  combinators add no allocation; named function values and capture-free
  lambdas are two-word values with no allocation; closures with captures
  allocate one small tracked environment record; exception checks add one
  pending-state test after `may_throw`/indirect calls with frame snapshots
  (max 32 retained frames) captured only on `throw`.

## Alternatives considered

* **Full unchecked exceptions/unwinding through C frames** — rejected: would
  require destructor metadata across FFI and opaque call boundaries, hidden
  control flow, and unpredictable cleanup. The accepted slice keeps explicit
  scoped `throw Error`/`try`/`catch`, total cleanup, thread-local state, and
  uncatchable traps.
* **Static-only `fn` parameters (no runtime function values)** — superseded:
  combinators now take ordinary function-value parameters, so named functions
  and closures work uniformly; capture-free function values remain allocation-
  free and the optimizer conservatively handles closure/indirect-call
  functions. Direct top-level function syntax is unchanged.
* **`fn` parameter closure captures by reference/GC** — rejected: capturing
  Copy values by snapshot into an immutable tracked environment gives
  deterministic lifetime/ownership semantics consistent with the no-GC model.
* **Implicit error conversion without a trait** — rejected: conversion must be
  explicit and statically resolved; `impl From[S] for T` keeps conversions
  visible, coherent, and allocation-free, and `E0409` reports missing/ambiguous
  conversions.
* **`?` on `Option[T]` only via combinators** — rejected in favor of uniform
  `?` on Option and two-variant result-like enums, with strict success-type
  matching and no implicit Option/Result mixing (`E0348`).
* **Child-thread exceptions trapping immediately in the child** — rejected:
  storing the payload/backtrace on the handle and re-raising through
  `join`/`await`/scope gives deterministic parent-side handling; detached
  threads still trap R0015 from the child.
* **Catching traps as errors** — rejected: traps represent defined-runtime
  faults that abort with 101 and deterministic frame reports; contract/runtime
  failures are not recoverable values and cannot be caught.
* **`Result` as a builtin/special-compiler type** — rejected: `Option`/
  `Result`/`Error`/`From` are ordinary prelude declarations compiled by the
  same frontend; `?` recognizes result-like enum shapes and `throw`/`catch`
  require the prelude `Error` enum.

## Compatibility and migration

`?` was added as punctuation and postfix syntax; error-values additions append
`E0369`/`E0370` and trap `R0015`, and this completion slice appends
`E0409`/`E0410`/`E0411`, `lambda_expr`, generic trait parameters/trait
arguments, and additive bytecode v9 `make_closure`/`call_fn` plus additive
runtime ABI exception-frame/thread-exception helpers (additive in ABI 6 and present in ABI 7); `E0333`/`W0103` retain
their codes. `fn`, `throw`, `try`, and `catch` remain the reserved keywords
introduced by the earlier slice; `From`, `impl`, and `trait` reuse existing
trait syntax, and no new keywords are added. The prelude adds only the `From`
trait and earlier `Error`/combinator declarations, leaving existing
`Option`/`Result`/helper APIs unchanged. Behavior changes from the earlier
error-values slice are documented in `docs/guide/migration/0.6.0-m6.md`:
`fn` parameters/returns/locals/globals/fields now hold first-class function
values (named functions and lambdas) instead of compile-time-only static
targets; `?` accepts Option/custom result-like operands and converts differing
error types via `From`; a child-thread/async uncaught exception now propagates
at `join`/`await`/scope instead of trapping only the child (detached threads
still trap R0015); and uncaught `R0015` reports preserved throw-site frame
lines. The pre-1.0 lane continues to follow
[`spec/version.md`](../../spec/version.md) §V.3 and
[`spec/compatibility.md`](../../spec/compatibility.md) §20.7.
