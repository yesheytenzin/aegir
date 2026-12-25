# Aegir M2 — Expressions and Evaluation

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
* **Unary `-` / `!` / `~`:** evaluate the operand, then apply the operator.
* **Binary operators** (other than `&&`, `||`): evaluate the left operand to a
  value, then the right operand, then apply the operator. If evaluating the
  left operand traps, the right operand is not evaluated.
* **`&&` / `||`:** evaluate the left operand (must be `bool`); then, only if
  required, evaluate the right operand (§04.8). A trap or print in a skipped
  right operand does not occur.
* **Function calls:** evaluate the argument expressions left-to-right to
  values, then perform the call. For a direct call to a user function, the
  evaluated argument values are bound to the parameters left-to-right, then
  the body executes. For an indirect call through a local/parameter/global
  function value, the function value is read after argument evaluation (a
  read of a Copy function value, which never moves it) and the call invokes
  its target with the explicit arguments followed by the closure captures.
  For builtins, the argument values are computed left-to-right and then the
  builtin performs its single output action.
* **Lambda expressions:** evaluating `fn(params) -> ret { block }` copies the
  current values of its captured Copy variables (in first-occurrence order)
  into an immutable closure environment and yields a function value. Creating
  a capture-free lambda or a named function value has no allocation; a
  closure with captures allocates one environment record. The body does not
  execute until the function value is called.
* **Assignment statement** (`x = e;`, §05.3): evaluate `e` to a value, then
  store it in `x`.
* **Conditions:** evaluate the condition expression; then choose the branch
  (`if`) or exit/repeat (`while`).
* **Struct literals:** evaluate each field initializer expression in **source
  order** (the order written, regardless of declaration order), then construct
  the struct value. The field expression results are stored into their
  declared fields after all are evaluated; side effects (prints/traps) occur in
  source order.
* **Enum constructors:** evaluate payload expressions left-to-right in source
  order, then construct the enum value with its tag.
* **Field access `base.field`:** evaluate `base` to a value/place, then read
  the field. Reading a field does not move a struct variable and has no side
  effect beyond evaluating `base`; auto-deref through a reference reads the
  referenced struct.
* **Casts `e as T`:** evaluate `e`, then convert the value exactly per §04.12.
  Casts are total and never trap.
* **Borrows `&x` / `&mut x`:** create a reference view of the local variable
  without evaluating/copying its value; no output or trap occurs at borrow
  creation (conflicts are compile-time `E0402`/`E0405`). The borrow's static
  lifetime is described in §07.2.
* **Dereference `*r`:** evaluate the reference expression `r`, then read the
  pointed-to Copy value; no user-visible side effect beyond evaluating `r`.
  Dereferencing a non-Copy value in value position is a compile-time `E0407`.
* **Spawn expression:** evaluate argument expressions left-to-right exactly
  like a call, then start the target function on a new OS thread with the
  argument values moved into its parameters and produce a `Thread` handle.
  A failed thread creation traps `R0004`; a non-Send argument is a compile-time
  `E0332` (§10.1).
* **Match statement / match expression:** evaluate the scrutinee expression
  once (for a direct local variable scrutinee this is a shared-borrowed read,
  not a move; other expressions use normal evaluation/move rules). Test arms
  in source order: an enum pattern matches when the runtime tag equals its
  variant, a bool pattern when the scrutinee equals its literal, an integer
  pattern when the scrutinee equals its typed literal, and `_` always
  matches. On a pattern match, bind any enum payload payload values
  left-to-right to the arm's binding locals, then evaluate the optional guard
  if present; a false guard continues with the next arm. The first arm whose
  pattern and guard both succeed executes its statement body (match statement)
  or evaluates its value expression to produce the match value (match
  expression). No other arm body/value is evaluated. Match is exhaustive over
  unguarded arms, so exactly one arm succeeds for every runtime value.

The only observable effects in M1 are output from the print builtins and
runtime traps. Because output order and trap timing are observable, all
evaluation order rules above are normative.

## §04.2 Literals and identifiers

Module constant references (§06.13) evaluate to their compile-time literal
values and are indistinguishable from literals at runtime (except that a
`str` constant reference pushes the constant's decoded bytes as a string
value and is Copy).

* **Integer literals** produce the integer value of their decimal digits with
  the contextually determined type (§03.3). Range violations are compile-time
  errors (`E0317` or, above `2^64−1`, `E0106`); they never trap at runtime.
  The bit pattern within the type is the two's-complement encoding of the
  value.
* **Floating-point literals** (§01.11) produce an IEEE-754 `f32` or `f64`
  value determined by context and rounded from the decimal value with
  round-to-nearest-even (§03.3). A literal whose rounded magnitude is infinite
  or a nonzero decimal that rounds to zero is a compile-time `E0353` at the
  literal token; subnormal results and negative zero are valid. Values are
  never computed with host excess precision and never depend on the literal's
  original spelling beyond its exact decimal magnitude.
* **Bool literals** produce `true` or `false` of type `bool`.
* **String literals** produce a `str` value whose bytes are the decoded
  literal (§01.7). No terminating NUL is added; embedded `\0` bytes are part
  of the value.
* **Identifier expressions** produce the current value of the resolved local
  variable or parameter. The bare name of a concrete defined top-level
  function (non-generic, non-extern, non-export, non-drop, non-prototype)
  produces a Copy function value of its signature (`E0410` for function
  namespace entries that cannot be values; builtin names are still `E0316`).
  A non-Copy struct/enum variable used in a consuming value context is
  **moved** (the expression yields its value and the binding becomes moved,
  §07.1); a Copy variable is copied. Reading a moved variable is `E0401`;
  reading a variable currently mutably borrowed is `E0402`. Struct field
  access and borrows read without moving the base variable.
* **Lambda expressions** `fn(type name, ...) -> type { block }` (§02.18,
  §03.22) evaluate to a Copy function value; captures are copied at creation
  as described in §04.1/§03.22. A lambda expression is not a compile-time
  constant (`E0352`/`E0358` through the constant path).

## §04.3 Calls

A call expression has the syntax `identifier [ type_args ] ( [ expression { "," expression } ] )`.
The callee is resolved in order against the local/parameter/global value
namespace and the function namespace (§03.6): a local, parameter, or module
global whose type is a function value `fn(T...) -> R` is an **indirect call**
through that value; otherwise the name resolves to a user function declared
anywhere in the file or a builtin. An unknown callee reports `E0318`.
Recursion and indirect calls follow the same runtime call-depth limit.

* For an indirect call, the function value expression's parameter types are
  the expected argument types and its return type is the expression result
  type; the arguments are evaluated left-to-right like any call and an
  incompatible argument count/type reports `E0305`/`E0306`. Supplying type
  arguments to a function value is `E0342`. A function value's signature must
  match when bound to a function-typed local/parameter/return/field/argument
  (`E0370`); calling a non-function value in value position is `E0318` or a
  normal type diagnostic. Indirect calls are conservatively treated as
  potentially throwing for exception propagation because their target is only
  known at runtime.
* Arguments are checked against the callee's parameter types with no implicit
  conversion (§03.3). Argument count and types are fixed at compile time.
  Struct/enum arguments are passed by value, moving the argument value from a
  variable when the argument is a variable expression (§07.1). Reference
  parameters (`&T`/`&mut T`) accept a borrow expression of the matching base
  type and mutability, or a reference parameter variable reborrowed for the
  call (a `&mut T` variable or place may be reborrowed as `&T`, §07.2; the
  reverse never holds); other mutability/base mismatches are `E0306` at the argument (`&` token for
  borrow expressions). Borrow expressions passed as call arguments create a
  temporary borrow that is active while evaluating all arguments of that call
  and during the call itself, and ends when the call expression completes
  (§07.2).
* Calling a user function creates a new activation frame. Arguments are
  passed by value (or by borrowed view for reference parameters). The maximum
  number of simultaneously active user-function activations (including `main`
  as the first activation) is **1024**. A call that would create activation
  1025 MUST trap with `R0003` before entering the callee and before executing
  any of its body. The failed call's arguments have already been evaluated
  (left-to-right) per §04.1. Builtin calls do not create user activations and
  do not count toward the limit. Returning a non-Copy struct/enum value moves
  the value to the call result; the caller receives an owned temporary value.
* Recursion and mutual recursion are allowed.
* A call to a `void` function produces no value; it may only be used as the
  complete expression of an expression statement (§03.4). A call to a
  non-`void` function produces a value of its declared return type and may be
  used anywhere that type is accepted, including as an expression statement
  (value discarded).
* Returning from a function is described in §05.9. `main`'s return value
  determines the process exit code (§06.5).

## §04.4 Builtin output

The nine print builtins write bytes to **standard output** in the following
exact format. They never write to standard error, never add a trailing newline
except `print_nl`, and return `void`.

| Builtin | Output |
|---|---|
| `print_i32(v)` | `v` in base 10, optional leading `-` for negative values, no `+`, no leading zeros (zero is `0`). Examples: `0`, `-1`, `2147483647`, `-2147483648`. |
| `print_i64(v)` | same as `print_i32` for all `i64` values, including `-9223372036854775808` and `9223372036854775807`. |
| `print_u32(v)` | `v` in base 10 with no sign and no leading zeros; `0` prints `0`; maximum `4294967295`. |
| `print_u64(v)` | `v` in base 10 with no sign and no leading zeros; maximum `18446744073709551615`. |
| `print_f32(v)` | canonical decimal text: NaN (any sign/payload) prints `nan`; positive/negative infinity print `inf`/`-inf`; negative zero prints `-0`, positive zero prints `0`; every other finite value prints with C-locale `%.9g` (9 significant digits, lowercase `e`, two-digit signed exponent, trailing zeros removed). Examples: `1.5` -> `1.5`, `0.1` -> `0.100000001`, `1.0 / 3.0` -> `0.333333343`, `-0.0` -> `-0`. |
| `print_f64(v)` | same canonical rules with C-locale `%.17g` (17 significant digits). Examples: `0.1` -> `0.10000000000000001`, `1e20` -> `1e+20`, `1.0 / 3.0` -> `0.33333333333333331`, `-0.0` -> `-0`. |
| `print_str(s)` | the exact bytes of `s` (length-delimited; may include `0x00` and UTF-8 bytes); no quotes, no escaping, no added newline. An empty string writes nothing. |
| `print_bool(b)` | exactly `true` (4 bytes) or `false` (5 bytes). |
| `print_nl()` | exactly one LF byte (`0x0A`). |

Output ordering across multiple print calls is the program's evaluation order
(§04.1). The output byte stream of a program is the concatenation of those
writes. Buffering is an implementation detail but MUST NOT change the bytes,
their order, or their presence: stdout MUST be flushed before the process exits
normally or after a trap (§08).

## §04.5 Unary operators

* **Unary `-`** applies to `i32`/`i64`, `f32`/`f64` (or an untyped
  integer/float literal, folded per §03.3):
  * For an untyped integer literal expression, `-` folds into a negative
    literal value; no runtime negation occurs and no overflow is possible at
    that step (range checking happens against the context type).
  * For a runtime `i32`/`i64` value `v`, the mathematical result is `-v`. If
    `v` equals the minimum value of its type (`-2^31` for `i32`, `-2^63` for
    `i64`), the mathematical result is not representable and the operation
    traps with `R0002`. Otherwise the result is the exact negation.
  * For `f32`/`f64`, unary `-` negates the IEEE value by flipping its sign bit:
    it never traps, maps `+0.0` to `-0.0` (and `-0.0` to `+0.0`), negates
    infinities, and leaves NaN a NaN (the folded literal form handles `-0.0`
    and negative literals identically).
  * Unary `-` on `u32`/`u64`/`bool`/`str`/`void` is a compile-time error
    (`E0314`); unsigned negation does not wrap.
* **Unary `!`** applies only to `bool`: `!true` is `false`, `!false` is
  `true`. It never traps. Any non-bool operand is `E0314`.
* **Unary `~` (bitwise complement)** applies only to integer operands
  (`i32`, `i64`, `u32`, `u64`); any non-integer operand (including `f32`/`f64`)
  is `E0314` at `~`.
  The result has the operand's type: every bit of the `N`-bit two's-complement
  representation is inverted (`~0i32 == -1`, `~0u32 == 4294967295`,
  `~0u64 == 18446744073709551615`). It never traps and has no side effect
  beyond evaluating the operand. An untyped literal/expression `~e` is
  resolved by pushing the context type into `e` before complementing
  (§03.3, §04.20).
* **Unary `*` (dereference):** the operand MUST be an expression of reference
  type (`&T` or `&mut T`) or raw pointer type (`*T` or `*mut T`). For a
  reference, the result is `T`; reading a non-Copy `T` (struct/enum) by value
  is `E0407` at `*`; reading a local reference variable while its binding has
  an active mutable borrow is `E0402`; writing through `*r = v` requires
  `&mut T` (§05.3). For a raw pointer, dereference requires an enclosing
  `unchecked` block (`E0368` outside), traps `R0014` on a null pointer, and
  yields the Copy scalar/`str` pointee `T`; a write `*p = v` requires `*mut T`
  (`E0404` through `*T`), is `E0368` outside `unchecked`, and traps `R0014`
  on null. Any other operand type/undeclared name is `E0329`/`E0301`/`E0316`.
* **Unary `&` / `&mut` (borrow):** the operand MUST be exactly one local
  variable identifier that is not itself a reference type and not moved, or a
  field path `x.f`, `x.f.g`, ... rooted at a local variable, a reference
  variable, or a call that returns a reference (§07.2);
  otherwise `E0405` at the `&` token (or `E0401` if the target is moved;
  undeclared/function targets use `E0301`/`E0316`). The result type is `&T`
  (shared, read-only) or `&mut T` (unique, mutable) where `T` is the target's
  type. Borrow creation checks conflicts per §07.2 (`E0402` at the `&` token)
  and creates a temporary borrow (lifetime §07.2) or, when used directly as the
  initializer of a reference local, a lexical borrow lasting to the end of the
  binding's enclosing scope. `&T`/`&mut T` are valid as reference parameter
  arguments and reference local initializers; other contexts result in the
  normal type-mismatch diagnostics.

## §04.6 Arithmetic operators

`+`, `-`, `*`, `/`, `%` require both operands to have the same integer or
float type after literal resolution (§03.3): mixed `i32`/`i64`/`u32`/`u64`,
mixed `f32`/`f64`, mixed integers and floats, and any `bool`, `str`, `void`, or
aggregate operands are `E0314`. `%` accepts integer operands only; float `%`
is `E0314`. Evaluation order is left operand then right operand (§04.1);
integer traps occur at the operation when both operand values have been
computed. Floating-point operations never trap.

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

### Floating-point arithmetic (`f32`, `f64`)

The types, literals, and casts are specified in §03.20, §01.11, and §04.12;
this section defines operation semantics. All implementations MUST provide
IEEE-754 binary32/binary64 arithmetic with the default round-to-nearest,
ties-to-even rounding direction and gradual underflow (subnormals); no
rounding-mode control, floating-point exception flags, fast-math relaxation,
fused multiply-add, or reassociation is observable. Every `+`, `-`, `*`, `/`
rounds the exact mathematical result once to the operand/target type.

* **`a + b`, `a - b`, `a * b`, `a / b`:** the result is the correctly rounded
  IEEE binary32/binary64 sum, difference, product, or quotient. Evaluation is
  left-to-right; both operands are always evaluated and no float operation
  traps (`R0001`/`R0002` apply only to integer operands).
* **Division by zero:** for `a / b` with `b == ±0.0`:
  * if `a` is nonzero finite or infinite, the result is `+∞` or `-∞` with
    sign equal to the XOR of the operand signs (`1.0 / 0.0 == inf`,
    `1.0 / -0.0 == -inf`, `-1.0 / 0.0 == -inf`, `-1.0 / -0.0 == inf`);
  * if `a` is `±0.0` or NaN, the result is NaN (`0.0 / 0.0` is NaN; NaN
    propagates).
* **NaN:** invalid operations (`0/0`, `∞/∞`, `∞ - ∞`, `0 * ∞`, etc.) and
  propagation of an existing NaN produce a quiet NaN. NaN payload/sign bits
  are not observable through language operations: any NaN prints `nan`,
  compares false with every ordered operator, is unequal to itself under
  `==` (`nan != nan` is `true`), and converts to integer zero. Infinity
  arithmetic follows IEEE (`∞ + finite == ∞`, `finite / ∞ == ±0.0`,
  `∞ / finite == ±∞`, `∞ / ∞ == NaN`).
* **Signed zero:** `-0.0` is distinct from `+0.0` for multiplication, division,
  and printing, but `-0.0 == 0.0` is `true` and `-0.0 < 0.0` is `false`.
  Unary minus flips the sign bit; `(-0.0) + 0.0` is `+0.0`, `(-0.0) + (-0.0)`
  is `-0.0`, and division/multiplication signs follow IEEE sign rules (e.g.
  `0.0 / -1.0 == -0.0`, `-1.0 * 0.0 == -0.0`).
* **Precision examples (`f32`):** binary32 has a 24-bit significand
  (7–9 decimal digits); e.g. `16777217.0` rounds to `16777216`, `0.1` is
  `0.100000001`, and `1.0 / 3.0` is `0.333333343`. For `f64` (53-bit
  significand, 15–17 decimal digits), `0.1` is `0.10000000000000001` and
  `1.0 / 3.0` is `0.33333333333333331`. Finite overflow produces `±∞` and
  underflow produces subnormals or `±0.0`; neither is a trap. Literal overflow
  and nonzero-literal underflow are instead rejected at compile time with
  `E0353` (§01.11).
* **No `%` or bitwise operators:** `%`, `&`, `|`, `^`, `<<`, `>>`, and `~`
  are compile-time `E0314` errors on any float operand. Use explicit `as`
  casts to convert between integer and float domains.

## §04.7 Comparisons and equality

* **Relational `< <= > >=`** require two operands of the same integer or
  float type after literal resolution (§03.3), or two `str` operands. Signed
  integer types compare mathematically (e.g. `-1 < 0` is true); unsigned
  integer types compare mathematically (e.g. `u32 4294967295 > 0` is true).
  Floats compare by IEEE order: any ordered comparison with NaN is `false`;
  `-0.0` equals `+0.0`; `-∞ < finite < +∞`. Strings compare bytewise
  lexicographically over the decoded bytes interpreted as unsigned 0..255:
  compare bytes from offset 0, the first differing byte decides the order,
  and if one byte sequence is a proper prefix of the other the shorter string
  is less (`"abc" < "abd"`, `"abc" < "abcd"`, `"\0" < "a"`, `"é" > "z"`
  because `0xC3 > 0x7A`). Equal byte sequences satisfy `<=` and `>=` but not
  `<` or `>`. They produce `bool`, never trap, and have no side effects other
  than operand evaluation. Mixed types (including integer vs float and `f32`
  vs `f64`), `bool` operands, and `str` mixed with a non-`str` type are
  `E0314` at the operator. Both operands are always evaluated (left then
  right) before the comparison result is produced.
* **Equality `== !=`** produce `bool` and never trap. Valid operand pairs:
  * integers of the same type after literal resolution (including a literal
    unified to the other operand's type), compared mathematically — signed and
    unsigned values of the same type compare by value;
  * floats of the same type after literal resolution: IEEE equality (`-0.0 ==
    0.0` is `true`; any NaN is unequal to everything, so `nan == nan` is
    `false` while `nan != nan` is `true`; infinities compare equal to
    same-signed infinities);
  * `bool` with `bool` (`true == false` is `false`, `true != false` is `true`).
  * `str` with `str`: byte-wise equality on the decoded bytes, never traps.
  * All other pairs are compile-time errors `E0314`: mixing `bool` and
    numbers, comparing integers with floats, comparing any integer or float
    types of different types, comparing `str` with a non-`str`, or comparing
    `void`.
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
* `1 + 2 << 3` is `24` (`+` binds tighter than `<<`); `1 << 2 + 1` is `8`.
* `1 | 2 ^ 3 & 6` is `1` (`&` tighter than `^` tighter than `|`, all tighter
  than comparisons); `1 & 3 == 1` is `true` (`&` binds tighter than `==`).
* `p.x + 1` reads field `x` first (postfix binds tightest).
* `-1 as u32` is `(-1) as u32` (unary binds tighter than `as`), yielding
  `4294967295`; `x as i32 as i64` is `(x as i32) as i64`.
* `-1.5 * 2.0` is `-(1.5) * 2.0` (`-3.0`); `1.0 / 0.0 + 1.0` is `(+inf) + 1.0`
  (`+inf`); `0.0 / 0.0 == 0.0` is `false` (NaN equality).
* `*r.x` parses as `*(r.x)` and is rejected by sema (`E0329`) because `r.x` is
  not a reference; `(*r).x` dereferences first and accesses a field.

## §04.10 Assignment and expression statements

Assignment is a statement form (`lvalue = expression;`, §05.3), **not** an
expression: it produces no value, cannot be chained (`x = y = 1;` is a syntax
error), and cannot appear inside another expression or as a call argument.
The lvalue forms are a local identifier, a field chain rooted at an identifier
(`p.x = v;`), and a dereference of a local reference variable (`*r = v;`,
where `r` may be a reference parameter or reference local; requires `&mut`).
Compound assignment (`+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`,
`>>=`) is specified in §05.3 and is likewise a statement, not an expression.

An expression statement evaluates its expression and discards the result. A
`void` call is allowed as an expression statement; a non-`void` call, literal
expression, or operator expression is also allowed and its value is discarded.
Discarding a non-Copy struct/enum variable expression moves (and drops) it
from the binding (§07.1). Discarding a `Thread` value (`spawn f();` or a bare
`Thread` variable expression statement) is rejected with `E0331` at the
expression start because the handle must be joined or detached (§10.1). For an untyped integer expression with no expected
type, `i32` is used and range-checked (§03.4), so `1 + 2;` is valid,
`4294967295;` reports `E0317`, and `print_nl();` is valid.

## §04.11 Runtime traps summary

All traps abort execution immediately, write exactly one line to standard
error (§08.2), flush standard output first, and exit with code **101**. Traps
can only come from defined checks in well-typed programs:

| Trap | Condition | Applies to |
|---|---|---|
| `R0000` | internal VM/runtime error (malformed bytecode or invariant failure) | any program |
| `R0001` | division by zero (`/`), modulo by zero (`%`) | all integer types |
| `R0002` | signed overflow in `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1`; shift count outside `0..width-1` for any `<<`/`>>`/compound shift | `i32`/`i64` for arithmetic; all integer types for shifts |
| `R0003` | call would exceed 1024 active user-function activations | user calls |
| `R0004` | OS thread creation failed | `spawn` expression |
| `R0005` | execution reached an `extern "C"` call in the dev VM/reference interpreter | `extern` calls (native links the symbol) |
| `R0006`–`R0009` | contract/loop clause failures (`precondition`, `postcondition`, `loop invariant`, `decreases`) | defined contract clauses |
| `R0010` | array/slice index or slice range out of bounds, or negative `buf_reserve` capacity | fixed arrays, slices, slot buffers |
| `R0014` | null raw pointer dereference or pointer arithmetic | `*T`/`*mut T` operations in `unchecked` |

Floating-point operations (`+`, `-`, `*`, `/`, unary `-`, comparisons, and
`as` casts involving floats) never trap: IEEE infinity, NaN, signed zero, and
saturating float-to-integer conversions are defined values. `R0001`/`R0002`
apply only to integer arithmetic and shift counts.

Compile-time errors never produce a trap, and runtime traps never produce a
compile-time diagnostic. `aegir check` never executes code and therefore never
traps.

## §04.12 Cast semantics

All scalar `as` casts are total, deterministic, and never trap.

### Integer/bool to integer bit-preserving conversions

Given a source value `v` with integer or `bool` type `S` and target integer
type `T`, `v as T` is defined exactly by bit extension/truncation:

1. Obtain a 64-bit raw pattern `raw` from the source:
   * `bool`: `1` for `true`, `0` for `false`;
   * `i32` or `i64`: sign-extend the source two's-complement bit pattern to 64
     bits (so `-1` yields `raw = 2^64 - 1`);
   * `u32` or `u64`: zero-extend the source unsigned bit pattern to 64 bits.
2. Produce the target:
   * `i32` / `u32`: keep the low 32 bits of `raw`; `i32` interprets those bits
     as two's-complement signed 32-bit (`0xFFFFFFFF` -> `-1`), `u32` as
     unsigned 32-bit;
   * `i64` / `u64`: keep all 64 bits of `raw`; `i64` interprets them as
     two's-complement signed 64-bit, `u64` as unsigned 64-bit.

Examples: `-1` (`i32`) `as u32` -> `4294967295`; `-1` (`i32`) `as u64` ->
`18446744073709551615`; `4294967295u32 as i32` -> `-1`; `4294967296i64 as
i32` -> `0`; `4294967295u32 as i64` -> `4294967295`; `true as i32` -> `1`;
`false as u64` -> `0`.

### Integer/bool to float conversions

`v as f32` / `v as f64` converts `bool` `true`/`false` to `1.0`/`0.0` and an
integer value to the nearest representable IEEE binary32/binary64 value with
round-to-nearest, ties-to-even. All 64-bit integer values are within the
finite range of both formats; conversion never traps and is exact when the
integer is representable (e.g. all `i32`/`u32` values are exact in `f64` and
all `i32`/`u32` values up to 2^24 are exact in `f32`). The sign of a negative
nonzero integer is preserved; zero converts to `+0.0`.

### Float to float conversions

`f32 as f64` is exact (binary32 is a subset of binary64). `f64 as f32` rounds
to nearest binary32, ties-to-even, with gradual underflow to subnormals/`±0.0`
and IEEE overflow to `±∞` (never a trap); NaN stays NaN and the sign of zero
is preserved. Same-type float casts are identity casts. Examples:
`16777217.0 as f64 as f32` rounds to `16777216.0`; a large finite `f64` such
as `1e300` cast `as f32` yields `inf`.

### Float to integer conversions

`v as T` for integer target `T` is saturating and total:

* if `v` is NaN, the result is `0`;
* otherwise let `t = trunc(v)` (toward zero). If `t < min(T)`, the result is
  `min(T)`; if `t > max(T)`, the result is `max(T)`; otherwise the result is
  `t` converted to `T`;
* infinities therefore saturate to `max(T)` for `+∞` and `min(T)` for `-∞`;
  negative values below the unsigned range saturate to `0`; values in
  `(-1.0, 1.0)` truncate to `0` (preserving no sign, i.e. integer zero).

Examples: `2.9 as i32` -> `2`; `-2.9 as i32` -> `-2`; `(0.0 / 0.0) as i32` ->
`0`; `1e30 as i32` -> `2147483647`; `(-1.5) as u64` -> `0`; `(1e30) as i64`
-> `9223372036854775807`; `(-1e30) as i64` -> `-9223372036854775808`. Casts
never trap; there is no checked/cast-to-Option.

## §04.13 Struct and enum values

* A struct literal evaluates fields in source order (§04.1) and produces a
  temporary struct value with all declared fields set. Reading a field
  (`base.field`) returns the stored Copy scalar; assigning a field mutates the
  struct value in place (only permitted on a mutable local or through `&mut`).
* An enum constructor evaluates payload expressions left-to-right and produces
  a temporary enum value with its variant tag and payload. Copying/moving an
  enum value transfers the tag and all payload Copy values.
* Struct and enum values are not comparable with `==`/`!=`, not usable in
  arithmetic/logical/relational operators (`E0314`), not printable directly
  (use fields/payloads with the print builtins), and not castable (`E0324`).

## §04.14 Match execution

Match is a statement (§05.12) or an expression (§03.9). It evaluates the
scrutinee expression exactly once. A direct local variable scrutinee is read
under a shared borrow without being moved; any other scrutinee expression is
evaluated under ordinary expression move/borrow rules and its resulting value
is matched once. `*r` and `r.f` read an enum through a reference `r` without
moving it when no arm binds a payload that is not Copy; otherwise they are
`E0407`. Arms are checked in source order: at runtime an arm is
selected if its pattern matches (enum tag equality, bool literal equality,
integer literal equality, or wildcard `_`) and its optional guard, evaluated
after payload bindings are bound, is absent or evaluates to `true`. The first
such arm executes; no other arm body or value is evaluated. Duplicate or
unreachable arms are compile-time `E0326`, and missing unguarded coverage is
`E0325` (§03.9), so exactly one arm matches every runtime value.

The matched arm's payload entries are bound left-to-right to fresh Copy local
variables (in scope for the guard and arm body/value) and the arm body
statement executes for a match statement or the arm value expression is
evaluated to produce the match expression's value. Control then continues
after the match statement (or returns/breaks/continues as the arm body
specifies); a match expression leaves exactly the selected arm's value on the
enclosing expression path. No arm fallthrough or implicit break value exists.
Assigning to a directly-named shared-borrowed local scrutinee inside an arm is
rejected statically (`E0403`) because it is shared-borrowed for the match.

## §04.15 Reference evaluation and dereference

A reference value is a non-owning view of a local variable created by a borrow
expression and passed to a function parameter, bound to a lexically scoped
reference local, stored in struct fields/enum payloads/reference arrays/generic
aggregates, or returned from a function under the non-escaping rules of §07.2.
Reading `*r` reads the current pointed-to Copy value; writing `*r = v` writes
the pointed-to value (requires `&mut`). Field access on a reference to a struct
auto-dereferences: `r.x` reads field `x` of the referenced struct and `r.x = v`
mutates it (requires `&mut`; shared `&` mutation is `E0404`). Reference-typed
field/index/deref paths can themselves be dereferenced or assigned (`*s.r = v`,
`p.m.x = v`, `a[i] = &mut x`) subject to §07.2 capability/consumption and
storage-origin rules. A dereference or field access may be applied to a call
returning a reference (e.g. `*same(&x)` or `getp(&p).x`).

References are never null. A reference local's lexical borrow keeps its target
alive and unmodified while the binding is in scope; a returned reference must
derive from a reference parameter or external place, so its target outlives
the call. Stored references in aggregates are promoted to lexical borrows or
consume mutable-reference holder capabilities; aggregate values carry
local/external origin and cannot escape their target scope (`E0408`). The
borrows of reference arguments to a reference-returning/reference-containing
call last through the end of the enclosing statement (and are promoted to
lexical borrows when the result is stored), so a returned reference cannot be
used after a statement or stored into a reference local. Therefore no dangling
reference can be formed in a well-typed program.

## §04.16 Concurrency expressions and builtin results

`spawn f(args...)` produces a move-only `Thread` value; its argument
evaluation order is left-to-right and a trap during argument evaluation
prevents thread creation. The target must name a top-level function (spawn
does not accept a closure value); a `fn` typed parameter may receive a
function value as an argument. The spawned function's execution is concurrent
with the caller; observable interleaving of prints from different threads is
not deterministic beyond per-call atomic writes, while joins, channel
synchronization, and sequential-consistency atomics provide defined ordering.
A child thread/task that ends with a pending typed exception stores it on its
handle; `join`/`await` re-raise it in the parent (preserving the payload and
throw-site backtrace), and scoped threads propagate the first child exception
at scope exit (§05.18, §05.20).

`async f(args...)` evaluates/checks arguments identically and returns a
move-only `Thread` task handle scheduled on the M:N executor (§10.10).
`await(t)` joins a task handle exactly like `join`. `select { ... }` evaluates
channel/send operands left-to-right before blocking and then runs the selected
arm body (§10.8); `scope { ... }` establishes scoped spawn/join cleanup
(§10.9).

The concurrency builtins (`chan_*`, `mutex_*`, `atomic_*`, `join`, `detach`,
`await`, `task_*`, ordered `*_ord` atomics, wait/wake) evaluate arguments
left-to-right exactly like §04.1 calls and then perform their specified
blocking/atomic operation (`spec/concurrency.md` §10.2–§10.11). `chan_recv`
writes the received `T` (i64 for bare `chan`) through its `&mut T` argument
before returning `true`; when it returns `false` the out variable is unchanged.
`atomic_*_ord` validate their ordering string literal at compile time (`E0362`)
and lower it to the runtime exact order; `atomic_wait`/wake are valid only in
unchecked blocks (`E0350`). A worker-thread trap aborts the whole process with
`R####`/exit 101 per §08.2.

## §04.17 Array literals and indexing

An array literal `[e0, e1, ...]` is evaluated left-to-right into a temporary
array value whose elements must match the expected array type's element type
(§03.15); a missing expected array type or a length mismatch is `E0344` at
the opening `[`. An empty literal `[]` is always `E0344` because array lengths
are at least 1.

`base[index]` evaluates `base`, then `index` (an `i64`). For an array, slice,
or `str` base it checks `0 <= index < length(base)` (trapping `R0010` for
arrays/slices and `R0011` for `str`) and loads the element; slice lengths are
dynamic (§04.23). Range slicing `base[lo..hi]` evaluates `base`, then `lo`,
then `hi` left-to-right and checks `0 <= lo <= hi <= length(base)` (trapping
`R0010`), yielding a view slice (§04.23). Indexed assignment
`base[index] = rhs` evaluates `base`, `index`, then `rhs` left-to-right,
performs the same bounds check (`R0010`), and stores the element; `base` must
be assignable (a local or `&mut`-reachable aggregate, as for field assignment),
and string indexing is not an assignment target (`E0344` at `[`). Compound
indexed assignment `base[index] += rhs` evaluates `index` once, then `rhs`,
reads the element after the bounds check, and stores the result. Array values
are Copy, so reading an array variable copies its elements; passing/returning
an array copies it.

## §04.18 String, assertion, eprint, and builder execution

The string/assert/eprint/buf builtins (§03.17) evaluate arguments left-to-right
before performing their operation:

* `str_len`, `str_eq`, `str` ordering, and `str` indexing are pure.
* `str_byte` traps `R0011` on out-of-bounds; the trap report first line is
  `runtime error[R0011]: string index out of bounds`.
* `s[i]` (string indexing) evaluates `s`, then `i` (an `i64`), checks
  `0 <= i < str_len(s)` (trapping `R0011` with
  `runtime error[R0011]: string index out of bounds` on failure), and yields
  the unsigned byte at byte offset `i` as `i32` (`0..255`). Byte offsets are
  over the decoded UTF-8 bytes, so multi-byte scalar values are indexed
  byte-by-byte (consistent with `str_byte`/`str_slice`). Strings are
  immutable and indexing does not allocate.
* `s1 < s2`, `s1 <= s2`, `s1 > s2`, `s1 >= s2` compare the two strings
  bytewise lexicographically over unsigned bytes (shorter proper prefix is
  less) and yield `bool`; the comparison never traps or allocates. `==`/`!=`
  remain byte-wise equality (`str_eq` semantics).
* `str_slice(s, start, count)` traps `R0011` on invalid bounds (`start < 0 ||
  count < 0 || start > len || count > len - start`), then returns a `str`
  view of `count` bytes beginning at `start` (no allocation; the bytes remain
  valid for the lifetime of the source string/runtime arena).
* `str_concat` computes `len(a)+len(b)`; if the result exceeds 65,535 bytes or
  allocation fails it traps `R0013` (`runtime error[R0013]: allocation failed`).
  Otherwise it returns a fresh `str` with `a` followed by `b`.
* `assert(false)` traps `R0012` with `runtime error[R0012]: assertion failed`;
  `assert(true)` produces no output.
* `eprint_str`/`eprint_nl` write to stderr unbuffered; stdout/stderr ordering
  matches the execution order of the calls in one thread.
* `buf_new` creates an empty slot buffer; `buf_reserve` grows capacity to at
  least the requested non-negative slot count, moving the slots that exist (a
  negative capacity traps `R0010`, while overflow/OOM traps `R0013`);
  `slot_load`/`slot_store` bounds-check against capacity (`R0010`), also for
  slot references; `buf_free(b)` releases storage and is safe on a zeroed/empty
  buffer; `buf_free[T](b, lo, hi)` runs the destructors of slots `hi - 1` down
  to `lo`, does nothing when `lo >= hi`, and traps `R0010` at the first slot
  outside the capacity. All of them except
  `buf_new` run only inside `unchecked` blocks (§03.17). These operations are
  the only language-level heap interface besides string concatenation/slicing
  and the raw allocation builtins of §07.12.

## §04.19 Error propagation (`?`)

`operand?` is a postfix expression (same precedence level as field access and
indexing, left-to-right; `#`/`§02.4` updated with `postfix_expr`). The operand
must have a result-like enum type: prelude `Result[T, E]`, prelude `Option[T]`,
or a custom enum with exactly two variants where variant 0 is the success
payload and variant 1 is the single error payload (prelude `Error` is
excluded). The enclosing function must return a compatible result-like enum:
`Option[T]` for an `Option` operand, or a non-`Option` result-like enum with
the same success payload type `T` for a `Result`/custom operand. Evaluation:

1. Evaluate `operand` once, left-to-right, yielding the result-like enum value
   (a move if the operand is a local variable; borrow/move rules apply).
2. If the enum tag is the success variant (`Ok` for `Result`, `Some` for
   `Option`, variant 0 for a custom result-like enum), yield its payload `T`
   as the expression value.
3. If the enum tag is the error variant (`Err`, `None`, or variant 1), take
   the error payload `E` (if any). For an `Option` operand, construct the
   enclosing return type's `None` (variant 0, no payload). For a
   `Result`/custom operand: if the operand error type equals the enclosing
   return error type, construct the return type's error variant (variant 1)
   with that payload; if the error types differ, invoke the statically
   resolved `From[E] for ReturnError` conversion method `from(payload)` once
   to obtain the return error payload (the conversion is an ordinary
   function call and may itself throw), then construct the return type's
   error variant with the converted payload. Missing, ambiguous, or ill-formed
   conversions are `E0409` at the `?` token. Then run the enclosing function's
   `ensures` clauses with the constructed result, drop all active
   local/parameter destructors in reverse declaration order (innermost scope
   outward), and return the constructed value from the enclosing function.

`?` is rejected with `E0348` (at the `?` token) when the operand is not a
result-like enum, the enclosing function does not return a compatible
result-like enum (including `Option` in a non-`Option` function or a
non-`Option` operand in an `Option` function), or the success payload types
differ. `E0409` reports failed error conversion. `?` is not allowed in a
contract clause (`E0333`) or a `defer` body (`E0357`). The VM, native backend,
and reference interpreter execute this identical observable behavior: no
hidden exceptions or hidden allocation, and `?` error/None propagation
proceeds only through the explicit `From` call (when needed), `ensures`, drop,
and return steps (typed `throw`/`try` exceptions are separate explicit syntax,
§04.23).

## §04.20 Bitwise and shift operators

Binary bitwise `&`, `|`, `^`, shifts `<<`, `>>`, and unary `~` apply to
integer operands only; any `f32`/`f64` operand is `E0314` at the operator.
Both operands of a binary operator MUST have the same integer type after
literal resolution (§03.3): mixed `i32`/`i64`/`u32`/`u64`, `bool`, `str`,
`void`, or aggregates are `E0314` at the operator. Operands are evaluated
left-to-right (§04.1); bitwise operations never trap.

### Bitwise operations

Let `N` be the type width (32 for `i32`/`u32`, 64 for `i64`/`u64`). Bitwise
`&`, `|`, `^`, and `~` operate on the `N`-bit two's-complement representation
and produce the same type as the operands:

* `a & b`: bit `i` is set iff bit `i` is set in both `a` and `b`.
* `a | b`: bit `i` is set iff bit `i` is set in either `a` or `b`.
* `a ^ b`: bit `i` is set iff bit `i` differs between `a` and `b`.
* `~a`: bit `i` is the complement of bit `i` of `a` within `N` bits.

The result is the value of that `N`-bit pattern in the operand type. Signed
and unsigned operands use the same bit rule; no overflow check applies. For
example `i32 -1 & 255 == 255`, `i32 ~6 == -7`, `u32 ~0 == 4294967295`, and
`i32 6 ^ 3 == 5`. Bitwise operators do not short-circuit and always evaluate
both operands.

### Shift operations

For `a << k` and `a >> k`, both `a` and `k` have the same integer type `T`.
The shift amount `k` MUST be in `0 .. N-1`. If the signed value of `k` is
negative or if `k >= N`, the operation traps with `R0002` (`integer overflow`)
at the shift operator after both operands have been evaluated.

* **Left shift `a << k`:** shift the `N`-bit pattern of `a` left by `k` bits,
  discarding high bits that leave the width and filling the low bits with
  zero. The result is the `N`-bit pattern interpreted as `T`. Value overflow
  is not a trap: bits shifted out are discarded for signed and unsigned types
  alike (e.g. `i32 1 << 31 == -2147483648`, `u32 1 << 31 == 2147483648`,
  `u64 18446744073709551615 << 1 == 18446744073709551614`).
* **Right shift `a >> k`:** for unsigned `u32`/`u64`, shift right filling the
  high bits with zero (logical shift). For signed `i32`/`i64`, shift right
  filling the high bits with the sign bit (arithmetic shift), so the result is
  `floor(a / 2^k)` (e.g. `i32 -16 >> 2 == -4`, `i32 -1 >> 1 == -1`,
  `u32 4294967295 >> 4 == 268435455`).

Shift count range is a runtime check; `1 << 32` is well-typed as `i32` and
traps `R0002` when evaluated, while `1 << 4294967296` is `E0317` because the
literal does not fit the contextual type. Compound shift assignment `<<=` and
`>>=` applies the same count check and trap (§05.3). Bitwise and shift
operations are not supported by the static contract solver; a contract using
them is reported unknown unless discharged by an external solver.

Examples: `i32 1 + 2 << 3 == 24`, `i32 -1 & 255 == 255`, `i32 ~0 == -1`,
`u32 ~0 == 4294967295`, `i64 -16 >> 2 == -4`, and `1 << 4 == 16`.

## §04.21 Compile-time constant expressions

A constant expression is the initializer of a module-scope or block-scope
`const` declaration (§06.13). Its value is computed at compile time and folded
into a literal at every reference; it has no runtime evaluation cost and never
traps at runtime. The allowed forms are:

* integer, boolean, and string literals (`§04.2`);
* a reference to a constant visible at that point: a module constant
  (including imported constants, in any declaration order; module cycles are
  `E0352`), or a block constant visible lexically (an earlier declaration in
  the same or an enclosing block; a block constant's own name is in scope so
  self-reference is a cycle `E0352`, and a later block constant is not in
  scope, §06.13);
* parenthesized constant expressions (`§04.9`);
* unary `-`, `!`, `~` and binary `+ - * / %`, `& | ^ << >>`, `< <= > >= ==
  !=`, `&& ||` with the same precedence, associativity, typing, and untyped
  integer literal rules as the corresponding non-constant expressions
  (§03.3, §04.5–§04.8, §04.20);
* integer/bool casts `e as T` with §04.12 semantics (never trap).

Anything else — calls, field access, indexing, array literals, struct
literals/enum constructors, borrows, dereference, `?`, `spawn`, interpolated
string literals (`$"..."`, at `$`), and references to local variables or
parameters — is rejected with `E0352` at the construct's first token (a call
reports at its callee identifier; a dereference reports at `*`; a local/
parameter reference reports at its identifier).

Evaluation follows the runtime operators exactly, with two differences:
because evaluation is at compile time, an operation that would trap at runtime
is reported as a compile-time `E0352` diagnostic at the operator token
(`-`/`~` for unary operations): signed `i32`/`i64` overflow (including
`min / -1` and `min % -1`), division/modulo by zero, and out-of-range or
negative shift counts. Unsigned arithmetic wraps as in §04.6; bitwise and
shift results use the N-bit pattern rules of §04.20; comparisons/equality use
§04.7 including byte-wise `str` equality and bytewise lexicographic `str`
ordering. Logical `&&`/`||` short-circuit, so
an unevaluated operand (for example the right operand of `false && ...`) is
not evaluated and cannot produce a compile-time trap diagnostic. String
constants cannot be concatenated or indexed at compile time (`str_concat` is
a call and indexing is `E0352`); only string literals, other string constants,
and comparisons (`== != < <= > >=`) between strings are constant string forms.


## §04.22 Interpolated string evaluation

An interpolated string literal `$"..."` (§01.12, §03.21) evaluates to a `str`
byte sequence. Its parts are the decoded literal chunks and the placeholder
expressions in source order. Each placeholder has an optional deterministic
format specifier (`{expression:format_spec}`, §02.16).

* **Evaluation order and count.** Literal chunks contribute their decoded
  bytes without evaluation. Each placeholder expression is evaluated **exactly
  once**, strictly left-to-right in source order (not right-to-left and never
  re-evaluated), followed by formatting/padding its value and appending it
  before the next part. Format specifiers contain no expressions and evaluate
  nothing. There is no short-circuiting. If evaluating an expression traps,
  its trap propagates and later expressions are not evaluated; if formatting,
  padding, appending, or allocation traps `R0013` while processing a part,
  later expressions are likewise not evaluated.
* **Default formatting (no format specifier).** Without `:format_spec`, each
  placeholder value is formatted with the exact canonical text of the matching
  `print_*` builtin (§04.4), with no leading/trailing delimiter, quoting, or
  escaping:
  * `str`: exact string bytes (length-delimited, including embedded `0x00`
    and UTF-8 bytes); an empty string contributes zero bytes.
  * `bool`: `true` or `false`.
  * `i32`/`i64`: base-10 signed decimal, optional leading `-` for negative
    values, no `+`, no leading zeros (`0` is `0`), full minimum/maximum range.
  * `u32`/`u64`: base-10 unsigned decimal, no sign and no leading zeros.
  * `f32`/`f64`: canonical text `nan` (any NaN), `inf`/`-inf`, `-0` for
    negative zero, `0` for positive zero, otherwise C-locale `%.9g` (`f32`) or
    `%.17g` (`f64`) exactly as `print_f32`/`print_f64` (§04.4).
* **Format specifier grammar and validation.** The ASCII specifier grammar is
  `[[align][sign][0][width][.precision][type]]` (§02.16): alignment `<`
  (left), `>` (right), or `^` (center); sign `+` (explicit leading `+` on
  nonnegative values) or `-` (default, negative-only `-`); zero-padding flag
  `0`; decimal width `1..65535`; precision `.digits` with `0..64`; and type
  letter (`s`, `d`/`x`/`X`/`o`/`b`, or `f`/`e`/`E`/`g`/`G`). Any malformed
  specifier or out-of-range/combination error is already `E0360`, and type
  compatibility is checked by §03.21 (`E0360` at the offending component;
  `E0306` first for unsupported placeholder value types). Formatting never
  uses locale grouping, `0x`/`0b` prefixes, or runtime type tags.
* **Width, alignment, and padding.**
  * Let `core` be the formatted value text (including any sign) and `width`
    be the specifier width (`0`/absent means no minimum). The field length is
    `max(width, len(core))`; a longer `core` is never truncated. Padding is
    spaces unless the zero flag applies.
  * Default alignment is right for numeric values (`i32`/`i64`/`u32`/`u64`/
    `f32`/`f64`) and left for `str`/`bool`. `<` left-aligns (padding after
    `core`), `>` right-aligns (padding before `core`), and `^` center-aligns
    with `floor(pad/2)` spaces before and `ceil(pad/2)` after `core`.
  * The zero flag is valid only for numeric values and requires a width; it
    cannot combine with an alignment letter. For finite numeric values it
    fills the padding with ASCII `0` **after** any leading `+`/`-` sign
    (`-7` width `04` is `-007`); `width` includes the sign. For `nan`/`inf`/
    `-inf`, zero padding is ignored and normal space padding applies.
* **Sign rules.** Negative finite values and negative zero always start with
  `-`. With sign `+`, nonnegative signed/unsigned integers and positive
  infinity (or `inf`) start with `+`; with sign `-` (or absent) they have no
  leading sign. `nan` never has a sign, even with `+`. Unsigned values are
  never negative; `+` adds a leading `+` when requested.
* **Integer formatting.** Type absent or `d`: base-10 decimal. `x`/`X`:
  lowercase/uppercase hexadecimal; `o`: octal; `b`: binary. A negative signed
  value formats its magnitude in the selected radix with a leading `-` (not a
  two's-complement bit pattern), e.g. `-42` with `x` is `-2a`. Zero is `0`,
  digits have no leading zeros except those produced by zero-padding, and
  uppercase applies only to `A`–`F` digits. Precision is rejected for
  integers.
* **Float formatting.**
  * Special values are always `nan` (for any NaN), `inf`, or `-inf`; `+` on
    positive infinity yields `+inf`, and NaN never carries a sign. Uppercase
    type letters do not uppercase these special tokens.
  * Finite values preserve `-0.0` as `-0` / `-0.000...`. Formatting uses
    C-locale decimal conversion on the IEEE `f32`/`f64` value (with `f32`
    converted exactly to `double` before conversion):
    * absent type and absent precision: canonical `%.9g` (`f32`) / `%.17g`
      (`f64`) as in §04.4;
    * absent type with precision `N`: general format with `N` significant
      digits, equivalent to `%.Ng` (`N = 0` behaves as `1`);
    * `f`: fixed-point decimal with `N` digits after the decimal point
      (default `N = 6`; `N = 0` omits the decimal point);
    * `e`/`E`: scientific notation with one digit before the decimal point and
      `N` digits after (default `6`), a lowercase/uppercase `e`/`E` exponent
      marker, explicit exponent sign, and at least two exponent digits;
    * `g`/`G`: general format with `N` significant digits (default `6`; `0`
      behaves as `1`), selecting scientific notation exactly when the decimal
      exponent is `< -4` or `>= N`, removing trailing fractional zeros and a
      trailing decimal point; `G` uses uppercase `E`.
  * Float precision/notation rounding is the host IEEE conversion
    (round-to-nearest-even on the decimal representation) and is identical
    across VM, reference, and native backends.
* **String and bool formatting.** `str` with absent type or `s` uses its exact
  bytes (`0x00` and UTF-8 bytes preserved; empty string length 0); `bool` with
  absent type or `s` uses `true`/`false`. Sign, zero padding, and precision are
  rejected for these types; width/alignment pads with spaces only.
* **Result construction and bounds.** The result is the concatenation of the
  literal chunks and formatted placeholder values in source order. The total
  byte length is the sum of those lengths. If at any append step the
  cumulative length would exceed **65,535 bytes**, or if formatting or
  allocation fails, the evaluation traps `R0013`
  (`runtime error[R0013]: allocation failed`) at the interpolation literal's
  `$` source position; the partial result is not observable. On success the
  result length is `0 .. 65,535` bytes. A valid width (`<= 65535`) makes one
  formatted placeholder at most 65,535 bytes; combining it with nonempty other
  parts can still exceed the result bound and trap `R0013`.
* **Allocation behavior.** The language exposes the following deterministic
  costs (unoptimized VM/native/reference execution):
  * A literal-only interpolated string (no placeholder expressions, including
    `$""`) is compiled to a single static string literal: **zero** runtime
    allocations and **zero** formatting work; its bound `<= 65,535` was
    checked lexically (`E0107`).
  * A placeholder whose expression has type `str` and **no explicit format
    specifier** yields that same immutable `str` view: **zero** runtime
    allocations and no copy.
  * Each placeholder value that is not `str`, or any placeholder with an
    explicit format specifier (including `str`/`bool` with `s`/width), is
    formatted into a temporary fixed-size stack core buffer (512 bytes, no
    heap) and padded/copied into **one** fresh exact-length byte buffer of
    `max(width, core_len)` bytes (`1 .. 65,535`; zero allocation when the
    result length is 0, e.g. empty `str` with no width). The formatted core
    text before width padding is at most 375 bytes (f64 fixed precision 64).
  * Concatenating parts left-to-right allocates one fresh exact-length byte
    buffer per append (one fresh buffer of the combined length per additional
    nonempty part; empty literal chunks are skipped). For `P` nonempty parts
    with `S` non-copy/view placeholder conversions (non-`str` default or any
    formatted placeholder with nonzero result), unoptimized evaluation
    performs exactly `S + max(0, P - 1)` fresh byte allocations; every `str`
    value and literal chunk is immutable and no result buffer is mutated after
    creation. Buffers have the same process-lifetime/runtime-arena retention
    as `str_concat`/`str_slice` storage (§03.17).
  * An optimizing backend MAY constant-fold interpolated string literal parts
    whose placeholder expressions are compile-time constants and whose format
    specifiers are valid (including formatting/padding) into static string
    literals when each formatted part and the combined length are `<= 65,535`
    and no compile-time trap occurs; folded evaluation allocates nothing.
    Folding MUST NOT remove an interpolation whose combined length exceeds
    65,535 bytes (its `R0013` trap is preserved), and never changes the bytes
    or evaluation order of non-constant expressions.
* **Trap location.** `R0013` raised by interpolation formatting, padding, or
  concatenation carries the source position of the opening `$` of the
  interpolated literal as its instruction location; traps raised while
  evaluating a placeholder expression keep that expression's own location.
* **No other traps.** Interpolation introduces no arithmetic, bounds, or
  assertion checks of its own; only `R0013` (size/allocation) and traps from
  evaluating placeholder expressions can occur.

Example: `$"n={n + 1}, ok={flag}, f={1.5}"` with `n=2`, `flag=true` yields
`n=3, ok=true, f=1.5`; `$"{{{x}}}"` with `x = 7` yields `{7}`;
`$"{n:05d} {255:X} {d:.2f} {s:>4}"` with `n=-7`, `d=3.14159`, `s="hi"`
yields `-0007 FF 3.14   hi`.

## §04.23 Trait method calls, slice literals, slicing, and raw pointer evaluation

A static method call is a postfix expression (`method_call`, §02.16):

```ebnf
method_call = "." , identifier , [ type_args ] ,
              "(" , [ argument_list ] , ")" ;
```

* **Receiver and evaluation order.** `receiver.name[U](args...)` evaluates
  `receiver` first (fully, including any move/borrow checks) and then each
  argument left-to-right, exactly once, before invoking the selected
  implementation method. The receiver expression must have a concrete
  resolved type (`E0365` at the method name for an untyped literal or
  non-value expression; there is no contextual inference). The receiver is
  passed as the method's first `Self` parameter by value: Copy scalar/array
  receivers copy, non-Copy struct/enum receivers move (use after move is
  `E0401`, borrowing conflicts `E0402`), and no implicit borrow/ dereference is
  inserted. A `&Self` method takes a receiver of type `&T` and only borrows it
  (§03.22). Reference implementation targets receive their reference value
  directly (e.g. `r.get()` where `impl Get for &i32`); explicit `&`/`&mut`
  arguments follow ordinary reference-argument reborrow rules.
* **Static resolution.** The compiler considers implementations of traits
  whose trait declares a method with the given name and whose target matches
  the receiver's concrete type, checking each implementation's parameter
  bounds. Exactly one applicable implementation is required: zero with no
  structurally matching implementation is `E0365` at the method name; zero
  with a matching implementation whose bounds fail is `E0363` at the method
  name; more than one applicable implementation is `E0364` at the method
  name. The selected trait signature supplies method type parameters and
  bounds: the call must supply exactly the declared number of explicit type
  arguments (`E0342` at the method name), each satisfying its bounds
  (`E0363` at that type argument). The implementation method is instantiated
  for `(Self, impl args, method args)`; wrong value-argument count is `E0305`
  at the method name and argument type mismatches are `E0306` at the
  argument/initializer rules. The result has the instantiated method's
  return type.
* **Dispatch cost and lowerings.** Dispatch is entirely static and
  monomorphized: it lowers to an ordinary direct function call (bytecode
  `BC_CALL` / native C call) with the receiver as argument 0, allocates no
  objects or vtables, emits no runtime type metadata, and preserves the same
  observable behavior on the VM, native C backend, optimizer/verifier, and
  Python reference interpreter. The monomorphization instance cache and
  `.mono` artifact keys include the concrete combined method arguments.
* **Contexts where calls are rejected.** Method calls are not compile-time
  constant expressions (`E0352` at the method name/expression in constant
  initializers) and not allowed in contract clauses (`E0333` at the method
  name; contracts are pure scalar boolean/integer expressions).

### Slice literals, slicing, and raw pointer evaluation

* **Slice literals.** A non-empty or empty array literal `[e0, ...]` in an
  expected slice type context (`&[T]` or `&mut [T]`) evaluates its elements
  left-to-right against `T`, then allocates fresh runtime-owned storage for
  the elements (`0..65,536` elements; literals with more than 65,536 items are
  `E0344` at `[`). Allocation failure or size overflow traps `R0013` with the
  literal's `[` location. The resulting `&[T]`/`&mut [T]` view points at that
  fresh storage with `len == count`; storage is process-lifetime runtime-owned
  (tracked and freed at VM/process exit, never freed explicitly in source,
  §07.12). Every evaluation of a slice literal allocates fresh storage. An
  empty slice literal `[]` yields `{null, 0}` and performs no allocation. A
  literal without an expected slice/array type is `E0344` at `[`.
* **Slice indexing.** `s[i]` evaluates `s`, then `i` (`i64`), traps `R0010`
  with location at `[` when `i < 0` or `i >= slice_len(s)`, then yields the
  element. `s[i] = v` (mutable slice local/parameter base) evaluates `base`,
  `index`, `value` left-to-right, checks the bounds (`R0010`) before storing,
  and stores `v`. Compound `s[i] += v` evaluates `index` once and `v` once,
  reads the element after the bounds check, applies the scalar operator, and
  stores the result.
* **Slice range slicing.** `s[lo..hi]` evaluates `s`, `lo`, and `hi`
  left-to-right, requires `lo`/`hi` of type `i64`, and checks
  `0 <= lo <= hi <= slice_len(s)`; `lo < 0`, `hi < lo`, or `hi > len` traps
  `R0010` with location at `[`. The result is a view with the same element
  type and mutability, data pointer offset by `lo` elements, and length
  `hi - lo`; it shares the source backing storage (writes through a mutable
  subview are visible through the source/underlying array). Borrowing a fixed
  array range `&arr[lo..hi]`/`&mut arr[lo..hi]` evaluates `lo`/`hi`
  left-to-right after establishing the array borrow and applies the same
  bounds check against `N`.
* **Borrowing a fixed array as a slice.** `&arr`/`&mut arr` produce a slice
  view over the local array's `N` elements without copying; `&arr[lo..hi]`
  produces the checked subview. The borrow records/conflicts are exactly the
  reference borrow rules of §07.2; the target array is frozen until the
  borrow ends (temporary to statement end, or lexical for a slice local
  initialized by the borrow).
* **`slice_len(s)`** returns the dynamic length as `i64` without allocating
  or trapping.
* **Pointer casts.** Inside `unchecked`, `&x as *T`, `&mut x as *mut T`,
  `&[T]`/`&mut [T]`-typed slice expressions cast to `*T`/`*mut T`, and
  `0 as *T`/`0 as *mut T` create raw pointers. The cast evaluates its operand
  once (for a slice, the view's data pointer becomes the result pointer, null
  for empty slices); mismatched pointee types or shared-to-`*mut` casts are
  `E0324`, and non-literal/nonzero integer-to-pointer casts are `E0324`.
  Null pointer values have an unspecified address representation but compare
  only by their defined operations; no pointer comparisons are provided.
* **Pointer dereference/store.** `*p` evaluates `p` once, traps `R0014`
  (`null pointer dereference`, location at `*`) if `p` is null, and loads `T`
  from the pointee; `*p = v` evaluates `p` then `v` left-to-right, traps
  `R0014` on null, and stores `v` (`*mut T` only; `E0404` for `*T`). Reading
  or writing beyond the live object is UB within `unchecked` (§03.22).
* **Pointer arithmetic.** `p + n`/`p - n` (and `p += n`/`p -= n`) evaluate
  `p` then `n` (`i64`) once, trap `R0014` if `p` is null, scale `n` by
  `sizeof(T)`, and trap `R0002` if the element/byte offset computation
  overflows the signed/pointer range. The result has the type of `p`. Pointer
  arithmetic is `E0368` outside `unchecked`; RHS types other than `i64`, or
  pointer-pointer combinations, are `E0314`.
* **Trap locations and order.** Slice bounds/range traps carry the `[` source
  location; null pointer dereference/arithmetic traps carry the `*`/operator
  location; pointer arithmetic overflow carries the operator location. Slice
  indexing/range expressions evaluate base then indices before any trap;
  pointer dereference evaluates the pointer before any trap.

### Error-value evaluation (function values and exceptions)

* **Function values and lambdas.** Evaluating a named function identifier
  yields a Copy function value `{invoke, env}` with a null environment and no
  allocation. Evaluating a lambda expression copies each captured Copy value
  into an immutable environment record (allocated only when the lambda has at
  least one capture; tracked process-lifetime storage) in first-occurrence
  capture order, then yields a function value whose target is the hidden
  lambda function. Captures are snapshots: later changes to the outer binding
  do not affect the closure. A capture-free lambda allocates nothing.
* **Indirect calls.** `f(args...)` through a function value evaluates the
  argument expressions left-to-right exactly as a direct call, reads the
  function value (Copy; no move), and invokes its target with the explicit
  argument values followed by the closure captures; the result is the
  target's return value (or `void`). The target's ordinary argument/move/
  borrow/return rules apply, and an indirect call is a potential exception
  source: after it returns, pending-exception state is checked like a
  `may_throw` direct call.
* **`throw e;`** evaluates `e` once left-to-right to an `Error` value (moving
  a variable operand), snapshots the active Aegir frame stack at the throw
  point (innermost first, max 32 retained with true total), and transfers the
  value and snapshot into the pending exception state of the current thread.
  No other expression evaluation continues.
* **Exception propagation on expressions/calls.** Every evaluating call to a
  `may_throw` function (including an indirect call) and every `join`/`await`
  that re-raises a stored child exception is followed by a pending-exception
  check before its result is used for `?`, operators, field/index access,
  constructors, or assignment. If pending, all in-flight operand-stack values
  from the current expression are discarded and scoped cleanup executes before
  the catch or function unwind proceeds (§05.18, §07.9). Only already-scoped
  locals, parameters, and `defer` entries are owned cleanup targets; a
  temporary expression value not yet bound to a parameter or local is not
  retained across the throw (normal programs bind any drop-managed temporary
  they need to destroy directly into a local).
* **Thread/task boundaries.** A spawned or async target that ends with a
  pending exception stores the payload and frame snapshot on its handle; the
  child function does not trap. `join`/`await` re-raises the stored exception
  in the caller after joining, preserving its payload and throw-site
  backtrace; a `scope` exit joins tracked threads in spawn order and raises
  the first stored exception. A detached thread's uncaught exception traps
  `R0015` in that thread with its backtrace (§05.18, §05.20).
* **Traps remain distinct.** Division by zero (`R0001`), overflow/shift
  (`R0002`), call depth (`R0003`), thread creation (`R0004`), VM extern
  (`R0005`), contracts (`R0006`–`R0009`), bounds/assert/allocation
  (`R0010`–`R0013`), null pointer dereference/arithmetic (`R0014`), and
  uncaught exception (`R0015`) abort immediately per §08.2 and are never caught by `try`. A `try` catches only explicit
  `throw Error` values propagated from its body or callees (including
  re-raised child-thread errors).
