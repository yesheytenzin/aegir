# Aegir M3 language reference

This page is the user-friendly reference for Aegir `0.4.0-m3` (M3). The
normative specification is [`spec/`](../../spec/00-overview.md) and the
normative grammar is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); if
this page and the specification disagree, the specification wins. Aegir is a
C-family systems language: braces delimit blocks, semicolons terminate
statements, declarations are explicit and C-like (`Type name = expression;`),
types precede names, newlines are whitespace, and there is no automatic
semicolon insertion, no `:=`, and no type-inference binding syntax.

## Lexical structure

### Source files, encoding, lines, and comments

- Source files have the extension `.agr`; `lang run` and `lang check` require
  the exact lowercase extension. One `.agr` file is one implicit module.
- Source bytes must be valid UTF-8. A single UTF-8 BOM (`EF BB BF`) at byte 0
  is allowed and ignored. A raw NUL byte anywhere (including comments/strings),
  invalid UTF-8, or unknown punctuation is `E0101` at that byte.
- The maximum source file size is 16,777,216 bytes (`E0205` at 1:1).
- A line terminator is LF (`0x0A`); CR is whitespace (CRLF is CR then LF).
  Lines and columns are 1-based; columns are **byte** columns.
- Whitespace is only space, tab, LF, CR. Newlines carry no statement
  termination semantics.
- `//` line comments end before LF; `/* ... */` block comments are non-nested
  and must close (`E0103` at the opening `/`). UTF-8/NUL rules apply in
  comments and strings.

### Identifiers and keywords

Identifiers are ASCII `[A-Za-z_][A-Za-z0-9_]*`, case-sensitive, max **255**
bytes (`E0105`). `_` alone is valid. The **29 reserved keywords** are:

| Category | Keywords |
|---|---|
| Built-in type keywords | `void` `bool` `i32` `i64` `u32` `u64` `str` `chan` `mutex` `atomic` |
| Boolean literals | `true` `false` |
| Control keywords | `if` `else` `while` `return` `break` `continue` |
| M1 declarations/types/matching | `struct` `enum` `match` `mut` `as` |
| M2 FFI/concurrency | `extern` `spawn` |
| M3 contracts | `requires` `ensures` `invariant` `decreases` |

`mut` appears only in `&mut T` / `&mut x`; ordinary locals and parameters are
mutable bindings as in M0 (there is no `mut` declaration modifier). No other
words are reserved: `for`, `loop`, `let`, `import`, `Option`, `null`, etc. are
ordinary identifiers (and may produce syntax/type errors where unsupported).
`result` and `old` are contextual names inside `ensures` only, not keywords.
`Thread` is a predeclared type name (not a keyword); a user type named
`Thread` is `E0302`. The 21 builtin names listed under
[Builtin functions](language.md#builtin-functions) are ordinary identifiers
predeclared in the function namespace.

### Literals

- **Integer literals** are decimal `[0-9](_?[0-9])*` with underscores only
  between digits; no hex/octal/binary/float/char literals. Value range is
  `0 .. 2^64-1` (`E0106`). Leading zeros are decimal. An integer literal has
  no inherent type; it is contextually typed (§03.3) with range checks (`E0317`
  for a literal outside its contextual type's range). Unary `-` directly
  applied to a literal folds to a negative literal before range check, so
  `-9223372036854775808` is a valid `i64` value.
- **Boolean literals** are `true` and `false` (`bool`).
- **String literals** are double-quoted; no interpolation/raw/multiline
  forms. Escapes are `\n` `\t` `\\` `\"` `\0`; any other escape is `E0104` at
  the backslash. Unescaped raw LF/CR or EOF is `E0102` at the opening quote;
  raw controls in strings are `E0101`. Decoded length is at most 65,535 bytes
  (`E0107`). Strings are immutable `str` values; M1 still has no string
  concatenation, comparison, indexing, or length operation.

### Punctuation and operators

The token set is:

```text
( ) { } ; , . : :: = => + - * / % ! == != < <= > >= && || &
```

Tokens use maximal munch: `::`, `=>`, `==`, `!=`, `<=`, `>=`, `&&`, and `||`
are single tokens; single `&` is the borrow/reference token (bitwise AND is
not supported); `:` is used in struct literal fields and `::` separates an
enum type from a variant. `.` is field access, not a float point. Single `|`
is invalid (`E0101`). There are no tokens for `++`, `--`, `->`, `:=`, `+=`,
`-=`, `*=`, `/=`, `%=`, `^`, `~`, `<<`, `>>`, `?`, `[`, `]`, `'`, `#`, `@`,
`$`, or backtick (such bytes are `E0101` outside strings/comments; `+=` lexes
as `+` then `=` and is rejected by the parser).

### Implementation limits

| Item | Limit | Violation |
|---|---|---|
| Source file size | 16,777,216 bytes | `E0205` at 1:1 |
| Identifier length | 255 bytes | `E0105` at identifier start |
| Integer literal value | `0 .. 2^64-1` | `E0106` at literal start |
| String literal decoded length | 65,535 bytes | `E0107` at opening quote |
| Block nesting depth | 256 | `E0205` at `{` |
| Statement nesting depth | 256 | `E0205` at first token |
| Expression delimiter/unary depth | 256 | `E0205` at token opening level 257 |
| Parameters per function | 255 | `E0205` at 256th parameter's type |
| Struct fields per struct | 16 | `E0205` at 17th field's type |
| Variants per enum | 64 | `E0205` at 65th variant's name |
| Payload types per variant | 16 | `E0205` at 17th payload type |
| Active runtime call depth | 1024 user activations | `R0003` trap |

Lexical errors are reported for the whole file before parsing and the earliest
byte offset wins (`E0101` invalid character, `E0102` unterminated string,
`E0103` unterminated block comment, `E0104` invalid escape, `E0105` long
identifier, `E0106` int range, `E0107` long string).

## Grammar summary

The authoritative grammar is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf);
[`spec/02-grammar.md`](../../spec/02-grammar.md) explains it. Key productions:

```ebnf
program        = { top_decl } , eof ;
top_decl       = function_decl | extern_decl | struct_decl | enum_decl ;
extern_decl    = "extern" , string_literal , type , identifier ,
                 "(" , [ param_list ] , ")" , ";" ;
struct_decl    = "struct" , identifier , "{" , field_decl , { field_decl } , "}" ;
field_decl     = type , identifier , ";" ;
enum_decl      = "enum" , identifier , "{" , variant_decl ,
                 { "," , variant_decl } , "}" ;
variant_decl   = identifier , [ "(" , type , { "," , type } , ")" ] ;
function_decl  = type , identifier , "(" , [ param_list ] , ")" ,
                 { contract_clause } , block ;
contract_clause = ( "requires" | "ensures" ) , expression , ";" ;
param_list     = param , { "," , param } ;
param          = type , identifier ;
type           = [ "&" , [ "mut" ] ] , ( builtin_type | identifier ) ;
builtin_type   = "void" | "bool" | "i32" | "i64" | "u32" | "u64" | "str"
               | "chan" | "mutex" | "atomic" ;

block          = "{" , { block_item } , "}" ;
block_item     = statement | local_decl ;
statement      = block | if_stmt | while_stmt | match_stmt | return_stmt
               | break_stmt | continue_stmt | assign_stmt | expr_stmt
               | empty_stmt ;
local_decl     = type , identifier , "=" , expression , ";" ;
match_stmt     = "match" , "(" , expression , ")" , "{" , { match_arm } , "}" ;
match_arm      = pattern , "=>" , statement ;
pattern        = identifier , "::" , identifier ,
                 [ "(" , identifier , { "," , identifier } , ")" ] ;
while_stmt     = "while" , "(" , expression , ")" , { loop_clause } , statement ;
loop_clause    = ( "invariant" | "decreases" ) , expression , ";" ;
assign_stmt    = lvalue , "=" , expression , ";" ;
lvalue         = identifier , { "." , identifier } | "*" , identifier ;

expression     = or_expr ;
or_expr        = and_expr , { "||" , and_expr } ;
and_expr       = equality_expr , { "&&" , equality_expr } ;
equality_expr  = relational_expr , { ( "==" | "!=" ) , relational_expr } ;
relational_expr = additive_expr , { ( "<" | "<=" | ">" | ">=" ) , additive_expr } ;
additive_expr  = multiplicative_expr , { ( "+" | "-" ) , multiplicative_expr } ;
multiplicative_expr = cast_expr , { ( "*" | "/" | "%" ) , cast_expr } ;
cast_expr      = unary_expr , { "as" , type } ;
unary_expr     = "-" , unary_expr | "!" , unary_expr
               | "*" , unary_expr | "&" , [ "mut" ] , unary_expr
               | postfix_expr ;
postfix_expr   = primary_expr , { "." , identifier } ;
primary_expr   = int_literal | bool_literal | string_literal
               | call_expr | variant_expr | struct_lit | spawn_expr
               | identifier | "(" , expression , ")" ;
call_expr      = identifier , "(" , [ argument_list ] , ")" ;
variant_expr   = identifier , "::" , identifier ,
                 [ "(" , [ argument_list ] , ")" ] ;
spawn_expr     = "spawn" , identifier , "(" , [ argument_list ] , ")" ;
struct_lit     = identifier , "{" , [ field_init , { "," , field_init } ] , "}" ;
field_init     = identifier , ":" , expression ;
argument_list  = expression , { "," , expression } ;
```

### Lookahead and structural rules

- Top level: `struct`/`enum` start type declarations; `extern` starts an
  `extern_decl`; a type-start token followed by an identifier starts a function
  declaration; anything else is `E0201` (with the `E0204` malformed-declaration
  cases).
- Block item: a builtin type, a reference local-declaration shape, or
  `IDENT IDENT` starts `local_decl`; `IDENT "="` and lvalues followed by `=`
  start assignment; other expression starts produce expression statements;
  `{`, `if`, `while`, `match`, `return`, `break`, `continue`, `;` select their
  productions.
- Unbraced `if`/`else`/`while`/match-arm bodies cannot contain declarations
  (`E0204`).
- Primary expressions: `IDENT "("` is a call; `IDENT "::"` is an enum
  constructor; `IDENT "{"` is a struct literal; `spawn IDENT "("` is a
  `spawn_expr`; other `IDENT` is a variable.
- Assignment is a statement parsed as expression `=` expression only if the
  left side is an lvalue (`identifier`, `identifier.identifier...`, or
  `*identifier`); otherwise `=` is `E0202` missing `;`. No chained/compound
  assignment.
- `match` arms are not comma-separated: each arm ends with its `statement`.
  `match` is a statement, not an expression.
- `else` binds to the nearest unmatched `if`. Function bodies are blocks with
  no trailing semicolon. An empty file is valid syntax and fails sema with
  `E0315` missing `main`.

### Precedence and associativity

| Level | Operators | Associativity | Typing |
|---|---|---|---|
| 1 (lowest) | `\|\|` | left | bool -> bool, short-circuit |
| 2 | `&&` | left | bool -> bool, short-circuit |
| 3 | `==` `!=` | left | bool/bool or same integer type -> bool |
| 4 | `<` `<=` `>` `>=` | left | same integer type -> bool |
| 5 | `+` `-` | left | same integer type -> that type |
| 6 | `*` `/` `%` | left | same integer type -> that type |
| 7 | `as Type` | left | integer/bool -> integer target |
| 8 | unary `-` `!` `*` `&` `&mut` | right | signed int / bool / deref / borrow |
| 9 (highest) | primary, call, enum path, struct literal, `.` field, `( ... )` | — | as specified |

All binary operators are left-associative; unary chains right-to-left
(`--x` is `-(-x)`; `*r.x` is `*(r.x)`). `-1 as u32` is `(-1) as u32`.
Parentheses group only and cannot turn an assignment into an expression.
Constant folding is not required; `1 / 0` is well-typed and traps at runtime.

### Parser limits and syntax errors

Parser limits report `E0205` at the offending token before recursing/allocating
(§02.6). The parser reports one syntax error, the first in token order:

| Code | Base message | When |
|---|---|---|
| `E0201` | `unexpected token` | token cannot start the required category |
| `E0202` | `expected token` | required token/keyword/type/identifier missing (incl. `:`, `::`, `=>`, `(`/`)`, `{`/`}`, `;`, `=`, `,`, type after `as`/`&`) |
| `E0203` | `expected expression` | expression required but next token cannot start one |
| `E0204` | `declaration not allowed here` | global var, prototype, nested function/type, declaration as unbraced body/arm |
| `E0205` | `limit exceeded` | any implementation limit above |

## Types and typing

M1 types:

| Type | Values / rules |
|---|---|
| `void` | no value; only a function return type (§06) |
| `bool` | `true`, `false`; Copy |
| `i32`, `i64` | signed two's-complement integer ranges; Copy |
| `u32`, `u64` | unsigned integer ranges; Copy |
| `str` | immutable byte string 0..65,535 bytes; Copy |
| `chan` | Copy Send/Share handle carrying `i64` messages |
| `mutex` | Copy Send/Share OS mutex handle |
| `atomic` | Copy Send/Share sequentially consistent i64 atomic |
| `Thread` | predeclared move-only join handle (not Send), consumed by `join`/`detach` |
| `struct Name { ... }` | product type with 1..16 Copy scalar fields; **move-only** |
| `enum Name { ... }` | sum type with 1..64 variants and 0..16 Copy scalar payloads each; **move-only** |
| `&T`, `&mut T` | non-owning shared/mutable reference views; **only allowed as parameter types**; Copy view, not storable |

- Struct fields and enum payload types MUST be one of `bool`, `i32`, `i64`,
  `u32`, `u64`, `str` (`E0328` for user/nested types; `E0319` for `void`;
  `E0327` for references; `E0303` for unknown types). No nested aggregates,
  recursive types, arrays, slices, raw pointers, floats, `Option`/`Result`,
  or generics in M1.
- Every declaration states its explicit type. There is no type inference for
  bindings and **no implicit conversion** between any types. A reference type
  outside a parameter position is `E0327`.
- There is no truthiness: conditions and logical/`!` operands must be `bool`.
- Integer literals/expressions built only from untyped integer literals are
  contextual (`i32` default in expression statements); out-of-range literals
  are `E0317`. Binary integer operators unify operands: a literal adopts the
  other operand's type; two different real integer types are `E0314`.
  `bool`/`str`/struct/enum/reference operands never unify.

```agr
i32 main() {
    i32 small = -2147483648;
    i64 big = 2147483648;
    u64 huge = 18446744073709551615;
    print_i32(small);
    print_nl();
    print_i64(big);
    print_nl();
    print_u64(huge);
    print_nl();
    return 0;
}
```

Expected output:

```text
-2147483648
2147483648
18446744073709551615
```

### Structs and enums

```agr
struct Point {
    i32 x;
    i32 y;
}

enum Shape {
    Dot,
    Line(i32),
    Rect(i32, i32)
}

i32 area(Shape s) {
    match (s) {
        Shape::Dot => { return 0; }
        Shape::Line(n) => { return n; }
        Shape::Rect(w, h) => { return w * h; }
    }
}

i32 main() {
    Point p = Point { y: 2, x: 40 };
    p.x = 10;
    print_i32(p.x + p.y);
    print_nl();
    Shape s = Shape::Rect(6, 7);
    match (s) {
        Shape::Dot => { print_i32(0); print_nl(); }
        Shape::Line(n) => { print_i32(n); print_nl(); }
        Shape::Rect(w, h) => { print_i32(w + h); print_nl(); }
    }
    print_i32(area(s));
    print_nl();
    return 0;
}
```

Expected output:

```text
12
13
42
```

- Struct literal fields may appear in any order, must be complete and
  non-duplicate (`E0320` unknown, `E0321` missing at struct name, `E0302`
  duplicate), and are **evaluated in source order**. Fields are read/updated
  with `.`; field types are Copy. Reading a field does not move the struct.
- Enum construction is `Enum::Variant` or `Enum::Variant(args...)` (`E0323`
  unknown/wrong variant, `E0305` argument count, `E0306`/`E0317` arg type).
- `match (local_enum)` requires a local enum variable scrutinee (not moved;
  shared-borrowed for the match), one arm per variant, exact payload binding
  count, no duplicate binding/arm (`E0326`), and exhaustive variant coverage
  (`E0325` at `match`). Patterns have the form `Enum::Variant` or
  `Enum::Variant(b1, ...)`; bindings are Copy locals scoped to that arm.
  Match is a statement. A match guarantees return if every arm does.
- Repeated matching of the same enum is allowed because match does not move
  the scrutinee.

### Casts

`expr as Type` is total between integer types and from `bool` to any integer
type; target `bool`/`str`/`void`/struct/enum is `E0324` at `as`. Source `str`,
structs, enums, references, `void` are `E0324`; unknown target type `E0303`;
reference target `E0327`.

Semantics: sign/zero-extend the source to 64 bits (signed sign-extends,
unsigned zero-extends, bool yields 0/1), then for 32-bit targets take the low
32 bits (interpreted per signedness), for 64-bit targets use the 64 bits
(interpreted per signedness). Examples: `-1 as u32 == 4294967295`,
`-1 as u64 == 18446744073709551615`, `4294967295u32 as i32 == -1`,
`true as i32 == 1`. Casts never trap; checked casts are deferred.

```agr
i32 main() {
    i32 a = -1;
    u32 b = a as u32;
    i64 c = 4294967296;
    i32 d = c as i32;
    print_u32(b);
    print_nl();
    print_i32(d);
    print_nl();
    return 0;
}
```

Expected output:

```text
4294967295
0
```

### Ownership, moves, and references

- **Copy types:** `bool`, integers, `str`, reference views. **Move-only:**
  structs and enums. Using a struct/enum variable by value moves it: local
  initializer, assignment RHS, argument by value, `return`, or expression
  statement discard. Then the binding is moved and further use (value read,
  field base, borrow, match) is `E0401` until reassigned. `p = p;` is allowed
  (consumes and reinitializes same binding). Struct field access/borrow reads
  do not move.
- Branch/move rules: each `if` branch starts from the state after the condition;
  after `if` a variable is moved if moved in either branch. Each match arm
  starts from match entry; after match moved if moved in any arm. In a `while`
  condition/body, a non-Copy variable declared outside the loop MUST NOT be
  moved (`E0401`); variables declared inside the loop are fresh each iteration.
  After a loop outer move state is conservatively restored to pre-loop state.
- **References** `&T` (shared read-only) and `&mut T` (unique read-write) are
  allowed only as function parameter types. `&x`/`&mut x` borrow operand must be
  a plain local variable identifier not a reference and not moved
  (`E0405`/`E0401`). Borrows are temporary: a borrow passed as a call argument
  is active while evaluating all arguments and during the call, then ends; a
  borrow elsewhere ends at the end of its statement; an `if`/`while` condition
  borrow ends before the branch/body. Passing/reborrowing a reference parameter
  adds a temporary reborrow record (`f(r, r)` with two `&mut` args is `E0402`).
- Conflict rules: shared borrows may coexist and allow reading/field reads;
  shared borrow blocks assignment/move/`&mut` on the target (`E0403`/`E0402`);
  mutable borrow is exclusive and blocks direct reads/writes/moves/borrows of
  the target (`E0402`/`E0403`); access through the reference itself is allowed.
- Deref `*r` reads a **Copy** pointee inside a reference parameter; reading a
  non-Copy struct/enum by value is `E0407` at `*`. `*r` is not a general
  deref of arbitrary expressions (`E0329`). Field access auto-dereferences a
  reference to struct: `r.x` reads and `r.x = v` writes (write requires
  `&mut`; shared write is `E0404`). `*r = v` writes through `&mut` only
  (`E0404` for `&`). Reference bindings cannot be assigned (`E0406`).
- References cannot be stored in locals/fields/payloads or returned (`E0327`);
  there is no dangling reference, RC, GC, allocator, destructor, or `unchecked`
  in M1. The VM uses a per-run arena for aggregate values reclaimed at exit;
  moves/borrows/field access/casts are O(1) and never deep-copy.

```agr
struct Counter { i32 n; }

void bump(&mut Counter c) {
    c.n = c.n + 1;
}

i32 read(&Counter c) {
    return c.n;
}

void add(&mut i32 x, i32 d) {
    *x = *x + d;
}

i32 main() {
    Counter c = Counter { n: 0 };
    bump(&mut c);
    bump(&mut c);
    print_i32(read(&c));
    print_nl();
    i32 x = 10;
    add(&mut x, 5);
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
2
15
```

## Declarations and functions

A program has top-level functions and top-level struct/enum declarations (in
any order). There are no global variables, constants, prototypes, nested
functions/types, methods, imports, packages, or manifests in M1.

- Function syntax: `Type name([Type param, ...]) { ... }`. Return type may be
  `void`, built-in scalar/str, or user struct/enum (returning struct/enum
  moves the value); reference return types are `E0327`. A bodyless function
  `i32 f();` is `E0204` at `;`.
- Function names share one namespace with the builtins. Duplicate
  function names (`E0302`), function name as value (`E0316`), unknown callee
  (`E0318`), wrong arg count (`E0305`), wrong arg type (`E0306`), literal
  range (`E0317`). Functions are not values; calls only target identifiers.
- Signatures are collected after all type declarations and before bodies, so
  functions may call later functions and use later type declarations; mutual
  recursion is allowed. Runtime call depth is at most 1024 active user calls
  including `main` (`R0003`).
- Parameter types may be built-ins, user types, or references `&T`/`&mut T`
  (only here). `void` parameter or reference-to-void is `E0319`; unknown type
  `E0303`; duplicate parameter name `E0313`; max 255 params (`E0205`). No
  trailing comma. Parameters are mutable by-value copies/moves; assigning to a
  scalar/user-type parameter does not affect caller. Reference parameters are
  views of caller locals and cannot be assigned (`E0406`).
- Duplicate struct/enum type names are `E0302`; duplicate struct fields and
  enum variants are `E0302`; unknown type names `E0303`. Structs need 1..16
  fields, enums 1..64 variants with ≤16 payload types.
- `main` must be exactly `i32 main()` (zero parameters); missing is `E0315` at
  1:1, wrong signature is `E0315` at the `main` identifier. `main` returns the
  process exit code's low 8 bits (`r & 0xFF`).
- A non-`void` function must guarantee return on every structural path
  (`E0312` at the closing `}`). `if` guarantees return only if both branches
  do; `match` guarantees return iff it has at least one arm and every arm body
  guarantees return; `while` never guarantees return.

### Builtin functions

| Builtin | Signature | Output |
|---|---|---|
| `print_i32` | `(i32) -> void` | decimal signed 32-bit, `-` if negative |
| `print_i64` | `(i64) -> void` | decimal signed 64-bit |
| `print_u32` | `(u32) -> void` | decimal unsigned 32-bit |
| `print_u64` | `(u64) -> void` | decimal unsigned 64-bit |
| `print_str` | `(str) -> void` | exact bytes, no quotes/newline |
| `print_bool` | `(bool) -> void` | `true` or `false` |
| `print_nl` | `() -> void` | exactly one LF byte |
| `chan_create` | `(i32) -> chan` | create bounded (>0) or unbounded (<=0) `i64` channel |
| `chan_send` | `(chan, i64) -> bool` | block while full; `false` if closed |
| `chan_recv` | `(chan, &mut i64) -> bool` | block while empty; `false` when closed+drained |
| `chan_close` | `(chan) -> void` | close and wake waiters; buffered messages drain |
| `mutex_create` | `() -> mutex` | create unlocked OS mutex |
| `mutex_lock` | `(mutex) -> void` | acquire (blocking, non-reentrant) |
| `mutex_unlock` | `(mutex) -> void` | release |
| `atomic_create` | `(i64) -> atomic` | create seq_cst atomic |
| `atomic_load` | `(atomic) -> i64` | seq_cst load |
| `atomic_store` | `(atomic, i64) -> void` | seq_cst store |
| `atomic_add` | `(atomic, i64) -> i64` | wrapping add; return previous value |
| `atomic_cas` | `(atomic, i64, i64) -> i64` | compare-and-swap; return observed value |
| `join` | `(Thread) -> void` | consume handle; wait for worker |
| `detach` | `(Thread) -> void` | consume handle; detach worker |

Builtins cannot be redeclared (`E0302`), used as values (`E0316`), or called
with wrong count/type (`E0305`/`E0306`, literal range `E0317`). A local may
shadow a builtin in the value namespace; calls still resolve to builtins.
Builtins do not count toward the call-depth limit.

### Scopes and shadowing

- Block scopes; function body scope contains parameters declared first. A
  local's scope begins after its declaration (initializer sees outer binding).
  Same-scope duplicate is `E0302`; inner-block shadowing is allowed and creates
  a fresh binding with unmoved state.
- Value lookup searches local scopes outward; function/builtin names live in a
  separate function namespace. Calls never resolve to locals.

```agr
i32 main() {
    i32 x = 1;
    {
        i32 x = 2;
        print_i32(x);
        print_nl();
    }
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
2
1
```

## Statements

- **Block** `{ ... }`: items execute in order; new scope. Control transfer
  skips later items; unreachable statements are still typechecked (no
  unreachable diagnostic).
- **Local declaration** `Type name = expr;`: only as block item; initializer
  mandatory. Type must resolve to non-void value type (reference local
  `E0327`, void `E0319`, unknown `E0303`). Initializer checked with `E0304`
  (`E0317` literal range). Non-Copy initializer variable is moved. Binding
  enters scope after initializer.
- **Assignment** `lvalue = expr;`: lvalue is local identifier, field chain
  rooted at local (`p.x`, `&mut` ref field `r.x`), or `*refparam`. Target
  checked first (undeclared `E0310`, function target `E0316`, non-struct
  `E0322`, unknown field `E0320`, ref binding `E0406`, shared ref mutation
  `E0404`, borrowed target `E0403`, moved field base `E0401`, invalid deref
  `E0329`), then RHS checked against target type (`E0311`/`E0317`, consumes
  non-Copy RHS), then stored. Self-assignment valid; chained/compound
  assignment syntax errors.
- **Expression statement** `expr;`: evaluates and discards; non-Copy variable
  discard moves it; untyped integer defaults to `i32` (`E0317` if out of range).
- **Empty statement** `;`: no-op.
- **`if (cond) stmt [else stmt]`**: `cond` must be `bool` (`E0307`). Condition
  borrows end before branches. Move state merges as described above. `else`
  binds nearest unmatched `if`. Unbraced branch cannot declare (`E0204`).
- **`while (cond) stmt`**: pre-test loop, condition re-evaluated after each
  iteration/continue; condition must be `bool`; outer non-Copy moves forbidden
  in condition/body; local declarations inside body are fresh each iteration.
- **`break;` / `continue;`**: only lexically inside a `while` body (including
  inside `if`/block/`match` within it); otherwise `E0309`. Target innermost
  `while`; match is not a loop.
- **`return;` / `return expr;`**: bare return only in `void`; value return
  only in non-`void` matching declared type (`E0308`, `E0317`). `return expr;`
  moves a non-Copy local value to caller.
- **`match (local_enum) { ... }`**: statement, exhaustive; executes matching
  arm with payload bindings; scrutinee shared-borrowed during arms, not moved;
  move state merges across arms. Scrutinee must be local enum variable
  (`E0326` otherwise).

```agr
i32 main() {
    i32 x = 10;
    x = x + 5;
    if (x > 10) {
        print_i32(x);
        print_nl();
    } else {
        print_str("small\n");
    }
    while (x > 12) {
        x = x - 1;
        if (x == 13) { continue; }
        if (x == 12) { break; }
    }
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
15
12
```

## Expressions and evaluation

Evaluation is deterministic left-to-right except `&&`/`||` short-circuit.
Operands/calls/arguments/fields/casts/constructors evaluate as specified in
§04. Observable effects are print builtins and traps; evaluation order is
normative.

- Literals, variable reads (moved check `E0401`, mutable-borrow read conflict
  `E0402`), parenthesized groups.
- Field access `base.field`: evaluate base, auto-deref `&`/`&mut` struct, read
  Copy field (`E0322`/`E0320`). Struct literal fields evaluate in source order
  and construct a struct value.
- Enum constructor arguments evaluate left-to-right and construct enum value.
- Casts evaluate operand then convert per bit rule above.
- Borrows `&x`/`&mut x` create temporary reference views; deref `*r` reads Copy
  pointee; write/mutate via assignment.
- Calls evaluate args left-to-right, move non-Copy by-value args, create
  temporary argument borrows, then call. Returning struct/enum moves result to
  caller. Calls to unknown names `E0318`.
- `&&`/`||`: bool operands; short-circuit skips right operand entirely (no
  print/trap).
- Unary `-` on signed types traps `R0002` on minimum; unary `!` bool only.
- Arithmetic `+ - * / %`: same integer type; signed overflow traps `R0002`;
  division/modulo by zero traps `R0001`; truncation toward zero and remainder
  sign of dividend; unsigned wraps modulo 2^N; `min / -1`, `min % -1` trap
  `R0002`.
- Comparisons/equality: relational integers same type -> bool; equality
  integers same type or bool/bool -> bool; no string/struct/enum/ref
  comparisons (`E0314`).
- Struct/enum values cannot be printed directly or used with operators; use
  fields/payload bindings.
- Traps flush stdout, write one exact line `runtime error[R####]: <message>`
  to stderr, exit 101. Normal exit code is `main & 0xFF`.

```agr
i32 main() {
    i32 a = 7;
    i32 b = 2;
    print_i32(a / b);
    print_nl();
    print_i32(a % b);
    print_nl();
    print_bool(a > b && (a != 0));
    print_nl();
    i32 z = 0;
    print_bool(false && (1 / z == 0));
    print_nl();
    return 0;
}
```

Expected output:

```text
3
1
true
false
```

## Diagnostics and traps

Compile-time diagnostics are one three-line block on stderr and exit 1:
`<path>:<line>:<col>: error[E####]: <message>`, source line, caret line
(displayed lines longer than 512 bytes are truncated with `...`). With
`--json`, compile diagnostics are one versioned JSON object on stdout.
Traps write `runtime error[R####]: <message>` followed by source-located
`  at <file>:<line>:<col> in <func>` frames and exit 101. CLI usage errors
exit 2 with `lang: error: <message>` plus usage line. M3 has 53 compile-time
codes (`E0000`, `E0101`–`E0107`, `E0201`–`E0205`, `E0301`–`E0333`,
`E0401`–`E0407`) and 10 traps (`R0000`–`R0009`). See the
[error reference](errors.md) for every code with a tested fix.

Key M1 codes:

| Code | Meaning |
|---|---|
| `E0320` | unknown field |
| `E0321` | missing field in struct literal |
| `E0322` | not a struct |
| `E0323` | invalid enum variant / wrong enum path |
| `E0324` | invalid cast |
| `E0325` | non-exhaustive match |
| `E0326` | invalid match (scrutinee/duplicate arm/binding arity) |
| `E0327` | reference type only allowed as parameter |
| `E0328` | invalid field or payload type |
| `E0329` | invalid dereference |
| `E0401` | use of moved value |
| `E0402` | borrow conflict |
| `E0403` | assignment to borrowed value |
| `E0404` | mutation through immutable reference |
| `E0405` | invalid borrow target |
| `E0406` | cannot assign to reference |
| `E0407` | cannot move out of borrowed content |

## See also

- [Normative specification](../../spec/00-overview.md)
- [Normative grammar](../../grammar/grammar.ebnf)
- [CLI reference](cli.md)
- [Error reference](errors.md)
- [Coverage map](coverage.md)
- [Getting started](../guide/getting-started.md)
- [Migration 0.2.0-m1](../guide/migration/0.2.0-m1.md)

## M3 additions

### Contracts (`requires` / `ensures` / `invariant` / `decreases`)

M3 adds pure, runtime-checked contract clauses (`spec/contracts.md` §13):

```agr
i32 sum_to(i32 n) requires n >= 0;
{
    i32 i = 0;
    i32 s = 0;
    while (i < n) invariant i >= 0 && i <= n; decreases n - i;
    {
        s = s + i;
        i = i + 1;
    }
    return s;
}

i32 inc(i32 x) requires x >= 0; ensures result == x + 1;
{
    return x + 1;
}
```

* `requires`/`ensures` appear between a function's `)` and `{`.
  `invariant`/`decreases` appear between a `while` condition's `)` and its
  body. Clauses are semicolon-terminated; multiple clauses of either kind are
  allowed.
* `requires` must be `bool`; `ensures` must be `bool` and may use `result`
  (return-time value) and `old(param)` (entry value of a parameter); parameters
  in `ensures` refer to their return-time values. Loop `invariant` must be
  `bool`; `decreases` must be an integer measure that is non-negative and
  strictly decreases each iteration.
* Contract expressions are a pure fragment of ordinary expression syntax:
  `bool`/integer literals, in-scope parameters/locals, `result`/`old(param)`
  where allowed, unary `-`/`!`, integer `+ - * / %` and comparisons, integer or
  bool equality, and `&&`/`||`. Calls (other than `old`), `spawn`, fields,
  aggregates, borrows/derefs, casts, strings, and non-`bool`/non-integer
  variables are rejected with `E0333`.
* Runtime checks are always enabled in VM, native, and reference execution:
  false preconditions trap `R0006`, false postconditions `R0007`, false loop
  invariants `R0008`, and invalid/decreasing measures `R0009`. The trap
  location is the clause keyword; evaluation traps use normal operator
  locations.
* `lang verify <file>` extracts deterministic obligations
  (`V<module>.<func>.<kind>.<n>`), proves/fails/returns unknown using a
  built-in linear-arithmetic solver or `--solver <path>` (SMT-LIB2), records
  content hashes, waivers (`extern "C"`), cache entries, and writes
  `build/verify/obligations.json` and `waivers.json`. Default static mode fails
  on any failed/unknown obligation; `--allow-runtime` reports unknown as
  runtime. See [`cli.md`](cli.md) and [`spec/contracts.md`](../../spec/contracts.md).

### Debug info, stack traces, JSON diagnostics, and timing

* Bytecode v4 carries source line/column for every instruction. Traps report
  `runtime error[R####]: <message>` followed by
  `  at <file>:<line>:<col> in <func>` frames innermost→outermost (capped at
  32, then `  ... <N> more frames`). The same frames are produced by VM,
  native, and reference engines; the first line text is unchanged.
* Native C emits `#line` directives and is compiled with `-g`; gdb/lldb
  breakpoints on `.agr` file:line work in `-O0` builds (C symbols are mangled
  `ag_fn_<index>`, `ag_l<slot>`, etc.). See
  [`../internals/debugging.md`](../internals/debugging.md).
* `--json` compile/check/build/run/verify diagnostics use schema version 1 on
  stdout (`{"schema_version":1,"diagnostics":[...]}`); `-v` prints stage
  timings to stderr in stable order (`lex parse sema ir lower opt verify emit
  cc link`) or a JSON timings object with `--json -v`.
* Compiler internal errors (`E0000`) include compiler version, input path, and
  command line context lines.

### M3 diagnostics and traps

* `E0333` — `invalid contract`.
* `R0006` — `precondition failed`; `R0007` — `postcondition failed`;
  `R0008` — `loop invariant failed`; `R0009` — `decreases violation`.

The registry now has 53 compile-time diagnostic codes and 10 trap codes.

## M2 additions

### `extern "C"` FFI

`extern "C" Type name(Type param, ...);` declares a host C function at top
level. Only `"C"` is accepted (other ABI strings `E0330`). Signature types
must be `void` (return only), `bool`, `i32`/`i64`/`u32`/`u64`, or a flat
`struct` of those fields; `str`, references, `chan`/`mutex`/`atomic`, `Thread`,
enums, and `void` parameters are `E0330`. Extern declarations share the
function namespace (`E0302` duplicates), may be called like normal functions
(`E0305`/`E0306`), and `main` must be defined (`E0315` for `extern main`).

Native builds link and call the C symbol; the dev VM and reference interpreter
trap `R0005` if an extern call executes. Ownership transfers are value-only
(no pointers/strings/callbacks in M2). `lang build --link <obj>` links
helpers. Full rules: [`spec/ffi.md`](../../spec/ffi.md).

```agr
extern "C" i32 abs(i32 x);
i32 main() {
    print_i32(abs(-5));
    print_nl();
    return 0;
}
```

Native output `5`; VM exit 101 with `R0005`.

### Threads, channels, mutexes, atomics

`spawn worker(args...)` starts a defined top-level `void` function on a 1:1 OS
thread and returns a move-only `Thread`. Arguments evaluate left-to-right and
must be Send; references `&T`/`&mut T` and `Thread` are not Send (`E0332`).
`join(t)` blocks; `detach(t)` detaches; both consume `t`, so reuse is `E0401`.
Discarding a `Thread` value is `E0331`. Non-void/extern/builtin spawn targets
are `E0331`; unknown targets `E0318`.

`chan`, `mutex`, and `atomic` are Copy Send/Share handles. `chan` carries
`i64` messages with bounded (`capacity > 0`) or unbounded (`capacity <= 0`)
buffering; `chan_close` wakes waiters and `chan_recv` drains buffered messages
before returning `false`. Atomics are sequentially consistent; `atomic_add`
wraps modulo 2^64 and returns the previous value; `atomic_cas` returns the
observed value. A trap in any thread flushes stdout, prints the trap line, and
exits 101. Details: [`spec/concurrency.md`](../../spec/concurrency.md).

```agr
void worker(chan c) {
    chan_send(c, 42);
}
i32 main() {
    chan c = chan_create(1);
    Thread t = spawn worker(c);
    i64 v = 0;
    if (chan_recv(c, &mut v)) {
        print_i64(v);
        print_nl();
    }
    join(t);
    return 0;
}
```

Expected output: `42`.

### Native builds and `--emit`

`lang build file.agr` lowers to verified bytecode v3, runs the cheap verified
optimizer (`-O2`, `--no-check-elision` to disable identity check elision),
emits deterministic C11, compiles with `cc -Wall -Wextra -Werror`, and links
`librt`. `--emit=c`/`--emit=ir` print generated C/IR to stdout;
`lang run --release` builds and runs natively. See
[`docs/internals/abi.md`](../internals/abi.md),
[`docs/internals/optimizer.md`](../internals/optimizer.md), and
[`spec/runtime.md`](../../spec/runtime.md).

### M2 diagnostics and traps

| Code | Meaning |
|---|---|
| `E0330` | invalid extern declaration (ABI or FFI-unsafe signature type) |
| `E0331` | invalid spawn target or discarded `Thread` expression |
| `E0332` | spawn argument is not Send (reference or `Thread`) |
| `R0004` | thread creation failed |
| `R0005` | external call unavailable in VM/reference interpreter |
