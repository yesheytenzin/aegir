# Aegir M0 — Statements and Control Flow

This section defines statement execution, scoping effects, assignment,
control-flow transfer, and the guaranteed-return rule. Typing is in §03.

## §05.1 Blocks

A block is `{` followed by zero or more block items and `}`.

* A block introduces a new lexical scope (§03.6). A local declared in the block
  is visible to subsequent block items in the same block and to nested blocks,
  and ceases to exist when the block exits.
* Block items execute in source order. If an item transfers control (`return`,
  `break`, or `continue`), later items in that block are not executed.
* If a block has no control transfer, control continues with the next item
  after the block.
* Statements after a `return`, `break`, or `continue` in the same block are
  **unreachable**: they are still parsed and typechecked (so errors in them are
  reported) but are never executed. M0 has no unreachable-code diagnostic.
* There are no destructors or cleanup actions on block exit in M0 (§07).

## §05.2 Local variable declarations

`Type name = expression;` is allowed only as a block item.

* **Declaration-time semantics:** evaluate the initializer `expression` first.
  The new variable `name` is **not** in scope in its own initializer (§03.6).
  Then bind `name` to the resulting value for the following statements in the
  block. A local's value never changes except by an assignment statement
  naming it.
* The initializer is mandatory (no default value, no uninitialized locals).
  The declared type must be a built-in non-`void` type; the initializer is
  checked against it with no implicit conversion (`E0304`, literal range
  `E0317`; type errors in the declared type `E0303`/`E0319`).
* Redeclaring a name already declared in the same block scope (including a
  parameter of the enclosing function at the top level of the body block) is
  `E0302`. Declaring the same name in a nested block is allowed shadowing and
  creates a distinct variable (§03.6).
* If the initializer traps, the variable is not bound and execution stops with
  the trap.

## §05.3 Assignment statements

`identifier = expression;` is a statement, not an expression.

* The target `identifier` is resolved in the value namespace: it MUST name a
  local variable or parameter visible at that point (parameters are ordinary
  mutable locals, §06.4).
  * If no such local is visible: if the name is a top-level function or builtin
    name, report `E0316`; otherwise report `E0310` (assignment to undeclared
    variable). Both at the target identifier.
  * A local variable named the same as a function shadows the function for
    value lookup and is a valid assignment target.
* The right-hand side is checked against the target variable's declared type
  with `E0311` for non-integer mismatch and `E0317` for an integer literal out
  of range. No implicit conversion is performed. The declared type of a
  variable never changes; assigning a value of another declared type requires
  a distinct variable (casts do not exist in M0).
* **Evaluation order:** evaluate the right-hand expression to a value; if it
  traps, nothing is stored and execution stops; otherwise store the value in
  the target variable. The value stored is exactly the evaluated value
  (for `str`, the immutable byte-sequence value).
* Assignment produces no value and is not an expression. `x = y = 1;` is a
  syntax error (`E0202`, expected `;` at the second `=`) and `(x) = 1;` is a
  syntax error (`E0202`, expected `;` after `(x)`). Compound assignment
  operators do not exist; `x += 1;` lexes as `x`, `+`, `=`, ... and is a
  syntax error.
* Self-assignment `x = x;` is valid and has no effect.

## §05.4 Expression statements

`expression;` evaluates the expression and discards its value.

* Any expression is permitted if it is well-typed; the result is ignored.
  Typical uses are calls to `void` builtins/functions (`print_nl();`) or calls
  whose result is intentionally discarded.
* A `void` expression (a call to a `void` function) is allowed as the whole
  expression statement and nowhere else. Using it as a value is rejected by
  the context's mismatch code (§03.4).
* An untyped integer expression in an expression statement is checked against
  `i32` (`Untyped` defaults to `i32`; a literal outside `i32` range is
  `E0317`). For example `1 + 2;` is valid, `4294967295;` is `E0317`.
* Evaluation follows §04.1; a trap in the expression stops execution.

## §05.5 Empty statement

`;` is the empty statement. It has no effect and always succeeds. It is a
valid statement anywhere a statement is allowed, including as the unbraced
body of `if`/`else`/`while` (`while (cond) ;` is a busy-wait loop that
repeatedly evaluates `cond`).

## §05.6 `if` statements

`if (condition) then_statement [ else else_statement ]`

* Evaluate `condition` (left-to-right per §04.1); its type must be `bool`
  (`E0307` otherwise, no truthiness). If evaluation traps, the statement stops.
* If the condition is `true`, execute `then_statement` and skip any `else`
  statement. If the condition is `false`, execute `else_statement` if present;
  otherwise do nothing.
* Statements are executed as defined in this section; a non-block statement
  body cannot contain a declaration (`E0204`, §02.7). Wrap locals in `{ }`.
* **Dangling else:** `else` binds to the nearest unmatched `if` (grammar in
  §02.3). For example, in
  `if (a) if (b) print_i32(1); else print_i32(2);` the `else` belongs to
  `if (b)`. Use braces to associate an `else` with an outer `if`.
* `else if` chains are parsed as `else` followed by another `if` statement.

## §05.7 `while` statements

`while (condition) body_statement`

Execution:

1. Evaluate `condition`; it must have type `bool` (`E0307` otherwise).
2. If it is `false`, exit the loop and continue after the loop.
3. If it is `true`, execute `body_statement`.
4. After the body completes normally (including after a `continue`), go to
   step 1 and evaluate the condition again. A `break` in the body exits the
   loop immediately; a `return` exits the function immediately.

* The condition is re-evaluated on every iteration, including after
  `continue`. It is evaluated at least once (it is a pre-test loop), so
  `while (false) { ... }` never executes its body.
* A non-block body cannot be a declaration (`E0204`).
* M0 has no `for`, `do ... while`, loop labels, or `else` clause on loops.

## §05.8 `break` and `continue`

* `break;` terminates execution of the **innermost lexically enclosing
  `while` statement** and continues with the statement after that `while`.
* `continue;` terminates the current iteration of the **innermost lexically
  enclosing `while` statement**: control jumps to the loop's condition
  evaluation (step 1 of §05.7), skipping the remainder of the loop body.
* A `break` or `continue` is valid only if it appears lexically inside the body
  of at least one `while` statement (including inside nested `if` statements
  and blocks within that body). It is a compile-time error `E0309` at the
  keyword otherwise: this includes `break`/`continue` directly in a function
  body with no enclosing loop, and in a function body where the only enclosing
  construct is an `if`.
* `break`/`continue` do not cross function boundaries (nested functions do not
  exist in M0), and they cannot appear in a loop condition because conditions
  are expressions, not statements.
* Both statements always transfer control when executed; they never trap.

## §05.9 `return` statements

`return;` or `return expression;`

* `return;` (no expression) is valid only in a function declared with return
  type `void`. In a non-`void` function it is `E0308` at the `return` keyword.
* `return expression;` is valid only in a non-`void` function and the
  expression is checked against the function's declared return type
  (`E0308` at the expression start for a type mismatch; `E0317` for an integer
  literal out of range). In a `void` function, `return expression;` is `E0308`
  at the `return` keyword even if the expression itself has type `void`.
* **Execution:** evaluate the expression (if present) left-to-right per §04.1;
  if it traps, execution stops and the function does not return. Otherwise
  leave the current function immediately, discarding its remaining statements
  and locals, and yield the value (for non-`void`) to the caller.
* In a `void` function, reaching the end of the body without executing a
  `return;` returns normally with no value. `return;` may be used for an early
  exit.
* `main` is a non-`void` function returning `i32`; returning from `main`
  yields the program exit status as defined in §06.5. A `return` value of
  `main` has no special clamping beyond the low-8-bit rule in §06.5.

## §05.10 Guaranteed return analysis

Every function with a non-`void` return type (including `main`) MUST have a
body that **guarantees return**: every execution path through the body reaches
a `return expression;` statement before falling off the end. This is a static,
conservative, structural check performed after the body typechecks; a violation
reports `E0312` at the closing `}` of the function body.

The predicate `guarantees_return(S)` for a statement `S` is defined exactly as:

| Statement `S` | `guarantees_return(S)` |
|---|---|
| `return expression;` | **true** |
| `Block { items... }` | **true** iff at least one block item `S_i` in the block has `guarantees_return(S_i) == true` |
| `if (c) T else E` | **true** iff both `T` and `E` exist and `guarantees_return(T)` and `guarantees_return(E)` are true |
| `if (c) T` (no `else`) | **false** |
| `while (c) B` | **false** (always; even `while (true)` is not analyzed) |
| `LocalDecl`, `AssignStmt`, `ExprStmt`, `EmptyStmt`, `break`, `continue` | **false** |

A non-`void` function body is a `Block`; it MUST satisfy
`guarantees_return(body) == true`. Consequences and examples:

* `i32 f() { if (c) { return 1; } else { return 2; } }` — **valid**.
* `i32 f() { if (c) { return 1; } }` — `E0312`.
* `i32 f() { if (c) return 1; else return 2; }` — **valid** (unbraced return
  statements guarantee return).
* `i32 f() { while (true) { return 1; } }` — `E0312` (while never guarantees).
* `i32 f() { return 1; i32 x = 2; }` — **valid**; the unreachable declaration
  after `return` is allowed and typechecked, and the block guarantees return
  because a `return` appears in it.
* `i32 f() { { return 1; } }` — **valid** (the nested block guarantees return;
  a block containing that block is a block item that guarantees return).
* `void f() { }` — **valid** (`void` has no guaranteed-return requirement; a
  `void` function may use `return;` early).

The analysis is purely structural and does not consider constant conditions,
reachability, or whether a `return` is itself unreachable after an earlier
transfer statement.

## §05.11 Statement diagnostics summary

| Condition | Code |
|---|---|
| local declaration as unbraced `if`/`while` body, global var, nested function, bodyless function | `E0204` |
| missing `;`, missing `=`, missing `(`/`)`/`{`/`}`, bad declaration syntax | `E0202` |
| missing expression where one is required | `E0203` |
| duplicate local in same block / parameter redeclared in body top level | `E0302` |
| unknown type in declaration | `E0303` |
| `void` as local/param type | `E0319` |
| initializer type mismatch | `E0304` |
| assignment target undeclared | `E0310` |
| assignment target is a function/builtin (unshadowed) | `E0316` |
| assignment type mismatch | `E0311` |
| non-bool condition | `E0307` |
| `break`/`continue` outside a `while` body | `E0309` |
| invalid return form/type | `E0308` |
| missing guaranteed return | `E0312` |
| integer literal out of range | `E0317` |
