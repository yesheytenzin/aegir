# Aegir M0 — Types and Type Checking

This section defines the type universe, typing rules, literal contextual
typing, scopes, and name resolution. All types are **explicit** in
declarations; there is no type inference for bindings and no implicit numeric
conversion anywhere.

## §03.1 Type universe

The only types in M0 are the seven built-in types:

| Type | Kind | Values |
|---|---|---|
| `void` | no-value return type | none; valid only as a function return type |
| `bool` | boolean | `true`, `false` |
| `i32` | signed 32-bit integer | −2,147,483,648 .. 2,147,483,647 |
| `i64` | signed 64-bit integer | −9,223,372,036,854,775,808 .. 9,223,372,036,854,775,807 |
| `u32` | unsigned 32-bit integer | 0 .. 4,294,967,295 |
| `u64` | unsigned 64-bit integer | 0 .. 18,446,744,073,709,551,615 |
| `str` | immutable byte string | byte sequence of length 0 .. 65,535 in M0 |

* All four integer types have two's-complement representation when stored and
  when passed to functions. Arithmetic semantics are defined in §04.6 (signed
  overflow traps; unsigned arithmetic wraps modulo 2^N).
* There are no user-defined types, type aliases, arrays, slices, pointers,
  references, generics, floats, characters, `Option`/`Result`, or function
  types in M0.
* There are no implicit conversions between any types, including between
  integer types of different widths or signedness. `i32` and `i64` are
  distinct types; a value of one is never automatically converted to the
  other.
* There is no truthiness: only `bool` is accepted where a condition or logical
  operand is required. Integers, `str`, and `void` are never implicitly bool.

## §03.2 Built-in function signatures

Seven builtin functions are predeclared in the function namespace (§06.6):

| Name | Parameters | Return |
|---|---|---|
| `print_i32` | `i32` | `void` |
| `print_i64` | `i64` | `void` |
| `print_u32` | `u32` | `void` |
| `print_u64` | `u64` | `void` |
| `print_str` | `str` | `void` |
| `print_bool` | `bool` | `void` |
| `print_nl` | none | `void` |

Their observable behavior is in §04.4 and §04.10. Builtins are functions, not
values: they cannot be assigned, passed, or used as expressions except as the
callee of a `call_expr`.

## §03.3 Typing rules and untyped integer literals

An integer literal token has no intrinsic width or signedness. During type
checking, expressions are typed by two mutually recursive functions:

* `synth(e)` returns either a real type, the pseudo-type **`IntLit(n)`** for an
  untyped integer literal expression with mathematical value `n`, or
  **`Untyped`** for a composite expression made only of untyped integer
  literals (such as `1 + 2`), or reports the indicated diagnostic.
* `check(e, T, C)` checks `e` against an expected real type `T`, reporting
  diagnostic `C` (supplied by the context) for a non-integer type mismatch and
  `E0317` for an integer literal value outside `T`'s range.

`IntLit(n)` and `Untyped` are **not** real types: they MUST NOT appear as the
type of a variable, parameter, return value, or argument after checking. Every
expression that reaches an observable position (initializer, assignment,
argument, return, condition, expression statement) is resolved to a real type
by `synth`/`check`; an `Untyped` expression in an expression statement defaults
to `i32` (§03.4).

### Literal and unary rules

1. **Integer literal token** with decoded value `n` (`0 ≤ n ≤ 2^64−1`):
   `synth = IntLit(n)`.
2. **Parenthesized** `( e )`: same `synth`/`check` as `e` (parentheses only
   group).
3. **Unary `-`**:
   * If `synth(operand)` is `IntLit(n)`, the result is `IntLit(-n)`
     (mathematically, no wrapping; `- -1` is `IntLit(1)` and
     `-9223372036854775808` is `IntLit(-9223372036854775808)`).
   * If `synth(operand)` is `Untyped`, the result is `Untyped`.
   * If `synth(operand)` is `i32` or `i64`, the result is that same type.
   * Otherwise (including `u32`, `u64`, `bool`, `str`, `void`) the rule fails
     at the `-` token with `E0314` (invalid operand type for operator).
4. **Unary `!`**: `check(operand, bool, E0314)`; result `bool`.
5. **Variable reference** `identifier`: resolve to the innermost visible local
   or parameter (§03.6). If found, `synth` is its declared type. If not found:
   * if the name is a top-level function or builtin, report `E0316` at the
     identifier (function name cannot be used as a variable/value);
   * otherwise report `E0301` at the identifier (unknown identifier).
6. **Call** `identifier ( arguments )`: resolve the callee name in the
   function namespace (user functions + builtins). If not found, `E0318` at
   the callee identifier. Check the argument count against the signature; a
   mismatch is `E0305` at the callee identifier. For each argument in source
   order, `check(arg, parameter_type, E0306)` at that argument (an integer
   literal outside the parameter type's range yields `E0317` at the literal
   instead of `E0306`). `synth` of the call is the declared return type, which
   may be `void`.

### Binary operator rules

For every binary operator, operands are typed left-to-right (the diagnostics
for the left operand are reported before the right operand's). Let `A` and `B`
be `synth(lhs)` and `synth(rhs)` after recursing into them.

**Integer unification** `unify_int(A, B)` is used by arithmetic, relational,
and equality operators on integer operands:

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

**Arithmetic `+ - * / %`**:
`unify_int(synth(lhs), synth(rhs))`; if it succeeds with real type `T`, the
result is `T`; if both operands are untyped (`IntLit`/`Untyped`), the result is
`Untyped`. Both operands MUST be integer types of the same type after
resolution; anything else is `E0314` at the operator.

**Relational `< <= > >=`**:
`unify_int(synth(lhs), synth(rhs))`; both operands MUST be integers (not
bool, not str). If the unified result is `Untyped`, both operands are
additionally checked as `i32` (a literal outside `i32` range reports `E0317` at
that literal). Result: `bool`.

**Equality `== !=`**:
* `bool == bool`, `bool != bool`: result `bool`.
* Integer operands: `unify_int(synth(lhs), synth(rhs))`; if both are untyped,
  both are checked as `i32` (`E0317` if out of range); result `bool`.
* `bool` vs integer (or any other mixed pair), `str` vs anything (including
  `str` — string equality is deferred), `void` vs anything, or any pair not
  listed: `E0314` at the operator.

**Logical `&& ||`**:
`check(lhs, bool, E0314)`; `check(rhs, bool, E0314)`; result `bool`. Evaluation
short-circuits per §04.8.

### `check(e, T, C)` rule

1. If `synth(e)` is `IntLit(n)`:
   * if `T` is an integer type: succeed iff `min(T) ≤ n ≤ max(T)`, else
     `E0317` at the start of `e`;
   * otherwise (T is `bool`, `str`, or `void`): report `C` at the start of `e`.
2. If `synth(e)` is `Untyped`:
   * if `T` is an integer type: recursively push `T` down into the untyped
     expression:
     * `( inner )`: `check(inner, T, C)`;
     * binary arithmetic `a op b`: `check(a, T, C)` then `check(b, T, C)`;
     * unary `-`: `T` MUST be `i32` or `i64` (else `E0314` at `-`), then
       `check(operand, T, C)`;
     * any other untyped form cannot occur (literals are `IntLit`).
     On success the expression has type `T`.
   * otherwise report `C` at the start of `e`.
3. If `synth(e)` is a real type `S`: succeed iff `S = T`, else report `C` at
   the start of `e`. In particular a `void` call used where a value of type `T`
   is required reports `C` (or `E0306`/`E0308`/`E0311`/`E0304`/`E0307` as
   supplied by the context; `E0314` as an operator operand).
4. `C` is never used for range errors: integer-literal range errors are always
   `E0317` at the literal token.

Examples (all valid): `i32 x = 1 + 2;` checks `1+2` against `i32`;
`i64 y = 3; u64 z = 18446744073709551615;` literals check against their
declared types; `i32 a = 1; i64 b = a + 2;` is **invalid** (`a + 2` types to
`i32`, then initializer `i64` vs `i32` reports `E0304` at `a + 2`);
`-2147483648` is a valid `i32`, `2147483648` as `i32` is `E0317`;
`u32 m = -1;` is `E0317`.

## §03.4 Statement and declaration typing

The following contexts supply the expected type and the mismatch code:

| Construct | Requirement | Diagnostic |
|---|---|---|
| local declaration `T x = e;` | `T` must name a built-in type and MUST NOT be `void`; `check(e, T, E0304)` | `E0303` unknown type (at type), `E0319` void type (at type), `E0304` initializer mismatch, `E0317` literal range; duplicate name `E0302` at `x` |
| assignment `x = e;` | `x` must resolve to a visible local/parameter; `check(e, type(x), E0311)` | `E0310` undeclared target, `E0316` function name target, `E0311` mismatch, `E0317` literal range |
| `return;` | allowed only in a `void` function | in a non-void function: `E0308` at `return` |
| `return e;` | allowed only in a non-void function; `check(e, return_type, E0308)` | in a `void` function: `E0308` at `return`; mismatch `E0308`; literal range `E0317` |
| `if (e)` / `while (e)` | `check(e, bool, E0307)` | `E0307` at the condition expression |
| expression statement `e;` | `synth(e)`; if result is `IntLit(n)` or `Untyped`, `check(e, i32, E0304)` (so `1 + 2;` is valid `i32`, and a literal > 2147483647 reports `E0317`); any real type or `void` is allowed and discarded | mismatch `E0304`; literal range `E0317` |
| binary arithmetic / relational / equality / logical | operand rules in §03.3 | `E0314` at operator; literal range `E0317` |
| call argument | `check(arg, param_type, E0306)` | `E0306`, or `E0317` for integer literal range |
| condition / logical operand / `!` operand | must be `bool` | `E0307` for conditions; `E0314` for `!`, `&&`, `||` operands |

A `void`-typed call may appear only as the whole expression of an expression
statement (e.g. `print_nl();`). Using a `void` expression in any other context
reports the context's mismatch code as described above.

## §03.5 Function signature rules

For each `function_decl` in source order:

1. Validate the return type: if it is an identifier that is not a built-in type
   keyword, report `E0303` at the type token. `void` is allowed as a return
   type for every function except `main` (§06.5). (Identifier type keywords are
   only the built-ins; user types do not exist in M0.)
2. Check the function name for duplicates against earlier top-level function
   declarations and against the seven builtin names. A duplicate is `E0302` at
   the second function's name token.
3. For each parameter left-to-right:
   * validate the parameter type: unknown type `E0303` at the type token;
     `void` parameter `E0319` at the type token;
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
2. **Local declarations** appear only as `block_item`s directly inside a
   block. A local variable's scope begins **after its declaration statement
   finishes** (i.e., at the next statement in the same block), not inside its
   own initializer. Therefore `i32 x = x + 1;` in a block where an outer `x`
   exists reads the outer `x`; with no outer `x` the initializer reports
   `E0301` (self-reference does not see the new binding). This guarantees no
   uninitialized local read.
3. **Duplicate declarations in the same scope are forbidden:** declaring a
   local with the same name as a parameter (at the top level of the body block)
   or as an earlier local in the same block is `E0302` at the second
   declaration's identifier. Duplicate parameters are `E0313` (§03.5).
4. **Shadowing in an inner scope is allowed:** a nested block may declare a
   local with the same name as a local or parameter in an enclosing scope. All
   references after the inner declaration resolve to the inner variable; after
   the inner block exits, the outer variable is visible again.
5. **Name resolution for value references** searches the innermost enclosing
   block scope outward to the function body scope. Parameters and locals live
   in this one value namespace. Top-level functions and builtins live in a
   separate **function namespace** and are **not** found by value lookup; a
   bare function name used where a value is required is `E0316` (unless a
   local with that name shadows it, in which case the local is found).
6. **Name resolution for calls** (`identifier (...)`) searches only the
   function namespace (builtins + top-level functions), never locals. A local
   variable named `print_nl` or `add` does not change what `print_nl(...)` or
   `add(...)` calls. A name that is not in the function namespace is `E0318`
   even if a local with that name exists.
7. **Types** live in a separate type namespace containing only the seven
   built-in type keywords. Any identifier in type position is `E0303` in M0.
8. There are no block-level function declarations; nested functions are
   `E0204`.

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

1. **Signature pass:** for each top-level function in source order: a)
   validate return type (`E0303`); b) duplicate function name (`E0302`);
   c) for each parameter left-to-right: validate type (`E0303`/`E0319`), then
   duplicate parameter (`E0313`). Note the token order is return type, function
   name, parameter types/names.
2. **Main check:** after all signatures are collected, require a function named
   `main` with return type `i32` and zero parameters (`E0315`; §06.5). Missing
   `main` is reported at line 1, column 1; a wrong signature is reported at the
   `main` identifier.
3. **Body pass:** for each function body in top-level source order, check the
   body block's statements top to bottom. Within a statement:
   * `Block`: check items in order.
   * `LocalDecl`: validate declared type (`E0303`/`E0319`), check duplicate
     name in the current block scope (`E0302`), then check the initializer with
     the variable not yet in scope (recursive expression checks), then
     `check(init, T, E0304)`, then insert the variable into the current scope.
   * `AssignStmt`: resolve the target identifier in the value namespace
     (`E0310` if not found; `E0316` if it is a function/builtin name and not
     shadowed by a local), then check the RHS with `check(rhs, type(x),
     E0311)`, then (no new errors) mark assignment valid. The target is checked
     before the RHS.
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
