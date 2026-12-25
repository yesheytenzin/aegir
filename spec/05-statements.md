# Aegir M3 — Statements and Control Flow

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
* Statements after a `return`, `break`, `continue`, or `goto` in the same block
  are **unreachable**: they are still parsed and typechecked (so errors in
  them are reported) but are never executed. M1 has no unreachable-code
  diagnostic (the linter reports `W0102`).
* Variables declared in a block are fresh bindings each time the block is
  entered (including each `while` iteration); their move state starts unmoved.
  Moving an outer non-Copy variable in a nested block updates the outer
  binding's move state after the block. Borrow temporary lifetimes and
  lexical borrows created by reference locals are specified in §07.2; a
  lexical borrow ends when its binding's enclosing block exits.
* Values with a `drop` destructor run their destructor on block exit in
  reverse declaration order (production safety, §07.5, §07.9); M1 code
  without `drop` declarations has no implicit cleanup.

## §05.2 Local variable declarations

`Type name = expression;` is allowed only as a block item.

* **Declaration-time semantics:** evaluate the initializer `expression` first.
  The new variable `name` is **not** in scope in its own initializer (§03.6).
  Then bind `name` to the resulting value for the following statements in the
  block. A local's value never changes except by an assignment statement
  naming it.
* The initializer is mandatory (no default value, no uninitialized locals).
  The declared type must be a built-in non-`void` value type (including
  `f32`/`f64`), a user struct/enum type, fixed array, or reference type
  `&T`/`&mut T`; reference-containing aggregates track origin/lifetime (§07.2).
  Remaining disallowed reference positions (cast/constant/global/slot type
  arguments) are `E0327`. The initializer is checked against the declared type
  with no implicit conversion (`E0304`, integer literal range `E0317`, float
  literal range `E0353`; type errors in the declared type
  `E0303`/`E0319`). Reference-containing aggregate initializers must not
  store local-origin references into a binding that outlives them (`E0408`).
* **Reference locals:** for `&T r = init;` or `&mut T r = init;`, `init` MUST
  be either a borrow expression `&x`/`&mut x` of a non-reference local of type
  `T`, or (for shared `&T` only) a shared reference place of the exact same
  type (variable, shared-reference field/element/deref place with provable
  origin). A borrow initializer registers a **lexical borrow** on its target
  that stays active until the end of the enclosing lexical scope of `r`
  (§07.2); the target cannot be assigned, moved, or conflictingly borrowed
  during that scope, while reads through `&T` or reads/writes through `&mut T`
  are allowed. Copying a `&mut T` reference place into a local is `E0402` at
  the initializer. Any other reference initializer (for example a call result
  returning a reference) is `E0408` at the initializer start. A reference
  local binding itself cannot be assigned (`E0406`).
* The initializer is evaluated before the new binding enters scope. If the
  initializer is a non-Copy struct/enum variable/value, it is moved into the
  new local (§07.1); the new binding starts unmoved.
* Redeclaring a name already declared in the same block scope (including a
  parameter of the enclosing function at the top level of the body block) is
  `E0302`. Declaring the same name in a nested block is allowed shadowing and
  creates a distinct variable with fresh move state (§03.6).
* If the initializer traps, the variable is not bound and execution stops with
  the trap.

## §05.3 Assignment statements

`lvalue = expression;` is a statement, not an expression. The three lvalue
forms are:

1. **Local identifier** `x = e;` — target resolves in the value namespace to a
   local variable or parameter visible at that point. If not found: function/
   builtin name is `E0316`, otherwise `E0310` (both at the target identifier).
   A reference parameter or reference local binding cannot be assigned
   (`E0406` at the target). The target variable must not have any active
   borrow (`E0403` at the target). Assigning to a moved non-reference local is
   allowed and reinitializes it (its move state becomes unmoved).
2. **Field** `base.field = e;` where `base` is a local struct variable or a
   mutable-reference place (`&mut T` variable/field/index/deref path)
   auto-dereferenced to a struct.
   * `base` must resolve to a visible local/parameter or a valid mutable
     reference place (`E0310`/`E0316`); a moved base is `E0401` at the base
     identifier; assignment through a call-returned reference is `E0408`; a
     non-struct base (or reference to non-struct) is `E0322` at the field
     token; an unknown field is `E0320` at the field token.
   * Writing through a shared `&T` reference is `E0404` at the target start;
     writing through `&mut T` is allowed.
   * Writing a field of a direct local struct requires the base variable to
     have no active borrow (`E0403` at the target start); writing through a
     `&mut` reference place requires no conflicting active borrow on the
     reference holder (`E0402` at the base identifier).
   * Nested struct/enum and reference-typed field chains are allowed; the
     lvalue target names `base.field` and the final field is assigned in place.
     Storing a reference-containing RHS through a reference-typed base or into
     an outer binding is `E0408` (§07.2); `&mut` fields consume capabilities.
3. **Dereference** `*r = e;` where `r` is a local reference variable or a
   reference-typed field/element/deref place.
   * `r` must evaluate to a mutable reference (`E0329` if not a reference,
     `E0310`/`E0316` if unresolved, `E0404` if shared); a moved base is
     `E0401` defensively; assignment through a call-returned reference is
     `E0408`; an active borrow on a direct reference variable binding is
     `E0402` at the target start.
   * Writing through shared `&T` is `E0404` at the target start (`*` token);
     writing through `&mut T` is allowed and writes the pointed-to value.
   * The target value type is the reference base type; assigning a struct/enum
     value moves the RHS into the pointee and the pointee becomes the new
     owned value. Storing a reference-containing value through a dereference
     target is `E0408` (§07.2).

The RHS is checked against the target's declared/inner type with `E0311` for
type mismatch, `E0317` for an integer literal out of range, and `E0353` for a
floating-point literal out of range. No implicit conversion is performed. For a non-Copy struct/enum RHS variable, the
RHS is moved (§07.1).

**Evaluation order:** the target place is resolved first (no user-visible
effect); then evaluate the right-hand expression to a value; if it traps,
nothing is stored and execution stops; otherwise store the value in the
target. For a field target, the base struct is modified in place; for a
dereference target, the pointed-to value is replaced. Assignment produces no
value and is not an expression. `x = y = 1;` is a syntax error (`E0202`,
expected `;` at the second `=`), `(x) = 1;` is a syntax error (`E0202`,
expected `;` after `(x)`). Self-assignment `x = x;` is valid (for a struct it
consumes and reinitializes the same binding with no observable change);
`p.x = p.y;` is valid when the types match.

**Compound assignment.** `lvalue += e;`, `lvalue -= e;`, `lvalue *= e;`,
`lvalue /= e;`, `lvalue %= e;`, `lvalue &= e;`, `lvalue |= e;`,
`lvalue ^= e;`, `lvalue <<= e;`, and `lvalue >>= e;` are statement forms. The
target is resolved first and must have an integer type (`i32`, `i64`, `u32`,
`u64`) or a floating-point type (`f32`, `f64`); otherwise `E0314` is reported
at the compound operator. A float target permits only `+=`, `-=`, `*=`, and
`/=`; `%=`, `&=`, `|=`, `^=`, `<<=`, and `>>=` with a float target are
`E0314`. The RHS is checked against that same target type with mismatch code
`E0314` at the operator token (literal range errors remain `E0317` for
integers and `E0353` for floats). Semantics evaluate the RHS once, read the
current target value, apply the operation, and store the result:

* for integer arithmetic (`+`, `-`, `*`, `/`, `%`): signed overflow `R0002`,
  division/modulo by zero `R0001`, unsigned wrapping; for bitwise/shift
  (`&`, `|`, `^`, `<<`, `>>`): never trap except shift-count `R0002`;
* for `f32`/`f64` (`+`, `-`, `*`, `/`): IEEE round-to-nearest-even arithmetic
  of §04.6, never trapping (IEEE infinity/NaN/negative zero results are
  stored normally).

For field, index, and dereference targets the place (base, index, or
reference) is evaluated once; an index target evaluates the index, then the
RHS, then checks bounds (`R0010`) before storing. No `++`/`--` operators exist.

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
  `E0317`). For example `1 + 2;` is valid, `4294967295;` is `E0317`. An
  untyped float expression is checked against `f64` (`UntypedFloat` defaults
  to `f64`; an out-of-range literal is `E0353`), so `1.5;` is valid `f64`.
* Discarding a non-Copy struct/enum value expression (e.g. a bare variable
  `p;`) consumes/moves it from its binding (§07.1).
* A `Thread`-typed expression statement (for example `spawn worker();` or a
  bare `Thread` variable) is rejected with `E0331` at the expression start:
  bind the handle and call `join`/`detach` (§10.1).
* Evaluation follows §04.1; a trap in the expression stops execution.

## §05.5 Empty statement

`;` is the empty statement. It has no effect and always succeeds. It is a
valid statement anywhere a statement is allowed, including as the unbraced
body of `if`/`else`/`while`/`for`/`loop` (`while (cond) ;` is a busy-wait loop
that repeatedly evaluates `cond`). `do` always requires a `block` body, so
`do ; while (cond);` is `E0202` (expected `{`).

## §05.6 `if` statements

`if (condition) then_statement [ else else_statement ]`

* Evaluate `condition` (left-to-right per §04.1); its type must be `bool`
  (`E0307` otherwise, no truthiness). If evaluation traps, the statement stops.
* If the condition is `true`, execute `then_statement` and skip any `else`
  statement. If the condition is `false`, execute `else_statement` if present;
  otherwise do nothing.
* Statements are executed as defined in this section; a non-block statement
  body cannot contain a declaration (`E0204`, §02.7). Wrap locals in `{ }`.
* **Move state across `if`:** the condition is evaluated once; each branch is
  checked starting from the move state after the condition. After the `if`
  statement, a variable is considered moved if it was moved in either the
  `then` branch or the `else` branch (or absent `else`); thus a variable moved
  in one branch must be reinitialized (assignment) before use after the `if`.
  Temporary borrows created in the condition end before either branch runs.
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
* **Ownership in loops:** the loop rule of §07.3 applies to every loop form:
  a non-Copy value declared outside the loop MUST NOT be moved in the loop
  condition or body (whether used by value, passed to a function, returned, or
  discarded), even if it is reassigned later in the body; a move attempt
  reports `E0401` at the moving expression ("cannot move outer value inside
  loop"). Variables declared inside the loop body are fresh each iteration and
  may be moved. After the loop, move state of outer variables is
  conservatively restored to its state before the loop (assignments inside a
  possibly-zero-iteration loop do not make a previously moved outer value
  usable after the loop). Temporary borrows in the condition end before the
  body executes; borrows inside the body end with their
  expression/statement. See §07.3.
* **Loop contracts (M3):** a `while` statement may carry `invariant` and
  `decreases` clauses between its condition and body (`§13.3`). On entry,
  before the first condition test, all invariants and decreases measures are
  evaluated in source order (invariants must be `true`, measures must be
  `>= 0`); after each normal body completion or `continue`, before the next
  condition test, invariants and measures are re-evaluated (measures must
  strictly decrease). A false invariant traps `R0008`; a negative or
  non-decreasing measure traps `R0009`. `break` exits without the post-body
  step check.
* A `while` statement may be prefixed with a loop label `name:` for labeled
  `break`/`continue` (§05.8). `for`, `loop`, and `do ... while` are defined in
  §05.13, §05.15, and §05.16. `while` and `for` support `invariant`/`decreases`
  clauses; clauses on `loop`/`do` are rejected with `E0355` (§05.15–§05.16).

## §05.8 `break` and `continue`, and loop labels

`break;` and `continue;` target the innermost lexically enclosing loop of any
of the four forms (`while`, `for`, `loop`, `do ... while`):

* `break;` terminates execution of that loop and continues with the statement
  after it. `continue;` terminates the current iteration, skipping the rest of
  the body, and jumps to the loop's next-iteration point: the condition of
  `while`/`do`, the step of `for` (then its condition), or the top of `loop`.
* A loop statement may carry a label: `name: while (...)`, `name: for (...)`,
  `name: loop ...`, or `name: do { ... } while (...);` where `name` is an
  ordinary identifier (contextual, not a keyword). The loop label is visible
  only within the labeled loop's body (including nested blocks and nested
  loops) for `break`/`continue`. Labels on sibling (non-nested) loops may be
  reused; a label that duplicates an enclosing active loop label is `E0354` at
  the inner label identifier.
* `break name;` and `continue name;` target the enclosing labeled loop with
  that identifier, skipping any inner loops. If no enclosing loop has that
  label (including when outside all loops) the jump is `E0354` at the label
  identifier. Only a label immediately before `while`, `for`, `loop`, or `do`
  is a loop label; any label before another statement is a general statement
  label (`§05.18`) and is not a `break`/`continue` target (naming it in
  `break`/`continue` is `E0354`).
* An **unlabeled** `break`/`continue` is valid only if it appears lexically
  inside the body of at least one loop (including nested `if`/blocks there).
  Outside all loops it is `E0309` at the keyword (for example directly in a
  function body or under only an `if`).
* `break`/`continue` do not cross function boundaries, and they cannot appear
  in a loop condition because conditions are expressions, not statements.
* Both statements always transfer control when executed; they never trap.
  Leaving a loop via `break`, `continue`, or a labeled jump to an outer loop
  runs deferred statements and destructors for all exited block/loop scopes in
  reverse registration order (§05.17, §07.9).

## §05.9 `return` statements

`return;` or `return expression;`

* `return;` (no expression) is valid only in a function declared with return
  type `void`. In a non-`void` function it is `E0308` at the `return` keyword.
* `return expression;` is valid only in a non-`void` function and the
  expression is checked against the function's declared return type
  (`E0308` at the expression start for a type mismatch; `E0317` for an integer
  literal out of range). In a `void` function, `return expression;` is `E0308`
  at the `return` keyword even if the expression itself has type `void`.
  A reference return requires an externally-originated reference place; an
  aggregate return containing references requires no local-origin references
  (`E0408` at the expression start, §07.2).
* **Execution:** evaluate the expression (if present) left-to-right per §04.1;
  capture the return value (`result`) if any; if evaluation traps, execution
  stops and the function does not return. Otherwise check `ensures` clauses
  (§13.2), run all active deferred statements and destructors for exited
  scopes in reverse registration order (§05.17, §07.9), leave the current
  function immediately, discarding remaining statements, and yield the captured
  value (for non-`void`) to the caller.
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
| `throw e;` | **true** (always transfers control) |
| `try { B } catch (e) { C }` | **true** iff `guarantees_return(B)` and `guarantees_return(C)` are both true |
| `Block { items... }` | **true** iff at least one block item `S_i` in the block has `guarantees_return(S_i) == true` |
| `if (c) T else E` | **true** iff both `T` and `E` exist and `guarantees_return(T)` and `guarantees_return(E)` are true |
| `if (c) T` (no `else`) | **false** |
| `while (c) B` | **false** (always; even `while (true)` is not analyzed) |
| `loop B` | **false** (always; even `loop { return x; }` is not analyzed) |
| `do B while (c)` | **false** (always; even a body that always returns is not analyzed) |
| `match (e) { P => B, ... }` | **true** iff there is at least one arm and every arm body `B` satisfies `guarantees_return(B) == true` (match is exhaustive; this conservative rule also applies to arms with guards, since all arms return regardless of which is selected) |
| `LabeledStmt` (`label: S`) | `guarantees_return(S)` (a label does not change structured return analysis) |
| `goto label;` | **false** |
| `LocalDecl`, `AssignStmt`, `ExprStmt`, `EmptyStmt`, `break`, `continue`, `defer` | **false** |

A non-`void` function body is a `Block`; it MUST satisfy
`guarantees_return(body) == true`. Consequences and examples:

* `i32 f() { if (c) { return 1; } else { return 2; } }` — **valid**.
* `i32 f() { if (c) { return 1; } }` — `E0312`.
* `i32 f() { if (c) return 1; else return 2; }` — **valid** (unbraced return
  statements guarantee return).
* `i32 f() { while (true) { return 1; } }` — `E0312` (while never guarantees).
* `i32 f() { loop { return 1; } }` and `i32 f() { do { return 1; } while (false); }`
  — `E0312` (the new loop forms are not analyzed either; add a `return` after
  the loop).
* `i32 f() { return 1; i32 x = 2; }` — **valid**; the unreachable declaration
  after `return` is allowed and typechecked, and the block guarantees return
  because a `return` appears in it.
* `i32 f() { { return 1; } }` — **valid** (the nested block guarantees return;
  a block containing that block is a block item that guarantees return).
* `void f() { }` — **valid** (`void` has no guaranteed-return requirement; a
  `void` function may use `return;` early).
* `i32 f(E e) { match (e) { E::A => { return 1; } E::B => { return 2; } } }` —
  **valid** (all arms guarantee return); if one arm falls through, `E0312`.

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
| invalid operand type for compound assignment | `E0314` |
| non-bool condition | `E0307` |
| unlabeled `break`/`continue` outside any loop body | `E0309` |
| duplicate/conflicting general or loop label, unknown/ambiguous `goto` target, or unknown labeled `break`/`continue` target | `E0354` |
| loop contract clause on `loop`/`do ... while` | `E0355` |
| invalid `goto` (jumps into a nested scope, bypasses/re-enters a local/constant/defer declaration, or `goto` inside a `defer` body via `E0357`) | `E0361` |
| invalid `defer` placement, control transfer out of defer body, or non-Copy outer reference in defer | `E0357` |
| invalid return form/type | `E0308` |
| missing guaranteed return | `E0312` |
| integer literal out of range | `E0317` |
| floating-point literal out of range | `E0353` |
| unknown field / missing field / not struct | `E0320` / `E0321` / `E0322` |
| invalid enum variant / invalid cast | `E0323` / `E0324` |
| non-exhaustive match / invalid match | `E0325` / `E0326` |
| match arm type mismatch | `E0356` |
| reference type outside allowed parameter/local/return/field/payload/array/generic positions / invalid field/payload type / invalid deref | `E0327` / `E0328` / `E0329` |
| use of moved value / borrow conflict / assignment to borrowed value | `E0401` / `E0402` / `E0403` |
| mutation through immutable ref / invalid borrow target / assign reference / move out of borrowed content / reference lifetime | `E0404` / `E0405` / `E0406` / `E0407` / `E0408` |

## §05.12 Match statements

`match (scrutinee) { pattern [if guard] => statement ... }` is a statement
whose scrutinee MUST be an expression of enum, bool, or integer type (§03.9,
§04.14, §03.4). It evaluates no value and produces none. Patterns are `_`
(wildcard), bool literals, integer literals (optionally negated), and
`Enum::Variant(payload bindings)`; each arm may carry a bool guard `if expr`
that is evaluated after payload bindings are bound and falls through to the
next arm when false (§03.9, §04.14). Arm bodies execute as ordinary statements;
the matched arm's payload bindings are fresh local variables scoped to that
arm's guard and body. Move state after the match is the union of moves
performed in any arm (conservatively: a variable is moved after the match if
it was moved in at least one arm, even though only one arm executes at
runtime).

When the scrutinee is a directly-named local variable and some arm binds a
drop-managed payload, the match takes ownership: the variable is moved
(`E0401` on later use), the matched arm owns the bound payloads, and each is
destroyed at the end of that arm unless moved out. If the matched arm binds no
drop-managed payload, the scrutinee is destroyed whole when the match is left.
A temporary scrutinee of a drop-managed type is always owned this way (§07.9).
A guard may read the bindings but not move them (`E0401`), and a move of an
outer variable in a guard counts as moved in every later arm.

Any other directly-named local variable scrutinee is shared-borrowed for arm
checking/execution, so it cannot be assigned or mutably borrowed inside an
arm. A non-identifier scrutinee expression is evaluated once. If its type
contains no reference, the borrows made while evaluating it end there;
otherwise the borrows its references came from last until the end of the match,
so `match (vec_ref[T](&v, i))` keeps `v` borrowed while a payload reference can
be used. An arm that binds no reference does not hold them: its guard and body
may change `v`. The match owns such a temporary, so an arm may bind a `&mut`
payload from it. `break`/`continue` inside an
arm apply to an enclosing `while`/`for`, if any; `return` returns from the
function. Exhaustiveness over unguarded arms is guaranteed statically (§03.9)
so there is no runtime "no arm matched" trap. A match expression (§03.9)
shares these matching and guard rules but yields a typed value and uses
comma-separated expression arms.

## §05.13 `for` statements

`for (init; condition; step) body` executes as follows:

1. `init` is either an empty `;` or a local declaration `Type name = expr;`
   evaluated once in a fresh scope that encloses the condition, step, and
   body. The declared variable is visible in all three and disappears after
   the loop.
2. Before each iteration, `condition` (required, type `bool`, else `E0307`)
   is evaluated; `false` exits the loop normally.
3. The body statement executes. `break` exits the loop; `continue` jumps to
   the step (not the condition). `return` returns from the enclosing function.
   `break`/`continue` inside a `for` are accepted exactly like inside
   `while`; outside any loop they are `E0309`.
4. `step`, when present, is either an lvalue assignment (`i = i + 1` or
   `i += 1`, no semicolon) or an expression statement expression (e.g. `f()`); it is
   executed after each body/continue and before the next condition check.
   Its moves/borrows follow ordinary assignment/expression rules.

A `for` statement may be prefixed with a loop label `name:` whose scope is the
loop body and which is the target of `break name;`/`continue name;` (§05.8);
`break`/`continue` inside a labeled inner loop may target an enclosing labeled
`for`.

**Loop contracts on `for` (M6):** a `for` statement may carry zero or more
`invariant <expr>;`/`decreases <expr>;` clauses after its header `)` and
before its body statement, with the same expression fragment, types
(`invariant` bool, `decreases` integer), visibility (parameters, the `for`
initializer variable, and locals visible at the `for` statement, including
block constants in their enclosing scope), trap codes (`R0008` at the
`invariant` keyword, `R0009` at the `decreases` keyword), and default
all-clause source-order evaluation as `while` (§13.3):

1. Execute `init` once in the fresh loop scope.
2. **Entry check (before the first condition test):** evaluate all loop
   clauses in source order; each `invariant` MUST be `true` and each
   `decreases` measure MUST be `>= 0` and is recorded as the previous measure.
   Entry checks execute even if the condition is initially `false`.
3. Before each iteration, evaluate `condition`.
4. Execute the body. `break` targeting this loop exits to after the loop
   without running post-iteration clause checks; `return`/`?` exit the
   function and run deferred/destructor cleanup according to §05.9/§05.17.
5. After normal body completion, or after `continue` (which jumps to the
   `step`), execute `step` when present.
6. **Post-iteration check (before the next condition test):** evaluate all
   loop clauses in source order; each `invariant` MUST be `true` and each
   `decreases` measure MUST be `>= 0` and strictly less than the previously
   recorded measure, then becomes the recorded measure. Then go to step 3.
7. Leaving via `break`, condition false, or loop exhaustion runs the exited
   `for` scope's deferred statements and destructors (including the initializer
   variable's destructor, if any) in reverse registration order.

Move rules treat a `for` like a `while`: an outer non-Copy variable cannot be
moved in the initializer/condition/step/body (`E0401`); the initializer
variable itself is scoped to the loop and fresh. Guaranteed-return analysis
treats a `for` statement as never guaranteeing return (like `while`), even
with a constant condition (`E0312` if it is the only statement in a non-void
function).

## §05.14 `unchecked` blocks

`unchecked "annotation" { statement* }` is a statement form (grammar
`unchecked_stmt`). It introduces a nested lexical block scope exactly like
`{ ... }` (locals declared inside end at its closing brace and are dropped in
reverse order), may appear anywhere a statement is permitted (including as the
bodied statement of `if`/`while`/`for`/match arms and nested inside another
`unchecked`), and does not change control-flow guarantees (`return` inside
guarantees a return of the enclosing function).

* The annotation is a string literal immediately after `unchecked`; its
  decoded byte length MUST be non-zero and MUST NOT contain a NUL or other
  non-printable control byte,
  otherwise `E0350` is reported at the string literal.
* The annotation documents the invariant/proof that justifies entering the
  unchecked boundary, or references an approved waiver as
  `waiver: <id>` matching `spec/unchecked-waivers.toml` (§07.11).
* Safe code cannot enter unchecked behavior implicitly: the `unchecked`
  keyword and annotation are explicit syntax, every site is lexically
  discoverable, and `aegir audit` reports all sites (§17.9). Runtime checks
  inside generated bytecode/C are never disabled by an `unchecked` block.
* The raw slot operations `buf_reserve`, `buf_free`, `slot_load`, `slot_store`,
  `slot_get_opt` and `slot_try_push` are permitted only inside a lexically
  enclosing `unchecked` block (`E0368` outside, §03.17).
* Raw pointer creation casts, dereferences, writes through `*mut T`, and
  pointer arithmetic are permitted only inside a lexically enclosing
  `unchecked` block (`E0368` outside, §03.22); slices, arrays, and all other
  checks remain safe and active inside/outside `unchecked`, and the block never
  disables runtime bounds, overflow, division, contract, or trap checks.
* Malformed `unchecked` syntax (missing string literal or block) is `E0202`.

## §05.15 `loop` statements

`[label:] loop body_statement` (grammar `loop_stmt`) is an unconditional
infinite loop:

1. Execute `body_statement` repeatedly. There is no condition and no
   pre-test; the body always runs at least once unless the loop is never
   reached.
2. After a normal body completion (including `continue` targeting this loop or
   an unlabeled `continue` inside it), begin the next iteration immediately at
   step 1. `break` targeting this loop exits it and continues after the loop.
   `return` exits the function. A labeled `break`/`continue` targeting an
   enclosing outer loop exits/continues that outer loop after running exited
   scope destructors (§05.8, §07.5).

* `body_statement` is any `statement` (typically a block). A local declaration
  directly as the unbraced body is `E0204`; wrap locals in `{ }`.
* Each iteration creates fresh block-scope body locals with fresh move state
  and runs their destructors in reverse declaration order when the iteration
  exits by fall-through, `continue`, `break`, or a jump to an outer loop.
* **Ownership:** the loop rule of §07.3 applies: an outer non-Copy value MUST
  NOT be moved in the body (`E0401`), and outer move state is conservatively
  restored to its pre-loop state after the loop (for any code reachable after
  a `break`).
* **Contracts:** `loop` does not accept `invariant`/`decreases` clauses; an
  `invariant`/`decreases` token after `loop` is rejected with `E0355` at the
  clause keyword. Use a `while` or `for` loop when contracts are required.
* Guaranteed-return analysis treats `loop` as never guaranteeing return
  (`§05.10`, `E0312`).
* A `loop` statement may be labeled; label scope and `E0354` rules are in
  §05.8.

## §05.16 `do ... while` statements

`[label:] do block while ( condition ) ;` (grammar `do_stmt`) is a post-test
loop:

1. Execute the required `block` body once. The block introduces a fresh
   lexical scope for each iteration; locals declared in the body are not
   visible in the condition or after the loop, and their destructors run at
   the end of the body block on fall-through, `continue`, `break`, or return.
2. After normal body completion (including `continue`), evaluate `condition`;
   it must have type `bool` (`E0307` at the condition start otherwise). If it
   is `true`, go to step 1 and execute the body again. If it is `false`, exit
   the loop and continue after the `;`.
3. `break` targeting this loop exits immediately without evaluating the
   condition; `return` exits the function. `continue` targeting this loop jumps
   to step 2 (the condition evaluation). Labeled jumps follow §05.8.

* The body MUST be a `block` (`{ ... }`); a non-block body is `E0202` at the
  token where `{` is expected. A required semicolon terminates the statement
  (`do { } while (cond);`); a missing `while`, `(`, `)`, or `;` is `E0202`
  at the offending token.
* **Scoping and evaluation order:** the condition is evaluated in the scope
  enclosing the `do` statement (after the body block's scope has ended), so
  body-local names are not visible in it (`E0301` if referenced). The
  condition is evaluated at least once (after the first body execution).
* **Ownership:** the loop rule of §07.3 applies: an outer non-Copy value MUST
  NOT be moved in the body or condition (`E0401`), and outer move state is
  conservatively restored to its pre-loop state after the loop.
* **Contracts:** `do ... while` does not accept `invariant`/`decreases`
  clauses; an `invariant`/`decreases` token directly after `do` or after
  `while (condition)` is rejected with `E0355` at the clause keyword. Use a
  `while` or `for` loop when contracts are required.
* Guaranteed-return analysis treats `do ... while` as never guaranteeing
  return (`§05.10`, `E0312`), even though the body executes at least once.
* A `do ... while` statement may be labeled; label scope and `E0354` rules
  are in §05.8.

## §05.17 `defer` statements

`defer statement` (grammar `defer_stmt`) registers a deferred action for the
innermost enclosing lexical block scope. The `defer` keyword is reserved
(§01.5). A `defer` statement is valid only as a direct block item: directly
inside a function body block, nested `{ ... }` block, loop/do/if/else/match or
`unchecked` block. A `defer` in any unbraced control-flow body, match-arm
body, `for` initializer, or other statement position is `E0357` at the `defer`
keyword (`defer statement is only allowed directly in a block`). The deferred
body is a `statement`; use `defer { ... }` when locals or multiple statements
are required (a local declaration directly as the defer body is `E0204`).

**Registration and execution:**

* When control reaches a `defer` statement, its body is registered in the
  current block scope and is NOT evaluated or executed at that point. The
  registration order is the dynamic source/control-flow order in which the
  statement is reached.
* The innermost enclosing block scope exits on normal fall-through end of the
  block, `return`, `break`/`continue` leaving the block, `?` error
  propagation, or loop iteration end. On every such exit that continues
  program execution, all deferred bodies registered in exited scopes execute
  in **reverse registration order** (last registered runs first).
* Deferred bodies are interleaved with destructors of drop-managed locals by
  registration order: both locals with destructors (registered at their
  declaration) and `defer` statements (registered when reached) occupy the
  same scope-exit cleanup list, and the list executes last-registered-first.
  Thus a `defer` reached after a local declaration runs before that local's
  destructor, and one reached before it runs after that destructor.
* Nested scopes execute inner-scope cleanups before outer-scope cleanups:
  leaving multiple scopes (for example `return` from inside nested blocks, a
  labeled `break` to an outer loop, or `break`/`continue` across blocks)
  runs all active deferred bodies and destructors in reverse registration
  order, innermost scope first.
* Each loop iteration creates fresh state: a `defer` in a loop body block is
  registered on every iteration and executes at the end of that iteration
  (normal fall-through, `continue`, or `break`), before the next iteration.
  A deferred body registered in an outer block remains active across nested
  blocks/loops and executes when that outer block exits.
* On `return` (or `?` propagation), the return/error value is captured first;
  `ensures` clauses are checked; then all active deferred bodies and
  destructors run in reverse registration order; then the captured value is
  returned. A deferred body that the program executes cannot change the
  already-captured return value. On normal block exit (not a function return)
  cleanup runs immediately at block exit without checking `ensures`.
* Deferred bodies may reference variables visible at the `defer` statement and
  read their values at execution time (late binding): assignments or
  `defer` registration order that happen before scope exit are observed when
  the body runs. `defer` bodies may declare and use their own local variables
  inside `defer { ... }`; nested `defer` statements inside the deferred block
  are allowed and run when the deferred body's own block ends.
* **Traps:** a trap in normal code aborts execution immediately; registered
  deferred bodies and destructors are NOT run. A trap inside a deferred body
  likewise aborts immediately; remaining deferred bodies and destructors for
  that unwinding do NOT run. Traps are never catchable or unwound in Aegir.
* **Restrictions and diagnostics (`E0357`):**
  * A deferred body MUST NOT transfer control out of itself: `return`,
    `?`, `throw`, `try`/`catch`, `break`/`continue` targeting a loop outside
    the deferred body, or any `goto` is `E0357` at the control-transfer keyword
    (`return`/`break`/`continue`/`goto`/`throw`/`try`) or at the `?` token.
    `break`/`continue` that target a loop wholly defined inside the deferred
    body are allowed (for example a `while` loop inside `defer { ... }`);
    `goto` is rejected everywhere in a deferred body because deferred bodies
    are lowered at multiple exit sites, and normal fall-through of the deferred
    body simply completes the deferred action. Calling a `may_throw` function
    from a deferred body is also rejected (`E0369` at the callee, §05.18),
    keeping deferred cleanup non-throwing.
  * Because deferred bodies run later, a deferred body MUST NOT reference
    (read, assign, borrow, move, or pass) a non-Copy local variable or
    parameter declared outside the deferred body (structs/enums and other
    non-Copy owned values); such a reference is `E0357` at the referenced
    identifier. Copy-valued outer bindings (`bool`, integers, floats, `str`,
    `chan`/`mutex`/`atomic`, `buf`, fixed arrays of Copy scalars, references)
    are allowed; non-Copy locals declared inside the deferred body or inside
    an enclosing deferred body are allowed. This guarantees a deferred body
    cannot observe a moved or destroyed outer value.
  * All other type, name-resolution, borrow, and expression rules of ordinary
    statements apply when the deferred body is checked at its source position
    (`E0301`, `E0302`, `E0304`, `E0314`, `E0333` if it contains a contract
    clause, etc.). Type/move/borrow state changes made by a deferred body do
    not affect the move state of enclosing statements at registration time.
* `defer` does not guarantee return (`guarantees_return` is false), and a
  function still requires a structural `return` in non-void functions
  (`E0312`); a `return` inside a defer body is rejected as above.
* Implementation: lowering registers a LIFO cleanup entry alongside destructor
  entries and emits the deferred body (or guarded destructor call) inline at
  each structured exit point (block end, `break`/`continue`, `return`, `?`).
  No new bytecode opcode, bytecode format version, or runtime ABI change is
  introduced; VM, native C emitter, and reference interpreter share identical
  observable evaluation order and trap behavior.


## §05.18 `goto` statements and general statement labels

`goto label;` (grammar `goto_stmt`) transfers control within the enclosing
function to the statement carrying `label:`; `label: statement` (grammar
`labeled_stmt`) is a general statement label when the statement is not a loop
header (`§05.8`). Labels are contextual identifiers `label` written
`identifier ":"`; `goto` is a reserved keyword (`§01.5`).

* **Function-scoped target namespace:** labels do not cross function
  boundaries; a `goto` naming no label in its own function (including a label
  in another function) is `E0354` at the target identifier. General labels are
  unique across the entire function (including nested blocks/loops), and a
  general label MUST NOT share a name with any loop label in the function
  (either conflict is `E0354` at the later/conflicting label identifier).
  Loop labels on sibling loops may still reuse a name (`§05.8`); a `goto` whose
  name matches more than one loop label is ambiguous and is `E0354` at the
  target identifier. A label on a loop is both its loop label (for
  `break`/`continue`) and a `goto` target.
* **Labels do not introduce scopes or values:** `label: statement` executes
  `statement`; `label:` may precede any statement (including a block, `if`,
  `match`, `loop`, `return`, `goto`, empty `;`, or another label) but not a
  local/constant declaration (`E0204` at the declaration). A label on a loop
  targets the loop statement entry (including entry contract checks and, for
  `for`, its initializer); a label on a block targets entry to the block.
* **Scope entry rule:** a `goto` may jump to a label in the same lexical
  scope or an enclosing statement/block scope (exiting zero or more inner
  scopes), but MUST NOT jump into a nested block or control-flow body (an
  `if`/`else` arm, loop body, match arm, unchecked block, or defer body) or
  sideways between sibling scopes. Violations are `E0361` at the `goto`
  keyword. Thus `goto` from inside a loop/block to an outer label exits the
  inner scopes cleanly, while a target label inside such a scope is rejected.
* **Initialization/cleanup boundary rule:** within the label's target scope, a
  forward `goto` MUST NOT skip a direct local declaration, block constant, or
  `defer` statement, and a backward `goto` MUST NOT re-enter one (re-executing
  a declaration in the same scope would overwrite a live drop-managed local or
  bypass mandatory initialization, and re-registering a `defer` would duplicate
  cleanup). Both are `E0361` at the `goto` keyword. Declarations inside nested
  scopes that are skipped are never initialized; declarations inside scopes
  that are exited via `goto` are cleaned normally.
* **Cleanup on jumps:** leaving scopes via `goto` runs all active `defer`
  bodies and destructors for every exited block/loop/`for`-initializer scope in
  reverse registration order, exactly like `break`/`continue`/`return` cleanup
  (`§05.17`, `§07.9`), before control reaches the target label. Cleanup of
  scopes that remain active at the target is not run. A `goto` that stays
  within the same scope runs no cleanup. A trap during cleanup aborts without
  running remaining cleanups.
* **Ownership and moves:** `goto` does not introduce new syntax for
  ownership; ordinary move/borrow rules apply on the checked path. A
  backward `goto` (target textually/lexically before the jump, including a
  jump to an enclosing label on a loop or enclosing statement) forms a cycle;
  like a loop (`§07.3`), a non-Copy variable declared before/at the target
  MUST NOT be moved in any statement of the cycle (`E0401` at the moving
  expression, detail "cannot move outer value across a backward goto") and
  outer move state after the target is conservatively preserved. Variables
  declared inside exited scopes are fresh on each entry and may be moved.
  Borrows active at a target remain active; the linear borrow conflict rules
  (`E0402`–`E0407`) apply at each statement.
* **`defer` interaction:** any `goto` inside a deferred body is `E0357` at
  the `goto` keyword (`§05.17`); labels inside a deferred body cannot be
  targeted from outside because the defer body is a nested scope. A `goto`
  outside cannot jump over a `defer` in its target scope (the boundary rule
  rejects it), but jumping out of scopes whose registered defers then run
  them as cleanup.
* **Contracts and guaranteed return:** `goto` is not analyzed by guaranteed
  return (`§05.10`): a `goto` statement is `false`; a labeled statement
  (`label: S`) has the return guarantee of `S`. Contract clauses remain
  attached to loops/functions and are not affected by labels; jumping into a
  labeled loop entry re-evaluates its entry contract checks, and jumping out
  of a contracted loop via `goto` skips post-iteration checks like `break`.
  `goto` never traps itself.
* **Bootstrap subset:** `goto` and general statement labels are excluded from
  `bootstrap/` (`spec/bootstrap.md` §19): the bootstrap lexer reserves `goto`
  and the parser rejects `goto`/general labels as outside the subset.

### `throw` and `try`/`catch` statements

`throw expression;` and `try { ... } catch (name) { ... }` are explicit typed
exception statements over the prelude `Error` enum (§03.22, §02.18).

* **`throw e;`** evaluates `e` once to an `Error` value and transfers it as
  the thread's pending exception; it never continues to the next statement.
  It consumes a variable operand under ordinary move rules
  (`E0401`/`E0402` apply). A non-`Error` operand is `E0369` at the operand.
  `throw` is a terminator for guaranteed return (§05.10) and unreachable-code
  analysis (statements after it in the same block are still parsed/checked
  but never execute).
* **`try { B } catch (e) { C }`** executes `B`. If `B` (or any call transitively
  invoked from `B`) executes `throw`, unwinding:
  1. discards in-flight operand/dynamic expression state for the unwound
     frames;
  2. runs every deferred body and drop-managed local/parameter destructor in
     scopes exited between the throw point and the `try` boundary (and, for
     propagation past the function, all remaining scopes up to the function
     body) in reverse registration order, innermost scope first (§07.9,
     §05.17); `ensures` clauses of exited functions are NOT run on exceptional
     exit;
  3. binds the thrown `Error` by value to `e` in a fresh catch-block scope
     (the catch body may move `e`, match it, or rethrow it);
  4. executes `C`. After `C` completes normally, execution continues after the
     `try` statement. No catch runs when `B` completes normally or transfers
     control with `return`/`break`/`continue`/`?` (those run normal cleanup).
* **Nesting and loops.** A throw targets the innermost lexically enclosing
  `try` in the same function; otherwise it unwinds the current function to
  its caller (after scoped cleanup) and continues searching callers' active
  `try` scopes. A `try` may appear inside loops, branches, blocks, and match
  arms; a caught throw returns control to the containing loop (a `continue`
  or `break` inside the try body still transfers normally after cleanup). A
  throw in a catch body propagates to an outer `try` or function boundary.
* **Calling a throwing function.** A function is statically `may_throw` if
  it contains `throw` anywhere or calls a `may_throw` function (conservative:
  a throw fully handled by an inner `try` still marks the enclosing function
  for propagation checks, though it returns normally). Every call to such a
  function checks pending-exception state immediately after return; no other
  opcode/trap is catchable.
* **Cleanup must not throw.** `throw`/`try` statements are rejected inside
  `defer` bodies (`E0357` at their keyword) and destructor bodies (`E0369` at
  the statement keyword); additionally, a `defer` or `drop` body may not call
  a `may_throw` function (`E0369` at the callee). This makes cleanup total;
  contract expressions already reject calls (`E0333`).
* **Function boundaries and threads.** Each thread and async task has
  independent pending-exception state and lexical `try` scopes. If an
  exception leaves a spawned/async target, the runtime stores the `Error`
  payload and the throw-site frame snapshot on its thread handle rather than
  trapping immediately; `join(handle)`/`await(handle)` then re-raises the
  stored exception in the joining/awaiting thread (deterministically, after
  the child has completed), where an enclosing `try`/`catch` may handle it or
  it continues unwinding toward `main`. A scoped `spawn` thread joins at
  `scope` exit in spawn order and the first stored child exception (in spawn
  order) is raised after all tracked threads are joined; if the scope body is
  already unwinding, its exception takes precedence and child exceptions are
  discarded. `detach(handle)` does not join; an uncaught exception in a
  detached thread traps `R0015` from that child thread. If an exception reaches
  the outer `main` boundary without a matching `catch`, all scoped cleanup runs
  and the runtime emits `runtime error[R0015]: uncaught exception` (exit 101,
  §08.2) followed by the structured throw-site frame lines
  (`  at <file>:<line>:<col> in <func>`, innermost first, capped at 32, then
  `  ... <N> more frames` when deeper). The frame snapshot captured at the
  original `throw` is preserved across join/await/scope propagation; a catch
  consumes the exception and its snapshot, and a new `throw` captures a fresh
  snapshot.
* **Backtrace capture.** At `throw`, the runtime captures up to 32 active
  Aegir frames (innermost first) plus the true activation total. The snapshot
  is carried with the pending/thread-stored exception and reported only if the
  exception is uncaught at `main` or in a detached thread; caught exceptions
  report nothing. Ordinary traps keep their own frame reports (§08.2).
* **Traps are not exceptions.** `assert`, arithmetic/division/shift traps,
  bounds/string/allocation traps, contract traps (`R0006`–`R0009`), and
  recursion depth remain uncatchable process-aborting traps; they do not run
  pending `defer`/drop cleanup. Only explicit `throw` values are caught.

## §05.20 `scope` statements

`scope { ... }` is a statement whose body is a block. During evaluation,
every `spawn f(args...)` evaluated lexically inside the body is registered
with that scope frame (innermost scope wins); arguments may include
`&T`/`&mut T` borrows of locals declared outside the scope when `T` is Share,
with those borrows held by the borrow checker until the scope body exits.
On normal exit and on any early transfer (`return`, `break`, `continue`, `?`)
the body's drops/`defer` cleanups run first, then every still-unjoined scoped
thread is joined in spawn order, then enclosing cleanups continue. If one or
more scoped threads ended with a pending typed exception, scope exit completes
all joins and raises the first stored exception in spawn order (preserving its
payload and throw-site backtrace) in the enclosing thread; an exception already
unwinding out of the scope body takes precedence and discards child
exceptions. `detach` inside a scope is `E0331`; borrowing a local declared
inside the scope or a non-Share type is `E0331`/`E0332`; nesting depth > 64 is
`E0205`.
`async` tasks are not scoped. See §10.9.

## §05.21 `select` statements

`select { arm... }` is a statement with arms
`chan_recv(c, &mut v) => statement`, `chan_send(c, value) => statement`,
`chan_closed(c) => statement`, or `default => statement` (optional commas
between arms). All non-default arm actions are evaluated once left-to-right
before blocking; readiness and deterministic cyclic fairness use a per-program
runtime cursor; closed-empty recv arms are not ready (use `chan_closed`),
closed channels with buffered messages are recv-ready, send arms require an
open channel with capacity, and `default` is selected only when no other arm
is ready. Invalid/empty/duplicate-default arms are `E0372`; action type errors
use `E0306`/`E0305`/`E0342`. See §10.8.
