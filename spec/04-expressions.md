# Aegir M0 — Expressions and Evaluation

This section defines expression evaluation, operator semantics, traps, and the
exact observable output of the builtins. Typing rules are in §03; syntax and
precedence are in §02.4.

## §04.1 Evaluation order and determinism

Evaluation is deterministic and **eager left-to-right**, except for the
short-circuit operators `&&` and `||`:

* **Literals and identifier reads** have no effects other than the value
  produced. Reading a local always yields its current value; every local is
  initialized before it enters scope (§03.6) and parameters are initialized by
  the call.
* **Parentheses** evaluate the inner expression unchanged.
* **Unary `-` / `!`:** evaluate the operand, then apply the operator.
* **Binary operators** (other than `&&`, `||`): evaluate the left operand to a
  value, then the right operand, then apply the operator. If evaluating the
  left operand traps, the right operand is not evaluated.
* **`&&` / `||`:** evaluate the left operand (must be `bool`); then, only if
  required, evaluate the right operand (§04.8). A trap or print in a skipped
  right operand does not occur.
* **Function calls:** evaluate the argument expressions left-to-right to
  values, then perform the call. For user functions, the evaluated argument
  values are bound to the parameters left-to-right, then the body executes.
  For builtins, the argument values are computed left-to-right and then the
  builtin performs its single output action.
* **Assignment statement** (`x = e;`, §05.3): evaluate `e` to a value, then
  store it in `x`.
* **Conditions:** evaluate the condition expression; then choose the branch
  (`if`) or exit/repeat (`while`).

The only observable effects in M0 are output from the print builtins and
runtime traps. Because output order and trap timing are observable, all
evaluation order rules above are normative.

## §04.2 Literals and identifiers

* **Integer literals** produce the integer value of their decimal digits with
  the contextually determined type (§03.3). Range violations are compile-time
  errors (`E0317` or, above `2^64−1`, `E0106`); they never trap at runtime.
  The bit pattern within the type is the two's-complement encoding of the
  value.
* **Bool literals** produce `true` or `false` of type `bool`.
* **String literals** produce a `str` value whose bytes are the decoded
  literal (§01.7). No terminating NUL is added; embedded `\0` bytes are part
  of the value.
* **Identifier expressions** produce the current value of the resolved local
  variable or parameter. Top-level function names and builtin names are not
  values (`E0316`).

## §04.3 Calls

A call expression has the syntax `identifier ( [ expression { "," expression } ] )`.
The callee is resolved statically in the function namespace (§03.6): a user
function declared anywhere in the file, or one of the seven builtins. There
are no indirect calls, function values, closures, or recursive syntax
restrictions beyond the runtime call-depth limit.

* Arguments are checked against the callee's parameter types with no implicit
  conversion (§03.3). Argument count and types are fixed at compile time.
* Calling a user function creates a new activation frame. Arguments are
  passed by value. The maximum number of simultaneously active user-function
  activations (including `main` as the first activation) is **1024**. A call
  that would create activation 1025 MUST trap with `R0003` before entering the
  callee and before executing any of its body. The failed call's arguments have
  already been evaluated (left-to-right) per §04.1. Builtin calls do not create
  user activations and do not count toward the limit.
* Recursion and mutual recursion are allowed.
* A call to a `void` function produces no value; it may only be used as the
  complete expression of an expression statement (§03.4). A call to a
  non-`void` function produces a value of its declared return type and may be
  used anywhere that type is accepted, including as an expression statement
  (value discarded).
* Returning from a function is described in §05.9. `main`'s return value
  determines the process exit code (§06.5).

## §04.4 Builtin output

The seven builtins write bytes to **standard output** in the following exact
format. They never write to standard error, never add a trailing newline
except `print_nl`, and return `void`.

| Builtin | Output |
|---|---|
| `print_i32(v)` | `v` in base 10, optional leading `-` for negative values, no `+`, no leading zeros (zero is `0`). Examples: `0`, `-1`, `2147483647`, `-2147483648`. |
| `print_i64(v)` | same as `print_i32` for all `i64` values, including `-9223372036854775808` and `9223372036854775807`. |
| `print_u32(v)` | `v` in base 10 with no sign and no leading zeros; `0` prints `0`; maximum `4294967295`. |
| `print_u64(v)` | `v` in base 10 with no sign and no leading zeros; maximum `18446744073709551615`. |
| `print_str(s)` | the exact bytes of `s` (length-delimited; may include `0x00` and UTF-8 bytes); no quotes, no escaping, no added newline. An empty string writes nothing. |
| `print_bool(b)` | exactly `true` (4 bytes) or `false` (5 bytes). |
| `print_nl()` | exactly one LF byte (`0x0A`). |

Output ordering across multiple print calls is the program's evaluation order
(§04.1). The output byte stream of a program is the concatenation of those
writes. Buffering is an implementation detail but MUST NOT change the bytes,
their order, or their presence: stdout MUST be flushed before the process exits
normally or after a trap (§08).

## §04.5 Unary operators

* **Unary `-`** applies only to `i32` or `i64` (or an untyped integer literal,
  folded per §03.3):
  * For an untyped integer literal expression, `-` folds into a negative
    literal value; no runtime negation occurs and no overflow is possible at
    that step (range checking happens against the context type).
  * For a runtime `i32`/`i64` value `v`, the mathematical result is `-v`. If
    `v` equals the minimum value of its type (`-2^31` for `i32`, `-2^63` for
    `i64`), the mathematical result is not representable and the operation
    traps with `R0002`. Otherwise the result is the exact negation.
  * Unary `-` on `u32`/`u64`/`bool`/`str`/`void` is a compile-time error
    (`E0314`); unsigned negation does not wrap in M0.
* **Unary `!`** applies only to `bool`: `!true` is `false`, `!false` is `true`.
  It never traps. Any non-bool operand is `E0314`.

## §04.6 Arithmetic operators

`+`, `-`, `*`, `/`, `%` require both operands to have the same integer type
after literal resolution (§03.3); `i32`/`i64`/`u32`/`u64` operands of mixed
types are `E0314`, as are any `bool`, `str`, or `void` operands. Evaluation
order is left operand then right operand (§04.1); traps occur at the operation
when both operand values have been computed.

### Signed integers (`i32`, `i64`)

Let `min` and `max` be the type's minimum and maximum values (§03.1).

* **`a + b`, `a - b`, `a * b`:** compute the exact mathematical integer
  result. If it is outside `[min, max]`, the operation traps with `R0002`
  (integer overflow). Otherwise the result is that value. There is no wrapping
  of signed overflow.
* **`a / b`:** if `b == 0`, trap with `R0001` (`division by zero`). If
  `a == min` and `b == -1`, the exact quotient `-min` is not representable and
  the operation traps with `R0002`. Otherwise the result is the integer
  quotient truncated toward zero (e.g. `7 / 2 == 3`, `-7 / 2 == -3`,
  `7 / -2 == -3`, `-7 / -2 == 3`).
* **`a % b`:** if `b == 0`, trap with `R0001` (`modulo by zero`). If `a == min`
  and `b == -1`, trap with `R0002` (consistent with division; the remainder
  would be 0 but this pair is treated as an overflow trap). Otherwise the
  result is the remainder such that
  `a == (a / b) * b + (a % b)` with the quotient truncated toward zero; the
  result has the sign of the dividend `a` (or is zero). Examples:
  `7 % 2 == 1`, `-7 % 2 == -1`, `7 % -2 == 1`, `-7 % -2 == -1`.
* **Unary `-`** traps with `R0002` when the operand is `min` (§04.5).

### Unsigned integers (`u32`, `u64`)

Let `M = 2^32` for `u32` and `M = 2^64` for `u64`. Results are ordinary
unsigned integers in `[0, M-1]`.

* **`a + b`, `a - b`, `a * b`:** the result is the mathematical result modulo
  `M` (wrapping arithmetic, **defined**, never traps). For `u32` the result is
  computed modulo 2^32; for `u64` modulo 2^64. For example, with `u32 a = 0;`,
  `a - 1` is `4294967295` and does not trap.
* **`a / b`, `a % b`:** unsigned integer division truncated toward zero and
  the unsigned remainder (`a == (a / b) * b + (a % b)`). If `b == 0`, the
  operation traps with `R0001` (`division by zero` for `/`, `modulo by zero`
  for `%`). No other overflow is possible; `u32`/`u64` division never traps
  `R0002`.

## §04.7 Comparisons and equality

* **Relational `< <= > >=`** require two operands of the same integer type
  after literal resolution (§03.3). Signed types compare mathematically
  (e.g. `-1 < 0` is true); unsigned types compare mathematically
  (e.g. `u32 4294967295 > 0` is true). They produce `bool`, never trap, and
  have no side effects other than operand evaluation. Mixed types, `bool`
  operands, and `str` operands are `E0314`. Both operands are always evaluated
  (left then right) before the comparison result is produced.
* **Equality `== !=`** produce `bool` and never trap. Valid operand pairs:
  * integers of the same type after literal resolution (including a literal
    unified to the other operand's type), compared mathematically — signed and
    unsigned values of the same type compare by value;
  * `bool` with `bool` (`true == false` is `false`, `true != false` is `true`).
  * All other pairs are compile-time errors `E0314`: mixing `bool` and
    integers, comparing any integer types of different types, comparing `str`
    values (string equality is deferred), or comparing `void`.
  Both operands are always evaluated (left then right).

## §04.8 Logical operators (short-circuit)

`&&` and `||` require `bool` operands (`E0314` on a non-bool operand) and
produce `bool`. Evaluation is short-circuiting:

* **`a && b`:** evaluate `a`. If it is `false`, the result is `false` and `b`
  is **not** evaluated. If `a` is `true`, evaluate `b` and the result is `b`
  (which is `bool`).
* **`a || b`:** evaluate `a`. If it is `true`, the result is `true` and `b`
  is **not** evaluated. If `a` is `false`, evaluate `b` and the result is `b`.

Because the skipped operand is not evaluated, none of its prints occur and
none of its traps occur. Example: with `i32 z = 0;`, `false && (1 / z == 0)`
evaluates to `false` without trapping, and `true || (1 / z == 0)` evaluates to
`true` without trapping; `true && (1 / z == 0)` traps with `R0001`.

## §04.9 Parentheses and precedence in evaluation

Parentheses group subexpressions and change evaluation order exactly as
standard precedence dictates. The precedence table is in §02.4; all binary
operators are left-associative, so `a - b - c` evaluates as `(a - b) - c`,
`a / b / c` as `(a / b) / c`, and `a < b == c < d` as `((a < b) == (c < d))`
(where boolean equality is allowed). Unary operators bind tighter than any
binary operator, and function calls/parentheses bind tightest.

Examples:

* `1 + 2 * 3` is `7`.
* `(1 + 2) * 3` is `9`.
* `!true || true` is `true` (`!` binds tighter than `||`).
* `-7 / 2` is `-3` (`-` binds to the literal `7`, not the division result).
* `1 - 2 - 3` is `-4`.

## §04.10 Assignment and expression statements

Assignment is a statement form (`ident = expression;`, §05.3), **not** an
expression: it produces no value, cannot be chained (`x = y = 1;` is a syntax
error), and cannot appear inside another expression or as a call argument.
Compound assignment (`+=`, etc.) does not exist in M0.

An expression statement evaluates its expression and discards the result. A
`void` call is allowed as an expression statement; a non-`void` call, literal
expression, or operator expression is also allowed and its value is discarded.
For an untyped integer expression with no expected type, `i32` is used and
range-checked (§03.4), so `1 + 2;` is valid, `4294967295;` reports `E0317`,
and `print_nl();` is valid.

## §04.11 Runtime traps summary

All traps abort execution immediately, write exactly one line to standard
error (§08.2), flush standard output first, and exit with code **101**. Traps
can only come from defined checks in well-typed programs:

| Trap | Condition | Applies to |
|---|---|---|
| `R0000` | VM internal error (malformed bytecode or internal invariant violation) | any program |
| `R0001` | division by zero (`/`), modulo by zero (`%`) | all integer types |
| `R0002` | signed overflow in `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1` | `i32`, `i64` only |
| `R0003` | call would exceed 1024 active user-function activations | user calls |

Compile-time errors never produce a trap, and runtime traps never produce a
compile-time diagnostic. `lang check` never executes code and therefore never
traps.
