# 0003: Error Values and `Result` `?` Propagation

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `errors.try_propagation`, `types.prelude`, `memory.drop_raii`, `diag.E0348`; deferred rows `deferred.error_values`, `deferred.generic_constraints`
- **Affects:** syntax / types / semantics / stdlib / verification

## Summary

Fallible production code uses ordinary values: the prelude generic enums
`Option[T]` and `Result[T, E]` plus the postfix `?` operator. `operand?`
requires an instantiated prelude `Result[T, E]` and an enclosing function
returning the exact same `Result[T, E]`; `Ok(v)` yields `v`, and `Err(e)`
constructs the enclosing return `Err(e)`, runs `ensures`, drops active
destructors, and returns. There are no exceptions, no implicit error
conversion/`From` trait, and no hidden allocation. This RFC freezes the
accepted rules in [`spec/03-types.md`](../../spec/03-types.md) §03.18,
[`spec/04-expressions.md`](../../spec/04-expressions.md) §04.19,
[`spec/07-memory.md`](../../spec/07-memory.md) §07.9,
[`spec/08-errors.md`](../../spec/08-errors.md), and
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2, and records deferred error
surface.

## Motivation

Production libraries and applications need a deterministic, type-checked way
to propagate failures without exceptions, unwinding, or hidden allocation.
Runtime failures that are bugs remain traps (`R####`), contracts remain
runtime-checked traps, and recoverable failures are values. The accepted
`Result[T, E]`/`?` surface already provides early return, destructor, and
`ensures` ordering across the VM, Python reference interpreter, and native
backend, and is used by the test corpus and `lang verify` soundness fragment.
This RFC fixes the exact rules so future error combinators or constraint-based
conversions cannot create a second overlapping error mechanism.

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

Rules a user must remember:

* The enclosing function must return the identical `Result[T, E]`; mixed
  payload or error types are `E0348` at the `?` token. There is no implicit
  conversion and no `From` trait.
* `?` consumes/moves its operand like any other move; use-after-move and
  borrow rules (`E0401`/`E0402`) still apply.
* On `Err`, the function's `ensures` clauses run with the constructed `Err`
  result, then live destructors run in reverse declaration order, and the
  `Err` returns. A trapping `ensures` aborts and skips destructors.
* `?` is not allowed in contract clauses (`E0333`) and is not accepted on
  `Option[T]` or custom enums.
* Recoverable failures use `Result`/`Option`; runtime fault conditions
  (division by zero, bounds, allocation failure, assertion, contract failure)
  still trap with registered `R####` codes and exit 101. Exceptions are not
  part of the language.

## Reference-level specification

### Accepted current semantics

The normative rules are [`spec/03-types.md`](../../spec/03-types.md) §03.18,
[`spec/04-expressions.md`](../../spec/04-expressions.md) §04.19,
[`spec/07-memory.md`](../../spec/07-memory.md) §07.9,
[`spec/08-errors.md`](../../spec/08-errors.md) §08.1–§08.2, and
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2. Grammar: `?` extends
`postfix_expr` in [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf);
diagnostic `E0348` in [`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2
and [`docs/reference/errors.md`](../reference/errors.md#E0348).

1. **Prelude types.** The auto-imported prelude declares generic move-only
   enums `Option[T]` (`None`, `Some(T)`) and `Result[T, E]` (`Ok(T)`, `Err(E)`)
   plus `option_is_some`, `option_is_none`, `option_unwrap_or`,
   `result_is_ok`, `result_is_err`, and `result_unwrap_or` (`T`/`E` generic;
   helpers consume by move, §14.2, §18.2). `Result` origin must be the prelude
   `Result` with exactly two type arguments and variants `Ok`, `Err` in that
   order for `?`.
2. **Typing.** In expression position `operand?` requires `operand` to have
   type `Result[T, E]`; the enclosing function's declared return type must be
   `Result[T, E]` with the exact same `T` and `E`. Violations (non-Result
   operand, non-Result/void function, mismatched `T`/`E`) are `E0348` at the
   `?` token. The expression result type is `T`. `?` is excluded from contract
   expressions (`E0333`).
3. **Evaluation.** `operand` is evaluated once left-to-right. A move applies
   if the operand is a local variable (`E0401`/`E0402` and drop-flag rules
   apply). If the tag is `Ok`, the payload `T` is yielded as the expression
   value. If the tag is `Err`, the error payload `E` is taken, a new
   `Result[T, E]::Err(payload)` for the enclosing return type is constructed,
   the enclosing function's `ensures` clauses run with that result, all active
   local/parameter destructors run in reverse declaration order (innermost
   scope outward), and the constructed value returns from the enclosing
   function. No exceptions, unwinding through C frames, hidden allocation, or
   implicit conversion occurs.
4. **Lowering and parity.** `?` lowers entirely to existing verified opcodes
   (`BC_ENUM_TAG`, `BC_ENUM_PAYLOAD`, `BC_ENUM_NEW`, conditional jumps,
   `BC_RETURN_VALUE`, and guarded drop calls); no new bytecode opcode or
   version bump is introduced. VM, native, and Python reference execution
   agree on values, drop/ensures side effects, traps, and exit codes.
5. **Runtime faults versus error values.** Traps `R0001`–`R0013` and
   `R0006`–`R0009` remain process-aborting faults with exact `runtime
   error[R####]` messages, stdout flush, frames when tracked, and exit 101;
   `assert` traps `R0012`. They are never catchable exceptions. Lint warning
   `W0103` flags ignored `Option`/`Result` expression statements
   (`spec/tooling.md` §17.2); it does not change semantics.
6. **Diagnostics and JSON.** `E0348` is registered with base message
   `invalid error propagation` at the `?` token and has fix examples at
   [`docs/reference/errors.md`](../reference/errors.md#E0348); the human/JSON
   diagnostic rendering and exit codes are those of
   [`spec/08-errors.md`](../../spec/08-errors.md) §08.3–§08.4.

### Deferred items and open policy decisions

The following are **not accepted** today and require a future RFC and
maintainer sign-off:

* Exceptions, unwinding, catchable panics, and exception-like error handling
  are excluded (the production plan keeps exceptions out of the language);
  `deferred.error_values` records exceptions and extended Option/Result
  combinators as deferred.
* Richer combinators such as `map`/`and_then`/`or_else`, error context/wrapping
  helpers, and `unwrap`-style trapping helpers are not part of the prelude or
  stdlib.
* Trait/constraint-based error conversion (a `From`/`Into` analogue) and
  generic bounds would depend on the deferred constraints surface in RFC
  [0005](0005-generics-traits.md); no implicit conversion is accepted.
* `?` on `Option[T]`, custom enum types, or closures is not accepted; only the
  prelude `Result[T, E]` in a matching `Result`-returning function is.
* Structured error backtraces/context, `Result`-specific formatting macros,
  and refinement/range error types are not accepted (`spec/00-overview.md`
  §00.6).

## Proof obligations and tests

Error-value rules are enforced by type checking and checked by
cross-engine/differential tests; `lang verify` obligations on functions that
contain `?` are extracted normally, with early-return paths included in the
soundness mutation fragment.

* Conformance: `tests/conformance/errors/try_operator.agr` (Ok/Err, chained
  `?`, variable operands); `tests/conformance/memory/drop_raii.agr`
  (`fail_after` shows `?` drops a live `Res` before returning `Err`);
  `tests/conformance/memory/ensures_*_drop*.agr` (ensures ordering);
  `tests/conformance/m4/generics_option_result.agr` (prelude helpers).
* Diagnostics: `tests/conformance/diagnostics/e0348_try_non_result.agr`,
  `e0348_try_return_mismatch.agr`, `e0348_try_void.agr`,
  `e0333_contract_call.agr` (contract exclusion), and
  `tests/conformance/lint/w0103_ignored_result.agr`.
* Verification soundness: `tests/verify/run_verify_tests.py` includes a
  `?` early-return path fragment in its mutation corpus; `make verify`
  exercises obligation extraction and solver behavior.
* Parity/properties/mutation/sanitizers: `tests/run-tests.sh --ref --native`
  runs all conformance programs on VM, reference interpreter, and native;
  `make property`, `make mutation`, `make CONFIG=asan test`, and `make fuzz`
  cover generated/negative/bytecode/diagnostic cases. The coverage matrix is
  in [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety
  baseline".
* Cost: `?` adds a tag test and early-return branch, no allocation; benchmark
  impact is bounded and measured by `make bench-strict`.

## Alternatives considered

* **Exceptions / unwinding** — rejected: hidden control flow, non-local
  destructor behavior, and C/runtime interaction; Aegir keeps failures as
  values or traps.
* **Implicit error conversion (`From`-style trait)** — rejected now: would
  require trait constraints and can hide allocations/conversions; exact
  `T`/`E` matching keeps `?` local and predictable. A future trait-based
  conversion would need a new RFC.
* **`?` on `Option[T]`** — not accepted: returning an `Option` into a
  `Result` function (or vice versa) requires a conversion policy; match and
  prelude helpers cover the current use cases.
* **Catching traps as errors** — rejected: traps represent defined-runtime
  faults that abort with 101 and deterministic frame reports; contract/runtime
  failures are not recoverable values.
* **`Result` as a builtin/special-compiler type** — rejected: `Option`/
  `Result` are ordinary prelude generic enums compiled by the same frontend;
  only `?` recognizes the prelude `Result` origin.

## Compatibility and migration

`?` was added as punctuation and postfix syntax, `E0348` as an appended
diagnostic code; no existing valid program used `?` (it was previously an
invalid character), and existing `Option`/`Result`/helper APIs are unchanged.
`E0333`/`W0103` retain their codes. The additions are non-breaking for the
M5 compatibility corpus and are documented in
`docs/guide/migration/0.6.0-m6.md`; the pre-1.0 lane continues to follow
[`spec/version.md`](../../spec/version.md) §V.3 and
[`spec/compatibility.md`](../../spec/compatibility.md) §20.7. Any future error
combinator or conversion mechanism requires a new RFC and spec/diagnostic
updates rather than repurposing `E0348`.
