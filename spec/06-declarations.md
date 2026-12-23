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
   each non-extern prototype to its unique body-defined definition (generic
   template when the prototype is generic), verify signature equivalence
   (positional alpha-equivalence of generic signatures) and prototype-contract
   matching (`E0359`, §06.15).
3. **Constant pass:** validate module constant types and names in source
   order, then evaluate initializers in source order (with dependency
   resolution and cycle detection), folding each constant to its value
   (§06.13, §03.7).
4. **Global pass:** validate module global types/names and reference-global
   aliases in source order; fold static bool/integer initializers and
   type-check runtime initializers (including a hidden initializer function's
   temporaries) before `main` runs (§06.14).
5. **Body pass:** traverse function bodies in source order and check each body
   with all top-level types, signatures, constants, and globals already
   visible.
6. **Global dependency pass:** after bodies are checked, collect direct and
   transitive mutable-global references reachable from runtime initializers,
   reject spawn in reachable functions and self/cyclic dependencies (`E0358`),
   and topologically order runtime initialization before `main` (ties by
   combined declaration order); append hidden initializer/cleanup functions
   when needed (§06.14).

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
  may otherwise be any built-in non-`void` type, a user struct/enum, a
  reference/slice/raw pointer where permitted, or a first-class function type
  `fn(T...) -> R`; unknown type identifiers are `E0303`, and invalid function
  parameter/return types are `E0370`. Function values are Copy values passed
  by value (a `{invoke, env}` pair; closure environments are immutable and
  shared by the copy), and a `fn` parameter may be called indirectly or passed
  onward to another function/combinator (§03.22, §04.3).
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
  a shared reference place of matching type (variable/field/element/deref), or
  a reborrow of another reference parameter of matching type. Reference types
  are also allowed in local declarations (§05.2), non-escaping returns (§06.2,
  §07.2), struct fields, enum payloads, reference arrays (`&T[N]`), and
  generic type arguments; cast targets, constant/global types, and explicit
  slot builtin type arguments reject them (`E0327`). `&T` is read-only;
  `&mut T` permits mutation of fields or `*r`; the borrow and stored-reference
  rules are in §07.2.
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
| reference type outside allowed parameter/local/return/field/payload/array/generic positions (cast/constant/global/slot type arg) | `E0327` | `&`/type token |
| reference escaping, escaping stored reference, or unprovable reference-local initializer | `E0408` | expression/initializer/assignment RHS start |
| reference to void or void parameter/local/field/payload | `E0319` | `void`/type token |
| uninhabited recursive aggregate cycle (infinite-size field/payload graph) | `E0328` | field/payload type token closing the cycle |
| duplicate type name/field/variant | `E0302` | second name token |
| `void` parameter type | `E0319` | `void` token |
| missing `main` | `E0315` | 1:1 |
| wrong `main` signature | `E0315` | `main` identifier |
| legacy global variable or nested function/prototype or block `global` | `E0204` | identifier/`global`/first token per §02.7 |
| invalid global declaration or use | `E0358` | type token, offending initializer/alias/call/cycle identifier per §06.14 |
| invalid non-extern function prototype (missing/mismatched/contract) | `E0359` | prototype name identifier per §06.15 |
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
  `u64`, `f32`, `f64`, `str`), nested structs/enums, fixed arrays of those,
  references (`&T`/`&mut T`), reference arrays (`&T[N]`), generic
  instantiations, or inhabited recursive aggregate types (cycles with a
  terminating enum base case such as `Option[T]::None`, using boxed
  pointer-sized layout per §03.1/§07.8); unknown names `E0303`; `void`
  `E0319`; `Thread` `E0343`; uninhabited recursive aggregate cycles `E0328`;
  generic instantiation depth > 32 `E0343` (at the type token). A drop-managed
  struct (§07.9) cannot contain references or be recursive (`E0349`);
  reference fields follow §07.2.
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
  `f64`, `str`), nested structs/enums, fixed arrays of those, references,
  reference arrays, generic instantiations, or inhabited recursive aggregate
  types (at least one terminating enum variant in the cycle); unknown `E0303`;
  `void` `E0319`; uninhabited recursive cycles `E0328`; `Thread` `E0343`;
  instantiation depth `E0343`; references follow §07.2.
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
| reference type outside allowed parameter/local/return/field/payload/array/generic positions (cast/constant/global/slot type arg) | `E0327` | `&`/type token |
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
  and provides `Option[T]`, `Result[T, E]`, the typed `Error` enum, the generic
  `From[E]` conversion trait, their predicate/unwrap helpers, and the 13
  Option/Result combinators over first-class function values (§14.2, §18.2).
  An explicit `import prelude;` is harmless; importing the same module twice
  loads it once.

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
* **Global and prototype completion:** mutable module globals (`global
  NAME: Type = expr;`, §06.14) and non-extern prototypes (§06.15) now cover
  runtime initialization with deterministic dependency ordering, `f32`/`f64`/
  `str`/handles/Copy arrays/structs/enums/reference globals, restricted global
  borrows and static reference aliases, drop cleanup on normal exit, and
  generic or contract-bearing prototypes. Legacy `type name = expr;` globals
  remain `E0204`; function pointers, global getters/setters, unchecked pointer
  storage, and full-language self-hosting remain deferred outside this slice.


## §06.14 Module-scope global variables

Syntax: `global NAME : Type = expression ;` (`global_decl`, §02.11). A
`global` declaration is a top-level item only; `global` is a reserved keyword
(§01.5). A `global` inside a block, as an unbraced body, or in any statement
position is `E0204` at `global`. Legacy `type name = expr;`/`type name;`
top-level forms remain `E0204` at the identifier.

* **Type:** the mandatory type must resolve to void-free storage:
  * **Atomic scalar storage:** `bool`, `i32`, `i64`, `u32`, `u64`, `f32`,
    `f64`.
  * **Synchronized value storage:** `str`, `chan`, `mutex`, `atomic`, fixed
    arrays `T[N]`, user structs/enums whose types are Send, and references
    `&T`/`&mut T` subject to the reference-global rules below. Drop-managed
    struct types are accepted only in single-threaded programs (no `spawn`).
  * **Rejected:** unknown names `E0303`; `void` and reference-to-void
    `E0319`; `buf`, `Thread`, or any non-Send aggregate `E0358`; any
    reference global in a program containing a `spawn` expression `E0358`;
    any drop-managed global in a program containing a `spawn` expression
    `E0358`.
* **Thread-local globals (`@thread_local`):** `@thread_local global NAME:
  Type = expr;` declares per-OS-thread mutable scalar storage. `@thread_local`
  may only precede a top-level `global` declaration (`E0441` at the attribute
  otherwise), the type must be a scalar `bool`/`i32`/`i64`/`u32`/`u64`
  (`E0441` at the type otherwise), and the initializer must be a pure
  compile-time constant expression of that type (`E0441` at the initializer
  otherwise; the §06.13 constant rules apply). Each thread has an independent
  value initialized from the declaration's template value at first access, so
  writes in one thread are never observed by another; spawning and joining are
  unconstrained (no Send/reference/global-borrow restrictions apply to these
  scalar cells), and reference globals cannot alias thread-local globals
  (`E0441`). Thread-local globals are not drop-managed and do not participate
  in `__ag_fini`. Native builds emit `_Thread_local` storage; VM per-thread
  state and the Python reference interpreter provide identical observable
  behavior. Async task fibers see the per-OS-worker thread storage (tasks may
  migrate between workers).
* **Initializer / runtime initialization model:** every initializer is an
  expression of exactly the declared type (`E0304` mismatch; literal range
  `E0317`/`E0353`). There is no contextual conversion.
  * **Static scalar fast path:** a `bool`/integer scalar global whose
    initializer is a pure compile-time constant expression (literals,
    parentheses, unary `-`/`!`/`~`, arithmetic/bitwise/shift/comparison/logical
    chains, casts, and module constants; no calls, fields, indexing,
    constructors, borrows, dereferences, `?`, `spawn`, floats, or mutable
    globals) is evaluated at compile time with the exact §06.13 rules. Signed
    overflow, division/modulo by zero, invalid signed shift counts, and
    `min / -1` in that expression are `E0358` at the operator (unsigned
    arithmetic wraps). Its folded value is installed in the global table
    before runtime initialization starts.
  * **Runtime initialization:** every other global initializer runs once,
    before `main`, in the hidden module initializer function `__ag_init`.
    This includes all `f32`/`f64`/`str`/handle/aggregate/array/reference
    globals and any `bool`/integer initializer that contains calls, mutable
    globals, constructors, fields, indexing, borrows, `?`, or other runtime
    expression forms. Runtime initials may call user functions, construct
    values, read/assign already-initialized globals, and use ternaries/match
    expressions. `spawn` is `E0358` directly or transitively from an
    initializer.
  * **Initialization order and visibility:** runtime globals are initialized
    in deterministic dependency order. A runtime global depends on every
    mutable global read, written, or borrowed directly in its initializer, or
    reachable through any function it calls (transitively through resolved
    calls, including monomorphized generic instances); static bool/integer
    globals count as already initialized. Dependencies are emitted first;
    ties are broken by declaration order in the combined program (loaded
    module order, then source order within each module). Self-reference is
    `E0358` at the referencing identifier; a dependency cycle reports `E0358`
    at the first remaining global's identifier. During initialization, reads
    that follow the computed order observe initialized values; there is no
    lazy initialization and no uninitialized read because every cycle is
    rejected.
* **Names / visibility:** global names share the single top-level value
  namespace with functions, prototypes, externs, module constants, and
  builtins; a duplicate or builtin collision is `E0302` at the second
  declaration's name. Globals are visible to every loaded module and all
  functions regardless of declaration order or imports (flat program
  namespace, §14.1); there is no visibility modifier. Locals, parameters, and
  block constants may shadow a global from their scope; a block constant
  referencing a global in its initializer is `E0352`, and a global name used
  in a function contract clause is `E0333`.
* **Use, ownership, mutability, and cleanup:**
  * Copy storage (`bool`, integers, floats, `str`, handles, arrays) reads copy
    their value. Reads of aggregate globals copy values for field/index access;
    **moving a non-Copy struct/enum global out by value** (local initializer,
    assignment RHS, call argument, return, match scrutinee, or discarded
    expression) is `E0401` at the name; copy a field or borrow the global
    instead. Moving a non-Copy field out of a global is `E0407`.
  * Whole-global assignment (`g = expr;`) evaluates the RHS and replaces the
    stored value; field (`g.f = expr;`), index (`g[i] = expr;`), and `*r = expr`
    (through a reference) assignments mutate/copy back under synchronization.
    Numeric scalar/field/index compound assignments (`+=`, `-=`, `*=`, `/=`,
    `%=` where valid, `&=`/`|=`/`^=`/`<<=`/`>>=` on integers) follow ordinary
    scalar rules. Neither a reference-typed global binding nor a global
    reference binding may be assigned (`E0406`).
  * A global struct with a `drop` destructor is **drop-managed**: replacing
    it evaluates the RHS first, runs the old value's destructor once while the
    old value is still stored, then stores the new value. On normal `main`
    return (after `main`'s own locals/defers/destructors), the hidden cleanup
    function `__ag_fini` runs each drop-managed global's destructor exactly
    once in reverse initialization order. Traps (including during
    initialization, `main`, or cleanup) abort with exit 101 and do not run
    remaining global destructors.
  * Globals cannot be callees (`E0318`), used in constant initializers
    (`E0352`), or referenced in contract clauses (`E0333`).
* **Global borrows and reference globals:** references are non-owning views
  over static global storage.
  * A borrow expression `&g`/`&mut g` may target a mutable global of a
    non-reference type in a program with **no** `spawn` (`E0405` in a
    spawning program). Borrow conflicts follow §07.2 against the target
    global (`E0402`/`E0403`); borrows are temporary through the enclosing
    call/statement. A reference local initialized from a global borrow is
    `E0408`; pass the borrow directly to a reference parameter (or use a
    reference global). Returning a reference to a global is `E0408`. Global
    borrows are legal in global initializers only for the static reference
    initializer form below; any other initializer borrow observes the same
    single-threaded and dependency rules.
  * A reference global `global r: &T = &g;` or `global r: &mut T = &mut g;`
    must initialize from a direct borrow of an **earlier-declared** mutable
    global `g` of exact non-reference inner type `T` and matching mutability
    (`E0358` otherwise; target must be declared earlier). Multiple shared
    reference globals to one target are allowed; a `&mut` reference global
    requires no other reference global to the target. Once a global is a
    static reference target, every direct use of its name (read, write,
    borrow, field/index base) is `E0402`; access is only through reference
    globals. `r` can be dereferenced (`*r` for Copy pointees), field-read or
    field-assigned (`r.f = v` for `&mut` structs), and passed to a matching
    reference parameter. Copying a shared reference global into a local view
    is allowed; copying a `&mut` reference global into a local is `E0402`;
    reference globals cannot be target of another reference global and cannot
    be borrowed (`E0405`). Static reference aliases require a single-threaded
    program (`E0358` if `spawn` appears anywhere).
* **Concurrency / data-race prevention:** atomic scalar globals (`bool`,
  integers, `f32`, `f64`) are sequentially consistent load/store cells; float
  cells store IEEE bits behind sequentially consistent 32/64-bit atomic
  operations. Non-scalar globals copy complete cells through a runtime
  process-wide mutex: every direct read, whole-value store, and load-copy-
  mutate-store field/index/compound step is data-race free, but a compound or
  field/index update is **not** an atomic read-modify-write operation and
  concurrent updates may lose updates (use `atomic`/mutex handles for RMW).
  Programs containing `spawn` reject reference globals, drop-managed globals,
  and global borrows, so no unsynchronized alias or exit cleanup race exists.
* **Representation/backends:** bytecode v9 records each global as
  `(type, flags, init_bits)` where flags mark `atomic`, `static`, and `drop`;
  the header carries hidden `init_index`/`fini_index` entries and the
  `make_global_ref` opcode creates static-lifetime global references.
  `__ag_init`/`__ag_fini` are ordinary verified/lowered functions executed
  before/after `main` by the VM, native C wrapper, and reference interpreter.
  Native C emits plain file-scope variables, `__atomic_load_n`/`__atomic_store_n`
  (runtime float-bit helpers) for atomic scalars, and `rt_global_lock`/
  `rt_global_unlock` around non-scalar cell copies; VM cells use atomic
  builtins and a module mutex with aggregate cloning into module-owned
  storage. Verifiers validate global tables/flags/hidden indices and operand
  stack types; the optimizer preserves global reads/writes and hidden
  functions; package interfaces include global names, types, and initializer
  source text; formatter/LSP/tree-sitter cover `global_decl`.

## §06.15 Non-extern function prototypes

Syntax: `Type name ( [ Type param { "," Type param } ] ) [ generic_params ] ;`
with zero or more `requires`/`ensures` clauses before `;` — a `function_decl`
(§02.11) without a body. Prototypes are top-level declarations only; a
prototype or nested function inside a block is `E0204`. A non-extern prototype
does not require `extern`; `extern "C"` declarations remain the separate FFI
form (§06.11).

* **Signature validation:** return/parameter types resolve exactly like a
  defined function, including generic parameter lists (`[T, ...]`, up to 8):
  non-generic prototypes resolve concrete types (`E0303` unknown, `E0319` void
  parameter/reference-to-void, `E0327` reference in disallowed positions,
  `E0313` duplicate parameter names, `E0205` >255 parameters, reference
  returns/params permitted). Generic prototypes validate every `TypeRef`
  structurally against the prototype's type parameters, known structs/enums/
  builtins, array element Copy-scalar/str or reference rules, and reference restrictions
  (`E0303`/`E0319`/`E0327`/`E0342`/`E0343`). Contract clauses are accepted on
  both generic and non-generic prototypes; each clause is matched later and
  need not be type-checked separately when it matches a definition clause
  (the definition's clause does the typing/runtime checks).
* **Names / duplicates:** prototype names share the top-level value namespace
  with functions, externs, constants, globals, and builtins. Builtin name
  collisions and duplicate declarations are `E0302` at the second name token.
  At most **one** prototype may pair with **one** body-defined function of the
  same name; two prototypes, two definitions, a prototype paired with an
  extern/export/drop declaration, or a prototype paired with any const/global
  is `E0302` at the later declaration. A generic prototype pairs only with a
  generic definition template, and a non-generic prototype with a non-generic
  definition; a genericity mismatch leaves the prototype unmatched (`E0359`).
* **Matching:** after all signatures are resolved, every prototype MUST match
  exactly one non-extern, non-`drop` body-defined function with the same name
  (definition may appear before or after the prototype):
  * Non-generic: resolved return type and parameter count/types are identical
    (parameter names may differ).
  * Generic: definition has the same number of type parameters and every
    return/parameter `TypeRef` is alpha-equivalent under one consistent
    positional mapping of prototype type parameters to definition type
    parameters; concrete type names, array lengths, and reference mutability
    must match.
  * Contracts: every prototype `requires`/`ensures` clause must structurally
    match (same kind and alpha-equivalent expression under positional
    parameter mapping; casts also alpha-match type parameters) a **distinct**
    clause of the same kind on the definition. The definition may carry
    additional clauses; a prototype with no clauses matches any definition
    contracts. Matching prototype clauses are interface assertions; the
    definition's clauses are the executable runtime checks (no duplicate code
    is emitted from the prototype). Missing definition, signature mismatch,
    or unmatched prototype contract reports `E0359` at the prototype name.
  * A prototype named `main` must match the defined `i32 main()`; missing or
    mismatched definitions follow these checks, and the definition remains
    subject to `E0315`.
* **Semantics/ordering:** prototypes are pure declarations. They introduce no
  runtime object, emit no bytecode/function record, and have no effect at
  execution; calls and `spawn` always resolve to the body definition (or its
  monomorphized instance), which is collected before body checking (forward
  calls work with or without a prototype). Prototype order relative to the
  definition or other declarations does not affect name resolution or runtime
  behavior. Package interface descriptors include prototype entries with
  generic parameters, parameter/return types, and contract clause source text
  so prototype/contract edits invalidate dependents.
* **Bootstrap:** prototypes (including generic/contract-bearing forms) and
  globals are outside the bootstrap subset (§19.1) and are rejected cleanly by
  the self-hosted subset compiler.


## §06.16 Trait and implementation declarations

Syntax (`trait_decl`, `impl_decl`, `bound_list`, `bound`, `generic_params`,
`generic_param`, `trait_item`, `impl_item`, `assoc_type_decl`,
`assoc_type_binding`, §02.17):

```ebnf
trait_decl = "trait" , identifier , [ generic_params ] ,
             [ ":" , bound_list ] , "{" , { trait_item } , "}" ;
impl_decl  = "impl" , [ generic_params ] ,
             [ identifier , [ type_args ] , "for" ] , type ,
             "{" , { impl_item } , "}" ;
trait_item = assoc_type_decl | function_decl ;
impl_item  = assoc_type_binding | function_decl ;
assoc_type_decl = "type" , identifier , ";" ;
assoc_type_binding = "type" , identifier , "=" , type , ";" ;
bound = identifier , [ type_args ] ;
bound_list = bound , { "+" , bound } ;
generic_param = identifier , [ "[" , "_" , { "," , "_" } , "]" ] ,
                [ ":" , bound_list ] ;
generic_params = "[" , generic_param , { "," , generic_param } , "]" ;
```

`trait` and `impl` are reserved keywords (`E0347` if used as identifiers);
both declarations are top-level only (in a block/statement position they are
`E0204`). Trait names share the user type namespace: duplicate trait names and
conflicts with a `struct`, `enum`, `Thread`, or `buf` are `E0302` at the later
name token. Implementation declarations are unnamed (trait implementations are
keyed by trait arguments and target; inherent implementations by target).

* **Trait bodies.** A trait may declare generic parameters
  (`trait Convert[U]`, with optional bounds on ordinary parameters; bounds on
  constructor parameters are `E0422`), associated type declarations
  `type Item;`, and signature-only methods `Ret name[U: B...] (Self first, ...);`
  parsed by `function_decl` with a `;` terminator. Bodies or contract clauses
  on trait methods are `E0362` at the method name; methods/parameters are unique
  within the trait (`E0302`/`E0313`). For a non-generic trait, the first
  parameter MUST be exactly `Self` by value (no reference, array, projection,
  or type arguments; else `E0362` at that parameter type); generic traits may
  declare methods whose `Self` appears in the return and/or parameter types
  without a leading `Self` parameter (for example `From`'s `Self from(E
  value)`), and non-`Self`-first generic trait methods are invoked through
  conversion resolution rather than `receiver.method(...)` syntax unless their
  target matches uniquely. Additional parameters and the return type may use
  trait type parameters, `Self`, and associated type projections
  (`Self::Item`, `T::Item`) anywhere a named type may appear. Trait type
  parameters and `Self` are visible in method signatures and method bounds.
  Supertraits must name declared traits with matching argument counts
  (`E0362`/`E0421`) and may not form cycles (`E0367`).
* **Associated types.** Each associated type declaration in a trait requires
  exactly one binding `type Item = Type;` in every implementation of that
  trait. Missing, extra, malformed (`type Item[U]`, `type Item = ...` in a
  trait, associated type in an inherent impl), or duplicate bindings are
  `E0419`/`E0302`. Binding types are validated with implementation parameters
  and `Self` in scope. Projections `Self::Item`/`T::Item`/`Base::Item` resolve
  through the unique applicable implementation and its binding; unknown,
  unbound, or ambiguous projections are `E0420` at `::`; recursive bindings
  beyond depth 32 are `E0419`. Projections may be used in trait/impl method
  signatures, impl bodies, generic bounds/parameters/returns/fields, and
  nested type arguments; they resolve statically per monomorphized instance.
* **Trait implementations.** `impl GenericParams Trait[Args...] for Type
  { ... }` requires a declared visible trait (`E0365`/`E0371`) and matching
  trait argument count (`E0421`), supplies the complete method set, and each
  member is a normal function definition with a body (a `;` prototype inside a
  trait impl is `E0365`). The target and trait arguments use ordinary type
  syntax/validation; implementation type parameters are in scope in trait
  arguments/target/method signatures and must all occur in the target or trait
  arguments (`E0365`); generic impls such as `impl[T] From[Option[T]] for
  Target` bind their parameters from the target or trait arguments, and an
  impl whose parameter appears solely in a trait argument is reachable through
  `?` conversion or a uniquely determined trait context rather than
  receiver-only method dispatch. Method names are unique (`E0302`); each method must match one
  trait method by name, parameter count, substituted/resolved signature (with
  `Self`, trait parameters, and associated projections substituted), and
  method type-parameter bounds (`E0365` at the method name for
  extra/missing/mismatched methods; missing trait methods report at the trait
  name). Implementation methods may carry contracts and are not exported
  automatically. Coherence unifies implementation target plus trait argument
  patterns (with each implementation's type parameters as variables); any
  unifiable pair for the same trait is `E0364` at the second trait token.
* **Inherent implementations.** `impl[GenericParams] Type { methods... }`
  creates traitless methods resolved before trait methods. The target follows
  ordinary type validation and impl type parameters must occur in the target;
  a bare type-parameter target is `E0424`, and constructor-kind impl
  parameters are `E0422`. Methods must have bodies (`E0424` for prototypes) and
  a leading by-value receiver that is exactly `Self` or the resolved target
  (`E0424` otherwise; missing receiver is `E0424`). Method names are unique
  per impl (`E0302`); overlapping inherent impls declaring the same method
  name conflict with `E0423` at the later method name, while distinct names
  are allowed. Privacy follows `pub impl` (`E0371` cross-module otherwise).
* **Bounds and instantiation.** `generic_params` entries `P: T1[Args] + T2`
  restrict all concrete instantiations (§03.22). `generic_param` accepts
  higher-kinded constructor parameters `F[_]`/`F[_, _]` (hole count = arity);
  malformed kind holes, bounds on constructor parameters, non-constructor or
  wrong-arity constructor arguments, bare constructors as value types,
  applying value-kind parameters, and constructor parameters in impl
  declarations report `E0422`. Bound names must name declared traits (`E0362`),
  trait argument counts must match (`E0421`), duplicates within one parameter
  are `E0362`, and at most 16 bounds per parameter are accepted (`E0205`).
  Concrete instantiations check every bound recursively through supertraits
  and generic trait arguments (`E0363` at the offending type argument);
  resolution cycles/depth over 64 are `E0367`. Constructor template parameter
  bounds are checked when the constructor parameter is applied.
* **Lowering and caching.** Implementation methods are compiled as ordinary
  functions with internal synthetic names; method calls lower to direct calls
  in bytecode and native C, with no vtable or runtime type metadata. Generic
  implementation and method templates instantiate with the combined concrete
  arguments `(Self, impl args, method args)` and share the cached
  monomorphization table/depth rule (`E0343`); concrete type arguments include
  constructor descriptors keyed by template-name hash and arity. Package
  interface descriptors include trait declarations (generic parameters,
  supertraits with arguments, associated types, method signatures/bounds) and
  implementation descriptors (trait with arguments, inherent flag, target,
  bounds, associated bindings, method signatures), so interface changes
  invalidate dependents; concrete generic method instances are cached in
  `.mono` artifacts like generic functions.
* **Unsupported forms.** Trait objects (traits as value types), blanket
  implementations whose target is a bare type parameter, and user operator
  overloading remain unsupported (`E0366` for the first two). HKT supports the
  practical constructor-parameter subset only; higher-order parameters,
  partial application/currying, and constructor-kind impl parameters are
  rejected with `E0422`.
* **Bootstrap.** Traits with generic parameters/arguments, associated types,
  higher-kinded forms, inherent methods, and method calls are host-compiler
  features outside the self-hosting subset (`spec/bootstrap.md` §19.1); the
  subset compiler rejects the unsupported forms with `E0366`/`E0342` as
  documented there.
