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
* **47 reserved keywords:** `void bool i32 i64 u32 u64 f32 f64 str chan mutex
  atomic`, `true false`, `if else while for loop do defer goto return break
  continue`, `struct enum match mut as`, `extern spawn`, `drop unchecked`,
  `requires ensures invariant decreases`, `import const global`, `trait impl`,
  `fn throw try catch`.
  `Thread` and `buf` are predeclared type identifiers (not keywords);
  `Option`/`Result`/`Error` come from the auto-imported prelude. Builtin function
  names are ordinary identifiers.
* Integer literals are decimal `[0-9](_?[0-9])*`, value `0..2^64-1` (`E0106`),
  contextually typed with range checks (`E0317`); unary `-` on a literal folds
  before range check so `-9223372036854775808` fits `i64`.
* Floating-point literals are decimal digits with either a fractional part
  (`.` followed by a digit) and/or an exponent (`e`/`E`, optional sign,
  digits), with underscores only between digits: `1.5`, `1_000.25`, `1e10`,
  `1.5E-3`. There is no suffix, hex float, or literal `nan`/`inf`; `.` remains
  field access (`p.x`, `1.x` is not a float). Literals are contextually typed
  to `f32`/`f64` with round-to-nearest-even; overflow to infinity or nonzero
  underflow to zero is `E0353`; `-0.0` is negative zero (`spec/01.11`).
* Boolean literals are `true`/`false`. String literals use double quotes with
  escapes `\n \t \r \\ \" \0`; max decoded length 65,535 bytes (`E0107`), raw
  newlines/controls or bad escapes are `E0102`/`E0104`/`E0101`. Interpolated
  string literals `$"..."` add literal chunks with the same escapes plus
  `{{`/`}}` brace escapes and `{expression}` placeholders (§01.12, §04.22);
  `$` elsewhere is `E0101`.
* Punctuation/operators: `( ) { } [ ] ; , . : :: = => -> + - * / % ! ~ == != < <= > >= && || & | ^ << >> ? @ ..`,
  plus compound-assignment operators `+= -= *= /= %= &= |= ^= <<= >>=`.
  `..` is the slice-range token in `base[lo..hi]`.
  No `++`, `--`, `:=`, `&&=`, `||=`, or `>>>`. Generic
  arguments use `[...]` (`Vec[Vec[i32]]`), so `>>` is always a shift token and
  never needs angle-bracket splitting.
* Limits: file 16 MiB, block/statement/expression depth 256, 255 parameters,
  16 struct fields, 64 enum variants, 16 payload entries, 8 generic parameters,
  array length 1..65,536, call depth 1024 (`R0003`).

## Grammar overview

```ebnf
program        = { import_decl | top_decl } ;
import_decl    = "import" , identifier , { "::" , identifier } , ";" ;
top_decl       = function_decl | extern_decl | struct_decl | enum_decl | drop_decl | const_decl | global_decl ;
const_decl     = "const" , identifier , ":" , type , "=" , expression , ";" ;
global_decl    = "global" , identifier , ":" , type , "=" , expression , ";" ;
function_decl  = type , identifier , [ generic_params ] , "(" , [ param_list ] , ")" ,
                 { contract_clause } , ( block | ";" ) ;
struct_decl    = "struct" , identifier , [ generic_params ] , "{" , field_decl , { field_decl } , "}" ;
enum_decl      = "enum" , identifier , [ generic_params ] , "{" , variant_decl , { "," , variant_decl } , "}" ;
generic_params = "[" , identifier , { "," , identifier } , "]" ;
type           = "&" , [ "mut" ] , "[" , type , "]"
               | "*" , [ "mut" ] , ( builtin_type | identifier , [ type_args ] )
               | [ "&" , [ "mut" ] ] , ( builtin_type | identifier , [ type_args ] ) ,
                 [ "[" , int_literal , "]" ] ;
statement      = block | if_stmt | while_stmt | for_stmt | loop_stmt | do_stmt
               | match_stmt | unchecked_stmt | return_stmt | break_stmt
               | continue_stmt | assign_stmt | expr_stmt | empty_stmt ;
loop_label     = identifier , ":" ;
for_stmt       = [ loop_label ] , "for" , "(" , ( local_decl | ";" ) ,
                 expression , ";" ,
                 [ lvalue , "=" , expression | expression ] , ")" , statement ;
loop_stmt      = [ loop_label ] , "loop" , statement ;
do_stmt        = [ loop_label ] , "do" , block , "while" , "(" , expression , ")" , ";" ;
```

The full authoritative grammar is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf);
M4 additions (unchanged in M5) are explained in `spec/02-grammar.md` §02.10.

## Types

| Type | Notes |
|---|---|
| `void` | function return only (`E0319` elsewhere) |
| `bool`, `i32`, `i64`, `u32`, `u64` | Copy scalars; no implicit conversions; signed overflow and invalid shift counts trap `R0002`, unsigned arithmetic wraps; bitwise ops `& \| ^ ~` use two's-complement bits (§04.20) |
| `f32`, `f64` | IEEE-754 binary32/binary64 Copy Send scalars; contextual decimal literals, `+ - * /`, unary `-`, comparisons; division by zero yields IEEE inf/NaN and never traps; no `%`/bitwise/logical ops; `==`/`!=`/ordering follow IEEE NaN and signed-zero rules (§03.20, §04.6) |
| `str` | immutable byte string (len 0..65,535), Copy; byte indexing `s[i] -> i32`, bytewise ordering, and builtins |
| `chan`, `chan[T]`, `mutex`, `mutex[T]`, `atomic`, `atomic[T]` | Copy Send/Share concurrency handles; bare `chan`/`atomic` are `[i64]`, bare `mutex` has no payload (§10.2–§10.3, §10.6) |
| `Thread` | predeclared move-only, non-Send thread handle (not storable in aggregates) |
| `buf` | predeclared Copy handle to a runtime slot buffer (`buf_*` primitives) |
| `T[N]` | fixed array of Copy scalar/`str` or reference elements (`&T[N]`/`&mut T[N]`), 1..65,536; Copy for scalar/str elements, move-only for reference elements |
| `struct`, `enum` | user product/sum types, generic/nested/recursive (recursive cycles require a terminating enum base case and use pointer-sized boxed values); fields/payloads may hold references with §07.2 lexical-origin rules (drop-managed structs cannot contain references, `E0349`); move-only |
| `Option[T]`, `Result[T, E]` | prelude generic enums (auto-imported) |
| `&T`, `&mut T` | shared/mutable references (parameters, lexically scoped locals, non-escaping returns, struct fields, enum payloads, reference arrays, and generic arguments; §07.2 lexical-origin rules) |
| `&[T]`, `&mut [T]` | fat-pointer slice views (16 bytes `{ptr, len}`; `T` Copy scalar/`str`); bounds-checked indexing/range slicing/`slice_len`, slice literals, array borrows; parameters/locals/returns only (not fields/payloads) |
| `*T`, `*mut T` | nullable Copy raw pointers to Copy scalar/`str`; creation/deref/store/arithmetic require a lexical `unchecked` block (`E0368`); null dereference/arithmetic traps `R0014`; non-null OOB/dangling deref is the documented unchecked UB boundary |

* Struct fields and enum payloads may be nested aggregates/arrays/generic
  types, references (`&T`/`&mut T`; drop-managed structs cannot contain
  references, `E0349`), and inhabited recursive aggregates (`Option[Node]`,
  `List::Cons(i32, List)`, mutually recursive structs/enums, generic recursive
  types). Recursive aggregate values use one pointer-sized owned box per value
  and are move-only; a by-value cycle with no terminating enum base case is
  `E0328`, generic instantiation depth > 32 is `E0343`, `void` is `E0319`,
  `Thread` is `E0343`, and drop-managed types (including a recursive type's
  own field) are `E0349`. References remain rejected in cast targets,
  constants/globals, and explicit slot builtin type arguments (`E0327`).
* Casts `x as T` are total and never trap (`E0324` for invalid source/target):
  integer/bool bit extension/truncation (untyped literal uses target if it
  fits, else `i32`), bool/integer -> `f32`/`f64` (round-to-nearest-even),
  `f32` <-> `f64`, and `f32`/`f64` -> integer (truncate toward zero, clamp to
  target range, NaN -> 0). No strings/aggregates.
* `==`/`!=` work on integers, floats, bools, and strings; `< <= > >=` work on
  integers, floats, and strings (bytewise lexicographic over unsigned bytes,
  shorter proper prefix first); float NaN is unequal to everything (ordered
  comparisons false), and `-0.0 == 0.0`; `str` equality uses `str_eq`; mixed
  `str`/non-`str` comparisons are `E0314`; structs/enums/arrays have no
  equality operators. No implicit conversion between `f32`/`f64` or
  integers/floats (`E0314`).

### Generics

```agr
// no_run: generic syntax overview
struct Pair[T] { T first; T second; }
enum Maybe[T] { Empty, Present(T) }
T first_of[T](Pair[T] p) { return p.first; }
```

Generic declarations take at most 8 type parameters; uses supply explicit
type arguments (`Pair[i32]`, `first_of[i32](p)`, `Maybe[i32]::Present(3)`).
Type parameters may carry static trait bounds (`T: Show + Ord`) on structs,
enums, functions, implementations, and methods; each concrete instantiation
must satisfy every bound (`E0363` at the offending type argument). Instances
are monomorphized and cached; wrong/missing arguments are `E0342`;
instantiation depth is capped (`E0343`). `extern` functions cannot be generic.

### Traits and implementations

M5 adds explicit, statically resolved traits (no inference, no dynamic
dispatch, no vtables; `spec/03-types.md` §03.22, §04.23, §06.16):

```agr
// run: explicit static trait, bounds, generic impl, and method call
trait Show {
    str show(Self v);
}

impl Show for i32 {
    str show(i32 v) {
        if (v == 7) { return "seven"; }
        return "other";
    }
}

struct Box[T: Show] {
    T value;
}

impl[T: Show] Show for Box[T] {
    str show(Box[T] b) { return b.value.show(); }
}

str describe[T: Show](T x) { return x.show(); }

i32 main() {
    i32 n = 7;
    print_str(describe[i32](n)); print_nl(); // expect: seven
    Box[i32] b = Box[i32] { value: 7 };
    print_str(b.show()); print_nl(); // expect: seven
    return 0;
}
```

* `trait Name[P...] [: Super+...] { type Item; Ret method(Self first, ...); ... }`
  declares optional generic parameters (for example
  `trait From[E] { Self from(E value); }`), associated types (`type Item;`),
  and signature-only methods. For a non-generic trait the first parameter is
  exactly by-value `Self`; generic traits may use `Self` in return/parameter
  positions (as in `From`, whose conversion methods are reached through `?`
  conversion resolution). Supertraits (including generic supertraits
  `Super[Args]`) must be implemented too (`E0363` if missing; wrong
  trait-argument counts are `E0421`; cyclic supertraits are `E0367`). Trait
  names conflict with type names (`E0302`).
* `impl[P: Bound+...] Trait[Args] for Type { type Item = T; method bodies... }`
  supplies trait arguments, associated type bindings, and exactly the trait's
  methods with matching substituted signatures/bounds (`E0365`; missing/extra
  associations are `E0419`). Implementation targets plus trait argument
  patterns are coherent: overlapping/unifiable pairs are `E0364` at the second
  implementation's trait name. Generic impl parameters are bound from the
  impl target and trait arguments (used by `From[E]` conversion resolution). A
  blanket implementation for a bare type parameter is `E0366`.
* `Self::Item`, `T::Item` (for a bound generic parameter), and concrete
  `Base::Item` projections resolve statically through the unique applicable
  implementation binding (`E0420` if unknown/unbound/ambiguous). They may be
  used in trait/impl method signatures, impl bodies, generic bounds/returns/
  fields, and nested type arguments.
* Generic type parameters may be higher-kinded constructor parameters
  `F[_]`/`F[_, _]` with matching-arity generic structs/enums passed as
  arguments (`Wrap[Option, i32]`, `Wrap[Box, i32]`, `Wrap2[Result, i32, bool]`)
  and applied as `F[T...]` in type positions; malformed kinds/applications
  report `E0422`. Template parameter bounds are checked at application.
* `impl Type { ... }` / `impl[T] Box[T] { ... }` declares inherent methods
  without a trait. Methods take `Self` (or the target type) by value and take
  precedence over trait methods with the same name; overlapping inherent impls
  with the same method name are `E0423`, and prototypes/mismatched receivers
  are `E0424`.
* `x.method[U](args)` is a static call; the receiver is evaluated first, then
  arguments left-to-right, and is passed by value as `Self` (Copy receivers
  copy, move-only receivers move). There is no implicit borrow/dereference.
  Method calls are direct calls after monomorphization and are not allowed in
  contracts (`E0333`) or constants (`E0352`).
* Remaining unsupported forms report `E0366`: trait objects/dynamic dispatch,
  blanket implementations over bare type parameters, and negative impls for
  traits other than the built-in `Send`/`Share` markers. Operator overloading,
  higher-order/curried HKT forms, and bounds on HKT constructor parameters do
  not exist (`E0422` for the HKT forms).

### Constants (module and block scope)

Immutable compile-time constants use explicit types and literal or
constant-expression initializers at top level and as a direct block item
(`spec/03-types.md` §03.19, §04.21, §06-declarations.md §06.13):

```agr
const LIMIT: i32 = 100;
const DOUBLE: i32 = LIMIT * 2;
const NAME: str = "aegir";
const READY: bool = LIMIT > 0 && NAME == "aegir";

i32 main() {
    const STEP: i32 = DOUBLE / 10; // 20
    print_i32(STEP); print_nl();    // expect: 20
    return 0;
}
```

* Supported types: `bool`, `i32`, `i64`, `u32`, `u64`, `str`.
* Initializers may use literals, other visible constants (module constants
  including imported ones in any order; earlier block constants in the same
  or enclosing block, or the constant itself as a cycle error), parentheses,
  unary `-`/`!`/`~`, binary arithmetic/bitwise/shift/comparison/equality/
  logical operators, short-circuit `&&`/`||`, and integer/bool casts (`as`).
  Calls, fields, indexing, arrays, structs/enums, borrows, dereference, `?`,
  `spawn`, and local/parameter references are `E0352`.
* Values are evaluated at compile time and folded into literals at each use;
  they have no runtime storage or initialization. Signed overflow, divide/
  modulo by zero, and bad shift counts are compile-time `E0352` (unsigned
  arithmetic wraps as usual); short-circuiting skips unevaluated operands.
* Constants are immutable: assignment is `E0352`, borrowing is `E0405`,
  dereference is `E0329`. Module constant names share one flat namespace with
  functions/builtins and are visible across all loaded modules (duplicates are
  `E0302`). Block constants are lexically scoped and shadowable (including
  shadowing module constants, outer block constants, and locals); duplicate
  names in the same block are `E0302`, later block constants are not in scope
  (forward references are `E0301`/`E0316`), and block constants may reuse
  function/builtin names in value position. Block constants are visible in
  loop clauses in their enclosing block but not in function contract clauses
  (checked before the body).

## Globals and prototypes

* **Mutable module globals:** `global NAME: Type = expr;` at top level declares
  synchronized mutable storage. Supported types are atomic scalars
  `bool`/`i32`/`i64`/`u32`/`u64`/`f32`/`f64`, and synchronized values `str`,
  `chan`, `mutex`, `atomic`, Copy arrays, Send structs/enums, and restricted
  references (`E0358` for unsupported/non-Send types; `void` `E0319`,
  unknown `E0303`). Pure compile-time `bool`/integer constant initializers are
  folded statically with `const` rules (compile-time traps `E0358`); all other
  initializers (including floats/strings/aggregates/handles/references and
  runtime scalar expressions) run before `main` in deterministic dependency
  order (direct and transitive mutable-global references; ties by combined
  declaration order). Self-references/cycles and `spawn` in reachable
  initializers are `E0358`; type mismatches `E0304`, literal ranges `E0317`/
  `E0353`. Non-Copy aggregate globals cannot be moved out by value (`E0401`);
  field/index reads, field/index/whole assignment, compound numeric updates,
  and whole-global replacement are supported. Drop-managed struct globals run
  their destructor once on replacement and in reverse initialization order on
  normal exit (single-threaded programs only). Atomic scalar cells use
  sequentially consistent load/store; non-scalar cells copy under a runtime
  process-wide lock (compound/field steps are not atomic RMW). Programs with
  `spawn` reject reference globals, drop-managed globals (`E0358`), and global
  borrows (`E0405`). Globals share the flat top-level value namespace
  (duplicates/builtin collisions `E0302`); locals/block constants shadow them;
  contract references are `E0333`.
* **Global borrows and reference globals (single-threaded):** `&g`/`&mut g`
  may temporarily borrow a mutable non-reference global in a call argument or
  expression in programs without `spawn`, with the same borrow conflict rules
  as locals (`E0402`/`E0403`); binding a borrow of a global into a reference
  local is `E0408`, and returning a global reference is `E0408`.
  `global r: &T = &g;` / `&mut T = &mut g;` creates a static alias to an
  earlier-declared global of exact non-reference type; multiple shared aliases
  are allowed, `&mut` is exclusive, direct uses of the aliased target are
  `E0402`, and `r` supports `*r`, `r.field`, field assignment for `&mut`, and
  reference-parameter passing. Reference-global bindings are not assignable
  (`E0406`).
* **Non-extern prototypes:** `Type name(params);` at top level shares the
  function/value namespace and must match exactly one body-defined function
  (or generic template). Non-generic signatures match by resolved types;
  generic prototypes match a generic template with the same type-parameter
  count and positionally alpha-equivalent return/parameter types. Prototype
  `requires`/`ensures` clauses (allowed on non-generic and generic prototypes)
  must each structurally match a distinct same-kind clause on the definition
  (parameter/type-parameter names may differ; definition may have extra
  clauses). Missing/mismatched definitions or unmatched clauses are `E0359`;
  duplicates/genericity mismatches with other declarations follow `E0302`
  (`E0359` when the prototype is left unmatched). Prototypes emit no runtime
  code/bytecode; calls and `spawn` resolve the definition. Package interfaces
  include prototype signatures and contract source text.

## Expressions

* Literals, variables, calls `f(args)`, generic calls `f[T](args)`,
  `Enum::Variant` / `Enum[T]::Variant(args)`, struct literals
  `Name { field: expr, ... }` (fields in any order, evaluated source order),
  `spawn f(args)`, parentheses.
* Postfix `.field` and `[index]` in any chain (`a.b[i].c`), auto-dereferencing
  references for field access. Arrays and `str` index with an `i64` (`E0344`
  otherwise); array results have the element type and out-of-range traps
  `R0010`, while `s[i]` yields the `i32` byte `0..255` and out-of-range traps
  `R0011`. String indexing is byte-oriented (UTF-8 bytes) and immutable
  (`s[i] = v` is `E0344`).
* Unary `-` (signed ints/literals and `f32`/`f64`; flips the float sign bit
  including `-0.0`), `!` (bool), `~` (integer bitwise complement; floats are
  `E0314`), `*` (reference deref of a reference variable, field/element, or
  reference-returning call), `&`/`&mut` (borrow a local for a call,
  reference-local initializer, or stored-reference construction).
* Binary precedence (high to low): postfix, unary, `as`, `* / %`, `+ -`,
  `<< >>`, `&`, `^`, `|`, `< <= > >=`, `== !=`, `&&`, `||`. All evaluation is
  left-to-right. `+ - * /` also apply to `f32`/`f64` with IEEE semantics
  (including non-trapping division by zero and canonical NaN); `%`, bitwise,
  and shifts require matching integer types. Bitwise `& | ^ ~` operate on
  two's-complement bits without trapping; `<<` discards high bits, signed `>>`
  is arithmetic, unsigned `>>` is logical, and a shift count outside
  `0..width-1` traps `R0002`.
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
* `s[i]` returns the `i32` byte `0..255` at byte offset `i` (UTF-8 bytes,
  same model as `str_byte`); `i < 0` or `i >= str_len(s)` traps `R0011`;
  non-`str` bases and non-`i64` indices are `E0344`; strings are immutable.
* `s1 < s2`, `<=`, `>`, `>=` compare `str` operands bytewise
  lexicographically as unsigned bytes (shorter proper prefix is less) and
  return `bool`; `==`/`!=` remain byte-wise equality; mixed `str`/non-`str`
  operands are `E0314`.
* `assert(bool)->void` traps `R0012` on false.
* `eprint_str(str)`/`eprint_nl()` write to stderr unbuffered.
* **String interpolation `$"..."`** (§01.12, §03.21, §04.22): literal text uses
  ordinary escapes; `{{`/`}}` emit literal braces; `{expr}` inserts one
  expression. Supported values are `str`, `bool`, integers, and floats;
  without a format specifier they format exactly like the matching `print_*`
  builtin (no quoting/escaping of `str` bytes). Untyped literals default to
  `i32`/`f64`; other types are `E0306` at the expression.
* **Format specifiers** inside placeholders: `{expr:spec}` with
  `spec = [[align][sign][0][width][.precision][type]]` (§02.16):
  * align `<` left, `>` right, `^` center (default right for numeric, left
    for `str`/`bool`); space padding unless zero flag;
  * sign `+` explicit leading `+` on nonnegative numerics, `-` default;
  * zero flag `0` pads numerics with zeros after any sign (requires width);
  * width `1..65535` (`max(width, len)`; core never truncated);
  * precision `0..64` for floats (also requires a float value);
  * integer types `d` decimal, `x`/`X` lower/upper hex, `o` octal, `b`
    binary (negative signed prints `-` plus magnitude; no prefixes);
  * float types `f` fixed, `e`/`E` scientific, `g`/`G` general (default
    precision 6; no type + no precision = canonical `print_f*`; no type +
    precision = general with N significant digits; specials always
    `nan`/`inf`/`-inf`; `-0.0` keeps `-`);
  * `str`/`bool` accept absent type or `s`; integers accept absent or
    `d x X o b`; floats accept absent or `f e E g G`; incompatible or
    malformed specifiers are `E0360` at the offending byte (invalid lexical
    specifier byte such as space is `E0101`).
  Expressions evaluate exactly once left-to-right and formatting follows
  evaluation. Literal-only interpolation folds to one static `str`; default
  non-`str` values and any formatted placeholder allocate one fresh exact
  buffer, plus one per append, trapping `R0013` if the result exceeds 65,535
  bytes or allocation/formatting fails. Interpolation is rejected in `const`
  initializers (`E0352`) and contract clauses (`E0333`). There are no separate
  printf-style format macros or print-prefix format overloads.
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
* `while (cond) [invariant ...;] [decreases ...;] stmt` is a pre-test loop;
  `break`/`continue` target the innermost enclosing loop (`E0309` outside
  loops).
* `for (init; cond; step) stmt`: `init` is a local declaration or empty `;`,
  `cond` is required and `bool`, `step` is optional (lvalue assignment,
  compound assignment, or expression, no trailing `;`); `continue` jumps to
  `step`. `for` accepts the same `invariant`/`decreases` loop clauses after
  its header `)`; entry checks run after `init` and before the first condition,
  and post-iteration checks run after `step` and before the next condition;
  `break` skips post checks.
* `loop stmt` is an unconditional infinite loop (`break` exits; `continue`
  starts the next iteration).
* `do { ... } while (cond);` executes its required block body at least once,
  then evaluates the `bool` condition (`E0307`); `continue` jumps to the
  condition, `break` exits without evaluating it. Body locals are not visible
  in the condition.
* Any loop (`while`, `for`, `loop`, `do ... while`) may be labeled `name:` for
  `break name;`/`continue name;` targeting an enclosing labeled loop. A
  duplicate active loop label, general-label duplicate/conflict, unknown or
  ambiguous target, or unknown loop target is `E0354`; control clauses on
  `loop`/`do` are rejected with `E0355`.
* `goto label;` jumps within the same function to `label: statement` (general
  statement labels; a label immediately before a loop keyword is its loop
  label and also a `goto` target). General labels are unique function-wide
  and cannot conflict with loop labels; `goto` may target the same or an
  enclosing scope (jumping outward runs exited-scope defer/drop cleanup), but
  jumping into a nested scope or bypassing/re-entering a direct local,
  constant, or `defer` declaration is `E0361` at `goto`. Backward `goto` cycles
  reject moving outer non-Copy values (`E0401`); `goto` inside a defer body is
  `E0357`; labels do not change guaranteed-return except `label: S` has `S`'s
  guarantee and `goto` is false. The bootstrap subset rejects `goto`/general
  labels.
* `defer statement` (direct block item only; keyword `defer`) registers its
  statement/block to run at the end of the innermost enclosing block scope in
  reverse registration order, interleaved with destructors. Deferred bodies
  run on block exit, `return`, `break`/`continue`, and `?` (after `ensures` on
  function exit), run per loop iteration when in a loop body block, read outer
  values at execution time, and do not run on traps. A deferred body may not
  transfer control out (`return`/`?`/`break`/`continue` targeting outside),
  may not reference non-Copy outer locals/params, and `defer` outside a direct
  block item is `E0357`.
* `match (scrutinee) { pattern [if guard] => stmt ... }` is an exhausted
  statement over an enum/bool/integer scrutinee; patterns include `_`, bool
  and integer literals (including negative), and `Enum::Variant` with payload
  bindings; an optional bool guard `if expr` falls through to the next arm
  when false. `match (scrutinee) { pattern [if guard] => expr, ... }` is the
  expression form (comma-separated expression arms, all the same non-void
  type; arm type mismatches are `E0356`). Payload bindings are fresh locals in
  the arm scope; duplicate/unreachable arms and incompatible patterns are
  `E0326`, and unguarded coverage (guards do not count) is required (`E0325`).
  A directly-named local scrutinee is shared-borrowed and not moved; other
  scrutinee expressions are evaluated once. No fallthrough.
* `return [expr];` must match function return type (`E0308`); non-void
  functions must structurally guarantee a return (`E0312`; `while`/`for`/
  `loop`/`do ... while` never guarantee it).
* Assignments (`lvalue = expr;`) and compound assignments (`lvalue += expr;`,
  `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`; `f32`/`f64` targets
  allow only `+= -= *= /=`, integer targets allow all with §04.6/§04.20 trap
  rules), expression statements (`expr;`), and empty `;` complete the statement
  set.

### Contracts

Functions may carry `requires expr;`/`ensures expr;` clauses after the
parameter list; `while` and `for` loops may carry `invariant expr;`/`decreases
expr;` (contracts on `loop`/`do` are `E0355`).
Clauses are pure boolean/integer linear expressions over parameters/locals and
`result`/`old(param)` in `ensures` (`E0333` for invalid fragments/types/scope).
Runtime checks always run: failures trap `R0006` (precondition), `R0007`
(postcondition), `R0008` (invariant), `R0009` (decreases). `aegir verify`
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

Top-level declarations are module-private unless marked `pub`; cross-module
references to non-`pub` items report `E0368`.


Top-level `import a::b;` loads modules from the entry directory, stdlib root,
or package dependency roots (§14). All declarations share one namespace;
missing modules are `E0341`, cycles `E0340`, duplicates `E0302`. The prelude
is auto-imported. A directory with `lang.toml` is an optional package with
path dependencies, features, `lang.lock`, `--locked`/`--offline`, and vendor
support; single-file programs need no manifest. See
[`spec/modules.md`](../../spec/modules.md) and
[`spec/packages.md`](../../spec/packages.md).

## Memory model, concurrency, FFI

* **Copy types:** scalars (including `f32`/`f64`), `str`,
  `chan`/`mutex`/`atomic`/`buf`, fixed arrays of Copy scalars, references (as
  views). **Move-only:** structs, enums, `Thread`, and fixed arrays of
  references (`&T[N]`/`&mut T[N]`). Moving transfers ownership; use-after-move
  is `E0401`.
* **References:** `&T`/`&mut T` may be function parameters, lexically scoped
  locals (`&i32 r = &x;`), non-escaping returns (`&i32 f(&i32 p) { return
  p; }`), struct fields, enum payloads, reference arrays, and generic
  arguments. Borrow rules enforce no aliasing mutable borrows or mutation of
  borrowed/immutable values (`E0402`–`E0407`); reference locals hold their
  lexical borrow until the enclosing scope ends, mutable references cannot be
  copied (`E0402`) but can be consumed/reborrowed (a `&mut T` argument is
  accepted where a `&T` parameter is expected), and escaping requests
  (local-origin returns/stores, storing through a reference, unprovable
  reference initializers) are `E0408`. Stored references promote lexical
  borrows or consume mutable holder capabilities; `&mut` fields cannot be
  read through shared references (`E0404`), drop-managed structs cannot
  contain references (`E0349`), and reference-containing types are not Send
  (`E0332`). Binding a call result returning a reference to a reference local,
  returning a call result reference, and assigning through a returned
  reference remain unsupported. Outer non-Copy values cannot move inside
  loops.
* **Slices and raw pointers:** `&arr`/`&mut arr` and `&arr[lo..hi]` borrow local
  fixed arrays as checked slices following reference borrow rules; slice
  indexing `s[i]` and range slicing `s[lo..hi]` trap `R0010` out of bounds;
  slice-context literals `[e0, ...]` allocate fresh process-lifetime runtime
  storage (`R0013` on failure, max 65,536 elements; empty `[]` allowed).
  `slice_len(s)` returns the dynamic length. Raw pointers are created only
  inside `unchecked` (`&x as *T`/`&mut x as *mut T`, slice casts, `0 as *T`),
  dereferenced/stored/written with `*p`/`*p = v`, and offset with `p ± i64`
  (`p += n`/`p -= n`); any such operation outside `unchecked` is `E0368`, null
  deref/arithmetic traps `R0014`, and pointer-poison/dangling/OOB use is the
  `unchecked` UB boundary (no pointer comparisons/casts to integers).
* **Heap:** explicit `str_concat`/string-slice viewing, slice-literal storage,
  and `buf_*`/`slot_*` primitives; no GC/RC/destructors; allocation failure
  traps `R0013`; bounds trap `R0010`/`R0011`.
* **Concurrency:** `spawn f(args)` creates a move-only `Thread` for a defined
  `void` top-level function; `join`/`detach` consume it. `chan`/`chan[T]`,
  `mutex`/`mutex[T]`, and `atomic`/`atomic[T]` are Copy Send/Share handles
  (`spec/concurrency.md` §10): bare `chan`/`atomic` are `i64`, bare `mutex`
  has no payload; `chan[T]`/`mutex[T]` require Send non-drop payloads,
  `atomic[T]` accepts `bool`/`i32`/`i64`/`u32`/`u64`, and `*_ord` builtins
  accept string-literal atomic orderings/fences. `select { ... }` chooses
  ready `chan_recv`/`chan_send`/`chan_closed`/`default` arms with
  deterministic cyclic fairness; `scope { ... }` auto-joins scoped spawns and
  permits Share-checked borrows of enclosing locals; `async f(args)`/`await`
  run FIFO M:N tasks (`task_set_workers`, `task_cancel`, `task_cancelled`,
  `task_sleep_ms`); `atomic_wait`/`atomic_wake_*` require `unchecked`.
  Non-Send `spawn` arguments are `E0332`.
* **FFI:** `extern "C" Type name(params);` accepts C-compatible scalars
  (`bool`/integers/`f32`/`f64`), flat structs, pointers (`*T`/`*mut T`),
  references (`&T`/`&mut T`), slices (`&[T]`/`&mut [T]`), length-delimited
  `str`/C strings, and callback function pointers (`fn(...) -> ...`) under the
  native backend (`f32`->`float`, `f64`->`double`); VM calls trap `R0005`;
  invalid signatures are `E0330` (`spec/ffi.md` §11). FFI calls/callbacks
  carrying pointer/reference/slice/string/callback types require a lexical
  `unchecked` block (`E0368`); value-only calls remain safe.

## Standard library

`prelude` (`Option`/`Result`/`Error` and combinators), `core`, `io`, `math`, `os`, `testing`,
`text::string`, `collections::{vec,map,set}` are written in Aegir and
documented in [`docs/reference/stdlib/`](stdlib/index.md). See
[`spec/stdlib.md`](../../spec/stdlib.md) and the [guide](../guide/README.md).

## Errors and diagnostics

Diagnostics are `path:line:col: error[E####]: message` with a source line and
caret; at most one per invocation. `--json` emits schema version 1 on stdout.
Runtime traps print `runtime error[R####]: message` plus source-located
`  at file:line:col in func` frames and exit 101; an uncaught exception
`R0015` reports the structured throw-site frame snapshot captured at `throw`
(preserved across join/await/scope propagation; capped at 32 with a
`... N more frames` marker). All codes/traps/warnings are
registered in [`spec/diagnostics.md`](../../spec/diagnostics.md) with fix
examples in [errors.md](errors.md). Lint warnings `W0101`–`W0106`/`W0199`/`W0200` are
emitted only by `aegir lint`.

## M5 additions

M5 keeps the M4 language surface and adds bounded file/program-argument
builtins: `fs_read_file(str, &mut str) -> bool`, `fs_write_file(str, str) ->
bool`, `fs_exists(str) -> bool`, `arg_count() -> i32`, and `arg_at(i32) ->
str` (program arguments after `--` in `aegir run`). It also adds the `E0347`
removed/changed syntax diagnostic and the `W0200` deprecation lint warning.
See [`spec/03-types.md`](../../spec/03-types.md) §03.2,
[`spec/compatibility.md`](../../spec/compatibility.md) §20, and
[`spec/bootstrap.md`](../../spec/bootstrap.md) §19 for the self-hosting subset.

## Production safety additions

These additions extend M5 without changing existing programs:

* **Error propagation `?`:** postfix `?` works on `Result[T, E]`, `Option[T]`
  (in `Option`-returning functions), and custom two-variant result-like enums
  (variant 0 success, variant 1 error). Success unwraps; `Err`/`None` returns
  early after `ensures` checks and active destructor drops. Differing error
  types convert through the prelude `From[E]` trait (`impl From[S] for T`);
  missing/ambiguous/invalid conversions are `E0409`, and success/return shape
  mismatches are `E0348`.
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
  `spec/unchecked-waivers.toml` by `aegir audit`, which also rejects
  non-printable annotation bytes. Checks are never disabled.
* **C ABI:** `@repr(c)` marks a non-generic struct as C-layout (fields checked
  with `E0351`, size/alignment/offset `_Static_assert`s emitted);
  `extern "C" Ret name(params) { body }` exports an Aegir function under the
  exact C symbol; `aegir build --emit=header` prints the generated header.
  C ABI rules apply (`E0330`); pointers, references, slices, `str`/C strings,
  callback function pointers, and ownership/allocator helpers are accepted
  under the `unchecked` boundary; custom/non-C calling conventions remain
  deferred.
* **RAII guard:** `import sync;` provides `MutexGuard`/`mutex_guard(mutex)`;
  dropping the move-only guard unlocks the mutex (`stdlib/sync`).

Module and block constants (`const NAME: Type = expr;`) are described above
under Constants; mutable module globals (runtime initialization, non-scalar
storage, restricted borrows/reference aliases, drop cleanup) and non-extern
prototypes (generic and contract-bearing matching) are described under
Globals and prototypes.

## Error values, first-class functions, and exceptions

* **Function values and lambdas:** `fn(T1, ..., Tn) -> R` is a first-class
  Copy Send/Share value type (parameters, returns, locals, globals, struct
  fields, enum payloads, generic arguments; no fixed arrays, `E0343`). A
  concrete defined top-level function name (non-generic, non-extern,
  non-export, non-drop, non-prototype) or a lambda
  `fn(T1 p1, ...) -> R { block }` produces a value; other function namespace
  entries are `E0410` and builtins `E0316`. Lambdas capture Copy outer locals
  by value snapshot (scalars, `str`, Copy handles, nested function values;
  aggregates/references/slices/pointers and block-scoped constants are
  `E0411`) and may nest. Calling `f(args...)` when `f` is a local/parameter/
  global of function type is an indirect call; arguments follow ordinary call
  rules, type arguments on a value are `E0342`, and mismatched signatures are
  `E0370`. Named function values and capture-free lambdas allocate nothing;
  closures with captures allocate one tracked environment record at creation.
  Function values are internal two-word `ag_fn` values and are not FFI-safe;
  raw C callback `fn(...) -> ...` types in `extern "C"`/`@repr(c)`/local
  callback positions remain the separate C callback surface (§11). See
  [`spec/03-types.md`](../../spec/03-types.md) §03.22 and
  [`spec/04-expressions.md`](../../spec/04-expressions.md) §04.3.
* **Prelude combinators:** `Error` is a non-generic prelude enum
  `Message(str) | Code(i64)`. The prelude also provides generic helpers
  `option_map`, `option_and_then`, `option_or_else`,
  `option_unwrap_or_else`, `option_ok_or`, `option_ok_or_else`, `result_map`,
  `result_map_err`, `result_and_then`, `result_or_else`,
  `result_unwrap_or_else`, `result_ok`, and `result_err`; their callback
  parameters are first-class `fn` values, so named functions and closures both
  work, callbacks run only on the branch that needs them, and combinator
  bodies allocate nothing. See [`spec/stdlib.md`](../../spec/stdlib.md) §18.2.
* **Typed exceptions:** `throw expr;` requires an `Error` value and unwinds to
  the innermost enclosing `try { ... } catch (e) { ... }`, binding `e: Error`
  for the catch block. Unwinding runs active scoped `defer`s and destructors
  in reverse order (`ensures` of thrown-out functions are skipped). Cleanup
  bodies may not throw or call a `may_throw` function (`E0357`/`E0369`).
  Spawned/async targets store an uncaught `Error` plus throw-site backtrace on
  their handle; `join`/`await` re-raise it in the parent, and `scope` exit
  joins tracked threads in spawn order and raises the first child exception
  (an exception already unwinding from the scope body wins). Detached threads
  trap `R0015` from the child. Traps `R0001`–`R0015` remain process-aborting
  and are never caught. An exception uncaught at `main` traps `R0015`
  (exit 101) after cleanup, printing the preserved structured throw-site frame
  lines. See [`spec/03-types.md`](../../spec/03-types.md) §03.22,
  [`spec/05-statements.md`](../../spec/05-statements.md) §05.18/§05.20, and
  [`spec/08-errors.md`](../../spec/08-errors.md) §08.2.
* **Known limitation:** expression temporaries already pushed onto the
  operand stack when a later call throws (for example a drop-managed argument)
  are discarded without their destructor; scoped locals, parameters, `defer`
  blocks, and drops run.

## Float additions

IEEE-754 `f32`/`f64` are accepted across the host stack (VM, reference
interpreter, native C backend):

* **Types and literals:** `f32` and `f64` are Copy Send scalars valid in
  locals, parameters, returns, struct fields, enum payloads, fixed arrays,
  references, generic type arguments, and `slot_load`/`slot_store`; layout is
  4/4 and 8/8 bytes and FFI maps them to C `float`/`double`. Decimal float
  literals are contextually typed with round-to-nearest-even and `E0353` on
  overflow/underflow-to-zero; there are no implicit conversions (`E0314`).
* **Operations and runtime:** `+ - * /`, unary `-`, `== != < <= > >=` (NaN
  unequal/false, `-0.0 == 0.0`), and compound `+= -= *= /=`. Division by zero
  yields IEEE `±inf`/NaN and never traps; `0.0/0.0` is NaN; `-0.0` prints
  `-0`. `print_f32`/`print_f64` print canonical `nan`/`inf`/`-inf`/`-0` or
  `%.9g`/`%.17g` text (§04.4). Optimizer constant folding preserves IEEE
  NaN/-0/inf/division semantics and never elides float identities.
* **Casts:** bool/integer/float -> integer/float with total semantics:
  round-to-nearest integer->float, exact `f32`<->`f64`/overflow-to-inf,
  truncating saturating float->integer with NaN -> 0 (§04.12).
* **Excluded:** floats are rejected in contract clauses (`E0333`), and the
  bootstrap subset compiler continues to exclude them (`spec/bootstrap.md`
  §19.1). `%`/bitwise/shift/logical operators reject float operands (`E0314`).

## Match extensions

Match is both a statement and a primary expression. Statement arms end with a
statement and have no separators; expression arms are expressions separated by
commas (no trailing comma) and must all produce the same non-void value type
(`void` or inconsistent arms are `E0356` at the offending arm expression).
In expression position the expected type context (local initializer,
assignment, return, call argument, struct field) types literal arms; without a
context the first concrete arm type wins, and all-untyped integer/float arms
default to `i32`/`f64`. Patterns are `_` (wildcard), `true`/`false` (bool
scrutinees), `[ "-" ] int_literal` (integer scrutinees, range-checked with
`E0317`), and `Enum::Variant[(bindings)]` (enum scrutinees). A guard
`pattern if expr` must be `bool` (`E0307`) and is evaluated after payload
bindings are bound; a false guard continues with the next arm. Guarded arms
do not contribute exhaustiveness, and duplicate/unreachable arms are `E0326`
(guarded repeats are allowed). Exhaustiveness requires all enum variants/bool
values or an unguarded `_` (integers require an unguarded `_`), else `E0325`.
See `spec/03-types.md` §03.9, `spec/04-expressions.md` §04.14, and
`spec/05-statements.md` §05.12.

Traits/implementations/bounds/method calls report `E0362`–`E0367`; slice and
raw pointer operations report `E0368` outside `unchecked`; error values report
`E0369` invalid exception operation and `E0370` invalid function type
parameter; see the language reference entries below and
`spec/03-types.md` §03.22.

Concurrency extension (accepted, §10.6–§10.12): generic payload handles
`chan[T]`/`mutex[T]`/`atomic[T]` (Send/Copy/drop bounds, try/closed probes,
`mutex_get`/`mutex_swap`), explicit atomic orderings and fences via `*_ord`
string-literal builtins (`E0373`), `select { chan_recv(...) | chan_send(...) |
chan_closed(...) | default => stmt }` with deterministic cyclic fairness
(`E0372`), `scope { ... }` scoped threads with Share-checked outer-local
borrows and automatic joins, `async f(args)`/`await(t)` tasks on a
work-stealing stackful M:N worker pool with `task_cancel`/`task_cancelled`/
`task_sleep_ms`, `clock_now_ms`/`timer_after`/`timer_expired`/
`timer_remaining_ms`/`timer_wait`/`task_await_timeout`, unchecked-gated
`atomic_wait`/`atomic_wake_one`/`atomic_wake_all`, unchecked-gated
`raw_alloc`/`raw_free`/`ptr_addr`/`ptr_from_addr`/`ptr_atomic_*` and
`collections::lockfree`, `@thread_local` globals with per-thread allocator
builtins, and Send/Share marker impls/opt-out (`E0439`/`E0440`/`E0441`).

Still deferred: `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, user-defined/generic
exception types, trait objects/dynamic dispatch, blanket trait implementations
and higher-order/curried higher-kinded forms, non-Copy generic collections,
printf-style string format macros, custom/non-C calling conventions, forced
preemption of pure-compute task loops, and distributed/remote concurrency
surfaces.
