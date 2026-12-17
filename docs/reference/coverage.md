# Documentation coverage map (M0)

This page maps every documentation-relevant M0 construct to its documentation
home so that a missing entry is visible. The normative sources are
[`spec/`](../../spec/00-overview.md) and
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); the user-facing
reference is [language.md](language.md), [cli.md](cli.md), and
[errors.md](errors.md).

## Grammar productions

Every production in `grammar/grammar.ebnf` is documented in
[language.md](language.md) (lexical rules in
[Lexical structure](language.md#lexical-structure), syntax in
[Grammar summary](language.md#grammar-summary), semantics in
[Types and typing](language.md#types-and-typing),
[Declarations and functions](language.md#declarations-and-functions),
[Statements](language.md#statements), and
[Expressions and evaluation](language.md#expressions-and-evaluation)).

| Production | Documentation |
|---|---|
| `program` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| `function_decl` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| `param_list` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| `param` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| `type` | [Grammar summary](language.md#grammar-summary), [Types and typing](language.md#types-and-typing) |
| `builtin_type` | [Lexical structure](language.md#lexical-structure), [Types and typing](language.md#types-and-typing) |
| `block` | [Grammar summary](language.md#grammar-summary), [Statements](language.md#statements) |
| `block_item` | [Grammar summary](language.md#grammar-summary), [Statements](language.md#statements) |
| `statement` | [Grammar summary](language.md#grammar-summary), [Statements](language.md#statements) |
| `local_decl` | [Statements](language.md#statements) |
| `if_stmt` | [Statements](language.md#statements) |
| `while_stmt` | [Statements](language.md#statements) |
| `return_stmt` | [Statements](language.md#statements), [Guaranteed return](language.md#guaranteed-return) |
| `break_stmt` | [Statements](language.md#statements) |
| `continue_stmt` | [Statements](language.md#statements) |
| `assign_stmt` | [Statements](language.md#statements) |
| `expr_stmt` | [Statements](language.md#statements) |
| `empty_stmt` | [Statements](language.md#statements) |
| `expression` | [Expressions and evaluation](language.md#expressions-and-evaluation) |
| `or_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Short-circuiting](language.md#short-circuiting) |
| `and_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Short-circuiting](language.md#short-circuiting) |
| `equality_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Operand typing](language.md#operand-typing) |
| `relational_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Operand typing](language.md#operand-typing) |
| `additive_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Arithmetic and traps](language.md#arithmetic-and-traps) |
| `multiplicative_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Arithmetic and traps](language.md#arithmetic-and-traps) |
| `unary_expr` | [Precedence and associativity](language.md#precedence-and-associativity), [Operand typing](language.md#operand-typing) |
| `primary_expr` | [Grammar summary](language.md#grammar-summary), [Expressions and evaluation](language.md#expressions-and-evaluation) |
| `call_expr` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| `argument_list` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| `identifier` | [Lexical structure](language.md#lexical-structure) |
| `letter` | [Lexical structure](language.md#lexical-structure) |
| `digit` | [Lexical structure](language.md#lexical-structure) |
| `int_literal` | [Lexical structure](language.md#lexical-structure) |
| `bool_literal` | [Lexical structure](language.md#lexical-structure), [Types and typing](language.md#types-and-typing) |
| `string_literal` | [Lexical structure](language.md#lexical-structure) |
| `string_char` | [Lexical structure](language.md#lexical-structure) |
| `escape` | [Lexical structure](language.md#lexical-structure) |
| `whitespace` | [Lexical structure](language.md#lexical-structure) |
| `line_comment` | [Lexical structure](language.md#lexical-structure) |
| `block_comment` | [Lexical structure](language.md#lexical-structure) |

## Keywords, literals, and operators

| Item | Documentation |
|---|---|
| 15 keywords (`void` `bool` `i32` `i64` `u32` `u64` `str` `true` `false` `if` `else` `while` `return` `break` `continue`) | [Lexical structure](language.md#lexical-structure) |
| Integer literals (`[0-9](_?[0-9])*`, range, contextual typing) | [Lexical structure](language.md#lexical-structure), [Types and typing](language.md#types-and-typing) |
| String literals and escapes (`\n` `\t` `\\` `\"` `\0`) | [Lexical structure](language.md#lexical-structure) |
| Boolean literals (`true`, `false`) | [Lexical structure](language.md#lexical-structure) |
| Operators `( ) { } ; , = + - * / % ! == != < <= > >= && \|\|` | [Lexical structure](language.md#lexical-structure), [Precedence and associativity](language.md#precedence-and-associativity) |

## Builtin functions

| Builtin | Signature | Documentation |
|---|---|---|
| `print_i32` | `(i32) -> void` | [Builtin functions](language.md#builtin-functions) |
| `print_i64` | `(i64) -> void` | [Builtin functions](language.md#builtin-functions) |
| `print_u32` | `(u32) -> void` | [Builtin functions](language.md#builtin-functions) |
| `print_u64` | `(u64) -> void` | [Builtin functions](language.md#builtin-functions) |
| `print_str` | `(str) -> void` | [Builtin functions](language.md#builtin-functions) |
| `print_bool` | `(bool) -> void` | [Builtin functions](language.md#builtin-functions) |
| `print_nl` | `() -> void` | [Builtin functions](language.md#builtin-functions) |

## CLI commands and flags

| CLI surface | Documentation |
|---|---|
| `lang run <file.agr> [-- args...]` | [CLI reference](cli.md#commands) |
| `lang check <file.agr>` | [CLI reference](cli.md#commands) |
| `lang version` | [CLI reference](cli.md#commands), [Version](../../spec/version.md) |
| `lang --help` | [CLI reference](cli.md#commands) |
| Exit codes `0` / `1` / `2` / `101` / `main & 0xFF` | [CLI reference](cli.md#exit-codes), [Language reference](language.md#diagnostics-and-traps) |
| Diagnostic and trap formats | [CLI reference](cli.md#source-diagnostic-format), [Error reference](errors.md) |
| Deferred flags/commands | [CLI reference](cli.md#deferred-cli-features) |

## Diagnostic and trap codes

Every code from `spec/diagnostics.md` has an explicit anchor and a fix
example in [errors.md](errors.md). The registry contains 32 compile-time codes
(`E0000` plus `E0101`–`E0107`, `E0201`–`E0205`, `E0301`–`E0319`) and 4 runtime
trap codes (`R0000`–`R0003`), for 36 documented codes total.

| Group | Anchors |
|---|---|
| Internal | [`E0000`](errors.md#E0000) |
| Lexical | [`E0101`](errors.md#E0101) [`E0102`](errors.md#E0102) [`E0103`](errors.md#E0103) [`E0104`](errors.md#E0104) [`E0105`](errors.md#E0105) [`E0106`](errors.md#E0106) [`E0107`](errors.md#E0107) |
| Syntax/limits | [`E0201`](errors.md#E0201) [`E0202`](errors.md#E0202) [`E0203`](errors.md#E0203) [`E0204`](errors.md#E0204) [`E0205`](errors.md#E0205) |
| Semantic | [`E0301`](errors.md#E0301) [`E0302`](errors.md#E0302) [`E0303`](errors.md#E0303) [`E0304`](errors.md#E0304) [`E0305`](errors.md#E0305) [`E0306`](errors.md#E0306) [`E0307`](errors.md#E0307) [`E0308`](errors.md#E0308) [`E0309`](errors.md#E0309) [`E0310`](errors.md#E0310) [`E0311`](errors.md#E0311) [`E0312`](errors.md#E0312) [`E0313`](errors.md#E0313) [`E0314`](errors.md#E0314) [`E0315`](errors.md#E0315) [`E0316`](errors.md#E0316) [`E0317`](errors.md#E0317) [`E0318`](errors.md#E0318) [`E0319`](errors.md#E0319) |
| Runtime traps | [`R0000`](errors.md#R0000) [`R0001`](errors.md#R0001) [`R0002`](errors.md#R0002) [`R0003`](errors.md#R0003) |

## Feature matrix rows

| Feature area | Documentation |
|---|---|
| Lexical features (`lex.*`) | [Lexical structure](language.md#lexical-structure) |
| Syntax/grammar features (`syntax.*`) | [Grammar summary](language.md#grammar-summary) |
| Types (`types.*`) | [Types and typing](language.md#types-and-typing) |
| Semantics (`semantics.*`, `runtime.*`) | [Statements](language.md#statements), [Expressions and evaluation](language.md#expressions-and-evaluation), [Diagnostics and traps](language.md#diagnostics-and-traps) |
| Diagnostics (`diag.E*`, `diag.R*`) | [Error reference](errors.md) |
| Deferred features (`deferred.*`) | [Deferred beyond M0](../internals/pipeline.md#deferred-beyond-m0) |

## See also

- [Normative feature matrix](../../spec/features.toml)
- [Normative diagnostic registry](../../spec/diagnostics.md)
- [Language reference](language.md)
- [CLI reference](cli.md)
- [Error reference](errors.md)
