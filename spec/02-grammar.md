# Aegir M3 — Grammar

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
  | top-level item | `struct` starts `struct_decl`; `enum` starts `enum_decl`; `extern` starts `extern_decl`; `drop` starts `drop_decl`; `const` starts `const_decl`; `global` starts `global_decl`; `trait` starts `trait_decl`; `impl` starts `impl_decl`; `builtin_type`, `fn`, `&`, `IDENT IDENT`, or other type-start identifier shapes start `function_decl` (a body `{ ... }` or a prototype ending `;`); any other token is `E0201` (except the `E0204` malformed-declaration cases in §02.7) |
  | after function `)` | zero or more `requires`/`ensures` clauses (`contract_clause`) precede the body block or prototype `;` |
  | after while `)` | zero or more `invariant`/`decreases` clauses (`loop_clause`) precede the body statement |
  | after for `)` | zero or more `invariant`/`decreases` clauses (`loop_clause`) precede the body statement |
  | block item | `const` starts `const_decl`; `defer` starts `defer_stmt`; `goto` starts `goto_stmt`; `IDENT ":"` starts a labeled statement: if the next token is `while`, `for`, `loop`, or `do` it attaches a `loop_label` to that loop (targetable by `break`/`continue`), otherwise it is a general label (`labeled_stmt`, targetable by `goto`); a builtin type keyword, `fn` (function type), a reference-type declaration shape `& [mut] TYPE IDENT "="`, a slice/pointer declaration shape `& [mut] [TYPE] IDENT "="` or `* [mut] TYPE IDENT "="`, or `IDENT IDENT` starts `local_decl`; `IDENT "="` or an `lvalue` followed by `=` starts `assign_stmt`; other `IDENT`/literal/`(`/unary starts `expr_stmt`; `{`, `if`, `while`, `for`, `loop`, `do`, `match`, `unchecked`, `return`, `break`, `continue`, `;` select their productions; anything else is `E0201` |
  | statement (non-block body of `if`/`else`/`while`/`for`/`loop`/`match` arm) | same as block item except declarations are not permitted: a local declaration or `struct`/`enum`/`trait`/`impl` declaration here is `E0204`; a `defer` statement here is `E0357` (defer is valid only as a direct block item) |
  | after `loop` / `do` keyword | `invariant`/`decreases` are rejected with `E0355` at the clause keyword (contracts are supported on `while` and `for` only); otherwise `loop` takes a `statement` and `do` requires a `block` followed by `while ( expression ) ;` |
  | primary expression | `IDENT "("` is `call_expr`; `IDENT "::"` is `variant_expr`; `IDENT "{"` is `struct_lit`; `match "("` is `match_expr`; `fn "("` is `lambda_expr`; other `IDENT` is an identifier expression; integer/float/string/bool literals and `(` select themselves |
  | match arm pattern | `_` is the wildcard pattern; `true`/`false` are bool patterns; an integer literal or `-` integer literal is an integer pattern; `IDENT "::"` is an enum pattern; any other token is `E0201` |
  | unary expression | leading `-`, `!`, `~`, `*`, or `&` (optionally `&mut`) is prefix; otherwise `postfix_expr` |
  | postfix expression | an expression followed by `.` and an identifier is field access, or a method call when followed by `(` optionally after explicit type arguments (lookahead scans balanced `[...]` then `(`), `[` starts indexing or range slicing `[lo..hi]`, and `?` is error propagation, repeatedly |
  | top-level `@` | `@` starts the declaration attributes `@repr(c)` before `struct` (§11.4) or `@thread_local` before `global` (§06.14); any other attribute is `E0351`, and `@thread_local` on a non-global declaration is `E0441` |
  | top-level `drop` | `drop` starts `drop_decl` (`drop Type { ... }` or `drop[T] Type[T] { ... }`, §07.9) |
  | statement `unchecked` | `unchecked` starts `unchecked_stmt` (`unchecked "annotation" block`, §05.14) |
  | block item `defer` | `defer` starts `defer_stmt` (`defer statement`, §05.17); outside direct block-item position it is `E0357` |
  | labeled loop or statement | `IDENT ":"` immediately followed by `while`, `for`, `loop`, or `do` attaches a `loop_label` for `break`/`continue` (§05.8); followed by any other statement it is a general statement label (`labeled_stmt`, §05.18); a label directly before a declaration is `E0204` and one before `}`/`;`-less EOF is `E0201`/`E0202` |

* Calls use `identifier (args...)` syntax: when the name resolves to a local,
  parameter, or global of function type `fn(T...) -> R`, the call is an
  indirect call through that first-class function value; otherwise it is a
  direct function/builtin call (§04.3). Trait method calls are the static
  `base.method[types](args)` form (§04.23). Lambda expressions
  `fn(params) -> ret { block }` are primary expressions (§02.18). Field access
  `base.field`, method calls, indexing/range slicing `base[i]`/`base[lo..hi]`,
  and `?` are the postfix forms.
* Enum construction is written `Enum::Variant` (zero payload) or
  `Enum::Variant(args...)` (payload). `::` is reserved for type-to-variant
  construction and match patterns; struct fields use `.`.
* Assignment is a **statement form**, not an expression. Its left-hand side is
  an `lvalue`: a local identifier, a postfix field/index access chain rooted at
  an identifier (`p.x`, `a[i]`, `p.arr[i]`), or a dereference `*e` of a
  reference place (`*r`, `*s.r`, `*p.m.x`, `**r`) or raw pointer expression
  (`*p`, `*(p + i)`; pointer dereference requires an enclosing `unchecked`
  block, §03.22).
  The parser parses an expression followed by `=` and accepts it as an
  assignment only if the expression has lvalue syntax; otherwise the offending
  `=` or compound operator is reported as `E0202` (expected `;`).
  Compound assignment `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`,
  `>>=` is a statement form; no increment/decrement or chained assignment
  exists.
* The type grammar accepts fixed arrays `T[N]` (including reference arrays
  `&T[N]`/`&mut T[N]`), references `&T`/`&mut T` (parameters, locals, returns,
  struct fields, enum payloads, reference arrays, and generic arguments),
  slices `&[T]`/`&mut [T]` (parameters, locals, returns, and `@repr(c)`
  fields), and raw pointers `*T`/`*mut T` (any value type position, including
  FFI signatures/exports and `@repr(c)` fields; FFI struct targets/void are
  accepted in FFI/unchecked contexts). `&[T]`
  and `*T` are parsed as type forms, not expressions, in type position.
* A cast `expression as Type` binds tighter than multiplicative operators and
  looser than unary operators; casts chain left-to-right
  (`x as i32 as i64`).
* Newlines are whitespace (§01.3); grammar productions may span lines freely
  and multiple statements may appear on one line. Semicolons are mandatory on
  every statement that the grammar terminates with `;` (blocks and `match`
  statements do not take a trailing semicolon).
* `else` binds to the nearest unmatched `if` (the grammar's optional
  `[ "else" statement ]` is greedy and unambiguous). `else if` is parsed as an
  `else` whose controlled statement is another `if_stmt`; there is no separate
  `elif` form.
* The block `{ ... }` is a statement and a controlled statement. A declaration
  (`local_decl` or `const_decl`) is a `block_item` only; it cannot be the
  unbraced body of `if`, `else`, `while`, `for`, or `loop`, or an unbraced
  match arm body. A `defer_stmt` is likewise accepted only as a direct block
  item (it is `E0357` in an unbraced body, match arm, or nested statement
  position; wrap it in `{ ... }`).
* A `match` statement is a statement; a `match` expression is a primary
  expression whose arms carry expressions separated by commas. Statement arms
  are separated only by the end of their `statement`; no commas are written
  between them. Both forms evaluate an arbitrary scrutinee expression of enum,
  bool, or integer type (§03.9, §04.14). A bare `_` in pattern position is the
  wildcard pattern; `true`/`false` are bool literal patterns; `[ "-" ]
  int_literal` is an integer literal pattern; and `Enum::Variant[(bindings)]`
  is an enum pattern. Any arm may carry a guard `if expr` before `=>`.
* A struct literal has the syntax `Name { field: expr, ... }`; an empty field
  list `Name {}` parses (and is verified against the declared fields, which are
  at least one). Trailing commas are not accepted in struct literals, variant
  payloads, parameter lists, or argument lists.
* An empty file is syntactically valid (`{ top_decl }` with zero declarations);
  it is then rejected semantically with `E0315` (missing `main`).

## §02.2 Program structure

```ebnf
program        = { top_decl } , eof ;
top_decl       = function_decl | extern_decl | struct_decl | enum_decl
               | drop_decl | const_decl | global_decl
               | trait_decl | impl_decl ;
const_decl     = "const" , identifier , ":" , type , "=" , expression , ";" ;
global_decl    = "global" , identifier , ":" , type , "=" , expression , ";" ;
extern_decl    = "extern" , string_literal , type , identifier ,
                 "(" , [ param_list ] , ")" , ";" ;
struct_decl    = "struct" , identifier , "{" , field_decl , { field_decl } , "}" ;
field_decl     = [ "pub" ] , type , identifier , ";" ;
enum_decl      = "enum" , identifier , "{" , variant_decl , { "," , variant_decl } , "}" ;
variant_decl   = identifier , [ "(" , type , { "," , type } , ")" ] ;
function_decl  = type , identifier , "(" , [ param_list ] , ")" ,
                 { contract_clause } , ( block | ";" ) ;
contract_clause = ( "requires" | "ensures" ) , expression , ";" ;
param_list     = param , { "," , param } ;
param          = type , identifier ;
type           = "&" , [ "mut" ] , "[" , type , "]"
               | "*" , [ "mut" ] , ( builtin_type | identifier , [ type_args ] )
               | [ "&" , [ "mut" ] ] ,
                 ( ( ( builtin_type | identifier ) , [ type_args ] ,
                     [ "[" , int_literal , "]" ] )
                   | function_type ) ;
function_type  = "fn" , "(" , [ type , { "," , type } ] , ")" , "->" , type ;
builtin_type   = "void" | "bool" | "i32" | "i64" | "u32" | "u64"
               | "f32" | "f64" | "str" | "chan" | "mutex" | "atomic" ;
trait_decl     = "trait" , identifier , [ generic_params ] ,
                 [ ":" , bound_list ] , "{" , { trait_item } , "}" ;
impl_decl      = "impl" , [ generic_params ] ,
                 [ [ "!" ] , identifier , [ type_args ] , "for" ] , type ,
                 "{" , { impl_item } , "}" ;
trait_item     = assoc_type_decl | function_decl ;
impl_item      = assoc_type_binding | function_decl ;
assoc_type_decl    = "type" , identifier , ";" ;
assoc_type_binding = "type" , identifier , "=" , type , ";" ;
bound          = identifier , [ type_args ] ;
bound_list     = bound , { "+" , bound } ;
```

* A file is a single module consisting of zero or more top-level function and
  type definitions in any order.
* A `struct` declaration MUST declare at least one field; an `enum` MUST
  declare at least one variant; a variant payload list, if parentheses are
  present, MUST contain at least one type. Empty forms are syntax errors
  (`E0202`).
* A `type` is a built-in type keyword, a user type name (struct or enum), or a
  reference type `&T` / `&mut T`. User names are resolved in the type namespace
  (§03.9); unknown names are `E0303`. Reference types are permitted as
  function parameters, local declaration types, function return types, struct
  fields, enum payloads, array elements (`&T[N]`/`&mut T[N]` is a fixed array
  of references), and generic type arguments; syntax parses them elsewhere and
  sema reports `E0327` for remaining disallowed positions (cast targets,
  constant/global types, explicit slot builtin type arguments) (§06, §07).
* Trait/implementation declarations and trait method calls are accepted
  (§02.16, §03.22, §06.16, §04.23); inherent (traitless) methods, trait
  objects, top-level statements, and legacy `type name = expr;` global-variable
  syntax are not accepted (`E0204`/`E0201`/`E0366`). Explicit mutable
  module-scope globals use `global NAME: Type = expr;` (§06.14); immutable
  module-scope compile-time constants use `const NAME: Type = expr;` (§02.11,
  §06.13); a `const` inside a block is `E0204`. Non-extern function prototypes
  `Type name(params);` are accepted at top level (§06.15), as is the `extern
  "C"` FFI form (§11).
* Function bodies are blocks. No semicolon follows a function's closing `}`;
  a semicolon after the parameter list/contracts instead declares a
  non-extern prototype (§06.15).
* Forward calls are resolved by collecting all type declarations and function
  signatures before checking bodies (§03.7, §06.3); prototypes are optional
  signature declarations that must match exactly one body definition.

## §02.3 Statements and blocks

```ebnf
block          = "{" , { block_item } , "}" ;
block_item     = statement | local_decl | const_decl ;
statement      = block | if_stmt | while_stmt | for_stmt | loop_stmt
               | do_stmt | match_stmt | unchecked_stmt | defer_stmt
               | goto_stmt | labeled_stmt
               | return_stmt | break_stmt | continue_stmt | assign_stmt
               | expr_stmt | empty_stmt ;
local_decl     = type , identifier , "=" , expression , ";" ;
if_stmt        = "if" , "(" , expression , ")" , statement , [ "else" , statement ] ;
loop_label     = identifier , ":" ;
while_stmt     = [ loop_label ] , "while" , "(" , expression , ")" ,
                 { loop_clause } , statement ;
loop_clause    = ( "invariant" | "decreases" ) , expression , ";" ;
loop_stmt      = [ loop_label ] , "loop" , statement ;
for_stmt       = [ loop_label ] , "for" , "(" , ( local_decl | ";" ) ,
                 expression , ";" ,
                 [ ( lvalue , ( "=" | compound_op ) , expression )
                 | expression ] , ")" , { loop_clause } , statement ;
do_stmt        = [ loop_label ] , "do" , block , "while" , "(" ,
                 expression , ")" , ";" ;
unchecked_stmt = "unchecked" , string_literal , block ;
defer_stmt     = "defer" , statement ;
goto_stmt      = "goto" , identifier , ";" ;
labeled_stmt   = identifier , ":" , statement ;
scope_stmt     = "scope" , block ;
select_stmt    = "select" , "{" , { select_arm , [ "," ] } , "}" ;
select_arm     = expression , "=>" , statement ;
match_stmt     = "match" , "(" , expression , ")" , "{" , { match_arm } , "}" ;
match_arm      = pattern , [ "if" , expression ] , "=>" , statement ;
match_expr     = "match" , "(" , expression , ")" , "{" ,
                 [ match_expr_arm , { "," , match_expr_arm } ] , "}" ;
match_expr_arm = pattern , [ "if" , expression ] , "=>" , expression ;
pattern        = "_" | bool_literal | [ "-" ] , int_literal
               | identifier , "::" , identifier ,
                 [ "(" , identifier , { "," , identifier } , ")" ] ;
return_stmt    = "return" , [ expression ] , ";" ;
break_stmt     = "break" , [ identifier ] , ";" ;
continue_stmt  = "continue" , [ identifier ] , ";" ;
assign_stmt    = lvalue , ( "=" | compound_op ) , expression , ";" ;
compound_op    = "+=" | "-=" | "*=" | "/=" | "%="
               | "&=" | "|=" | "^=" | "<<=" | ">>=" ;
lvalue         = identifier , { "." , identifier | "[" , expression , "]" }
               | "*" , unary_expr ;
expr_stmt      = expression , ";" ;
empty_stmt     = ";" ;
```

* A local variable declaration MUST have an initializer (`= expression`);
  `i32 x;` is a syntax error (`E0202` expecting `=` at `;`). There is no
  uninitialized local declaration in M1.
* A local declaration's type may be a built-in scalar/str, a user struct/enum,
  or a reference type `&T`/`&mut T` (reference locals are accepted with
  lexical borrow and non-escaping rules, §05.2 and §07.2).
* `return` has an optional expression syntactically; the presence/absence is
  checked against the function's return type in sema (`E0308`, §03.4).
* A local declaration is only allowed directly inside a block (`block_item`).
  It is not allowed as the unbraced body of `if`/`else`/`while`/`for`/`loop` or as an
  unbraced match-arm body (`E0204`). A block-scope constant (`const_decl`) is
  likewise allowed only as a `block_item` (not a statement, unbraced body, or
  `for` initializer; §06.13). A `defer_stmt` (`defer statement`) is allowed only
  as a direct `block_item` too; any other statement position reports `E0357`
  at the `defer` keyword, and its body is a `statement` (use a block for a
  declaration or multiple statements; a declaration body alone is `E0204`).
  `for` accepts zero or more `loop_clause` entries between its `)` and body
  statement. `do` always takes a `block`; an unbraced/statement `do` body is
  `E0202` (expected `{`). `goto_stmt` is `goto identifier ;` and
  `labeled_stmt` is `identifier : statement`; at a block/statement start an
  `IDENT ":"` followed by `while`/`for`/`loop`/`do` attaches that loop's
  `loop_label` instead of forming a `labeled_stmt` (§02.13, §05.18).
* A match statement arm body is a `statement`; use a block for multiple
  statements. Statement arms are written without separators: `Pattern =>
  statement Pattern => statement`. The `}` ends the match. Zero arms parse;
  sema then reports `E0325` (non-exhaustive) for the required cases.
* Match expression arms are `pattern [if guard] => expression` separated by
  commas (no trailing comma); zero arms parse and are `E0325`. An expression
  arm body cannot be a statement block; use a statement match instead. A
  statement-position `match` is always a match statement, so a match expression
  is written in an expression context (`x = match ...;`, `return match ...;`,
  arguments, conditions, field initializers, etc.).
* Blocks do not require a trailing semicolon.

## §02.4 Expressions and precedence

```ebnf
expression     = or_expr ;
or_expr        = and_expr , { "||" , and_expr } ;
and_expr       = equality_expr , { "&&" , equality_expr } ;
equality_expr  = relational_expr , { ( "==" | "!=" ) , relational_expr } ;
relational_expr = bit_or_expr , { ( "<" | "<=" | ">" | ">=" ) , bit_or_expr } ;
bit_or_expr    = bit_xor_expr , { "|" , bit_xor_expr } ;
bit_xor_expr   = bit_and_expr , { "^" , bit_and_expr } ;
bit_and_expr   = shift_expr , { "&" , shift_expr } ;
shift_expr     = additive_expr , { ( "<<" | ">>" ) , additive_expr } ;
additive_expr  = multiplicative_expr , { ( "+" | "-" ) , multiplicative_expr } ;
multiplicative_expr = cast_expr , { ( "*" | "/" | "%" ) , cast_expr } ;
cast_expr      = unary_expr , { "as" , type } ;
unary_expr     = "-" , unary_expr
               | "!" , unary_expr
               | "~" , unary_expr
               | "*" , unary_expr
               | "&" , [ "mut" ] , unary_expr
               | postfix_expr ;
postfix_expr   = primary_expr , { method_call | "." , identifier
                   | "[" , expression , "]" | "?" } ;
method_call    = "." , identifier , [ type_args ] ,
                 "(" , [ argument_list ] , ")" ;
primary_expr   = int_literal | float_literal | bool_literal | string_literal
               | array_literal | call_expr | variant_expr | struct_lit
               | spawn_expr | match_expr | lambda_expr | identifier
               | "(" , expression , ")" ;
lambda_expr    = "fn" , "(" , [ param_list ] , ")" , "->" , type , block ;
string_literal = '"' , { string_char | escape } , '"'
               | interpolated_string ;
call_expr      = identifier , "(" , [ argument_list ] , ")" ;
variant_expr   = identifier , "::" , identifier ,
                 [ "(" , [ argument_list ] , ")" ] ;
spawn_expr     = "spawn" , identifier , "(" , [ argument_list ] , ")" ;
struct_lit     = identifier , "{" , [ field_init , { "," , field_init } ] , "}" ;
field_init     = identifier , ":" , expression ;
argument_list  = expression , { "," , expression } ;
```

### Precedence and associativity

From lowest to highest binding power:

| Level | Operators | Associativity | Operand/result typing (§03, §04) |
|---|---|---|---|
| 1 (lowest) | `\|\|` | left | bool operands; bool result; short-circuit |
| 2 | `&&` | left | bool operands; bool result; short-circuit |
| 3 | `==` `!=` | left | bool, same integer type, or `str` (`str` bytewise equality); literals contextual; bool result |
| 4 | `<` `<=` `>` `>=` | left | same integer or float type (literals contextual), or two `str` operands (bytewise lexicographic); bool result; float NaN compares false with every ordered operator |
| 5 | `\|` | left | same integer type (literals contextual); that type result (§04.20) |
| 6 | `^` | left | same integer type (literals contextual); that type result (§04.20) |
| 7 | `&` | left | same integer type (literals contextual); that type result (§04.20) |
| 8 | `<<` `>>` | left | same integer type (literals contextual); that type result; shift count must be in `0..width-1` or traps `R0002` (§04.20) |
| 9 | `+` `-` | left | same integer or float type; that type result |
| 10 | `*` `/` `%` | left | same integer or float type for `*`/`/`; `%` integers only; that type result |
| 11 | `as Type` | left | bool/integer/float source to integer/float target; target type (§03.10) |
| 12 | unary `-` `!` `~` `*` `&` `&mut` | right (prefix) | `-`: signed integer or float; `!`: bool; `~`: integer; `*`: reference deref; `&`/`&mut`: borrow expression (§04.5, §04.20, §07) |
| 13 (highest) | primary, call, variant, struct literal, field `.`, `( ... )` | — | as specified |

* All binary operators are left-associative. Unary operators are prefix and
  chain right-to-left (`!-x` parses as `!(-x)`, which is a type error because
  `-x` is not bool; `--x` parses as `-(-x)`; `*r.x` parses as `*(r.x)`).
* `TYPE` in `as TYPE` and after `&`/`&mut` is parsed by `type`; reference
  targets in casts are rejected (`E0327`/`E0324`, §03.10), while reference
  local declarations, parameters, returns, fields, payloads, reference arrays,
  and generic arguments are accepted subject to §07.2 lifetime rules
  (`E0408`).
* A borrow expression syntactically accepts any unary operand, but sema
  requires its operand to be exactly a local variable identifier; other
  operands report `E0405` (§07.2).
* Parentheses group only; they have no other semantics and cannot turn an
  assignment or declaration into an expression. `(x) = 1;` is a syntax error
  (`E0202`, expected `;`).
* There is no ternary, comma, or `sizeof` syntax. Bitwise and shift operators
  (`|`, `^`, `&`, `<<`, `>>`, unary `~`) are specified in §04.20; their
  precedence is between relational and additive, so `a & b == c` parses as
  `(a & b) == c` and `a + b << c` parses as `(a + b) << c`. Prefix `&` is a
  borrow expression while infix `&` is bitwise AND; `&&` is logical AND.
* Struct literal field initializers may appear in any order (all declared
  fields must be present exactly once, §03.9); they are evaluated in source
  order.
* Constant folding is not required at compile time; the only compile-time
  literal rule is range checking against the contextual type (§03.3). `1 / 0`
  is a well-typed expression that traps at runtime if evaluated (`R0001`);
  floating-point division by zero is well-typed and produces IEEE infinity or
  NaN without trapping (§04.6).

## §02.5 Grammar productions summary

The normative file `grammar/grammar.ebnf` contains exactly these productions:

| Production | Section |
|---|---|
| `program`, `top_decl`, `const_decl`, `extern_decl`, `struct_decl`, `field_decl`, `enum_decl`, `variant_decl`, `function_decl`, `contract_clause`, `param_list`, `param`, `type`, `builtin_type` | §02.2, §02.11, §06, §11, §13 |
| `block`, `block_item`, `statement` | §02.3 |
| `local_decl`, `if_stmt`, `loop_label`, `while_stmt`, `loop_clause`, `for_stmt`, `loop_stmt`, `do_stmt`, `match_stmt`, `match_arm`, `match_expr`, `match_expr_arm`, `pattern`, `defer_stmt`, `return_stmt`, `break_stmt`, `continue_stmt`, `assign_stmt`, `lvalue`, `compound_op`, `expr_stmt`, `empty_stmt` | §02.3, §02.10, §02.13, §02.14, §05, §13 |
| `expression`, `or_expr`, `and_expr`, `equality_expr`, `relational_expr`, `bit_or_expr`, `bit_xor_expr`, `bit_and_expr`, `shift_expr`, `additive_expr`, `multiplicative_expr`, `cast_expr`, `unary_expr`, `postfix_expr`, `primary_expr`, `call_expr`, `variant_expr`, `spawn_expr`, `struct_lit`, `field_init`, `argument_list`, `method_call` | §02.4, §04, §10 |
| `trait_decl`, `impl_decl`, `bound_list`, `bound`, `generic_params`, `generic_param`, `trait_item`, `impl_item`, `assoc_type_decl`, `assoc_type_binding`, `method_call` | §02.17, §03.22, §04.23, §06.16 |
| `function_type`, `lambda_expr`, `throw_stmt`, `try_stmt` | §02.18, §03.22, §04.3, §05.18 |
| `scope_stmt`, `select_stmt`, `select_arm` | §02.19, §05.20, §05.21, §10 |
| `int_literal`, `float_literal`, `bool_literal`, `string_literal`, `interpolated_string`, `interpolation`, `format_spec`, `string_char`, `escape`, `identifier`, `letter`, `digit`, `whitespace`, `line_comment`, `block_comment` | §01, §02.14, §02.16 |

## §02.6 Parser limits

All limits are checked during parsing (or by the driver for file size) and
report `E0205` at the offending token (at 1:1 for file size):

| Limit | Rule |
|---|---|
| file size | > 16,777,216 bytes (`E0205` 1:1) |
| block nesting depth | The function body block has depth 1; each nested `{ ... }` block adds 1. Depth > 256 is `E0205` at the `{` that would exceed it. |
| statement nesting depth | A function body block's direct statements have depth 1; the body `statement` of `if`, `else`, `while`, `for`, `loop`, `do`, or a match arm adds 1; a nested `block` adds 1 for its statements. A statement at depth > 256 is `E0205` at its first token. |
| expression delimiter/unary depth | While parsing an expression, every open `(` (grouping **or** call argument list), struct literal field nesting, and every pending prefix unary `-`/`!`/`*`/`&` counts as one level. Depth > 256 is `E0205` at the token that would open level 257 (the `(` or the unary operator). |
| parameters per function | At most 255 `param` entries. The 256th parameter is `E0205` at its type token. |
| struct fields per struct | At most 16 `field_decl` entries. The 17th field type token is `E0205`. |
| variants per enum | At most 64 `variant_decl` entries. The 65th variant name token is `E0205`. |
| payload types per variant | At most 16 types in one variant's payload list. The 17th type token is `E0205`. |

These limits bound parser recursion and aggregate sizes; a conforming
implementation MUST enforce them before recursing or allocating beyond the
limit.

## §02.7 Syntax error conditions

The parser reports at most one diagnostic — the first syntax error in token
order — and stops. The exact conditions for the `E02xx` codes are:

### `E0201` — unexpected token

A token appears where a syntactic category begins and the token is not in the
category's FIRST set:

* top level: any token other than `struct`, `enum`, a type-start token, or an
  identifier (or, for the specific malformed declaration forms below,
  `E0204`), e.g. a stray `;`, `}`, `return`, or operator;
* block item or statement start: a token that cannot start a `block_item` /
  `statement`, e.g. `)`, `else`, `+`, `=`, `,`, `]`, a string/int literal is
  **not** this case because it starts an `expr_stmt`; a local declaration or
  `struct`/`enum` declaration in a non-block statement position is `E0204`;
* match arm start: a token other than an identifier (including `_`), bool
  literal, integer literal, or `-` (a pattern must begin with one of those);
* after a complete top-level declaration, any remaining token that is not the
  start of another declaration (e.g. `i32 main() { return 0; } ;` reports
  `E0201` at `;`).

### `E0202` — expected token

The parser requires a specific token, keyword, type, or identifier and the
next token is different (including EOF). The message MAY name the required
token. Cases include:

* missing `;` at the end of `local_decl`, `const_decl`, `assign_stmt`,
  `expr_stmt`, `return_stmt`, `break_stmt`, or `continue_stmt`;
  e.g. `return 0 }` ->
  `E0202` at `}` (expected `;`);
* missing `)` after a call argument list, parameter list, condition, or match
  scrutinee;
* missing `(` after a function name in `function_decl` or after `if`, `while`,
  `match`;
* missing `{` where a function body block, struct/enum body, match body, or
  struct literal body is required;
* missing `}` at EOF or before an unexpected token closing a block/struct/enum/
  match;
* missing identifier after a type in a `local_decl`, parameter, field
  declaration, enum variant, or function declaration;
* missing `=` in a `local_decl` (e.g. `i32 x;` -> `E0202` at `;`), or missing
  `:`/`=` in a `const_decl` (`E0202` at the offending token);
* missing `,` or `)` after an argument, parameter, variant payload type, or
  pattern binding (e.g. `f(1 2)` -> expected `,` or `)` at `2`);
* missing `,` or `}` after an enum variant or struct literal field;
* missing `:` after a struct literal field name, or missing field name;
* missing `::` between enum type and variant in a pattern, missing `=>`
  after a match pattern/guard, missing integer literal after `-` in a pattern
  (`E0202` expected integer literal pattern), or missing `,` or `}` between
  match-expression arms (no trailing comma is accepted);
* missing match pattern binding name (empty `(` in a pattern is `E0202`);
* missing `}` after a function's `)` that is followed by something other than
  `{` or the `E0204` prototype form (`;`);
* missing expression after `as` (expected type) in a cast;
* reference type missing its base type after `&` / `&mut`.

### `E0203` — expected expression

An expression is required and the next token cannot start an expression. This
applies after `=` in a `local_decl`, after `return` when a token other than
`;` is present but not an expression start, inside call arguments and variant
constructor arguments (including an empty slot `f(,1)`), after any binary or
unary operator, after `(`, in struct literal field values, and in an
`if`/`while`/`match` condition when a closing `)` appears immediately.
Position: the offending token (or EOF).

### `E0204` — declaration not allowed here

A declaration form appears where it is not permitted:

1. **Legacy global variable:** at top level, `type identifier` followed by `=`
   or `;` (e.g. `i32 x = 1;` or `i32 x;`). Reported at the identifier. Use
   `global NAME: Type = expr;` (§06.14) for mutable module globals or
   `const NAME: Type = expr;` (§06.13) for immutable compile-time constants.
   Only functions, prototypes, `struct`/`enum`/`drop`/`extern`, `const`, and
   `global` declarations may appear at top level.
2. **Nested function/prototype:** inside a block, `type identifier` is
   followed by `(` rather than `=`. Reported at the identifier.
3. **Declaration in statement position:** a `global` declaration, a `const`
   in a non-block statement position (unbraced body, `for` initializer, or
   standalone statement), or a declaration (`local_decl` or `const_decl`
   shape, `struct`/`enum`, or other declaration keyword) as the unbraced body
   of `if`, `else`, `while`, `for`, or a match arm appears. Reported at the
   first token of the declaration (`global`/`const`/type keyword). Wrap the
   declaration in `{ ... }`, except `global` which is top-level only.

### `E0205` — limit exceeded

Any implementation limit in §02.6 (or file size in §01.9) is exceeded.
Reported at the token that exceeds it (at 1:1 for file size). Message detail
SHOULD name the limit.

### Ordering within parser errors

Parsing proceeds left to right. The first token at which a rule above is
violated determines the reported diagnostic. If a malformed construct could be
classified two ways, the classification is fixed by the lookahead rules in
§02.1 and the specific conditions above; e.g. `i32 x = ;` is `E0203` (the `=`
is present, initializer expression missing), `i32 x;` is `E0202` (missing `=`),
`i32 x = 1;` at top level is `E0204` (legacy global variable), `i32 f();`
at top level is a prototype (§06.15), and `i32 x = 1` inside a block missing
`;` is `E0202` at EOF/`}`.

## §02.8 M2 grammar additions

M2 appends two productions without renaming or removing any M1 production:

* `extern_decl` — `extern "C"` FFI declaration at top level (§11.1). The ABI
  string is parsed as a `string_literal`; any string other than `"C"` is
  `E0330` (sema), and a non-string token after `extern` is `E0202`. An `extern`
  inside a block is `E0204`.
* `spawn_expr` — `spawn identifier ( [argument_list] )` primary expression
  (§10.1). `spawn` is an expression-start token; a `spawn` expression statement
  is parsed normally and rejected by sema with `E0331` because a `Thread`
  value must be bound and joined/detached.

`builtin_type` gains `chan`, `mutex`, and `atomic`; `Thread` is a predeclared
type identifier resolved by sema (not a keyword and not a new production). The
precedence table is unchanged: `spawn` is a primary expression with highest
binding power.

## §02.9 M3 grammar additions

M3 appends two productions without renaming or removing any M2 production:

* `contract_clause` — `requires <expression>;` or `ensures <expression>;`
  after a function's parameter list and before its body block (§13.2). The
  clause expression uses normal expression syntax and is restricted by sema
  (`E0333`).
* `loop_clause` — `invariant <expression>;` or `decreases <expression>;` after
  a `while` condition or a `for` header `)` and before the loop body statement
  (§13.3, §05.13). Clause order is free and preserved; multiple clauses of
  either kind are allowed.

`requires`, `ensures`, `invariant`, and `decreases` are reserved keywords
(§01.5); in any other position they are unexpected tokens (`E0201`) or
`E0202` where a specific token is required. `result` and `old` are contextual
names inside `ensures` only. The precedence table and all other productions
are unchanged.

## §02.10 M4 grammar additions

M4 appends five productions without renaming or removing any M0–M3
production (total 63 productions):

* `import_decl` — `import identifier { "::" identifier } ";"` at top level
  before/among declarations (§14.1). Imports are module-level declarations;
  an `import` inside a block is `E0201`.
* `generic_params` and `type_args` — `[` type/parameter identifier list `]`
  after a `struct`/`enum`/function name (declaration parameters) or after a
  type/callee/variant/struct-literal name (explicit type arguments)
  (§03.16, §06.12). At most 8 generic parameters are allowed (`E0205`).
* `for_stmt` — `for ( init ; condition ; step ) statement` (§05.13). `init`
  is either a local declaration (including its terminating `;`) or an empty
  `;`; `condition` is a required expression of type `bool`; `step` is optional
  and is either an lvalue assignment (including a compound-assignment step
  such as `i += 1`, without trailing `;`) or an expression.
  The loop body is a `statement` (use a block for multiple statements).
* `array_literal` — `[ expression { "," expression } ]`, including an empty
  `[]` which parses and is rejected by sema with `E0344` because an array type
  has length 1..65536 (§03.15, §04.17).

Other productions are extended in place:

* `struct_decl`, `enum_decl`, and `function_decl` accept an optional
  `generic_params` after the declared name.
* `type` accepts optional `type_args` after a named type and an optional
  `[ int_literal ]` array suffix after any base type, including named,
  builtin, and generic-instantiated types (`Inner[4]`, `Option[i32][2]`).
  An array suffix after a reference type (`&T[N]`/`&mut T[N]`) denotes a
  fixed array of `N` references (§03.15).
* `postfix_expr` accepts both `. identifier` and `[ expression ]` (array or
  `str` indexing; `str` indexing is read-only), in any left-to-right chain.
* `lvalue` accepts postfix field/index chains rooted at an identifier and
  recursive `*` dereferences of an lvalue (`*r = v`, `*s.r = v`, `**p = v`);
  string indexing is not assignable (`E0344`).
* `call_expr`, `variant_expr`, and `struct_lit` accept optional `type_args`
  after the identifier. A trailing `[` after an identifier is parsed as
  generic type arguments only when the matching `]` is followed by `(`, `{`,
  or `::` (two-token lookahead without ambiguity); otherwise it is indexing
  or an array type suffix.
* `pattern` is extended with wildcard `_`, bool literal, and integer literal
  (including negative) patterns alongside `Enum::Variant[(bindings)]`; type
  arguments on enum patterns are inferred from the scrutinee enum type
  (§03.16).
* `match_arm`/`match_expr_arm` accept an optional guard `if expression` before
  `=>`; `match_expr` is added to `primary_expr`.
* `primary_expr` includes `array_literal`; `statement` includes `for_stmt`.
* `buf` and `Thread` are predeclared type identifiers; `Option`/`Result` are
  defined by the prelude module, so no new builtin_type keywords are added
  beyond M2's ten.

Lookahead for `is_local_decl_start` skips balanced `[...]` type-argument and
array-suffix token groups (`IDENT IDENT`, `Option[i32] x = ...`,
`i32[4] a = ...`). `const` is a distinct keyword token handled before the
identifier/local-declaration shapes in block item position. `for` is recognized
wherever a statement may begin, and a local declaration in a `for` initializer
is allowed only in the initializer position (`const` is not accepted in a `for`
initializer; unbraced `for` body declarations are still `E0204`).

## §02.8 Production safety grammar additions (M6)

The authoritative `grammar/grammar.ebnf` is updated in lockstep with these
production additions:

```ebnf
top_decl       = function_decl | extern_decl | struct_decl | enum_decl
               | drop_decl ;
extern_decl    = "extern" , string_literal , type , identifier ,
                 "(" , [ param_list ] , ")" , ( ";" | block ) ;
attribute      = "@" , identifier , [ "(" , identifier , ")" ] ;
struct_decl    = [ attribute ] , "struct" , identifier ,
                 [ generic_params ] , "{" , field_decl ,
                 { field_decl } , "}" ;
drop_decl      = "drop" , [ generic_params ] , identifier , [ type_args ] , block ;
unchecked_stmt = "unchecked" , string_literal , block ;
postfix_expr   = primary_expr ,
                 { "." , identifier | "[" , expression , "]" | "?" } ;
```

* `extern_decl` with a trailing `;` remains an external declaration (§11.1);
  with a `block` body it is an exported C-ABI Aegir function (§11.4).
* `attribute` is syntactically generic (`@name` or `@name(arg)`) and semantically
  `@repr(c)` before `struct` (§11.4) and `@thread_local` before scalar module
  `global` declarations (§06.14) are accepted; invalid names, arguments,
  placement, or generic `@repr(c)` structs report `E0351`, and invalid
  `@thread_local` placement/type/initializer or alias use reports `E0441`.
* `drop_decl` declares at most one destructor per struct; a generic struct is
  named with its own type parameters in order, `drop[T] Box[T] { ... }`
  (§07.9); `drop` is reserved in all positions.
* `unchecked_stmt` requires a string literal annotation token immediately after
  `unchecked`; an empty or NUL-containing annotation is `E0350` (§05.14).
* `?` is a postfix operator binding at postfix precedence, after primary and
  interleaved with `.`/`[`; `x?` and `f()?` are valid, `?` alone is not an
  expression (§04.19).

## §02.11 Constants (module-scope and block-scope)

The constants feature uses one production, available both at top level and as
a `block_item`, without renaming or removing existing productions:

```ebnf
top_decl   = function_decl | extern_decl | struct_decl | enum_decl
           | drop_decl | const_decl | global_decl ;
block_item = statement | local_decl | const_decl ;
const_decl = "const" , identifier , ":" , type , "=" , expression , ";" ;
global_decl = [ attribute ] , "global" , identifier , ":" , type , "=" , expression , ";" ;
function_decl = type , identifier , [ generic_params ] , "(" ,
                [ param_list ] , ")" , { contract_clause } ,
                ( block | ";" ) ;
```

* `const` is a reserved keyword (§01.5). At top level it always starts a
  `const_decl`; in a block item position it starts a block-scope `const_decl`;
  in any other statement position (unbraced body, `for` initializer, or
  standalone statement) it is `E0204` at `const` (`const` is a declaration,
  not a statement). A missing `:`, `=`, or `;` is `E0202` at the offending
  token; a missing initializer expression is `E0203`.
* The constant type is required (no inference) and must name one of the
  built-in Copy scalar value types `bool`, `i32`, `i64`, `u32`, `u64`, or
  `str` (§06.13). `void` is `E0319`; a reference type `&T`/`&mut T` is
  `E0327`; any other type (array, struct, enum, handle) is `E0352` at the
  type's first token. Unknown type names are `E0303`.
* The initializer is a constant expression over literals, parentheses,
  unary `-`/`!`/`~`, binary arithmetic/bitwise/shift/comparison/equality/
  logical operators, `as` integer/bool casts, and references to visible
  constants: module constants (including imported constants, any order) and,
  inside a block, earlier block constants in the same or enclosing blocks
  (self-reference is a cycle; later block constants are not in scope). Calls,
  fields, indexing, arrays, structs/enums, constructors, borrows,
  dereferences, `?`, `spawn`, lambda expressions, and local/parameter references
  are rejected with `E0352` at the offending construct (§04.21, §06.13).
* The `const` section defines compile-time constants; mutable module globals
  use the separate `global NAME: Type = expr;` production (§06.14) and
  non-extern prototypes use `function_decl` with a trailing `;` (§06.15).
  Legacy `type name = expr;` globals remain `E0204`.

## §02.12 Floating-point grammar additions

The float feature extends existing productions without adding new lookahead or
precedence levels (total **73** productions):

```ebnf
builtin_type = "void" | "bool" | "i32" | "i64" | "u32" | "u64" | "f32"
             | "f64" | "str" | "chan" | "mutex" | "atomic" ;
primary_expr = int_literal | float_literal | bool_literal | string_literal
             | array_literal | call_expr | variant_expr | struct_lit
             | spawn_expr | identifier | "(" , expression , ")" ;
```

`float_literal` is the lexical production defined normatively in §01.11 and
reproduced in `grammar/grammar.ebnf`:

```ebnf
float_literal = digit , { [ "_" ] , digit } ,
                ( "." , digit , { [ "_" ] , digit }
                  , [ ( "e" | "E" ) , [ "+" | "-" ] , digit ,
                      { [ "_" ] , digit } ]
                | ( "e" | "E" ) , [ "+" | "-" ] , digit ,
                  { [ "_" ] , digit } ) ;
```

`f32` and `f64` are built-in type keywords like the integer keywords, so they
are recognized as `builtin_type` in every `type` position with no new
lookahead. A float literal token starts with a digit and contains either a
fraction followed by a digit or an exponent, so `.` field access (`p.x`), `.5`
(`.` then integer), and `1.x` (`1`, `.`, `x`) remain unambiguous. Float
literals are primary expressions; operators, casts, compound assignment, and
declarations use the existing productions unchanged.

## §02.13 Loop forms, labels, and `goto` grammar additions

The loop-forms slice appends three productions (`loop_label`, `loop_stmt`,
`do_stmt`), and the `goto`/general-label slice appends two more
(`goto_stmt`, `labeled_stmt`), without renaming or removing existing
productions (total **84** productions; budget 84):

```ebnf
loop_label = identifier , ":" ;
loop_stmt  = [ loop_label ] , "loop" , statement ;
do_stmt    = [ loop_label ] , "do" , block , "while" , "(" , expression ,
             ")" , ";" ;
goto_stmt  = "goto" , identifier , ";" ;
labeled_stmt = identifier , ":" , statement ;
```

Other productions are extended in place:

* `while_stmt` and `for_stmt` accept an optional leading `loop_label`;
  `loop` and `do` are new reserved keywords selecting `loop_stmt` and
  `do_stmt` (§01.5). `loop` and `do` are reserved in all positions, so
  identifiers named `loop`/`do` in earlier source report `E0347` at the
  identifier position (rename manually; see `docs/guide/migration/0.6.0-m6.md`).
* `loop` accepts any `statement` as its body (like `while`/`for`), so a
  declaration directly as the unbraced body is `E0204`. `do` requires a
  `block` body followed by `while ( expression ) ;`; a missing block is
  `E0202` (expected `{`) and a missing `while`, `(`, `)`, or `;` is `E0202`
  at the offending token.
* `break_stmt` and `continue_stmt` accept an optional label identifier between
  the keyword and `;`; the label must name an enclosing labeled loop (`E0354`
  at the label identifier otherwise), while an unlabeled jump outside all
  loops remains `E0309` at the keyword (§05.8).
* `IDENT ":"` followed by `while`, `for`, `loop`, or `do` attaches a
  `loop_label` to that loop (usable by `break`/`continue`, and also a `goto`
  target); followed by any other statement it forms a general statement label
  `labeled_stmt` (usable by `goto` only). A label directly before a
  declaration is `E0204` at the declaration, and a dangling label before `}`
  or EOF is `E0201`/`E0202`. The two-token `IDENT ":"` lookahead is
  unambiguous because no statement begins with an identifier followed by `:`
  otherwise. `goto` is a reserved keyword selecting `goto_stmt`; nested
  labels (`a: b: loop ...`) parse as a labeled statement whose body is another
  labeled statement/loop.
* Loop contract clauses (`loop_clause`) are syntactically valid on `while` and
  `for` (after the header `)`). `invariant`/`decreases` after `loop` or
  `do`/`while (cond)` (or directly after `do`) is rejected with `E0355` at the
  clause keyword.

## §02.14 Interpolated string grammar additions

An interpolated string literal is a primary expression. The authoritative
grammar adds two productions (`interpolated_string`, `interpolation`; 80
total at that slice, extended by `format_spec` in §02.16 to 83 total):

```ebnf
string_literal      = '"' , { string_char | escape } , '"'
                    | interpolated_string ;
interpolated_string = '$' , '"' ,
                      { ? interp_char: any Unicode scalar except '"', '\',
                          '{', '}', LF, CR, and C0 controls 0x00..0x1F, 0x7F ?
                      | escape | "{{" | "}}" | interpolation } , '"' ;
interpolation       = "{" , expression , [ ":" , format_spec ] , "}" ;
```

* `primary_expr` includes `string_literal`, so `$"..."` is accepted in every
  expression position, including inside another placeholder expression and
  as a call argument, condition, initializer, return value, or match arm.
* The literal chunks and placeholder braces are lexed into a literal-chunk
  stream plus ordinary expression tokens; parsing `interpolation` recursively
  parses one `expression` between `{` and its matching `}`. The placeholder
  expression is full Aegir expression syntax (no statement, declaration, or
  assignment form); an optional `:format_spec` follows the expression (§02.16).
* Syntax errors in a placeholder use the ordinary `E02xx` codes: empty `{}`
  is `E0203` at `}`; an extra token before `}` (such as a trailing comma) or
  malformed token sequence is `E0202` at that token; malformed format
  specifiers are `E0360` (§02.16); exceeding expression nesting depth
  256 (including nested interpolated literals) is `E0205`.
* Lexical malformations (stray `}`, bad escape, raw control character, raw
  LF/CR in literal text, unclosed literal/placeholder, or decoded literal
  chunks over 65,535 bytes) are `E0101`/`E0102`/`E0104`/`E0107` per §01.12.
* Loop contract clauses (`loop_clause`) are syntactically valid on `while` and
  `for` (after the header `)`). `invariant`/`decreases` after `loop` or
  `do`/`while (cond)` (or directly after `do`) is rejected with `E0355` at the
  clause keyword.

## §02.15 `defer` statement grammar addition

The defer slice appends one production without renaming or removing existing
productions (81 total at the defer slice; 85 total with `global_decl`, `format_spec`, and `goto_stmt`/`labeled_stmt`):

```ebnf
defer_stmt = "defer" , statement ;
```

* `defer` is a new reserved keyword (§01.5); identifiers named `defer` in
  earlier source report `E0347` at the identifier position (rename manually;
  see `docs/guide/migration/0.6.0-m6.md`).
* A `defer_stmt` is accepted syntactically in statement grammar but the parser
  accepts it only directly as a block item (function body block, nested block,
  loop/do/if/else/match-arm/unchecked block item); a `defer` in any unbraced
  control-body or match-arm statement position, or as the body of another
  `defer` (without a block), is `E0357` at the `defer` keyword.
* Its body is a `statement`; `defer { ... }` uses a block for declarations or
  multiple statements, while `defer expr;` / `defer return;` etc. parse and are
  then validated by sema (§05.17; `E0357` for control transfer out of the
  deferred body). A local declaration directly as the defer body is `E0204`.
* `for_stmt` accepts zero or more `loop_clause` entries after its `)` and
  before its body statement; `while_stmt` already did. Contracts remain
  rejected on `loop`/`do` with `E0355`.

## §02.16 Interpolation format specifier grammar addition

The format-specifier slice appends one grammar production without keywords or
backtracking (total **83** productions; budget 83); it extends `interpolation`
in place:

```ebnf
interpolation = "{" , expression , [ ":" , format_spec ] , "}" ;
format_spec   = [ "<" | ">" | "^" ] , [ "+" | "-" ] , [ "0" ] ,
                [ digit , { digit } ] ,
                [ "." , digit , { digit } ] ,
                [ "s" | "d" | "x" | "X" | "o" | "b"
                | "f" | "e" | "E" | "g" | "G" ] ;
```

* A single top-level `:` at placeholder brace depth 0 starts the specifier;
  `::` is an ordinary expression token and a colon inside nested `{ ... }`
  (struct-literal fields) belongs to the expression. The lexer emits one raw
  format-specifier token (bytes `0x21`–`0x7E` excluding `"`, `\`, `{`, `}`)
  followed by the placeholder `}`; any other byte in the specifier is `E0101`
  at that byte and EOF before `}` is `E0102` at the opening `"` (§01.12).
* The syntax components are ordered exactly as shown and may be omitted:
  alignment (`<` left, `>` right, `^` center), sign (`+` explicit positive,
  `-` default), zero-padding flag `0`, decimal width `1..65535`, precision
  `.digits` `0..64`, and type letter. `0` requires a width and cannot combine
  with an alignment letter. An empty specifier, an out-of-range width or
  precision, a missing precision digit, a repeated/out-of-order component, or
  an unknown type letter is `E0360` at the first offending byte (for an empty
  specifier, the closing `}` byte).
* Type compatibility is checked by sema after placeholder typing (§03.21):
  `str`/`bool` accept no type or `s` and reject sign/zero/precision; integer
  types accept no type or `d x X o b` and reject precision; float types accept
  no type or `f e E g G`. An incompatible component reports `E0360` at that
  component's byte (sign, zero flag, `.`, or type letter). Unsupported value
  types still report `E0306` at the placeholder expression start before
  specifier type validation.
* Evaluation, padding, radix, sign, precision/notation, special values, and
  bounds are specified in §04.22.

## §02.17 Trait, implementation, and bound grammar additions

The trait/constraint slices append ten productions without renaming or
removing existing productions (`trait_decl`, `impl_decl`, `bound_list`,
`method_call`, `bound`, `generic_param`, `trait_item`, `impl_item`,
`assoc_type_decl`, `assoc_type_binding`; total **102** productions after the §02.18–§02.19 additions) and extend
`generic_params`/`type`/`postfix_expr` in place:

```ebnf
trait_decl         = "trait" , identifier , [ generic_params ] ,
                     [ ":" , bound_list ] , "{" , { trait_item } , "}" ;
impl_decl          = "impl" , [ generic_params ] ,
                     [ [ "!" ] , identifier , [ type_args ] , "for" ] , type ,
                     "{" , { impl_item } , "}" ;
trait_item         = assoc_type_decl | function_decl ;
impl_item          = assoc_type_binding | function_decl ;
assoc_type_decl    = "type" , identifier , ";" ;
assoc_type_binding = "type" , identifier , "=" , type , ";" ;
bound              = identifier , [ type_args ] ;
bound_list         = bound , { "+" , bound } ;
generic_param      = identifier , [ "[" , "_" , { "," , "_" } , "]" ] ,
                     [ ":" , bound_list ] ;
generic_params     = "[" , generic_param , { "," , generic_param } , "]" ;
type               = [ "&" , [ "mut" ] ] ,
                     ( ( builtin_type | identifier ) , [ type_args ] ,
                       [ "::" , identifier ]
                       | function_type ) ,
                     [ "[" , int_literal , "]" ] ;
postfix_expr       = primary_expr , { method_call | "." , identifier
                       | "[" , expression , "]" | "?" } ;
method_call        = "." , identifier , [ type_args ] ,
                     "(" , [ argument_list ] , ")" ;
```

* `trait` and `impl` are reserved keywords (`E0347` when used as identifiers;
  see `docs/guide/migration/0.6.0-m6.md`) and are top-level only (`E0204` in a
  block/statement position). `trait_decl` accepts optional `generic_params`
  (generic traits), optional supertrait `bound_list`, associated type
  declarations (`type Item;`), and signature-only method declarations.
  `impl_decl` has an optional trait header `[GenericParams] Trait[Args] for
  Type`, optionally prefixed by `!` for a negative marker implementation
  (`impl !Send for Type {}` / `impl !Share for Type {}`; negative impls for
  any other trait are `E0366`); when the token after an identifier (and
  optional `type_args` bracket) is not `for`, the declaration is an inherent
  implementation `impl [GenericParams] Type { ... }`. A method in `trait_decl` MUST end `;` and
  carry no body/contracts (`E0362`); a trait method in an `impl` MUST have a
  body (prototype in trait impl is `E0365`, in inherent impl `E0424`).
* `bound` is a trait identifier with optional `type_args`; `bound_list` and
  supertraits use it. Generic trait argument-count mismatches are `E0421` at
  the bound/trait token. `generic_param` may declare a higher-kinded type
  constructor parameter with one or more `_` holes (`F[_]`, `F[_, _]`); the
  hole count is its arity. Malformed holes are `E0422`, bounds on a
  constructor parameter are `E0422`, and generic parameter lists may refer to
  parameters of the same declaration in bound arguments.
* `type` accepts an optional `"::" identifier` associated type projection
  after the base builtin/identifier and optional `type_args` (for example
  `Self::Item`, `T::Item`, `Option[i32]::Item`, `i32::Item`); a chained
  projection (`A::B::C`) is `E0420` at the second `::`. A second non-array
  type-argument bracket (`Box[T][U]`) is `E0422` at the second `[`.
  Type-argument positions accept bare type-constructor identifiers
  (`Wrap[Option, i32]`, `Wrap[Box, i32]`) when the corresponding parameter has
  constructor kind; bare constructors are rejected as value types with
  `E0422` when applied as ordinary types.
* Associated type declarations in traits and bindings in trait impls are
  `type IDENT;` / `type IDENT = TYPE;`. Malformed forms, generic associated
  types (`type Item[U];`), bindings in trait declarations (`type Item = ...;`),
  inherent associated types, missing bindings, and extra bindings are `E0419`
  at the offending token; duplicate names remain `E0302`.
* `method_call` is selected in a postfix `.` chain when the identifier is
  followed by `(` or by explicit `type_args` whose closing `]` is followed by
  `(` (bounded lookahead scan). Otherwise `.` is field access; `[` remains
  indexing, so `x.f[i]` is field-then-index while `x.f[i](...)` is a method
  call with type argument `i`. A missing `(` after method type arguments is
  `E0202`.
* Semantic trait/impl checks remain `E0362`/`E0365`/`E0313`/`E0302`; generic
  trait/argument diagnostics are `E0421`, associated type/projection errors
  `E0419`/`E0420`, higher-kinded kind/application errors `E0422`, inherent
  method conflicts `E0423`, and invalid inherent declarations/methods `E0424`
  with the spans in §03.22/§06.16.

## §02.18 Error values grammar additions (function types, lambdas, and typed exceptions)

The error-values slice appends three productions (`function_type`,
`throw_stmt`, `try_stmt`) and the error-values completion slice appends one
more (`lambda_expr`), without renaming or removing existing productions
(current total **102** productions):

```ebnf
function_type = "fn" , "(" , [ type , { "," , type } ] , ")" , "->" , type ;
lambda_expr   = "fn" , "(" , [ param_list ] , ")" , "->" , type , block ;
throw_stmt    = "throw" , expression , ";" ;
try_stmt      = "try" , block , "catch" , "(" , identifier , ")" , block ;
```

* `fn` is a generalized type keyword token (not a `builtin_type`): a
  `function_type` begins with `fn`, so `fn(T1, ..., Tn) -> R` is accepted
  wherever a `type` is parsed (parameters, returns, locals, globals, struct
  fields, enum payloads, generic arguments, and nested function types).
  Function-type parameters/returns must be valid value types (parameters may
  not be `void`, references, slices, raw pointers, or `Thread`; a non-`void`
  return follows the same rule; invalid types report `E0370`). Fixed arrays of
  function values are rejected by the array element rule (`E0343`). As a raw C
  callback type in `extern "C"`/export signatures, `@repr(c)` fields, and local
  declarations, an unwrapped `fn(...)` maps to a C function pointer and
  callback invocation/references require `unchecked` (`E0368`); `&fn(...)` or
  other wrapped callback uses are `E0370`. `->` is a single maximal-munch token
  (§01.8). A function type does not consume a `[N]` array suffix or generic
  `[...]` arguments.
* `lambda_expr` is a primary expression `fn(type name, ...) -> type block`:
  parameters use the ordinary `param_list` (`type identifier`), the return
  type is required, and the body is an ordinary `block`. The lambda's type is
  `fn(param_types...) -> return_type`. A lambda body is typechecked as a
  separate function scope: `return` returns from the lambda, captures are
  lexically resolved outer locals copied by value, and outer loop labels,
  `break`/`continue` targets, and `goto` labels are not in scope. In block
  item position a leading `fn` that forms a valid `local_decl` type shape
  (`fn(...) -> T NAME = ...`) starts `local_decl`; otherwise `fn(` in
  expression position starts `lambda_expr`. A lambda expression in a constant
  initializer is rejected with the constant diagnostic (`E0352`, or
  `E0358` for globals).
* `throw_stmt` and `try_stmt` are ordinary `statement` forms selectable in
  every statement position (`if`/loop/match bodies, blocks, etc.) and are
  listed in `statement`. `throw` requires a following `expression` and `;`
  (`E0202`/`E0203` otherwise). `try` requires a `block`, then the literal
  keyword `catch`, `(`, an identifier, `)`, and a `block` (`E0202` at the
  offending token otherwise); `catch` binds a fresh local of the prelude
  `Error` type in the catch block (§03.22, §05.18).
* In block-item/statement lookahead, `fn` at block-item start is parsed as a
  local declaration when followed by a valid type shape and identifier
  (`fn(...) -> T name = init;`); a lambda expression as a statement is an
  `expr_stmt`; in an unbraced control body a `local_decl` is a
  declaration-not-allowed `E0204`. `throw` and `try` are statements in all
  positions (they are not declarations and add no new lookahead beyond their
  first keyword). Calls to function values use the existing `call_expr`
  production `name(args...)`; sema resolves the callee and performs
  indirect-call checking (§03.22, §04.3).
* Reserved keywords `fn`, `throw`, `try`, and `catch` join §01.5 (51 total
  with later slices); identifiers using them report `E0347` at the identifier
  position.
## §02.19 Concurrency extension grammar additions

`grammar/grammar.ebnf` adds three productions for the M6 concurrency
extension (final total **102** productions, budget 102): `scope_stmt = "scope"
block`, `select_stmt = "select" "{" { select_arm [ "," ] } "}"` with
`select_arm = expression "=>" statement`, and `spawn_expr = ("spawn" |
"async") identifier "(" [ argument_list ] ")"`.
Select arm actions are ordinary expressions validated by sema: the call forms
`chan_recv(c, &mut v)`, `chan_send(c, value)`, `chan_closed(c)`, and a bare
`default` identifier. `type` permits an optional `type_args` list after any
built-in or user type name; sema accepts exactly one type argument for
`chan[T]`, `mutex[T]`, and `atomic[T]`, and rejects type arguments on other
built-in types with `E0342`. A trailing array suffix remains syntactically
available but arrays of handles/aggregates are rejected as before (`E0343`).
Formally, every other production is unchanged; `select`, `scope`, and `async`
are reserved keywords (§01.5).
