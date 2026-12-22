# 0003: Error Values, Typed Exceptions, and `Result` `?` Propagation

- **Status:** Accepted (extended by the M5 production-track error-value slice)
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `errors.try_propagation`, `types.prelude`, `types.prelude_combinators`, `types.static_fn_parameters`, `errors.exceptions`, `memory.drop_raii`, `diag.E0348`, `diag.E0360`, `diag.E0361`, `diag.R0014`; deferred rows `deferred.error_values` (narrowed), `deferred.generic_constraints`
- **Affects:** syntax / types / semantics / stdlib / verification

## Summary

Fallible production code uses ordinary values: the prelude generic enums
`Option[T]` and `Result[T, E]`, their zero-allocation combinators, and the
postfix `?` operator. `operand?` requires an instantiated prelude
`Result[T, E]` and an enclosing function returning the exact same
`Result[T, E]`; `Ok(v)` yields `v`, and `Err(e)` constructs the enclosing
return `Err(e)`, runs `ensures`, drops active destructors, and returns.

The language also accepts one explicit, typed exception mechanism for
unwinding to a lexical `try`: the prelude non-generic
`enum Error { Message(str), Code(i64) }`, statement forms `throw expr;` and
`try { ... } catch (e) { ... }`, and cross-function propagation with
per-thread pending-exception state. Cleanup bodies (`defer`, destructors) must
be total and cannot throw. Traps (`R0001`–`R0013`) remain process-aborting and
uncatchable; an uncaught exception at `main` or a spawned-thread entry traps
`R0014` after cleanup, and exceptions never cross a `spawn` boundary.

Extended Option/Result combinators (`map`, `map_err`, `and_then`, `or_else`,
`unwrap_or_else`, `ok_or`/`ok_or_else`, `ok`/`err`) are zero-allocation generic
prelude functions over **static function parameters** `fn(T...) -> R` bound at
each call site to a named defined function. There are no runtime function
pointers, closures, captures, or hidden allocation, and no implicit
error conversion/`From` trait.

This RFC freezes the accepted rules in
[`spec/03-types.md`](../../spec/03-types.md) §03.18 and §03.22,
[`spec/04-expressions.md`](../../spec/04-expressions.md) §04.19 and §04.23,
[`spec/05-statements.md`](../../spec/05-statements.md) §05.17–§05.18,
[`spec/07-memory.md`](../../spec/07-memory.md) §07.9,
[`spec/08-errors.md`](../../spec/08-errors.md), and
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2, and records remaining deferred
error-value extensions.

## Motivation

Production libraries and applications need a deterministic, type-checked way
to propagate failures without hidden allocation or runtime callbacks. Runtime
failures that are bugs remain traps (`R####`), contracts remain runtime-checked
traps, and ordinary recoverable failures are values (`Option`/`Result`/`?` and
their combinators). For the smaller set of cases where local cleanup and
non-local transfer to a lexically enclosing handler is clearer than manual
matching, typed `throw Error`/`try`/`catch` provides explicit, statically
visible unwinding with deterministic drop/defer ordering. Keeping the thrown
type fixed to a non-generic prelude `Error` with Copy payloads, forbidding
throwing from cleanup, and keeping traps uncatchable avoids C-frame unwinding,
hidden destructors, and thread-boundary ambiguity.

The original RFC fixed `Result`/`Option`/`?` and left exceptions and richer
combinators deferred. This extension accepts a tightly scoped exception
surface and zero-allocation combinators while narrowing what remains deferred
(runtime function values/closures, cross-thread exception propagation and
structured backtraces, `?` on `Option`/custom errors, and constraint-based
error conversion).

## Guide-level explanation

`Result[T, E]` has variants `Ok(T)` and `Err(E)`. `?` is postfix, at the same
precedence level as field access and indexing, and unwraps `Ok` or returns
`Err` from the enclosing function:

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
        Result::Ok(v) => {
            return v;
        }
        Result::Err(_e) => {
            return 0 - 1;
        }
    }
}

i32 main() {
    print_i32(show(twice_plus(32))); print_nl(); // expect: 9
    print_i32(show(twice_plus(7))); print_nl(); // expect: -1
    return 0;
}
```

Expected output: `9` then `-1` (the `half(32)`/`half(16)` chain succeeds,
while `half(7)` produces `Err("odd")`, propagated unchanged).

Combinators in the auto-imported prelude take bare defined function names for
their `fn` parameters and allocate nothing:

```agr
i32 inc(i32 x) { return x + 1; }

i32 main() {
    Option[i32] o = Option[i32]::Some(4);
    Option[i32] mapped = option_map[i32, i32](o, inc);
    print_i32(option_unwrap_or[i32](mapped, 0)); print_nl(); // expect: 5
    Result[i32, str] r = option_ok_or[i32, str](Option[i32]::None, "missing");
    print_bool(result_is_err[i32, str](r)); print_nl(); // expect: true
    return 0;
}
```

Expected output: `5` then `true`.

Explicit typed exceptions use the fixed prelude `Error` enum:

```agr
struct Res { i32 id; } // expect: defer
drop Res { print_str("drop "); print_i32(self.id); print_nl(); } // expect: drop 4

void fail(i32 n) {
    Res _r = Res { id: n };
    defer { print_str("defer"); print_nl(); }
    throw Error::Code(7);
}

i32 main() {
    try {
        fail(4);
    } catch (e) {
        match (e) {
            Error::Message(_m) => { print_str("message"); print_nl(); }
            Error::Code(c) => { print_str("code "); print_i64(c); print_nl(); } // expect: code 7
        }
    }
    return 0;
}
```

Expected output: `defer`, `drop 4`, `code 7` (inner `defer` runs before the
enclosing local destructor, then catch binds the thrown `Error`).

Rules a user must remember:

* The enclosing function of `?` must return the identical `Result[T, E]`;
  mixed payload or error types are `E0348` at the `?` token. There is no
  implicit conversion and no `From` trait.
* `?` consumes/moves its operand like any other move; use-after-move and
  borrow rules (`E0401`/`E0402`) still apply.
* On `?` `Err`, the function's `ensures` clauses run with the constructed
  `Err` result, then live destructors run in reverse declaration order, and
  the `Err` returns. A trapping `ensures` aborts and skips destructors.
* `?` is not allowed in contract clauses (`E0333`) and is not accepted on
  `Option[T]` or custom enums.
* `fn(T...) -> R` is allowed only as a parameter type of a generic function.
  The corresponding call argument must be the bare name of a defined,
  non-generic, non-extern, non-drop, non-prototype function whose signature
  matches after type substitution (`E0361`). Each distinct target produces a
  distinct monomorphized function body; there are no functions as values,
  closures, or lambdas.
* `throw e;` requires `e: Error` (`E0360`). `try { ... } catch (e) { ... }`
  catches only explicit `throw` values from its body or called functions;
  `catch` binds a fresh `Error` local. Traps (`R0001`–`R0013`, including
  `assert`, bounds, overflow, allocation, and contract failures) are never
  caught and immediately abort without running pending cleanup.
* Unwinding runs scoped locals/parameters destructors and `defer` bodies in
  reverse order; `ensures` clauses of functions exited by `throw` are NOT run.
  `defer` and destructor bodies cannot throw or call a function that may throw
  (`E0357`/`E0360`), keeping cleanup total.
* An exception that reaches `main` or a spawned-thread entry without a catch
  traps `R0014` (`runtime error[R0014]: uncaught exception`, exit 101) after
  cleanup. Exceptions never cross `spawn`; the parent's `try` cannot catch a
  child thread's exception.
* Known limitation: expression temporaries already evaluated onto the operand
  stack when a later call throws (for example a drop-managed argument) are
  discarded without running their destructor; scoped locals, parameters,
  `defer` blocks, and drops run normally.

## Reference-level specification

### Accepted current semantics

The normative rules are [`spec/03-types.md`](../../spec/03-types.md) §03.18 and
§03.22, [`spec/04-expressions.md`](../../spec/04-expressions.md) §04.19 and
§04.23, [`spec/05-statements.md`](../../spec/05-statements.md) §05.10 and
§05.17–§05.18, [`spec/07-memory.md`](../../spec/07-memory.md) §07.9,
[`spec/08-errors.md`](../../spec/08-errors.md) §08.1–§08.2, and
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2. Grammar: `?` extends
`postfix_expr`; `function_type`, `throw_stmt`, and `try_stmt` are added in
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf) and §02.16. Diagnostics are
`E0348`, `E0360`, `E0361`, and `R0014` in
[`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2–§09.3 and
[`docs/reference/errors.md`](../reference/errors.md#E0348).

1. **Prelude types and helpers.** The auto-imported prelude declares generic
   move-only enums `Option[T]` (`None`, `Some(T)`) and `Result[T, E]`
   (`Ok(T)`, `Err(E)`), the non-generic `enum Error { Message(str),
   Code(i64) }`, predicates/unwrap helpers, and the 13 combinators
   `option_map`, `option_and_then`, `option_or_else`,
   `option_unwrap_or_else`, `option_ok_or`, `option_ok_or_else`,
   `result_map`, `result_map_err`, `result_and_then`, `result_or_else`,
   `result_unwrap_or_else`, `result_ok`, and `result_err` (§14.2, §18.2).
   `Result` origin for `?` must be the prelude `Result` with exactly two type
   arguments and variants `Ok`, `Err` in that order.
2. **`?` typing.** In expression position `operand?` requires `operand` to
   have type `Result[T, E]`; the enclosing function's declared return type
   must be `Result[T, E]` with the exact same `T` and `E`. Violations
   (non-Result operand, non-Result/void function, mismatched `T`/`E`) are
   `E0348` at the `?` token. The expression result type is `T`. `?` is excluded
   from contract expressions (`E0333`).
3. **`?` evaluation.** `operand` is evaluated once left-to-right; a move
   applies if it is a local variable (`E0401`/`E0402` and drop-flag rules
   apply). If the tag is `Ok`, the payload `T` is yielded as the expression
   value. If the tag is `Err`, the error payload `E` is taken, a new
   `Result[T, E]::Err(payload)` is constructed, the function's `ensures`
   clauses run with that result, active local/parameter destructors run in
   reverse declaration order (innermost scope outward), and the value returns.
   No hidden exception, unwinding through C frames, hidden allocation, or
   implicit conversion occurs.
4. **Static function parameters (`fn`).** A `fn(T1, ..., Tn) -> R` type is
   allowed only as the entire parameter type of a generic function template
   (`E0361` elsewhere or when invalid/void by value/nested). At each call to a
   generic template, each `fn` parameter consumes the positional call argument,
   which must be a bare identifier naming a defined, non-generic, non-extern,
   non-drop, non-prototype function with no type arguments and with parameter
   and return types exactly matching the substituted `fn` signature (`E0361`
   at the argument or generic callee). Inside the instance, the parameter name
   is callable only as `f(args)`, which typechecks and lowers as a direct call
   to the bound target's concrete instance; using it as a value or supplying
   type arguments is `E0361`. The instantiation cache key is
   `(template, resolved type arguments, resolved target function identities)`,
   so different targets create distinct monomorphized bodies and identical
   tuples share one. Each `fn` parameter is erased at runtime to a dummy
   `bool` parameter/slot (callers pass `false`; the callee never reads it); no
   indirect-call opcode, closure environment, or allocation exists.
5. **Combinator semantics.** Each prelude combinator is ordinary Aegir source
   and behaves as its `match` over the input: `option_map` applies `f` only to
   `Some(v)`; `option_and_then` returns `f(v)` on `Some` and `None` otherwise;
   `option_or_else` calls `f()` only on `None`; `option_unwrap_or_else` calls
   `f()` only on `None`; `option_ok_or` wraps `Some(v)` in `Ok` and `None` in
   `Err(err)`; `option_ok_or_else` computes `Err(f())` only on `None`;
   `result_map` maps `Ok` payloads; `result_map_err` maps `Err` payloads;
   `result_and_then` chains `Ok` results; `result_or_else` calls `f(err)` only
   on `Err`; `result_unwrap_or_else` returns `Ok` or calls `f(err)` on `Err`;
   `result_ok` and `result_err` convert to `Option` discarding the other
   payload and never call callbacks. Input values are consumed (moved) under
   ordinary move rules and non-taken callbacks never execute.
6. **Exception typing.** `Error` is the fixed prelude non-generic two-variant
   enum with Copy payloads (`Message(str)`, `Code(i64)`); replacing it with a
   different shape or missing it is `E0360` at the throw/try keyword.
   `throw e;` requires `e: Error` (`E0360` at the expression otherwise),
   consumes/moves `e`, has type `void`, and always transfers control (so it
   counts as a guaranteed-return terminator). `try { B } catch (e) { C }`
   requires block bodies; `e` is a fresh mutable `Error` local scoped to `C`
   (`E0302` on duplicate in that immediate scope), moved/borrow-checked like
   any non-Copy local, and the catch block's move state is conservatively
   merged with the normal try exit. `throw` directly in a `defer` body and
   `try`/`throw` in a destructor are rejected (`E0357`/`E0360`).
7. **Exceptions and evaluation/cleanup.** `throw e;` evaluates `e` once
   left-to-right and stores the `Error` payload (tag plus `str`/`i64` payload)
   in thread-local pending-exception state (`RtException`,
   `rt_exception_pending`). A function is statically `may_throw` if its body
   contains `throw` anywhere (even inside a handled `try`) or calls a
   `may_throw` function (fixed-point over the call graph). Lowering emits a
   pending-exception check (`BC_EXC_CHECK`) immediately after every call to a
   `may_throw` function; on a pending exception the caller branches to an
   inline cleanup handler that runs active drops and `defer`s in reverse
   scope order to the innermost enclosing `try` (or the function exit),
   skipping `ensures` on functions exited by exception, then either transfers
   the `Error` into the catch binding (`BC_EXC_TAKE`, clearing pending state)
   and executes `C`, or returns with a well-typed zero placeholder (`BC_ZERO`)
   and the pending exception still set for the caller. A `try` does not catch
   values when `B` completes normally or transfers by `return`/`break`/
   `continue`; a throw inside `C` targets the next enclosing `try` or the
   function boundary. `defer` and destructor bodies cannot call `may_throw`
   functions (`E0360` at the callee), keeping cleanup total.
8. **Exceptions at boundaries and traps.** Each thread has independent
   pending-exception state; exceptions never cross `spawn`/thread boundaries
   and a parent `try` never catches a child's exception. If a pending
   exception reaches the outer `main` C wrapper or a spawned-thread trampoline
   after generated-function cleanup, the runtime traps
   `R0014 uncaught exception` (exit 101, after stdout flush, with no frame
   lines because unwinding is complete). Traps `R0000`–`R0013` (assert,
   arithmetic/division/shift, bounds, allocation, contracts, call depth,
   thread creation, VM extern) remain process-aborting, uncatchable, and
   abort without running remaining cleanup.
9. **Lowering and parity.** `?` and `drop` lower entirely to existing verified
   opcodes; static `fn` parameters erase to dummy `bool` slots and direct
   `BC_CALL`s; exceptions append `BC_THROW`, `BC_EXC_CHECK`, `BC_EXC_TAKE`,
   and `BC_ZERO` to bytecode v9 (additive, no version bump). The verifier
   validates operands, handler targets, stack consistency, and exception-only
   CFG edges. Optimizer proof analysis and rewrite passes conservatively skip
   functions containing exception opcodes. VM, native, and Python reference
   execution agree on values, drop/defer ordering, traps, and exit codes.
10. **Diagnostics and JSON.** `E0348` (`invalid error propagation`), `E0360`
    (`invalid exception operation`), `E0361` (`invalid function type
    parameter`), and `R0014` (`uncaught exception`) are registered in
    `spec/diagnostics.md` with fix examples at
    [`docs/reference/errors.md`](../reference/errors.md); human/JSON diagnostic
    rendering and exit codes follow [`spec/08-errors.md`](../../spec/08-errors.md)
    §08.3–§08.4. Lint warning `W0103` flags ignored `Option`/`Result`
    expression statements (`spec/tooling.md` §17.2).

### Deferred items and open policy decisions

The following remain **not accepted** and require a future RFC and maintainer
sign-off:

* Runtime function values, function pointers, closures/lambdas/captures, and
  C function-pointer callbacks are accepted by the extended FFI RFC
  [0004](0004-ffi-contract.md); runtime Aegir closures/lambdas remain deferred
  (`deferred.error_values`); static `fn` parameters are not first-class values.
* Exception propagation across `spawn`/thread boundaries, structured
  exception backtraces/context, and user-defined/generic exception types are
  not accepted; `Error` is the fixed non-generic prelude enum.
* `?` on `Option[T]`, custom enum types, or into a different `Result` error
  type is not accepted; only the prelude `Result[T, E]` in a matching
  `Result`-returning function is.
* Trait/constraint-based error conversion (a `From`/`Into` analogue) and
  generic bounds depend on the deferred constraints surface in RFC
  [0005](0005-generics-traits.md); no implicit conversion is accepted.
* Expression temporaries already present on the operand stack when a later
  call throws are not destructed on unwinding (documented limitation in
  §04.23/§03.22); fully scoped temporary-cleanup state across exceptional
  calls remains future work.
* `Result`-specific formatting macros and refinement/range error types are
  not accepted (`spec/00-overview.md` §00.6).

## Proof obligations and tests

Error-value rules are enforced by type checking, effect scanning, and
verifier checks, and are exercised by cross-engine/differential tests;
`lang verify` obligations on functions that contain `?` are extracted normally,
with early-return paths included in the soundness mutation fragment; exception
functions are conservatively excluded from optimizer proof elision.

* Conformance: `tests/conformance/errors/try_operator.agr` (Ok/Err, chained
  `?`, variable operands); `tests/conformance/errors/throw_try.agr`
  (typed throw/catch, propagation, nesting, loops, drop/defer ordering, `?`
  interaction); `tests/conformance/errors/trap_uncaught_exception.agr` and
  `trap_uncaught_exception_thread.agr` (`R0014`, cleanup before trap, thread
  boundary), `throw_skips_ensures.agr`, `throw_try_thread.agr`,
  `throw_return_in_try.agr`, and `trap_not_catchable.agr`;
  `tests/conformance/m5/combinators.agr` (all 13 combinators,
  short-circuit callbacks, move semantics); `tests/conformance/memory/drop_raii.agr`
  (`fail_after` shows `?` drops a live `Res` before returning `Err`);
  `tests/conformance/memory/ensures_*_drop*.agr` (ensures ordering);
  `tests/conformance/m4/generics_option_result.agr` (prelude helpers).
* Diagnostics: `tests/conformance/diagnostics/e0348_try_non_result.agr`,
  `e0348_try_return_mismatch.agr`, `e0348_try_void.agr`,
  `e0333_contract_call.agr` (contract exclusion),
  `e0360_throw_non_error.agr`, `e0360_try_in_drop.agr`,
  `e0360_throw_call_cleanup.agr`, `e0361_fn_non_generic.agr`,
  `e0361_fn_not_function.agr`, `e0361_fn_signature.agr`,
  `e0361_fn_param_value.agr`, `e0401_combinator_move.agr`,
  `tests/conformance/migration/e0347_fn_keyword.agr`, and
  `tests/conformance/lint/w0103_ignored_result.agr`.
* Verification soundness: `tests/verify/run_verify_tests.py` includes a
  `?` early-return path fragment in its mutation corpus; `make verify`
  exercises obligation extraction and solver behavior.
* Parity/properties/mutation/sanitizers: `tests/run-tests.sh --ref --native`
  runs all conformance programs on VM, reference interpreter, and native;
  `make property`, `make mutation`, `make CONFIG=asan test`, and `make fuzz`
  cover generated/negative/bytecode/diagnostic cases. Formatter/LSP/tooling/
  tree-sitter/docs coverage is exercised by `tests/tools/run_tool_tests.sh`,
  `tests/lsp/run_lsp_tests.py`, `grammar/tree-sitter` corpus tests, and
  `lang doc --check`/`lang test --docs`. The coverage matrix is
  in [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety
  baseline".
* Cost: `?` adds a tag test and early-return branch; combinators add no
  allocation and monomorphize per static target; exception checks add one
  pending-state test after calls to `may_throw` functions without runtime
  allocation except the existing Error payload. Benchmark impact is bounded
  and measured by `make bench-strict`.

## Alternatives considered

* **Full unchecked exceptions/unwinding through C frames** — rejected: would
  require destructor metadata across FFI and opaque call boundaries, hidden
  control flow, and unpredictable cleanup. The accepted slice keeps explicit
  scoped `throw Error`/`try`/`catch`, total cleanup, thread-local state, and
  uncatchable traps.
* **Runtime function pointers/closures for combinators** — rejected: would
  require indirect-call opcodes, ABI changes, closure environments, and hidden
  allocation. Static `fn` parameters bound to named functions give the same
  call-site ergonomics with zero runtime representation and direct calls.
* **Implicit error conversion (`From`-style trait)** — rejected now: would
  require trait constraints and can hide allocations/conversions; exact
  `T`/`E` matching keeps `?` local and predictable. A future trait-based
  conversion would need a new RFC.
* **`?` on `Option[T]`** — not accepted: returning an `Option` into a
  `Result` function (or vice versa) requires a conversion policy; match and
  prelude combinators cover the current use cases.
* **Catching traps as errors** — rejected: traps represent defined-runtime
  faults that abort with 101 and deterministic frame reports; contract/runtime
  failures are not recoverable values and cannot be caught.
* **`Result` as a builtin/special-compiler type** — rejected: `Option`/
  `Result`/`Error` are ordinary prelude enums compiled by the same frontend;
  only `?` recognizes the prelude `Result` origin and only `throw`/`catch`
  require the prelude `Error` enum.

## Compatibility and migration

`?` was added as punctuation and postfix syntax, `E0348` as an appended
diagnostic code, and the error-value slice appends `E0360`/`E0361` and trap
`R0014`; `E0333`/`W0103` retain their codes. The slice reserves `fn`, `throw`,
`try`, and `catch` as keywords (identifiers using them report `E0347`), adds
additive optional prelude declarations (`Error` and combinators), and leaves
existing `Option`/`Result`/helper APIs and bytecode version 8 unchanged. No
existing valid program needs changes unless it used one of the four new
keywords as an identifier. The additions are documented in
`docs/guide/migration/0.6.0-m6.md`; the pre-1.0 lane continues to follow
[`spec/version.md`](../../spec/version.md) §V.3 and
[`spec/compatibility.md`](../../spec/compatibility.md) §20.7. Any future error
combinator, conversion mechanism, or cross-thread exception extension requires
a new RFC and spec/diagnostic updates rather than repurposing `E0348`/`E0360`/
`E0361`/`R0014`.
