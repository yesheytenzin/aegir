# Aegir M0 language reference

This page is the user-friendly reference for Aegir `0.1.0-m0` (M0). The
normative specification is [`spec/`](../../spec/00-overview.md) and the
normative grammar is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); if
this page and the specification disagree, the specification wins. Aegir M0 is
a C-family systems language: braces delimit blocks, semicolons terminate
statements, declarations are explicit and C-like (`Type name = expression;`),
types precede names, newlines are whitespace, and there is no automatic
semicolon insertion, no `:=`, and no type-inference binding syntax.

## Lexical structure

### Source files and encoding

- Source files have the extension `.agr`; `lang run` and `lang check` require
  the exact lowercase extension. One `.agr` file is one implicit module.
- Source bytes must be valid UTF-8. A single UTF-8 byte order mark
  (`EF BB BF`) at byte offset 0 is allowed and ignored (it does not affect
  line 1, column 1). A BOM anywhere else is U+FEFF and is invalid outside a
  string or comment (`E0101`).
- A raw NUL byte (`0x00`) anywhere in the file, including comments and string
  literals, is `E0101`. The escape `\0` inside a string decodes to a data NUL
  byte and is valid.
- Invalid UTF-8 in any context, including comments and strings, is `E0101` at
  the first offending byte.
- The maximum source file size is 16,777,216 bytes (16 MiB); a larger file is
  `E0205` at line 1, column 1 before lexing.
- Source text is case-sensitive and has no Unicode normalization.

### Lines and columns

- A line terminator is a single LF byte (`0x0A`). A CR byte (`0x0D`) is
  whitespace; CRLF is therefore CR whitespace followed by an LF line
  terminator. A lone CR does not start a new line.
- Lines are 1-based. Columns are 1-based **byte** columns: a tab is one byte
  and advances the column by 1; a multi-byte UTF-8 scalar advances the column
  by its byte length.
- A token's position is the line and column of its first byte. The EOF
  position is the next line at column 1 if the file ends with LF, otherwise
  the current line at `line_length_in_bytes + 1`.

### Whitespace and comments

The only whitespace bytes are space (`0x20`), horizontal tab (`0x09`), LF
(`0x0A`), and CR (`0x0D`). Any other byte outside a token, comment, or string
literal is `E0101`; in particular vertical tab, form feed, and non-ASCII
whitespace are not whitespace in M0. Newlines carry no statement-termination
semantics.

- Line comment: `//` through the next LF or EOF (the LF is not consumed by the
  comment). CR before LF belongs to the comment content and is valid.
- Block comment: `/*` through the first `*/`, which is consumed. Block
  comments are non-nested: `/*/` is unterminated (`E0103`), and `/**/` is a
  closed empty comment. If EOF occurs before `*/`, `E0103` is reported at the
  opening `/`.
- Comments are whitespace for token separation, so `i32/*c*/x = 1;` is valid.
- UTF-8 validity and the raw-NUL rule are checked inside comments too.

### Identifiers and keywords

An identifier is `[A-Za-z_][A-Za-z0-9_]*`, ASCII-only, case-sensitive, with a
maximum length of **255 bytes**. An identifier token of 256 or more bytes is
`E0105` at its first byte. `_` alone is a valid identifier.

The 15 reserved keywords are:

| Category | Keywords |
|---|---|
| Built-in type keywords | `void` `bool` `i32` `i64` `u32` `u64` `str` |
| Boolean literals | `true` `false` |
| Control keywords | `if` `else` `while` `return` `break` `continue` |

Type keywords cannot be used as variable, parameter, or function identifiers.
The seven built-in function names (`print_i32`, `print_i64`, `print_u32`,
`print_u64`, `print_str`, `print_bool`, `print_nl`) are ordinary identifiers,
not keywords, and are predeclared in the function namespace. No other words
are reserved in M0: words such as `for`, `match`, `func`, `let`, `mut`,
`struct`, `import`, `int`, or `null` lex as identifiers and are rejected by the
grammar or type checker where they appear (for example `int x = 1;` reports
`E0303`; `let x = 1;` reports a syntax error).

### Integer literals

Integer literals are decimal only and match `[0-9](_?[0-9])*`:

- No hexadecimal (`0x`), octal, binary, floating-point, or character literals
  exist. Leading zeros are decimal: `007` has value 7.
- An underscore may separate two digits only; `1_` and `1__2` tokenize as `1`
  followed by an identifier and are rejected by the parser.
- The mathematical value must be in `0 .. 18,446,744,073,709,551,615`
  (`2^64 - 1`); larger values are `E0106` at the first digit.
- An integer literal has no intrinsic width or signedness. Its type is
  determined by context (`E0317` if the value is outside the contextual
  integer type's range). Unary `-` directly applied to a literal folds into a
  negative literal before range checking, so `-9223372036854775808` is a valid
  `i64` literal while `9223372036854775808` is not.

### String literals

A string literal is a double-quoted byte sequence with only these escapes:

| Escape | Decoded byte |
|---|---|
| `\n` | `0x0A` (LF) |
| `\t` | `0x09` (tab) |
| `\\` | `0x5C` (backslash) |
| `\"` | `0x22` (double quote) |
| `\0` | `0x00` (NUL) |

- Single quotes are not string delimiters; there is no string interpolation,
  raw-string form, or multi-line string form.
- An unescaped LF or CR ends the literal as unterminated (`E0102` at the
  opening quote). EOF before the closing quote, or a backslash followed by EOF
  or a line end, is also `E0102` at the opening quote.
- An unescaped control byte `0x00`–`0x1F` or `0x7F` (including raw tab) inside
  a string is `E0101` at that byte. Invalid UTF-8 is `E0101`.
- Any escape other than the five above is `E0104` at the backslash.
- The decoded value may contain embedded NUL bytes via `\0`; no terminating
  NUL is added. The decoded byte length must be at most **65,535 bytes**;
  longer literals are `E0107` at the opening quote.
- Strings have type `str` and are immutable. M0 has no string concatenation,
  comparison, indexing, or length operation.

### Punctuation and operators

The complete token set is:

```text
( ) { } ; , = + - * / % ! == != < <= > >= && ||
```

Tokens are recognized by maximal munch. `/` begins a line or block comment when
followed by `/` or `*`; otherwise it is division. `==`, `!=`, `<=`, `>=`,
`&&`, and `||` are single tokens; a single `&` or `|` is `E0101`. Bytes with no
token in M0 (such as `++`, `--`, `->`, `::`, `:=`, `+=`, `-=`, `*=`, `/=`,
`%=`, `^`, `~`, `<<`, `>>`, `?`, `:`, `.`, `[`, `]`, `'`, `"` in operator
position, `#`, `@`, `$`, or backtick) are `E0101` where they are not part of a
valid token. For example `+=` lexes as `+` then `=` and is rejected by the
parser (`E0202`). Maximal munch never merges across a comment: `a/*x*/b` is
two identifiers.

### Implementation limits

| Item | Limit | Violation |
|---|---|---|
| Source file size | 16,777,216 bytes | `E0205` at 1:1 |
| Identifier length | 255 bytes | `E0105` at identifier start |
| Integer literal value | `0 .. 2^64 - 1` | `E0106` at literal start |
| String literal decoded length | 65,535 bytes | `E0107` at opening quote |
| Block nesting depth | 256 | `E0205` at the opening `{` |
| Statement nesting depth | 256 | `E0205` at the statement's first token |
| Expression delimiter/unary depth | 256 | `E0205` at the token opening level 257 |
| Parameters per function | 255 | `E0205` at the 256th parameter's type token |
| Active runtime call depth | 1024 user activations | `R0003` trap |

### Lexical error order

The whole file is lexed before parsing, and the lexer reports the error with
the smallest byte offset and stops. A lexical error anywhere in the file
therefore takes precedence over any syntax or semantic error.

| Code | Base message | Condition | Position |
|---|---|---|---|
| `E0101` | `invalid character` | invalid byte/sequence, raw NUL, single `&`/`|`, non-ASCII outside string/comment, raw control in string, invalid UTF-8 | offending byte |
| `E0102` | `unterminated string literal` | EOF, raw LF/CR, or backslash+line-end/EOF before closing `"` | opening `"` |
| `E0103` | `unterminated block comment` | EOF before `*/` | opening `/` of `/*` |
| `E0104` | `invalid escape sequence` | `\` followed by a byte other than `n t \ " 0` | the `\` |
| `E0105` | `identifier exceeds 255 bytes` | identifier length > 255 bytes | first byte |
| `E0106` | `integer literal out of range` | decimal value > `2^64 - 1` | first digit |
| `E0107` | `string literal exceeds 65535 bytes` | decoded length > 65,535 bytes | opening `"` |

```agr
// Line comment.
/* Non-nested block comment. */
i32 main() {
    str s = "hello\tworld\n";
    print_str(s);
    return 0;
}
```

Expected output:

```text
hello	world
```

## Grammar summary

The authoritative grammar is [`grammar/grammar.ebnf`](../../grammar/grammar.ebnf);
[`spec/02-grammar.md`](../../spec/02-grammar.md) explains it. The core
productions are:

```ebnf
program        = { function_decl } , eof ;
function_decl  = type , identifier , "(" , [ param_list ] , ")" , block ;
param_list     = param , { "," , param } ;
param          = type , identifier ;
type           = builtin_type | identifier ;
builtin_type   = "void" | "bool" | "i32" | "i64" | "u32" | "u64" | "str" ;

block          = "{" , { block_item } , "}" ;
block_item     = statement | local_decl ;
statement      = block
               | if_stmt
               | while_stmt
               | return_stmt
               | break_stmt
               | continue_stmt
               | assign_stmt
               | expr_stmt
               | empty_stmt ;

local_decl     = type , identifier , "=" , expression , ";" ;
if_stmt        = "if" , "(" , expression , ")" , statement , [ "else" , statement ] ;
while_stmt     = "while" , "(" , expression , ")" , statement ;
return_stmt    = "return" , [ expression ] , ";" ;
break_stmt     = "break" , ";" ;
continue_stmt  = "continue" , ";" ;
assign_stmt    = identifier , "=" , expression , ";" ;
expr_stmt      = expression , ";" ;
empty_stmt     = ";" ;

expression     = or_expr ;
or_expr        = and_expr , { "||" , and_expr } ;
and_expr       = equality_expr , { "&&" , equality_expr } ;
equality_expr  = relational_expr , { ( "==" | "!=" ) , relational_expr } ;
relational_expr = additive_expr , { ( "<" | "<=" | ">" | ">=" ) , additive_expr } ;
additive_expr  = multiplicative_expr , { ( "+" | "-" ) , multiplicative_expr } ;
multiplicative_expr = unary_expr , { ( "*" | "/" | "%" ) , unary_expr } ;
unary_expr     = "-" , unary_expr
               | "!" , unary_expr
               | primary_expr ;
primary_expr   = int_literal
               | bool_literal
               | string_literal
               | call_expr
               | identifier
               | "(" , expression , ")" ;
call_expr      = identifier , "(" , [ argument_list ] , ")" ;
argument_list  = expression , { "," , expression } ;
```

### Lookahead and structural rules

- At top level, a built-in type keyword or identifier starts a `function_decl`;
  other tokens are `E0201` (except the malformed-declaration cases `E0204`).
- In a block item position, a built-in type starts `local_decl`; `IDENT IDENT`
  starts `local_decl` (an identifier type); `IDENT "="` starts `assign_stmt`;
  other `IDENT ...` starts `expr_stmt`; `{`, `if`, `while`, `return`, `break`,
  `continue`, and `;` select their productions.
- In a non-block `if`/`while`/`else` body, declarations are not permitted
  (`E0204`); wrap them in `{ ... }`.
- In expression position, `IDENT "("` is a call; other `IDENT` is an
  identifier expression. Calls are always an identifier followed by `(`;
  there are no postfix operators (no indexing, field access, or general
  callable expressions).
- Assignment is a statement, not an expression; its left-hand side is one
  identifier. Chained assignment and compound assignment do not exist.
- `else` binds to the nearest unmatched `if`; `else if` is an `else` whose
  statement is another `if`. Blocks do not need a trailing semicolon.
- An empty file is syntactically valid and fails semantically with `E0315`
  (missing `main`).
- Function bodies are blocks; no semicolon follows a function's closing `}`.
  A local declaration requires `= expression`; `i32 x;` is `E0202`.

### Precedence and associativity

From lowest to highest binding power:

| Level | Operators | Associativity | Operand/result typing |
|---|---|---|---|
| 1 (lowest) | `\|\|` | left | `bool` operands; `bool` result; short-circuit |
| 2 | `&&` | left | `bool` operands; `bool` result; short-circuit |
| 3 | `==` `!=` | left | `bool` or same integer type; `bool` result |
| 4 | `<` `<=` `>` `>=` | left | same integer type; `bool` result |
| 5 | `+` `-` | left | same integer type; that type result |
| 6 | `*` `/` `%` | left | same integer type; that type result |
| 7 | unary `-` `!` | right (prefix) | `-`: signed integer (`i32`/`i64`); `!`: `bool` |
| 8 (highest) | primary, call, `( ... )` | — | as specified |

All binary operators are left-associative. Unary operators bind tighter than
any binary operator and chain right-to-left (`--x` parses as `-(-x)`; `!-x`
parses as `!(-x)` and is a type error because `-x` is not `bool`). Parentheses
group only; they cannot turn an assignment or declaration into an expression.
There is no ternary, comma, `sizeof`, cast, or bitwise operator. Constant
folding is not required; `1 / 0` is well-typed and traps at runtime if
evaluated (`R0001`).

### Parser limits and syntax errors

The parser enforces the block, statement, expression-depth, and parameter
limits in the [implementation limits](#implementation-limits) table and
reports `E0205` at the offending token before recursing past the limit.

| Code | Base message | When it fires |
|---|---|---|
| `E0201` | `unexpected token` | token cannot begin the required category (e.g. top-level `;`, block item starting with `)`, stray token after a declaration) |
| `E0202` | `expected token` | required token/keyword/type/identifier is missing (e.g. missing `;`, `)`, `(`, `{`, `}`, identifier, `=`, `,`) |
| `E0203` | `expected expression` | an expression is required but the next token cannot start one (after `=`, binary/unary operator, `(`, in an empty argument slot, or empty condition) |
| `E0204` | `declaration not allowed here` | global variable, bodyless function/prototype, nested function, or declaration as unbraced `if`/`else`/`while` body |
| `E0205` | `limit exceeded` | an implementation limit in the table above is exceeded |

The parser reports at most one diagnostic, the first syntax error in token
order, and stops. See the [error reference](errors.md) for details and fixes.

## Types and typing

| Type | Kind | Values / range |
|---|---|---|
| `void` | no-value return type | none; valid only as a function return type |
| `bool` | boolean | `true`, `false` |
| `i32` | signed 32-bit integer | -2,147,483,648 .. 2,147,483,647 |
| `i64` | signed 64-bit integer | -9,223,372,036,854,775,808 .. 9,223,372,036,854,775,807 |
| `u32` | unsigned 32-bit integer | 0 .. 4,294,967,295 |
| `u64` | unsigned 64-bit integer | 0 .. 18,446,744,073,709,551,615 |
| `str` | immutable byte string | 0 .. 65,535 bytes in M0 |

- Every declaration states its type explicitly. There is no type inference for
  bindings, no casts, and **no implicit conversions** between any types,
  including between integer widths or signedness.
- There is no truthiness: only `bool` is accepted as a condition or logical
  operand.
- There are no user-defined types, type aliases, arrays, slices, pointers,
  references, generics, floats, characters, `Option`/`Result`, or function
  types in M0. An identifier in type position is parsed as a type and rejected
  with `E0303`. `void` as a local or parameter type is `E0319`.
- Integer literals and expressions built only from untyped integer literals
  (`1 + 2`, `-3`) are contextually typed by the declaration, assignment,
  argument, return, condition, or other operand they appear in. An untyped
  integer expression in an expression statement defaults to `i32`. A literal
  outside the contextual integer type's range is `E0317` at the literal (or at
  the `-` of a folded negated literal).
- Binary operators unify integer operands: a literal adopts the other
  operand's integer type; two real integer types must be identical or the
  operator reports `E0314`; two untyped literals stay untyped until context
  supplies a type. `bool` and `str` never unify with integers.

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

## Declarations and functions

A program is zero or more top-level function definitions. There are no global
variables, constants, prototypes, nested functions, imports, packages, or
manifests in M0. A file is one implicit module and all top-level functions are
visible to every other function in the file.

- Function syntax is `Type name([Type param, ...]) { ... }`. The return type
  may be `void` or a built-in value type. A bodyless function `i32 f();` is
  `E0204` at `;`.
- Function names share one namespace with the seven builtin names. Duplicate
  top-level names (including a builtin name) are `E0302` at the second name.
  Overloading does not exist.
- Function names are not values: using one where a value or assignment target
  is required is `E0316`; calling an unknown name is `E0318`. Calls resolve
  only in the function namespace and never to local variables.
- Signatures are collected before any body is checked, so functions may call
  functions defined later and mutual recursion is allowed. Recursion is
  limited only by the runtime call-depth limit (`R0003`, 1024 active user
  activations including `main`).
- Parameters are `Type name`, comma-separated, with no trailing comma and at
  most 255 parameters (`E0205`). A `void` parameter is `E0319`, duplicate
  parameter names are `E0313`, and unknown parameter/return types are
  `E0303`.
- Parameters are passed by value and are ordinary mutable locals; assigning to
  a parameter does not affect the caller. A local directly in the function
  body's top-level block cannot redeclare a parameter (`E0302`); shadowing in
  a nested block is allowed.
- Every program must define exactly `i32 main()` with zero parameters. A
  missing `main` is `E0315` at 1:1; a wrong signature (`void main()`,
  `i32 main(i32 x)`, `i64 main()`, ...) is `E0315` at the `main` identifier.
- A non-`void` function (including `main`) must guarantee a return on every
  structural path (`E0312` at the body's closing `}`). A `void` function may
  fall off the end or use `return;` for an early exit.
- `main` returns the process exit code's low 8 bits: `r & 0xFF` (for example
  `return 256;` exits 0 and `return -1;` exits 255).

### Builtin functions

Seven runtime builtins are predeclared in the function namespace:

| Builtin | Signature | Output |
|---|---|---|
| `print_i32` | `(i32) -> void` | decimal signed 32-bit value, `-` for negatives, no leading zeros |
| `print_i64` | `(i64) -> void` | decimal signed 64-bit value |
| `print_u32` | `(u32) -> void` | decimal unsigned 32-bit value, no sign |
| `print_u64` | `(u64) -> void` | decimal unsigned 64-bit value, no sign |
| `print_str` | `(str) -> void` | exact bytes of the string, no quotes or added newline |
| `print_bool` | `(bool) -> void` | exactly `true` or `false` |
| `print_nl` | `() -> void` | exactly one LF byte (`0x0A`) |

Builtins cannot be redeclared (`E0302`), used as values (`E0316`), or called
with the wrong number (`E0305`) or type (`E0306`) of arguments; literal range
errors are `E0317`. A local variable may shadow a builtin name in the value
namespace, but calls still resolve to the builtin in the function namespace.
Builtins do not create user activation frames and do not count toward
`R0003`.

```agr
i32 add(i32 a, i32 b) {
    return a + b;
}

i32 main() {
    print_i32(add(20, 22));
    print_nl();
    return 0;
}
```

Expected output:

```text
42
```

```agr
i32 main() {
    print_bool(true);
    print_str(" ");
    print_i64(-42);
    print_nl();
    return 0;
}
```

Expected output:

```text
true -42
```

### Scopes and shadowing

- Scopes are introduced only by blocks `{ ... }`. The function body block is a
  scope that also contains the parameters, which are declared in parameter
  order at the start of the body.
- A local declaration's scope begins after its declaration finishes, not
  inside its own initializer. `i32 x = x + 1;` reads an outer `x` if one
  exists; otherwise the initializer reports `E0301`.
- Declaring a duplicate name in the same scope (including a parameter in the
  body's top-level block) is `E0302` at the second declaration's identifier.
- A nested block may shadow an outer local or parameter; after the inner block
  exits, the outer binding is visible again.
- Top-level functions and builtins live in a separate function namespace and
  are not found by value lookup (`E0316`). Calls search only the function
  namespace (`E0318` if unknown), never locals.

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

### Guaranteed return

`guarantees_return(S)` is a purely structural check applied after a
non-`void` function body typechecks:

| Statement `S` | Guarantees return? |
|---|---|
| `return expression;` | yes |
| `Block { items... }` | yes iff at least one item guarantees return |
| `if (c) T else E` | yes iff both `T` and `E` exist and both guarantee return |
| `if (c) T` (no `else`) | no |
| `while (c) B` | no (always, even `while (true)`) |
| `LocalDecl`, `AssignStmt`, `ExprStmt`, `EmptyStmt`, `break`, `continue` | no |

Statements after `return`, `break`, or `continue` in the same block are
unreachable: they are still parsed and typechecked (so errors in them are
reported) but never executed. M0 has no unreachable-code diagnostic. Missing
guaranteed return is `E0312` at the body's closing `}`.

## Statements

```ebnf
block          = "{" , { block_item } , "}" ;
block_item     = statement | local_decl ;
statement      = block | if_stmt | while_stmt | return_stmt | break_stmt
               | continue_stmt | assign_stmt | expr_stmt | empty_stmt ;
local_decl     = type , identifier , "=" , expression , ";" ;
if_stmt        = "if" , "(" , expression , ")" , statement , [ "else" , statement ] ;
while_stmt     = "while" , "(" , expression , ")" , statement ;
return_stmt    = "return" , [ expression ] , ";" ;
break_stmt     = "break" , ";" ;
continue_stmt  = "continue" , ";" ;
assign_stmt    = identifier , "=" , expression , ";" ;
expr_stmt      = expression , ";" ;
empty_stmt     = ";" ;
```

- **Block** `{ ... }`: introduces a scope and executes items in source order.
  A control transfer (`return`, `break`, `continue`) skips later items. There
  are no destructors or cleanup actions in M0.
- **Local declaration** `Type name = expression;`: allowed only directly in a
  block. The initializer is mandatory. The declared type must be a built-in
  non-`void` type; the initializer is checked against it with no implicit
  conversion (`E0304`, literal range `E0317`; bad type `E0303`/`E0319`;
  duplicate `E0302`). The initializer is evaluated before the variable enters
  scope.
- **Assignment** `identifier = expression;`: a statement, not an expression.
  The target must resolve to a visible local or parameter (`E0310` if
  undeclared, `E0316` if it is an unshadowed function/builtin name). The RHS
  is checked against the target's declared type (`E0311`, literal range
  `E0317`). Evaluation order: evaluate the RHS; if it traps, nothing is
  stored; otherwise store the value. Self-assignment `x = x;` is valid.
  Chained assignment `x = y = 1;` and compound assignment (`+=`, etc.) are
  syntax errors.
- **Expression statement** `expression;`: evaluates and discards the value.
  Any well-typed expression is allowed; a `void` call is allowed only as the
  whole expression statement. An untyped integer expression defaults to `i32`
  (`4294967295;` is `E0317`).
- **Empty statement** `;`: does nothing and is valid anywhere a statement is
  allowed, including as an unbraced loop body.
- **`if (condition) statement [else statement]`**: the condition must be
  `bool` (`E0307`, no truthiness). Evaluates the condition, then executes the
  chosen branch. `else` binds to the nearest unmatched `if`; `else if` is an
  `else` containing another `if`. A non-block branch body cannot contain a
  declaration (`E0204`).
- **`while (condition) statement`**: pre-test loop. Evaluates the condition
  (must be `bool`); if true executes the body and returns to step 1, including
  after `continue`. `break` exits the loop; `return` exits the function.
  `while (false) { ... }` never executes its body. There is no `for`,
  `do`/`while`, loop label, or loop `else`.
- **`break;` / `continue;`**: valid only lexically inside a `while` body
  (including nested `if`/blocks there); otherwise `E0309` at the keyword. They
  target the innermost lexically enclosing `while`.
- **`return;` / `return expression;`**: `return;` is valid only in a `void`
  function; `return expression;` is valid only in a non-`void` function and
  the expression must match the declared return type (`E0308`; literal range
  `E0317`). A `void` function reaching the end returns normally; a non-`void`
  function must guarantee return.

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
        if (x == 13) {
            continue;
        }
        if (x == 12) {
            break;
        }
    }
    print_i32(x);
    print_nl();
    ; // empty statement
    return 0;
}
```

Expected output:

```text
15
12
```

## Expressions and evaluation

### Evaluation order

Evaluation is deterministic and eager left-to-right, except for `&&` and `||`:

- Literals and identifier reads have no effects other than producing a value.
- Parentheses evaluate their inner expression unchanged.
- Unary `-`/`!` evaluate the operand, then apply the operator.
- Binary operators (other than `&&`/`||`) evaluate the left operand, then the
  right operand, then apply the operator. If the left operand traps, the right
  operand is not evaluated.
- `&&`/`||` evaluate the left `bool` operand and evaluate the right operand
  only if needed (short-circuit). A skipped right operand produces no output
  and no trap.
- Calls evaluate argument expressions left-to-right to values, then perform the
  call. User functions bind by-value arguments to parameters left-to-right and
  execute the body. A call that would create activation 1025 traps `R0003`
  before entering the callee (arguments have already been evaluated); builtins
  do not count toward the limit.
- Assignment evaluates the RHS to a value, then stores it in the target.
- Conditions evaluate the condition expression, then choose the branch or loop
  behavior.

The only observable effects are output from the print builtins and runtime
traps; their order is normative.

### Operand typing

- Arithmetic `+ - * / %`: both operands must resolve to the same integer type
  (literals adopt the other operand's type); result is that type. `bool`,
  `str`, `void`, or mixed integer types are `E0314` at the operator.
- Unary `-`: only `i32`/`i64` or untyped integer literals; `u32`, `u64`,
  `bool`, `str`, and `void` are `E0314`. Unary `-` on an untyped literal folds
  into a negative literal before range checking; on a runtime value it negates
  and traps `R0002` if the value is the type's minimum.
- Unary `!`: only `bool`, result `bool`; non-bool is `E0314`.
- Relational `< <= > >=`: both operands must be the same integer type
  (untyped literals default to `i32` when both sides are untyped); result
  `bool`; `bool`/`str`/mixed types are `E0314`.
- Equality `== !=`: same integer type, or `bool` with `bool`; result `bool`.
  `str` with anything (including `str`), `void`, mixed types, and `bool` with
  integers are `E0314`.
- Logical `&& ||`: both operands must be `bool` (`E0314` otherwise); result
  `bool`; short-circuiting.

### Arithmetic and traps

Signed `i32`/`i64`:

- `+`, `-`, `*`: compute the exact mathematical result; if it is outside the
  type's range, trap `R0002` (`integer overflow`). Signed overflow never wraps.
- `/`: truncate toward zero; divisor 0 traps `R0001` (`division by zero`);
  `min / -1` traps `R0002`.
- `%`: remainder with the sign of the dividend such that
  `a == (a / b) * b + (a % b)` with truncating division; divisor 0 traps
  `R0001` (`modulo by zero`); `min % -1` traps `R0002`.
- Unary `-` on the minimum value traps `R0002`.

Unsigned `u32`/`u64`:

- `+`, `-`, `*` wrap modulo `2^32` / `2^64` (defined; never trap `R0002`).
  For example, with `u32 w = 0;`, `w - 1` is `4294967295`.
- `/` and `%` are ordinary unsigned division/remainder; divisor 0 traps
  `R0001`; no other overflow is possible.

```agr
i32 main() {
    i32 a = 7;
    i32 b = 2;
    print_i32(a / b);
    print_str(" ");
    print_i32(a % b);
    print_str(" ");
    print_i32(-7 / b);
    print_str(" ");
    print_i32(-7 % b);
    print_nl();
    u32 w = 0;
    w = w - 1;
    print_u32(w);
    print_nl();
    return 0;
}
```

Expected output:

```text
3 1 -3 -1
4294967295
```

### Short-circuiting

```agr
i32 main() {
    i32 z = 0;
    bool a = false && (1 / z == 0);
    bool b = true || (1 / z == 0);
    print_bool(a);
    print_str(" ");
    print_bool(b);
    print_nl();
    return 0;
}
```

Expected output:

```text
false true
```

### Parentheses and precedence in evaluation

Parentheses group subexpressions and change evaluation order according to the
precedence table. All binary operators are left-associative, so `a - b - c`
evaluates as `(a - b) - c` and `a / b / c` as `(a / b) / c`; `1 + 2 * 3` is
`7`, `(1 + 2) * 3` is `9`, `!true || true` is `true`, `-7 / 2` is `-3`, and
`1 - 2 - 3` is `-4`.

## Diagnostics and traps

Compilation runs in a fixed phase order: driver/read (including the file-size
limit), lexing, parsing, semantic checking, then lowering/encoding/verifying
for execution. At most one diagnostic is reported per invocation; a lexical
error anywhere takes precedence over syntax errors, which take precedence over
semantic errors. `lang check` stops after semantic checking and never executes
code or produces traps.

Compile-time diagnostics are written to stderr in this exact three-line form:

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line text>
  <prefix>^
```

`<path>` is the file operand unchanged; `<line>` and `<col>` are 1-based and
`<col>` is a UTF-8 byte column; the second line is two spaces plus the source
line; the third line is two spaces plus the first `col-1` bytes rendered as
spaces (TAB bytes preserved as TAB) followed by `^`. The base message from the
diagnostic registry is followed optionally by `: <detail>`. Internal compiler
errors use `lang: internal error[E0000]: <detail>` with no caret block.

Exit codes and streams:

| Result | Exit code | Streams |
|---|---|---|
| `lang check` success | 0 | stdout empty, stderr empty |
| `lang run` normal completion | `main` return value `& 0xFF` | program output on stdout, stderr empty |
| compile diagnostic / `E0000` | 1 | diagnostic on stderr, stdout empty, nothing executed |
| CLI usage or environment error | 2 | `lang: error: <message>` plus usage line on stderr, stdout empty |
| runtime trap | 101 | stdout flushed, one trap line on stderr |
| `lang version` / `lang --help` success | 0 | text on stdout |

Runtime traps abort immediately, flush stdout, write exactly one line
`runtime error[R####]: <message>` to stderr (no source location), and exit
101:

| Code | Exact message | Trigger |
|---|---|---|
| `R0000` | `internal VM error` (optional `: <detail>`) | malformed bytecode or internal VM invariant failure (implementation defect) |
| `R0001` | `division by zero` (for `/`); `modulo by zero` (for `%`) | integer `/` or `%` by zero, any integer type |
| `R0002` | `integer overflow` | signed `i32`/`i64` overflow in `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1` |
| `R0003` | `call depth limit exceeded` | a user call would create active activation 1025 (max 1024) |

### Diagnostic code summary

Every code has a meaning, trigger, and tested fix in the [error
reference](errors.md). Anchors are stable.

| Phase | Codes |
|---|---|
| Internal | [E0000](errors.md#E0000) |
| Lexical | [E0101](errors.md#E0101) [E0102](errors.md#E0102) [E0103](errors.md#E0103) [E0104](errors.md#E0104) [E0105](errors.md#E0105) [E0106](errors.md#E0106) [E0107](errors.md#E0107) |
| Syntax/limits | [E0201](errors.md#E0201) [E0202](errors.md#E0202) [E0203](errors.md#E0203) [E0204](errors.md#E0204) [E0205](errors.md#E0205) |
| Semantic | [E0301](errors.md#E0301) [E0302](errors.md#E0302) [E0303](errors.md#E0303) [E0304](errors.md#E0304) [E0305](errors.md#E0305) [E0306](errors.md#E0306) [E0307](errors.md#E0307) [E0308](errors.md#E0308) [E0309](errors.md#E0309) [E0310](errors.md#E0310) [E0311](errors.md#E0311) [E0312](errors.md#E0312) [E0313](errors.md#E0313) [E0314](errors.md#E0314) [E0315](errors.md#E0315) [E0316](errors.md#E0316) [E0317](errors.md#E0317) [E0318](errors.md#E0318) [E0319](errors.md#E0319) |
| Runtime traps | [R0000](errors.md#R0000) [R0001](errors.md#R0001) [R0002](errors.md#R0002) [R0003](errors.md#R0003) |

## See also

- [Normative specification overview](../../spec/00-overview.md)
- [Normative grammar](../../grammar/grammar.ebnf)
- [Error reference](errors.md)
- [CLI reference](cli.md)
- [Coverage map](coverage.md)
- [Getting started](../guide/getting-started.md)
- [Compiler pipeline](../internals/pipeline.md)
