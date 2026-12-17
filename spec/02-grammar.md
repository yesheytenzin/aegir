# Aegir M0 — Grammar

This section explains the normative grammar in `grammar/grammar.ebnf`. If this
prose and `grammar/grammar.ebnf` ever disagree, `grammar/grammar.ebnf` is
authoritative and this file is defective. Terminal spellings are defined in
§01.

## §02.1 Grammar conventions and lookahead

* `{ X }` means zero or more occurrences of `X`; `[ X ]` means optional `X`.
* A `,` in the EBNF is concatenation; `|` is alternation.
* Quoted strings are literal token sequences (with keyword/punctuation tokens
  as defined in §01).
* The grammar is **LL(1)-ish with at most two-token lookahead**:

  | Context | Lookahead decision |
  |---|---|
  | top-level item | `builtin_type` or `IDENT` starts a `function_decl`; any other token is `E0201` (except the `E0204` malformed-declaration cases in §02.7) |
  | block item | `builtin_type` starts `local_decl`; `IDENT IDENT` starts `local_decl` (an identifier used as a type name); `IDENT "="` starts `assign_stmt`; other `IDENT ...` starts `expr_stmt`; `{`, `if`, `while`, `return`, `break`, `continue`, `;` select their productions; anything else is `E0201` |
  | statement (non-block body of `if`/`while`) | same as block item except declarations are not permitted: a `builtin_type` or `IDENT IDENT` here is `E0204` |
  | primary expression | `IDENT "("` is `call_expr`; other `IDENT` is an identifier expression; literals and `(` select themselves |
  | unary expression | leading `-` or `!` is prefix; otherwise `primary_expr` |

* Function calls are syntactically `IDENT "(" ... ")"` only. There are no
  postfix operators (no indexing, field access, or general callable
  expressions) in M0.
* Assignment is a **statement form**, not an expression. The left-hand side of
  an assignment is exactly one identifier token. No compound assignment,
  increment/decrement, or chained assignment exists.
* Newlines are whitespace (§01.3); grammar productions may span lines freely
  and multiple statements may appear on one line. Semicolons are mandatory on
  every statement that the grammar terminates with `;`.
* `else` binds to the nearest unmatched `if` (the grammar's optional
  `[ "else" statement ]` is greedy and unambiguous). `else if` is parsed as an
  `else` whose controlled statement is another `if_stmt`; there is no separate
  `elif` form.
* The block `{ ... }` is a statement and a controlled statement. A declaration
  is a `block_item` only; it cannot be the unbraced body of `if` or `while`.
* An empty file is syntactically valid (`{ function_decl }` with zero
  functions); it is then rejected semantically with `E0315` (missing `main`).

## §02.2 Program structure

```ebnf
program        = { function_decl } , eof ;
function_decl  = type , identifier , "(" , [ param_list ] , ")" , block ;
param_list     = param , { "," , param } ;
param          = type , identifier ;
type           = builtin_type | identifier ;
builtin_type   = "void" | "bool" | "i32" | "i64" | "u32" | "u64" | "str" ;
```

* A file is a single module consisting of zero or more top-level function
  definitions. Global variables, constants, prototypes, and top-level
  statements are not in M0 (`E0204`/`E0201`).
* A `type` is either one of the seven built-in type keywords or an identifier.
  An identifier in type position is parsed and then rejected by sema with
  `E0303` (no user-defined types exist in M0).
* Function bodies are blocks. No semicolon follows a function's closing `}`.
* There are no explicit prototypes; forward references are resolved by
  collecting all top-level signatures before checking bodies (§06.3).

## §02.3 Statements and blocks

```ebnf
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
```

* A local variable declaration MUST have an initializer (`= expression`);
  `i32 x;` is a syntax error (`E0202` expecting `=` at `;`). There is no
  uninitialized local declaration in M0.
* `return` has an optional expression syntactically; the presence/absence is
  checked against the function's return type in sema (`E0308`, §03.4).
* A local declaration is only allowed directly inside a block (`block_item`).
  It is not allowed as the unbraced body of `if`/`while` (`E0204`).
* Blocks do not require a trailing semicolon.

## §02.4 Expressions and precedence

```ebnf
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

### Precedence and associativity

From lowest to highest binding power:

| Level | Operators | Associativity | Operand/result typing (§03, §04) |
|---|---|---|---|
| 1 (lowest) | `\|\|` | left | bool operands; bool result; short-circuit |
| 2 | `&&` | left | bool operands; bool result; short-circuit |
| 3 | `==` `!=` | left | bool or same integer type (literals contextual); bool result |
| 4 | `<` `<=` `>` `>=` | left | same integer type (literals contextual); bool result |
| 5 | `+` `-` | left | same integer type; that type result |
| 6 | `*` `/` `%` | left | same integer type; that type result |
| 7 | unary `-` `!` | right (prefix) | `-`: signed integer (`i32`/`i64`); `!`: bool |
| 8 (highest) | primary, call, `( ... )` | — | as specified |

* All binary operators are left-associative. `-` and `!` are prefix unary
  operators and chain right-to-left (`!-x` parses as `!(-x)`, which is a type
  error because `-x` is not bool; `--x` parses as `-(-x)`).
* Parentheses group only; they have no other semantics and cannot turn an
  assignment or declaration into an expression.
* There is no ternary, comma, `sizeof`, cast, or bitwise operator syntax in M0.
* Constant folding is not required at compile time; the only compile-time
  literal rule is range checking against the contextual type (§03.3). `1 / 0`
  is a well-typed expression that traps at runtime if evaluated (`R0001`).

## §02.5 Grammar productions summary

The normative file `grammar/grammar.ebnf` contains exactly these productions:

| Production | Section |
|---|---|
| `program` | §02.2 |
| `function_decl`, `param_list`, `param`, `type`, `builtin_type` | §02.2, §06 |
| `block`, `block_item`, `statement` | §02.3 |
| `local_decl`, `if_stmt`, `while_stmt`, `return_stmt`, `break_stmt`, `continue_stmt`, `assign_stmt`, `expr_stmt`, `empty_stmt` | §02.3, §05 |
| `expression`, `or_expr`, `and_expr`, `equality_expr`, `relational_expr`, `additive_expr`, `multiplicative_expr`, `unary_expr`, `primary_expr`, `call_expr`, `argument_list` | §02.4, §04 |
| `int_literal`, `bool_literal`, `string_literal`, `string_char`, `escape`, `identifier`, `letter`, `digit`, `whitespace`, `line_comment`, `block_comment` | §01 |

## §02.6 Parser limits

All limits are checked during parsing (or by the driver for file size) and
report `E0205` at the offending token (at 1:1 for file size):

| Limit | Rule |
|---|---|
| file size | > 16,777,216 bytes (`E0205` 1:1) |
| block nesting depth | The function body block has depth 1; each nested `{ ... }` block adds 1. Depth > 256 is `E0205` at the `{` that would exceed it. |
| statement nesting depth | A function body block's direct statements have depth 1; the body `statement` of `if`, `else`, or `while` adds 1; a nested `block` adds 1 for its statements. A statement at depth > 256 is `E0205` at its first token. |
| expression delimiter/unary depth | While parsing an expression, every open `(` (grouping **or** call argument list) and every pending prefix unary `-`/`!` counts as one level. Depth > 256 is `E0205` at the token that would open level 257 (the `(` or the unary operator). |
| parameters per function | At most 255 `param` entries. The 256th parameter is `E0205` at its type token. |

These limits bound parser recursion; a conforming implementation MUST enforce
them before recursing beyond the limit.

## §02.7 Syntax error conditions

The parser reports at most one diagnostic — the first syntax error in token
order — and stops. The exact conditions for the `E02xx` codes are:

### `E0201` — unexpected token

A token appears where a syntactic category begins and the token is not in the
category's FIRST set:

* top level: any token other than a type keyword or an identifier (or, for
  the specific malformed declaration forms below, `E0204`), e.g. a stray `;`,
  `}`, `return`, or operator;
* block item or statement start: a token that cannot start a `block_item` /
  `statement`, e.g. `)`, `else`, `+`, `=`, `,`, `]`, a string/int literal is
  **not** this case because it starts an `expr_stmt`; a type keyword or
  `IDENT IDENT` in a non-block statement position is `E0204`;
* after a complete top-level declaration, any remaining token that is not the
  start of another declaration (e.g. `i32 main() { return 0; } ;` reports
  `E0201` at `;`).

### `E0202` — expected token

The parser requires a specific token, keyword, type, or identifier and the
next token is different (including EOF). The message MAY name the required
token. Cases include:

* missing `;` at the end of `local_decl`, `assign_stmt`, `expr_stmt`,
  `return_stmt`, `break_stmt`, or `continue_stmt`; e.g. `return 0 }` ->
  `E0202` at `}` (expected `;`);
* missing `)` after a call argument list, parameter list, or condition;
* missing `(` after a function name in `function_decl`, or after a call
  callee is not applicable (a call requires the `(`);
* missing `{` where a function body block is required;
* missing `}` at EOF or before an unexpected token closing a block;
* missing identifier after a type in a `local_decl`, parameter, or function
  declaration;
* missing `=` in a `local_decl` (e.g. `i32 x;` -> `E0202` at `;`);
* missing `,` or `)` after an argument or parameter (e.g. `f(1 2)` ->
  expected `,` or `)` at `2`);
* missing `}` after a function's `)` that is followed by something other than
  `{` or the `E0204` prototype form (`;`).

### `E0203` — expected expression

An expression is required and the next token cannot start an expression. This
applies after `=` in a `local_decl`, after `return` when a token other than
`;` is present but not an expression start, inside call arguments (including
an empty slot `f(,1)`), after any binary operator, after unary `-`/`!`, after
`(`, and in an `if`/`while` condition when `)` appears immediately. Position:
the offending token (or EOF).

### `E0204` — declaration not allowed here

A declaration form appears where it is not permitted:

1. **Global variable:** at top level, `type identifier` followed by `=` or `;`
   (e.g. `i32 x = 1;`). Reported at the identifier. Only functions may be
   declared at top level in M0.
2. **Function prototype / bodyless function:** at top level, after
   `type identifier ( ... )`, the next token is `;` instead of `{`. Reported
   at the `;`. Function prototypes are not in M0; every function has a body.
3. **Nested function:** inside a block, `type identifier` is followed by `(`
   rather than `=`. Reported at the identifier.
4. **Declaration as unbraced body:** in the statement position that is the
   unbraced body of `if`, `else`, or `while`, a `builtin_type` token or an
   `IDENT IDENT` pair appears (a `local_decl`), or `type identifier (` for a
   function. Reported at the first token of the declaration. Wrap the
   declaration in `{ ... }`.

### `E0205` — limit exceeded

Any implementation limit in §02.6 (or file size in §01.9) is exceeded.
Reported at the token that exceeds it (at 1:1 for file size). Message detail
SHOULD name the limit.

### Ordering within parser errors

Parsing proceeds left to right. The first token at which a rule above is
violated determines the reported diagnostic. If a malformed construct could be
classified two ways, the classification is fixed by the lookahead rules in
§02.1 and the specific conditions above; e.g. `i32 x = ;` is `E0203` (the `=` is
present, initializer expression missing), `i32 x;` is `E0202` (missing `=`),
`i32 x = 1;` at top level is `E0204` (global variable), and `i32 x = 1`
inside a block missing `;` is `E0202` at EOF/`}`.
