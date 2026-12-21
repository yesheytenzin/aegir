# Aegir M5 language reference

This is the user-friendly reference for Aegir `0.6.0-m5` (M5). The normative
specification is [`spec/`](../../spec/00-overview.md) and the normative grammar
is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); if this page and the
specification disagree, the specification wins.

Aegir is a C-family systems language: braces delimit blocks, semicolons
terminate statements, explicit types precede names, newlines are whitespace,
there is no automatic semicolon insertion, and there is no `:=` or
type-inference binding syntax.

## Lexical structure

* Source files use `.agr`, must be valid UTF-8 with an optional leading BOM,
  contain no raw NUL bytes, and are at most 16,777,216 bytes (`E0205`).
  Invalid bytes/punctuation are `E0101`.
* Lines are LF-separated; CR is whitespace; columns in diagnostics are 1-based
  **byte** columns. Comments are `//` line comments and non-nested `/* ... */`
  block comments (`E0103` if unterminated).
* Identifiers are ASCII `[A-Za-z_][A-Za-z0-9_]*`, case-sensitive, max 255
  bytes (`E0105`); `_` alone is valid.
* **34 reserved keywords:** `void bool i32 i64 u32 u64 str chan mutex atomic`,
  `true false`, `if else while for return break continue`,
  `struct enum match mut as`, `extern spawn`, `drop unchecked`,
  `requires ensures invariant decreases`, `import const`.
  `Thread` and `buf` are predeclared type identifiers (not keywords);
  `Option`/`Result` come from the auto-imported prelude. Builtin function
  names are ordinary identifiers.
* Integer literals are decimal `[0-9](_?[0-9])*`, value `0..2^64-1` (`E0106`),
  contextually typed with range checks (`E0317`); unary `-` on a literal folds
  before range check so `-9223372036854775808` fits `i64`.
* Boolean literals are `true`/`false`. String literals use double quotes with
  escapes `\n \t \\ \" \0`; max decoded length 65,535 bytes (`E0107`), raw
  newlines/controls or bad escapes are `E0102`/`E0104`/`E0101`.
* Punctuation/operators: `( ) { } [ ] ; , . : :: = => + - * / % ! ~ == != < <= > >= && || & | ^ << >> ? @`,
  plus compound-assignment operators `+= -= *= /= %= &= |= ^= <<= >>=`.
  No `++`, `--`, `->`, `:=`, `&&=`, `||=`, `>>>`, or float tokens. Generic
  arguments use `[...]` (`Vec[Vec[i32]]`), so `>>` is always a shift token and
  never needs angle-bracket splitting.
* Limits: file 16 MiB, block/statement/expression depth 256, 255 parameters,
  16 struct fields, 64 enum variants, 16 payload entries, 8 generic parameters,
  array length 1..65,536, call depth 1024 (`R0003`).

## Grammar overview

```ebnf
program        = { import_decl | top_decl } ;
import_decl    = "import" , identifier , { "::" , identifier } , ";" ;
top_decl       = function_decl | extern_decl | struct_decl | enum_decl | drop_decl | const_decl ;
const_decl     = "const" , identifier , ":" , type , "=" , expression , ";" ;
function_decl  = type , identifier , [ generic_params ] , "(" , [ param_list ] , ")" ,
                 { contract_clause } , block ;
struct_decl    = "struct" , identifier , [ generic_params ] , "{" , field_decl , { field_decl } , "}" ;
enum_decl      = "enum" , identifier , [ generic_params ] , "{" , variant_decl , { "," , variant_decl } , "}" ;
generic_params = "[" , identifier , { "," , identifier } , "]" ;
type           = [ "&" , [ "mut" ] ] , ( builtin_type | identifier , [ type_args ] ) ,
                 [ "[" , int_literal , "]" ] ;
statement      = block | if_stmt | while_stmt | for_stmt | match_stmt
               | unchecked_stmt | return_stmt | break_stmt | continue_stmt
               | assign_stmt | expr_stmt | empty_stmt ;
for_stmt       = "for" , "(" , ( local_decl | ";" ) , expression , ";" ,
                 [ lvalue , "=" , expression | expression ] , ")" , statement ;
```

The full authoritative grammar is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf);
M4 additions (unchanged in M5) are explained in `spec/02-grammar.md` §02.10.

## Types

| Type | Notes |
|---|---|
| `void` | function return only (`E0319` elsewhere) |
| `bool`, `i32`, `i64`, `u32`, `u64` | Copy scalars; no implicit conversions; signed overflow and invalid shift counts trap `R0002`, unsigned arithmetic wraps; bitwise ops `& \| ^ ~` use two's-complement bits (§04.20) |
| `str` | immutable byte string (len 0..65,535), Copy; operations via builtins |
| `chan`, `mutex`, `atomic` | Copy Send/Share concurrency handles |
| `Thread` | predeclared move-only, non-Send thread handle (not storable in aggregates) |
| `buf` | predeclared Copy handle to a runtime slot buffer (`buf_*` primitives) |
| `T[N]` | fixed array of Copy scalar/`str` elements, 1..65,536; Copy |
| `struct`, `enum` | user product/sum types, generic and nested; move-only |
| `Option[T]`, `Result[T, E]` | prelude generic enums (auto-imported) |
| `&T`, `&mut T` | shared/mutable references (parameters, lexically scoped locals, and non-escaping returns) |

* Struct fields and enum payloads may be nested aggregates/arrays/generic
  types but not by-value recursive (`E0328`/`E0343`), `void` (`E0319`),
  references (`E0327`), or `Thread` (`E0343`).
* Casts `x as T` truncate/extend integers or convert `bool` to integer; no
  strings/aggregates; casts never trap (`E0324` for invalid source/target).
  An untyped integer literal cast uses the target type when its value fits,
  otherwise the `i32` default (so `-1 as u32` -> `4294967295`).
* `==`/`!=` work on integers and bools; `<` etc are integer-only; `str`
  equality uses `str_eq`; structs/enums/arrays have no equality operators.

### Generics

```agr
// no_run: generic syntax overview
struct Pair[T] { T first; T second; }
enum Maybe[T] { Empty, Present(T) }
T first_of[T](Pair[T] p) { return p.first; }
```

Generic declarations take at most 8 type parameters; uses supply explicit
type arguments (`Pair[i32]`, `first_of[i32](p)`, `Maybe[i32]::Present(3)`).
Instances are monomorphized and cached; wrong/missing arguments are `E0342`;
instantiation depth is capped (`E0343`). `extern` functions cannot be generic.

### Module constants

Top-level immutable compile-time constants use explicit types and literal or
constant-expression initializers (`spec/03-types.md` §03.19, §04.21,
§06-declarations.md §06.13):

```agr
const LIMIT: i32 = 100;
const DOUBLE: i32 = LIMIT * 2;
const NAME: str = "aegir";
const READY: bool = LIMIT > 0 && NAME == "aegir";
```

* Supported types: `bool`, `i32`, `i64`, `u32`, `u64`, `str`.
* Initializers may use literals, other constants (in any order, including
  imported ones), parentheses, unary `-`/`!`/`~`, binary arithmetic/bitwise/
  shift/comparison/equality/logical operators, short-circuit `&&`/`||`, and
  integer/bool casts (`as`). Calls, fields, indexing, arrays, structs/enums,
  borrows, dereference, `?`, and `spawn` are `E0352`.
* Values are evaluated at compile time and folded into literals at each use;
  they have no runtime storage or initialization. Signed overflow, divide/
  modulo by zero, and bad shift counts are compile-time `E0352` (unsigned
  arithmetic wraps as usual); short-circuiting skips unevaluated operands.
* Constants are immutable: assignment is `E0352`, borrowing is `E0405`,
  dereference is `E0329`. Locals may shadow constants. Constant names share
  one flat namespace with functions/builtins and are visible across all
  loaded modules (duplicates are `E0302`). Mutable global variables and
  block-scope constants remain deferred (`E0204`).

## Expressions

* Literals, variables, calls `f(args)`, generic calls `f[T](args)`,
  `Enum::Variant` / `Enum[T]::Variant(args)`, struct literals
  `Name { field: expr, ... }` (fields in any order, evaluated source order),
  `spawn f(args)`, parentheses.
* Postfix `.field` and `[index]` in any chain (`a.b[i].c`), auto-dereferencing
  references for field access. Arrays index with an `i64` (`E0344` otherwise);
  out-of-range traps `R0010`.
* Unary `-` (signed ints/literals), `!` (bool), `~` (integer bitwise
  complement), `*` (reference deref of a reference variable or
  reference-returning call), `&`/`&mut` (borrow a local for a call or
  reference-local initializer).
* Binary precedence (high to low): postfix, unary, `as`, `* / %`, `+ -`,
  `<< >>`, `&`, `^`, `|`, `< <= > >=`, `== !=`, `&&`, `||`. All evaluation is
  left-to-right. Bitwise `& | ^ ~` operate on two's-complement bits without
  trapping; `<<` discards high bits, signed `>>` is arithmetic, unsigned `>>`
  is logical, and a shift count outside `0..width-1` traps `R0002`.
* Array literals `[e0, e1, ...]` require an expected `T[N]` context with the
  same length (`E0344` otherwise).
* Assignment is a statement, not an expression; targets are locals, field
  chains, `*r`, or array elements (`a[i] = v`).

### String, assert, eprint, and buffer builtins

```agr
import text::string;

i32 main() {
    str s = str_concat("ab", "cd");
    print_str(s); print_nl(); // expect: abcd
    print_i64(str_len(s)); print_nl(); // expect: 4
    print_i32(str_byte(s, 1)); print_nl(); // expect: 98
    print_bool(str_eq(str_slice(s, 1, 2), "bc")); print_nl(); // expect: true
    assert(1 == 1);
    print_str(str_from_i64(7)); print_nl(); // expect: 7
    return 0;
}
```

* `str_len(str)->i64`, `str_byte(str,i64)->i32` (bounds trap `R0011`),
  `str_slice(str,start,count)->str` (view; invalid bounds `R0011`),
  `str_concat(str,str)->str` (>65,535 or OOM `R0013`), `str_eq(str,str)->bool`.
* `assert(bool)->void` traps `R0012` on false.
* `eprint_str(str)`/`eprint_nl()` write to stderr unbuffered.
* `buf_new()->buf`, `buf_reserve(buf,i64)->void` (negative `R0010`,
  overflow/OOM `R0013`), `buf_free(buf)->void`,
  `slot_get_opt[T](buf,i64,i64)->Option[T]`, `slot_try_push[T](buf,i64,i64,T)->i64`,
  `slot_load[T](buf,i64)->T`, `slot_store[T](buf,i64,T)->void` (T Copy scalar
  or `str`; out-of-range slot `R0010`).

## Statements and control flow

* Blocks `{ ... }` scope declarations; every local declaration has an explicit
  type and initializer (`Type name = expr;`).
* `if (cond) stmt [else stmt]`; `cond` must be `bool` (`E0307`); dangling
  `else` binds to the nearest `if`.
* `while (cond) [invariant ...;] [decreases ...;] stmt`; `break`/`continue`
  target the innermost enclosing `while` or `for` (`E0309` outside loops).
* `for (init; cond; step) stmt`: `init` is a local declaration or empty `;`,
  `cond` is required and `bool`, `step` is optional (lvalue assignment,
  compound assignment, or expression, no trailing `;`); `continue` jumps to
  `step`. `for` has no contract clauses.
* `match (enumVar) { Enum::Variant => stmt ... }` is an exhausted statement
  over a local enum variable (`E0325`/`E0326`); payload bindings are fresh
  Copy locals in the arm block. No fallthrough; no match expressions.
* `return [expr];` must match function return type (`E0308`); non-void
  functions must structurally guarantee a return (`E0312`; `while`/`for`
  never guarantee it).
* Assignments (`lvalue = expr;`) and compound assignments (`lvalue += expr;`,
  `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`; integer targets
  only, with §04.6/§04.20 trap rules), expression statements (`expr;`), and
  empty `;` complete the statement set.

### Contracts

Functions may carry `requires expr;`/`ensures expr;` clauses after the
parameter list; `while` loops may carry `invariant expr;`/`decreases expr;`.
Clauses are pure boolean/integer linear expressions over parameters/locals and
`result`/`old(param)` in `ensures` (`E0333` for invalid fragments/types/scope).
Runtime checks always run: failures trap `R0006` (precondition), `R0007`
(postcondition), `R0008` (invariant), `R0009` (decreases). `lang verify`
extracts/discharges proof obligations (`spec/contracts.md` §13).

```agr
// no_run: contract example verified by examples/tour/m3_tour.agr
i32 bump(i32 x) requires x >= 0;
ensures result == x + 1;
{
    return x + 1;
}
```

## Modules and packages

Top-level `import a::b;` loads modules from the entry directory, stdlib root,
or package dependency roots (§14). All declarations share one namespace;
missing modules are `E0341`, cycles `E0340`, duplicates `E0302`. The prelude
is auto-imported. A directory with `lang.toml` is an optional package with
path dependencies, features, `lang.lock`, `--locked`/`--offline`, and vendor
support; single-file programs need no manifest. See
[`spec/modules.md`](../../spec/modules.md) and
[`spec/packages.md`](../../spec/packages.md).

## Memory model, concurrency, FFI

* **Copy types:** scalars, `str`, `chan`/`mutex`/`atomic`/`buf`, fixed arrays
  of Copy scalars, references. **Move-only:** structs, enums, `Thread`.
  Moving transfers ownership; use-after-move is `E0401`.
* **References:** `&T`/`&mut T` may be function parameters, lexically scoped
  locals (`&i32 r = &x;`), or non-escaping returns (`&i32 f(&i32 p) { return
  p; }`). Borrow rules enforce no aliasing mutable borrows or mutation of
  borrowed/immutable values (`E0402`–`E0407`); reference locals hold their
  lexical borrow until the enclosing scope ends, mutable references cannot be
  copied into locals, and escaping/dangling returns or unprovable local
  initializers are `E0408`. Reference fields/payloads and storing references
  in aggregates remain rejected (`E0327`); binding a call result to a
  reference local, returning a reference-returning call result, copying a
  `&mut` reference into a local (`E0402`), and assigning through a returned
  reference remain unsupported. Outer non-Copy values cannot move inside
  loops.
* **Heap:** explicit `str_concat`/string-slice viewing and `buf_*`/`slot_*`
  primitives; no GC/RC/destructors; allocation failure traps `R0013`; bounds
  trap `R0010`/`R0011`.
* **Concurrency:** `spawn f(args)` creates a move-only `Thread` for a defined
  `void` top-level function; `join`/`detach` consume it. `chan` (bounded/
  unbounded `i64`), `mutex` (OS mutex), and `atomic` (seq_cst `i64`) are Copy
  Send/Share handles (`spec/concurrency.md` §10). Non-Send `spawn` arguments
  are `E0332`.
* **FFI:** `extern "C" Type name(params);` accepts only value-compatible
  types (`bool`/integers, flat such structs, optional void return) under the
  native backend; VM calls trap `R0005`; invalid signatures are `E0330`
  (`spec/ffi.md` §11).

## Standard library

`prelude` (`Option`/`Result`), `core`, `io`, `math`, `os`, `testing`,
`text::string`, `collections::{vec,map,set}` are written in Aegir and
documented in [`docs/reference/stdlib/`](stdlib/index.md). See
[`spec/stdlib.md`](../../spec/stdlib.md) and the [guide](../guide/README.md).

## Errors and diagnostics

Diagnostics are `path:line:col: error[E####]: message` with a source line and
caret; at most one per invocation. `--json` emits schema version 1 on stdout.
Runtime traps print `runtime error[R####]: message` plus source-located
`  at file:line:col in func` frames and exit 101. All codes/traps/warnings are
registered in [`spec/diagnostics.md`](../../spec/diagnostics.md) with fix
examples in [errors.md](errors.md). Lint warnings `W0101`–`W0106`/`W0199`/`W0200` are
emitted only by `lang lint`.

## M5 additions

M5 keeps the M4 language surface and adds bounded file/program-argument
builtins: `fs_read_file(str, &mut str) -> bool`, `fs_write_file(str, str) ->
bool`, `fs_exists(str) -> bool`, `arg_count() -> i32`, and `arg_at(i32) ->
str` (program arguments after `--` in `lang run`). It also adds the `E0347`
removed/changed syntax diagnostic and the `W0200` deprecation lint warning.
See [`spec/03-types.md`](../../spec/03-types.md) §03.2,
[`spec/compatibility.md`](../../spec/compatibility.md) §20, and
[`spec/bootstrap.md`](../../spec/bootstrap.md) §19 for the self-hosting subset.

## Production safety additions

These additions extend M5 without changing existing programs:

* **Error propagation `?`:** `Result[T, E]` values can use postfix `?` inside
  a function returning the exact same `Result[T, E]`. `Ok(v)` yields `v`;
  `Err(e)` returns `Result[T, E]::Err(e)` early after `ensures` checks and
  active destructor drops. Mismatches are `E0348`.
* **Destructors `drop`:** `drop Type { ... }` declares deterministic RAII for
  a non-generic struct; the implicit value parameter `self` is read as
  `self.field` (moving `self` is `E0349`). Destructors run in reverse
  declaration order on scope exit, `return`, `break`/`continue`, `?`, and
  temporary discard; reassignment destroys the old live value and moves clear
  the drop flag. Drop-managed types cannot be stored in aggregate fields or
  payloads (`E0349`).
* **Field move-out:** reading a non-Copy struct field as a value consumes the
  root binding conservatively (`E0401` on reuse); moving a field out of a
  `drop` type is `E0349`.
* **Unchecked boundary:** `unchecked "annotation" { ... }` is an explicit
  lexical block requiring a non-empty printable invariant/proof annotation
  (`E0350`); `waiver: <id>` annotations are validated against
  `spec/unchecked-waivers.toml` by `lang audit`, which also rejects
  non-printable annotation bytes. Checks are never disabled.
* **C ABI:** `@repr(c)` marks a non-generic struct as C-layout (fields checked
  with `E0351`, size/alignment/offset `_Static_assert`s emitted);
  `extern "C" Ret name(params) { body }` exports an Aegir function under the
  exact C symbol; `lang build --emit=header` prints the generated header.
  Value-only ABI rules still apply (`E0330`); pointers/strings/callbacks and
  ownership transfer remain deferred.
* **RAII guard:** `import sync;` provides `MutexGuard`/`mutex_guard(mutex)`;
  dropping the move-only guard unlocks the mutex (`stdlib/sync`).

Module constants (`const NAME: Type = expr;`) are described above under
Module constants; mutable global variables, block-scope constants, and
non-extern prototypes remain deferred (`E0204`).

Still deferred: trait/interface constraints and methods, non-Copy generic
collections, reference fields/payloads and aggregate reference storage, raw
pointer/string/slice/callback FFI, ownership transfer, generic concurrency
payloads, and scoped threads.
