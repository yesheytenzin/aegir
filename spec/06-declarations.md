# Aegir M2 — Declarations, Functions, and Entry Point

This section defines the top-level program structure, function declarations,
parameters, forward references, the entry point, and the predeclared builtins.

## §06.1 Compilation unit and module model

* One `.agr` source file is one module and one compilation unit. There are no
  imports, exports, package manifests, include files, or multiple-file builds
  in M1. Every top-level function and type in the file is visible to every
  other declaration in that file, regardless of order.
* The top level contains function/extern/drop definitions, non-extern
  function prototypes (§06.15), user type declarations (`struct_decl`,
  `enum_decl`), immutable module constants (`const_decl`, §06.13), and
  mutable module-scope globals (`global_decl`, §06.14). Blocks may also
  declare block-scope constants (`const_decl` as a `block_item`, §06.13).
  Legacy `type name = expr;` global syntax remains rejected (`E0204`, §02.7).
  Top-level statements and expressions are not allowed (`E0201`).
* No declaration is required to be "exported"; all functions, types, and
  module constants are visible across loaded modules in the single program
  namespace (§14.1). The only externally visible function is the entry point
  `main` (§06.5).

## §06.2 Function definitions

Syntax: `Type name ( [ Type param { , Type param } ] ) Block`

* `Type` is a built-in type keyword (`void`, `bool`, `i32`, `i64`, `u32`,
  `u64`, `f32`, `f64`, `str`), a user struct/enum type name, or a reference type
  `&T`/`&mut T` (allowed in return, parameter, and local positions; see
  §07.2). Unknown type identifiers are `E0303` at the type token; reference
  returns are subject to the non-escaping rules of §07.2 (`E0408` for escaping
  returns) and are rejected with `E0330` on `extern "C"`/exported functions.
* A function returns `void` or a value of one non-`void` type (built-in
  scalar/str or user struct/enum). Returning struct/enum moves the returned
  value (§07.1). The return type is fixed; there is no `auto`/inferred return
  type and no overloading.
* A function body is a block `{ ... }`. The closing `}` is not followed by a
  semicolon. A top-level bodyless non-extern declaration `i32 f();` is a
  prototype (§06.15); an `extern "C"` declaration without a body is an FFI
  declaration (§06.11), and a bodyless/nested function inside a block is
  `E0204` at the name identifier.
* Function names share one namespace with the builtin names and module
  constant names (§06.13). A function declared with the name of an earlier
  top-level function, module constant, or builtin name is `E0302` at the
  second occurrence of the name (for a user declaration and a builtin, the
  user declaration is the second occurrence).
* A function may call itself (recursion) and any other function in the file,
  including functions defined later (forward calls, §06.3). Recursion is
  unbounded statically; the runtime call-depth limit (§04.3, `R0003`) applies.
* Functions are not values: a function name cannot be assigned, passed as an
  argument, returned, or used as an expression (`E0316`). A call's callee is
  always an identifier resolved statically in the function namespace (`E0318`
  if unknown).
* Nested function definitions are not allowed (`E0204`).

## §06.3 Signature collection and forward calls

Type checking collects types and signatures before bodies:

0. **Type declaration pass:** collect all top-level struct/enum names, reject
   duplicates (`E0302`), resolve all fields/variants/payloads and enforce the
   Copy scalar field/payload rule and name uniqueness (§03.7, §03.9).
1. **Signature pass:** traverse top-level functions in source order and
   validate return types, names, parameter types, and parameter names
   (§03.5, §03.7). Record every function's signature and parameter list before
   checking any body.
2. **Prototype matching pass:** after all signatures are resolved, match
   each non-extern prototype to its unique body-defined function and verify
   return/parameter type equality (`E0359`, §06.15).
3. **Constant pass:** validate module constant types and names in source
   order, then evaluate initializers in source order (with dependency
   resolution and cycle detection), folding each constant to its value
   (§06.13, §03.7).
4. **Global pass:** validate module global types and names in source order,
   then evaluate each initializer as a compile-time constant expression in
   source order, folding its initial value before `main` runs (§06.14).
5. **Body pass:** traverse function bodies in source order and check each body
   with all top-level types, signatures, constants, and globals already
   visible.

Therefore:

* A function may call a function defined later in the same file and may use a
  struct/enum declared later in the same file (types are collected before
  function signatures in M1).
* Mutual recursion is allowed: `even` may call `odd` defined after it, and
  `odd` may call `even`.
* The order of function definitions has no effect on name resolution or
  semantics (other than diagnostic ordering for duplicate names/errors, which
  follows source order, §03.7).
* A call to a name with no top-level function or builtin definition is
  `E0318` at the callee identifier, regardless of whether a local variable has
  that name (calls never resolve to locals, §03.6).

Example with a forward call and mutual recursion:

```agr
i32 is_even(i32 n) {
    if (n == 0) {
        return 1;
    }
    return is_odd(n - 1);
}

i32 is_odd(i32 n) {
    if (n == 0) {
        return 0;
    }
    return is_even(n - 1);
}

i32 main() {
    print_bool(is_even(10) == 1);
    print_nl();
    return 0;
}
```

Expected stdout:

```text
true
```

## §06.4 Parameters

* A parameter is `Type name`, separated by commas; the list may be empty.
  There is no trailing comma allowed in M1 (`i32 f(i32 a,)` is a syntax error,
  `E0202`).
* At most **255** parameters are allowed per function; the 256th is `E0205`
  at its type token (§02.6).
* A parameter type of `void` is `E0319` at the `void` token. Parameter types
  may otherwise be any built-in non-`void` type; unknown type identifiers are
  `E0303`.
* Duplicate parameter names within one function are `E0313` at the second
  parameter's identifier.
* Parameters are passed **by value** for non-reference types. Each call
  evaluates arguments left-to-right and binds each parameter to the
  corresponding argument value before executing the body; non-Copy struct/enum
  arguments are moved from the caller's variable (§07.1). There is no implicit
  conversion at the call boundary (`E0306`, or `E0317` for an out-of-range
  integer literal).
* A reference parameter `&T` / `&mut T` is allowed where `T` is any non-void
  value type. It receives a borrowed view of a caller local (`&x`/`&mut x`),
  a copy of a shared reference local/parameter of matching type, or a reborrow
  of another reference parameter of matching type. Reference types are also
  allowed in local declarations (§05.2) and non-escaping returns (§06.2,
  §07.2); struct fields, enum payloads, cast targets, and generic type
  arguments reject them (`E0327`). `&T` is read-only; `&mut T` permits
  mutation of fields or `*r`; the borrow rules are in §07.2.
* Parameters are ordinary mutable local variables (as in M0; `mut` is only a
  reference keyword in M1): the body may assign to scalar/user-type parameters
  with `x = expression;` (§05.3). Assigning to a parameter does not affect the
  caller's variable. A reference parameter binding itself cannot be assigned
  (`E0406`).
* The parameters belong to the function body block's scope (§03.6): a local
  declaration directly in the body with a parameter's name is `E0302`;
  shadowing inside a nested block is allowed.
* Parameters are initialized before the body starts; there is no
  uninitialized-parameter state.

## §06.5 Entry point `main`

Every program MUST define the entry point with exactly this signature:

```agr
i32 main() { ... }
```

Requirements:

* A top-level defined function named `main` MUST exist. If absent (including
  an empty file or a file defining only other functions), report `E0315` at
  line 1, column 1, with a message indicating missing `main`. An `extern`
  declaration named `main` is not a definition and reports `E0315` at the
  `main` identifier.
* `main` MUST return `i32` and MUST take **zero** parameters. Any other
  signature (return `void`/`bool`/`i64`/`u32`/`u64`/`str`, or any parameter
  list, or unknown return type that otherwise passes signature syntax) is
  `E0315` at the `main` identifier. More precisely, signature-pass errors
  (`E0303` unknown return type, `E0302` duplicate, `E0313`, etc.) are reported
  first in source order; then the main check rejects a `main` whose resolved
  signature is not `i32 main()`. A `void main()` therefore reports `E0315`,
  not `E0319`.
* Because `main` returns `i32`, its body must guarantee return (§05.10);
  otherwise `E0312` at the body's closing `}`. `return;` in `main` is `E0308`.
* `main` is otherwise an ordinary function: it may be recursive, may call and
  be called by other functions (if declared/visible), and is subject to the
  runtime call-depth limit with itself as activation 1.
* **Process exit code:** when `main` returns an `i32` value `r`, the process
  exits normally with code `r & 0xFF` (the low 8 bits, as an unsigned value in
  `0..255`, following POSIX wait-status convention). Examples:
  * `return 0;` -> exit 0
  * `return 1;` -> exit 1
  * `return 256;` -> exit 0
  * `return -1;` -> exit 255
  * `return 2147483647;` -> exit 255
  This exit code is the process result only after successful compilation and
  execution; compile errors exit 1 and runtime traps exit 101 regardless of
  `main` (§08). Since 1/2/101 are also possible low-8-bit return values of a
  normal run, callers distinguish them by the absence of diagnostics/trap
  stderr and by stdout behavior.

## §06.6 Builtin functions

The runtime predeclares twenty-one functions in the function namespace. Their
signatures are in §03.2; print output semantics are in §04.4 and concurrency
semantics in §10.

| Builtin | Signature | Behavior |
|---|---|---|
| `print_i32` | `(i32) -> void` | write decimal signed 32-bit value to stdout |
| `print_i64` | `(i64) -> void` | write decimal signed 64-bit value to stdout |
| `print_u32` | `(u32) -> void` | write decimal unsigned 32-bit value to stdout |
| `print_u64` | `(u64) -> void` | write decimal unsigned 64-bit value to stdout |
| `print_str` | `(str) -> void` | write exact bytes of the string to stdout |
| `print_bool` | `(bool) -> void` | write `true` or `false` to stdout |
| `print_nl` | `() -> void` | write one LF (`0x0A`) to stdout |
| `chan_create` | `(i32) -> chan` | create bounded/unbounded `i64` channel |
| `chan_send` | `(chan, i64) -> bool` | block/send; false if closed |
| `chan_recv` | `(chan, &mut i64) -> bool` | block/receive; false when closed+drained |
| `chan_close` | `(chan) -> void` | close channel and wake waiters |
| `mutex_create` | `() -> mutex` | create unlocked OS mutex |
| `mutex_lock` | `(mutex) -> void` | acquire mutex |
| `mutex_unlock` | `(mutex) -> void` | release mutex |
| `atomic_create` | `(i64) -> atomic` | create seq_cst atomic i64 |
| `atomic_load` | `(atomic) -> i64` | seq_cst load |
| `atomic_store` | `(atomic, i64) -> void` | seq_cst store |
| `atomic_add` | `(atomic, i64) -> i64` | wrapping add; return previous value |
| `atomic_cas` | `(atomic, i64, i64) -> i64` | compare-and-swap; return observed value |
| `join` | `(Thread) -> void` | consume handle and wait for thread |
| `detach` | `(Thread) -> void` | consume handle and detach thread |

Rules:

* Builtins are not source declarations and cannot be redeclared: a top-level
  function with a builtin's name is `E0302` at its name token.
* Builtins are not values: using a builtin name as an expression or assignment
  target is `E0316`; assigning to a builtin name with a local of the same name
  absent is `E0316`.
* Calls to builtins check argument count (`E0305`), argument type (`E0306`),
  and literal range (`E0317`) like user functions. There are no implicit
  conversions: `print_i32(i64_value)` is `E0306`, `print_i32(2147483648)` is
  `E0317`, `print_bool(1)` is `E0306`, `print_nl(1)` is `E0305`.
* A local variable may have the same name as a builtin (it shadows the name in
  the value namespace only); calls `print_nl(...)` still resolve to the builtin
  in the function namespace (§03.6).
* Builtins do not create user activation frames and do not count toward the
  call-depth limit `R0003`.
* `join`/`detach` take a move-only `Thread` parameter: passing a `Thread`
  variable moves it (`E0401` on reuse). `chan_recv` takes a `&mut i64`
  parameter using the ordinary borrow rules (§07.2).

## §06.7 Declarations and diagnostics summary

| Condition | Code | Position |
|---|---|---|
| duplicate top-level function name or builtin name | `E0302` | second name token |
| duplicate parameter name | `E0313` | second parameter identifier |
| unknown type name in return/parameter type | `E0303` | type token |
| reference type outside parameter/local/return (field/payload/cast/type arg) | `E0327` | `&`/type token |
| reference escaping or unprovable reference-local initializer | `E0408` | expression/initializer start |
| reference to void or void parameter/local/field/payload | `E0319` | `void`/type token |
| uninhabited recursive aggregate cycle (infinite-size field/payload graph) | `E0328` | field/payload type token closing the cycle |
| duplicate type name/field/variant | `E0302` | second name token |
| `void` parameter type | `E0319` | `void` token |
| missing `main` | `E0315` | 1:1 |
| wrong `main` signature | `E0315` | `main` identifier |
| legacy global variable or nested function/prototype or block `global` | `E0204` | identifier/`global`/first token per §02.7 |
| invalid global declaration or use | `E0358` | type/initializer/referencing identifier per §06.14 |
| invalid non-extern function prototype (missing/mismatched/generic/contract) | `E0359` | prototype name identifier per §06.15 |
| invalid constant declaration or use | `E0352` | offending construct/type/constant/operator per §06.13 |
| nested function | `E0204` | identifier |
| too many parameters (>255) | `E0205` | 256th parameter's type token |
| more than one declaration with `main` name | `E0302` | second `main` identifier (later main-signature checks do not run) |
| non-`void` function missing guaranteed return | `E0312` | body closing `}` |

## §06.8 Struct declarations

Syntax: `struct Name { Type field; ... }` (§02.2).

* The name is a user type name in the type namespace; duplicate struct/enum
  names in the program are `E0302` at the second declaration's name token.
* A struct MUST have 1..16 fields (`E0205` at the 17th field's type token if
  more). Each field is `Type name;`; field names MUST be unique (`E0302` at the
  second duplicate field name).
* Field types MUST be built-in Copy scalars (`bool`, `i32`, `i64`, `u32`,
  `u64`, `f32`, `f64`, `str`), nested structs/enums, fixed arrays of those, or
  inhabited recursive aggregate types (cycles with a terminating enum base
  case such as `Option[T]::None`, using boxed pointer-sized layout per
  §03.1/§07.8); unknown names `E0303`; reference types `E0327`; `void`
  `E0319`; `Thread` `E0343`; uninhabited recursive aggregate cycles `E0328`;
  generic instantiation depth > 32 `E0343` (at the type token).
* A struct value is move-only (non-Copy). It is constructed with a struct
  literal (§03.9), fields are read/updated with `.` (`p.x`), and fields are
  Copy scalars. Passing/assigning/returning a struct value moves it.
* Struct literal rules (field uniqueness/order evaluation/errors) are in
  §03.9: fields may be listed in any order, must be complete and non-duplicate
  (`E0320`/`E0321`/`E0302`), and are evaluated in source order.

## §06.9 Enum declarations

Syntax: `enum Name { Variant, Variant(Type, ...), ... }` (§02.2).

* The name is a user type name sharing the user-type namespace with structs;
  duplicate type names are `E0302` at the second declaration's name.
* An enum MUST have 1..64 variants (`E0205` at the 65th variant's name token).
  Variant names MUST be unique (`E0302` at the second duplicate variant name).
* A variant has zero or more payload entries (parentheses with at least one
  `type`, at most 16, `E0205` at the 17th payload type token). Payload types
  MUST be built-in Copy scalars (`bool`, `i32`, `i64`, `u32`, `u64`, `f32`,
  `f64`, `str`), nested structs/enums, fixed arrays of those, or inhabited
  recursive aggregate types (at least one terminating enum variant in the
  cycle); unknown `E0303`; reference `E0327`; `void` `E0319`; uninhabited
  recursive cycles `E0328`; `Thread` `E0343`; instantiation depth `E0343`.
* Construct a value with `Name::Variant` (zero payload) or
  `Name::Variant(arg, ...)` (matching payload count/types; `E0323` unknown
  variant/non-enum type, `E0305` wrong argument count, `E0306`/`E0317` arg
  type/range). Enum values are move-only. Destructure with an exhaustive
  `match` statement (§03.9, §05.12): every variant must be covered (`E0325`
  missing at the `match` keyword; duplicate arm `E0326` at the variant;
  pattern enum mismatch/variant unknown `E0323`; binding arity mismatch
  `E0326` at the variant; duplicate binding `E0302`).

## §06.10 Updated declarations diagnostics summary

The M0 summary above remains normative for existing codes. M1 adds the
following declaration-related conditions (full registry in
`spec/diagnostics.md`):

| Condition | Code | Position |
|---|---|---|
| duplicate type name (struct/enum), duplicate struct field, duplicate enum variant, duplicate struct-literal field, duplicate match binding | `E0302` | second name token |
| unknown user type name anywhere in type position | `E0303` | type token |
| `void` local/parameter/field/payload or reference to `void` | `E0319` | type/`void` token |
| reference type outside parameter, local, or return positions | `E0327` | `&`/type token |
| uninhabited recursive aggregate cycle (infinite-size field/payload graph) | `E0328` | field/payload type token closing the cycle |
| struct/enum field/variant/payload limit exceeded | `E0205` | offending token |

## §06.11 Extern declarations (M2)

Syntax: `extern "C" Type name ( [ Type param { "," Type param } ] ) ;`
(an `extern "C"` declaration with a `{ ... }` body defines an exported
function, §11.4; the C ABI signature rules apply to both forms).
(grammar `extern_decl`). Only the `"C"` ABI is accepted in M2; other strings
are `E0330` at the string. The signature uses the same parameter-count limit
(255, `E0205`) and duplicate-parameter rule (`E0313`) as defined functions.
The return/parameter type restrictions, name namespace rules, `main`
restriction, native-only execution, and safety contract are specified in
`spec/ffi.md` §11. In summary: `extern` declarations share the top-level
function namespace (duplicate/builtin name `E0302`), may be called like
ordinary functions with `E0305`/`E0306` checking, are allowed only at top
level (block `extern` is `E0204`), and reject non-C-compatible signature types
(`str`, references, handles, `Thread`, enums, `void` parameters) with `E0330`.
A bodyless non-extern prototype remains `E0204`.

## §06.12 Generic declarations and imports

* `struct Name[P1, ...] { ... }`, `enum Name[P1, ...] { ... }`, and
  `Type name[P1, ...](params) { ... }` declare templates with at most 8 type
  parameters (`E0205` at the 9th name); duplicate type parameters are `E0302`.
  Type parameter identifiers are in scope only in that declaration's types and
  body. `extern` functions cannot be generic (`E0202` at `[`). Generic structs
  and enums are instantiated at use sites with `Name[Arg1, ...]`; type
  arguments must match the declared parameter count exactly (`E0342`).
* Imports (`import a;`, `import a::b;`) are top-level declarations parsed
  before/among declarations and resolved by the front end before semantic
  analysis (§14.1). All declarations from imported modules share the single
  program namespace; duplicate top-level names across modules are `E0302`.
* The prelude module is auto-imported for every compilation when available
  and provides `Option[T]`, `Result[T, E]`, and their predicate/unwrap helpers
  (§14.2). An explicit `import prelude;` is harmless; importing the same
  module twice loads it once.

## §06.13 Module and block-scope constants

Syntax: `const NAME : Type = expression ;` (`const_decl`, §02.11). A constant
declaration is either a top-level item or a `block_item` directly inside a
block. It is a declaration, not a statement: an unbraced `if`/`else`/`while`/
`for`/match-arm body containing `const` is `E0204` at `const`, and a `for`
initializer accepts only a `local_decl` (`E0202` at `const`). Constants are
immutable compile-time declarations; they are not runtime storage and are
folded into literal values at every use.

* **Type:** the type is mandatory and must resolve to `bool`, `i32`, `i64`,
  `u32`, `u64`, or `str`. Unknown names are `E0303`; `void` is `E0319`;
  references `&T`/`&mut T` are `E0327`; any other resolved type (array,
  struct, enum, handle) is `E0352` at the type's first token.
* **Module constant names:** top-level constant names share one namespace with
  functions and builtins. A duplicate name is `E0302` at the second
  declaration's name token (in program/source order across all loaded modules,
  §14.1). A local variable or block constant may shadow a module constant in
  value position inside its scope (§03.6).
* **Block constant names:** a block constant lives in the value namespace and
  is lexically scoped from its declaration to the end of the enclosing block.
  It may shadow a module constant, an outer block constant, or a local
  variable/parameter in an enclosing scope; nested blocks may shadow it in
  turn. Declaring a block constant with the same name as a parameter, local,
  or earlier block constant in the same block scope is `E0302` at the second
  name token. Unlike module constants, block constants do not share the
  top-level function namespace: a block constant may reuse a function/builtin
  name in value position (calls still resolve only the function namespace,
  §03.6). A block constant is not exported and is not part of a package
  interface descriptor.
* **Initializer type:** `check(init, Type, E0304)` — the initializer must have
  exactly the declared type; integer literals are range-checked with `E0317`.
* **Allowed constant expressions:** integer/bool/string literals,
  parenthesized expressions, references to other constants, unary `-`, `!`,
  `~`, binary `+ - * / %`, `& | ^ << >>`, comparisons `< <= > >= == !=`,
  short-circuit logical `&& ||`, and integer/bool casts `as` (§04.21). No
  other forms are constant expressions: calls (including builtins), field
  access, indexing, array literals, struct literals/enum constructors,
  borrows, dereference, `?`, and `spawn` are rejected with `E0352` at the
  construct's first token (a call reports at its callee identifier; a
  dereference reports at `*`). String constants support literals/other
  constants and `==`/`!=` only. Local variables and parameters are not
  constant expressions: referencing one in any constant initializer is
  `E0352` at the identifier. A block constant may reference any module
  constant (including imported ones, in any order) and any block constant
  visible at that point: earlier declarations in the same block and
  constants in enclosing blocks.
* **Evaluation and ordering:**
  * Module constants are validated and evaluated in source order after type
    declarations and function signatures, with recursive on-demand dependency
    resolution, so module constants may reference each other in any order
    (including forward and imported references). Referencing a module
    constant currently being evaluated is a cycle: `E0352` at the referencing
    identifier ("cyclic constant declaration"); self-reference is the same
    cycle (`const X: i32 = X;`). Dependency chains deeper than 256 report
    `E0352`.
  * Block constants are validated and evaluated at their declaration point in
    source order during the function body pass, after all module constants are
    available. A block constant's own name is in scope in its initializer, so
    self-reference is a cycle `E0352` at the referencing identifier and it
    shadows any same-named enclosing binding in its initializer. Forward
    references to a later block constant in the same block are not allowed:
    the name is not yet in scope, so it resolves to a visible outer/module
    binding of that name if one exists, otherwise `E0301` (or `E0316` when it
    names a function/builtin) at the identifier. Dependency chains deeper
    than 256 report `E0352`.
  * A block constant declaration produces no runtime code and has no
    per-iteration or per-call initialization effect when placed inside a loop
    or nested block; each textual declaration is evaluated once at compile
    time and folded at its uses.
* **Constant arithmetic:** operations follow the exact runtime semantics of
  §04.5–§04.8, §04.12, and §04.20: signed `i32`/`i64` overflow, division or
  modulo by zero, signed `min / -1` and `min % -1`, and out-of-range shift
  counts are compile-time errors `E0352` at the operator (or `-`/`~`) token;
  unsigned arithmetic wraps; bitwise/shift bit semantics and casts match
  runtime; logical `&&`/`||` short-circuit so an unevaluated operand does not
  trigger a trap; `==`/`!=` compare decoded string bytes byte-wise. Traps
  never become runtime traps because evaluation happens at compile time.
* **Use:** a module constant name in value position resolves after locals and
  block constants are searched (§03.6); a block constant resolves by lexical
  scope (innermost enclosing block outward) before module constants. A
  constant reference is a Copy value whose `str` value is copied, never moved,
  and it has no address (borrowing a constant is `E0405` at `&`; dereferencing
  one is `E0329`; assigning one is `E0352` at the target identifier; using a
  constant as a callee is `E0318` unless a function of that name exists, since
  callees resolve only in the function namespace). Constants may be used in
  conditions, arguments, initializers, struct fields, array indices, and loop
  clauses exactly like literals.
* **Contracts:** module constants of type `bool` or integer may be used in
  function contract clauses (`requires`/`ensures`) and loop clauses
  (`invariant`/`decreases`); `str` constants in contracts are `E0333`
  (§13). Function contract clauses are checked before the function body, so
  block constants are not visible there; only module constants, parameters,
  `result`, and `old(...)` may be referenced. Loop clauses are checked in the
  enclosing block scope during the body pass, so block constants declared
  earlier in that block (or an enclosing block) are visible under the same
  `bool`/integer rule (`str` block constants in loop clauses are `E0333`).
* **Representation/backends:** the program/bytecode module contains no
  constant records and block constants emit no bytecode instructions; every
  reference is lowered to the corresponding literal push (`i32`/`i64`/`u32`/
  `u64`, `bool`, or `str` table entry), so VM, native C, reference
  interpreter, optimizer, analyzer, and verifier observe only literals.
  Package interface descriptors include module constant names, types, and
  initializer source text so module constant changes invalidate dependents;
  block constants are local and absent from package interfaces.
* **Visibility/modules:** module constants follow the same flat namespace as
  all other module declarations: every loaded module's constants are visible
  to every other module (including entry and stdlib/prelude), there is no
  `pub`/visibility modifier, and duplicate names across modules are `E0302`.
  Block constants are visible only within their containing block in one
  function body; no mutable globals or hidden global state are introduced.
* **Bootstrap:** module and block constants, mutable module globals, and
  non-extern prototypes are outside the `spec/bootstrap.md` §19.1 subset; the
  host compiler accepts them and the self-hosted subset compiler rejects them
  cleanly (non-zero exit/diagnostic).
* **Remaining deferred declarations:** the accepted mutable-global form is
  deliberately restricted to explicit `global NAME: Type = expr;`
  declarations of `bool`/integer scalars with compile-time constant
  initializers and sequentially consistent atomic access (§06.14). Runtime
  initializer evaluation/order, `str`/float/aggregate/handle/array global
  types, global borrows/pointers, and generic or contract-bearing prototypes
  remain deferred (`deferred.globals_ext` in `spec/features.toml`), because
  they require aggregate synchronization/drop interaction, explicit runtime
  initialization-order rules, and generic-proto monomorphization semantics.
  Legacy `type name = expr;` globals remain `E0204`.


## §06.14 Module-scope global variables

Syntax: `global NAME : Type = expression ;` (`global_decl`, §02.11). A
`global` declaration is a top-level item only; `global` is a reserved keyword
(§01.5). A `global` inside a block, as an unbraced body, or in any statement
position is `E0204` at `global`. Legacy `type name = expr;`/`type name;`
top-level forms remain `E0204` at the identifier.

* **Type:** the type is mandatory and must resolve to one of the atomic Copy
  scalars `bool`, `i32`, `i64`, `u32`, `u64`. Unknown names are `E0303`;
  `void` is `E0319`; reference types are `E0327`; any other resolved type
  (`f32`/`f64`, `str`, structs, enums, arrays, handles) is `E0358` at the
  type's first token.
* **Initializer / initialization model:** the initializer must be a
  compile-time constant expression of exactly the declared type, using the
  same operator/literal/module-constant rules as §06.13/§04.21 (literals,
  parentheses, unary `-`/`!`/`~`, arithmetic/bitwise/shift/comparison/logical
  operators, `as` casts, and references to module constants in any order,
  including imported constants). Calls (including builtins), field access,
  indexing, array/struct/enum constructors, borrows, dereferences, `?`,
  `spawn`, local/parameter references, and **references to any mutable global**
  (self, earlier, or later) are rejected with `E0358` at the offending
  construct/identifier. Initializer type mismatch is `E0304`; literal range is
  `E0317`; compile-time arithmetic/shift traps are `E0358` at the operator
  (unsigned arithmetic wraps, signed overflow and division/modulo by zero are
  errors, matching §06.13). Each initial value is folded at compile time and
  installed in its global storage before `main` starts. There is no runtime
  top-level initializer code, no cross-global initialization dependency, and
  no observable declaration-order effect on initial values; source order only
  determines diagnostic order and the global table index.
* **Names / visibility:** global names share the single top-level value
  namespace with functions, prototypes, externs, module constants, and
  builtins; a duplicate or builtin collision is `E0302` at the second
  declaration's name. Globals are visible to every loaded module and all
  functions regardless of declaration order or imports (flat program
  namespace, §14.1); there is no visibility modifier. Locals, parameters, and
  block constants may shadow a global from their scope (value lookup prefers
  the innermost lexical local/block constant, then module constants, then
  globals); a block constant referencing a global in its initializer is
  `E0352`, and a global name used in a function contract clause is `E0333`.
* **Use and mutability:** a global in value position reads its current value;
  it may be the target of `=` or compound assignment (`+=`, `-=`, `*=`, `/=`,
  `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`) where the target type rules match
  ordinary integer/bool assignments. Globals are Copy scalars (no move state
  or drop glue). A global cannot be callee (`E0318`), borrowed with
  `&`/`&mut` (`E0405`), used as a field/index/deref base (normal type errors),
  or used in a constant initializer (`E0352`).
* **Concurrency / data-race prevention:** the explicit `global` declaration
  denotes synchronized scalar storage. Every read of a global is a
  sequentially consistent atomic load and every simple assignment or
  compound-assignment steps is a sequentially consistent atomic store/load
  (a compound assignment evaluates its RHS first and is **not** one atomic
  read-modify-write operation; use `atomic` handles (`atomic_add`/`atomic_cas`)
  for atomic RMW). Multiple threads may read/write the same global without
  data races; concurrent compound assignments may lose updates by design of
  the separate atomic accesses, exactly like ordinary atomic load/store code.
  No other mutable module-scope state exists.
* **Representation/backends:** bytecode v8 carries a global table
  (`type`, canonical `init_bits`) and appends `global_load`/`global_store`
  opcodes. The VM and Python reference interpreter allocate shared
  synchronized/atomic scalar cells per run; native C emits `_Atomic` file-scope
  variables and `atomic_load_explicit`/`atomic_store_explicit` with
  `memory_order_seq_cst`. Verifiers validate global table types/initial
  ranges and operand stack types; the optimizer never folds across or drops
  visible global accesses; package interface descriptors include global names,
  types, and initializer source text; formatter/LSP/tree-sitter cover
  `global_decl`.

## §06.15 Non-extern function prototypes

Syntax: `Type name ( [ Type param { "," Type param } ] ) ;` — a `function_decl`
(§02.11) whose parameter list/contracts are followed by `;` instead of a
`{ ... }` body. Prototypes are top-level declarations only; a prototype or
nested function inside a block is `E0204`. A non-extern prototype does not
require `extern`; `extern "C"` declarations remain the separate FFI form
(§06.11).

* **Signature validation:** return/parameter types resolve exactly like a
  defined function (unknown types `E0303`, `void` parameter `E0319`,
  reference restrictions `E0327`, duplicate parameter names `E0313`, >255
  parameters `E0205`, reference returns permitted). Prototypes are
  **non-generic** and **contract-free**: generic parameters or contract
  clauses on a prototype report `E0359` at the prototype name. (Because a
  contract clause itself ends in `;`, a syntactically parsed prototype with a
  clause requires a following `;` for the declaration terminator.)
* **Names / duplicates:** prototype names share the top-level value namespace
  with functions, externs, constants, globals, and builtins. Builtin name
  collisions and duplicate declarations are `E0302` at the second name token.
  The sole permitted shared name is **one** prototype paired with **one**
  non-generic body-defined function of that name; two prototypes, two
  definitions, a prototype paired with an extern/export/generic definition, or
  a prototype paired with any const/global is `E0302` at the later declaration.
* **Matching:** after all signatures are resolved, every prototype MUST match
  exactly one non-extern, non-generic body-defined function with the same name
  whose resolved return type is identical and whose parameter count and
  resolved parameter types are identical (parameter names may differ, and the
  definition may appear before or after the prototype; contracts live on the
  definition). A prototype with no matching definition or with a mismatched
  return/parameter signature reports `E0359` at the prototype name identifier.
  A prototype named `main` must match the defined `i32 main()`; missing or
  mismatched definitions follow these prototype checks, and the definition
  remains subject to `E0315`.
* **Semantics/ordering:** prototypes are pure declarations. They introduce no
  runtime object, emit no bytecode/function record, and have no effect at
  execution; calls and `spawn` always resolve to the body definition, which
  is already collected before body checking (forward calls work with or
  without a prototype). Prototype order relative to the definition or other
  declarations does not affect name resolution or runtime behavior.
* **Bootstrap:** prototypes are outside the bootstrap subset (§19.1) and are
  rejected cleanly by the self-hosted subset compiler.

## §06.16 Trait and implementation declarations

Syntax (`trait_decl`, `impl_decl`, `bound_list`, §02.16):

```ebnf
trait_decl = "trait" , identifier , [ ":" , bound_list ] , "{" ,
             { function_decl } , "}" ;
impl_decl  = "impl" , [ generic_params ] , identifier , "for" , type ,
             "{" , { function_decl } , "}" ;
bound_list = identifier , { "+" , identifier } ;
generic_params = "[" , identifier , [ ":" , bound_list ] ,
                 { "," , identifier , [ ":" , bound_list ] } , "]" ;
```

`trait` and `impl` are reserved keywords (`E0347` if used as identifiers);
both declarations are top-level only (in a block/statement position they are
`E0204`). Trait names share the user type namespace: duplicate trait names and
conflicts with a `struct`, `enum`, `Thread`, or `buf` are `E0302` at the later
name token. Implementation declarations are unnamed.

* **Trait bodies.** Each member is a method signature `Ret name[U: B...]
  (Self first, ...);` parsed by `function_decl` with a `;` terminator. Bodies
  or contract clauses on trait methods are `E0362` at the method name; they
  cannot be generic externs (see `extern_decl`), and methods/parameters are
  unique within the trait (`E0302`/`E0313`). The first parameter MUST be
  exactly `Self` by value (no reference, array, or type arguments; else
  `E0362` at that parameter type); additional parameters and the return type
  may use `Self` anywhere a named type may appear (including nested generic
  arguments and references). Method-level type parameters may carry bounds
  (`bound_list`), validated like other generic bounds.
* **Implementations.** `impl GenericParams Trait for Type { methods... }`
  requires a declared trait (`E0365` at the trait name) and at least the
  complete trait method set; each member is a normal function definition with
  a body (a `;` prototype inside `impl` is `E0365`). The target `Type` uses
  ordinary type syntax and validation; type parameters declared on the `impl`
  are in scope in the target and method signatures, and must all occur in the
  target (`E0365`). Method names must be unique (`E0302`), and each method
  must match one trait method by name, parameter count, resolved signature
  with `Self` replaced by the target, and method type-parameter bounds
  (`E0365` at the method name for extra/missing/mismatched methods; missing
  trait methods report at the trait name). Implementation methods may carry
  contracts (`requires`/`ensures`) and are not exported automatically.
* **Bounds and instantiation.** `generic_params` entries `P: T1 + T2` restrict
  all concrete instantiations of that struct/enum/function and of generic
  implementations/methods (§03.22). Bound names must name declared traits
  (`E0362`), duplicates within one parameter are `E0362`, and at most 16
  bounds per parameter are accepted (`E0205`). Concrete instantiations check
  every bound (`E0363` at the offending type argument), including supertraits
  and bounds required by generic implementation targets; resolution cycles
  and depth over 64 are `E0367`.
* **Coherence.** For a given trait, implementation targets are unified with
  each implementation's type parameters as variables; any unifiable pair is
  `E0364` at the second implementation's trait name (duplicate, generic,
  overlap, or ambiguous). A blanket implementation whose target is a bare
  type parameter is `E0366`; reference and array targets are accepted.
* **Unsupported forms.** Generic trait parameters (`trait T[U]`), generic
  trait bounds/implementation names (`Trait[T]` in bounds or `impl
  Trait[T]`), associated types (`type Item;` in a trait/impl body or
  `Self::Item` projections in types), higher-kinded type applications
  (`T[U]`/second bracket after type arguments), and trait names used as value
  types (trait objects) are `E0366` at the offending token. Inherent methods,
  trait objects/dynamic dispatch, and operator overloading do not exist.
* **Lowering and caching.** Implementation methods are compiled as ordinary
  functions with internal synthetic names; method calls lower to direct calls
  in bytecode and native C, with no vtable or runtime type metadata. Generic
  implementation and method templates instantiate with the combined concrete
  arguments `(Self, impl args, method args)` and share the cached
  monomorphization table/depth rule (`E0343`). Package interface descriptors
  include trait declarations (supertraits, method signatures, bounds) and
  implementation descriptors (trait, target, bounds, method signatures), so
  interface changes invalidate dependents; concrete generic method instances
  are cached in `.mono` artifacts like generic functions.
* **Bootstrap.** Traits, implementations, bounds, and method calls are
  host-compiler features outside the self-hosting subset (`spec/bootstrap.md`
  §19.1); the subset compiler rejects them.
