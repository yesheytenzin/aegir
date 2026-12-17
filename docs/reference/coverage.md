# Documentation coverage map (M1)

This page maps every documentation-relevant M1 construct to its documentation
home so a missing entry is visible. The normative sources are
[`spec/`](../../spec/00-overview.md) and
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); the user-facing
reference is [language.md](language.md), [cli.md](cli.md), and
[errors.md](errors.md). `make spec-check` enforces the machine-checkable parts
(feature rows, grammar productions, diagnostics, anchors, simplicity budgets).

## Grammar productions

Every production in `grammar/grammar.ebnf` is documented in
[language.md](language.md) (lexical rules in
[Lexical structure](language.md#lexical-structure), syntax in
[Grammar summary](language.md#grammar-summary), semantics in
[Types and typing](language.md#types-and-typing),
[Declarations and functions](language.md#declarations-and-functions),
[Statements](language.md#statements), and
[Expressions and evaluation](language.md#expressions-and-evaluation)) and
specified in `spec/01`–`spec/08` with tests named in `spec/features.toml`.

| Production group | Productions | Documentation |
|---|---|---|
| Program/declarations | `program`, `top_decl`, `struct_decl`, `field_decl`, `enum_decl`, `variant_decl`, `function_decl`, `param_list`, `param`, `type`, `builtin_type` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions) |
| Statements/blocks | `block`, `block_item`, `statement`, `local_decl`, `if_stmt`, `while_stmt`, `match_stmt`, `match_arm`, `pattern`, `return_stmt`, `break_stmt`, `continue_stmt`, `assign_stmt`, `lvalue`, `expr_stmt`, `empty_stmt` | [Grammar summary](language.md#grammar-summary), [Statements](language.md#statements) |
| Expressions | `expression`, `or_expr`, `and_expr`, `equality_expr`, `relational_expr`, `additive_expr`, `multiplicative_expr`, `cast_expr`, `unary_expr`, `postfix_expr`, `primary_expr`, `call_expr`, `variant_expr`, `struct_lit`, `field_init`, `argument_list` | [Grammar summary](language.md#grammar-summary), [Expressions and evaluation](language.md#expressions-and-evaluation) |
| Lexical | `identifier`, `letter`, `digit`, `int_literal`, `bool_literal`, `string_literal`, `string_char`, `escape`, `whitespace`, `line_comment`, `block_comment` | [Lexical structure](language.md#lexical-structure), `spec/01-lexical.md` |

Production names are stable and are checked against `spec/features.toml`
`grammar_rules` by `spec-check`.

## Keywords, literals, and operators

| Item | Documentation |
|---|---|
| 20 keywords (`void` `bool` `i32` `i64` `u32` `u64` `str` `true` `false` `if` `else` `while` `return` `break` `continue` `struct` `enum` `match` `mut` `as`) | [Lexical structure](language.md#lexical-structure), `spec/01-lexical.md` §01.5 |
| Integer literals (`[0-9](_?[0-9])*`, range, contextual typing) | [Lexical structure](language.md#lexical-structure), [Types and typing](language.md#types-and-typing) |
| String literals and escapes (`\n` `\t` `\\` `\"` `\0`) | [Lexical structure](language.md#lexical-structure) |
| Boolean literals (`true`, `false`) | [Lexical structure](language.md#lexical-structure) |
| Operators/punctuation `( ) { } ; , . : :: = => + - * / % ! == != < <= > >= && \|\| &` | [Lexical structure](language.md#lexical-structure), [Precedence and associativity](language.md#precedence-and-associativity) |
| Struct/enum/match/cast/reference constructs | [Structs and enums](language.md#structs-and-enums), [Casts](language.md#casts), [Ownership, moves, and references](language.md#ownership-moves-and-references) |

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
| `lang check <file.agr>` | [CLI reference](cli.md) |
| `lang version` | [CLI reference](cli.md), [Version](../../spec/version.md) |
| `lang --help` | [CLI reference](cli.md) |
| Exit codes `0` / `1` / `2` / `101` / `main & 0xFF` | [CLI reference](cli.md), [Language reference](language.md) |
| Diagnostic and trap formats | [CLI reference](cli.md), [Error reference](errors.md) |
| Deferred flags/commands | [CLI reference](cli.md), [Migration notes](../guide/migration/0.2.0-m1.md) |

## Diagnostic and trap codes

Every code from `spec/diagnostics.md` has an explicit anchor and a tested fix
example in [errors.md](errors.md). The registry contains 49 compile-time codes
(`E0000`, `E0101`–`E0107`, `E0201`–`E0205`, `E0301`–`E0319`,
`E0320`–`E0329`, `E0401`–`E0407`) and 4 runtime trap codes (`R0000`–`R0003`),
for 53 documented codes total.

| Group | Anchors |
|---|---|
| Internal | [`E0000`](errors.md#E0000) |
| Lexical | [`E0101`](errors.md#E0101) [`E0102`](errors.md#E0102) [`E0103`](errors.md#E0103) [`E0104`](errors.md#E0104) [`E0105`](errors.md#E0105) [`E0106`](errors.md#E0106) [`E0107`](errors.md#E0107) |
| Syntax/limits | [`E0201`](errors.md#E0201) [`E0202`](errors.md#E0202) [`E0203`](errors.md#E0203) [`E0204`](errors.md#E0204) [`E0205`](errors.md#E0205) |
| Semantic (M0) | [`E0301`](errors.md#E0301) … [`E0319`](errors.md#E0319) |
| Types/match/casts (M1) | [`E0320`](errors.md#E0320) [`E0321`](errors.md#E0321) [`E0322`](errors.md#E0322) [`E0323`](errors.md#E0323) [`E0324`](errors.md#E0324) [`E0325`](errors.md#E0325) [`E0326`](errors.md#E0326) [`E0327`](errors.md#E0327) [`E0328`](errors.md#E0328) [`E0329`](errors.md#E0329) |
| Ownership/borrows (M1) | [`E0401`](errors.md#E0401) [`E0402`](errors.md#E0402) [`E0403`](errors.md#E0403) [`E0404`](errors.md#E0404) [`E0405`](errors.md#E0405) [`E0406`](errors.md#E0406) [`E0407`](errors.md#E0407) |
| Runtime traps | [`R0000`](errors.md#R0000) [`R0001`](errors.md#R0001) [`R0002`](errors.md#R0002) [`R0003`](errors.md#R0003) |

## Feature matrix rows

| Feature area | Documentation |
|---|---|
| Lexical features (`lex.*`) | [Lexical structure](language.md#lexical-structure) |
| Syntax/grammar features (`syntax.*`) | [Grammar summary](language.md#grammar-summary), [Grammar productions](#grammar-productions) |
| Types (`types.*`) | [Types and typing](language.md#types-and-typing) |
| Memory/ownership (`memory.*`) | [Ownership, moves, and references](language.md#ownership-moves-and-references), `spec/07-memory.md` |
| Semantics (`semantics.*`, `runtime.*`) | [Statements](language.md#statements), [Expressions and evaluation](language.md#expressions-and-evaluation) |
| Diagnostics (`diag.E*`, `diag.R*`) | [Error reference](errors.md), [Diagnostic registry](../../spec/diagnostics.md) |
| Deferred features (`deferred.*`) | [Deferred beyond M1](../internals/pipeline.md#deferred-beyond-m1), `spec/00-overview.md` §00.6 |

## Simplicity and metrics

`make spec-check` prints budgets from [`spec/budgets.toml`](../../spec/budgets.toml):
keywords 20/25, grammar productions 54/80, builtins 7/7, compile-time
diagnostics 49/49, runtime traps 4/4. It fails on unknown/untested grammar
productions, missing feature tests, missing registry rows or docs anchors,
accepted/deferred violations, or a supplied compiler accepting deferred
probes.

## See also

- [Normative feature matrix](../../spec/features.toml)
- [Normative diagnostic registry](../../spec/diagnostics.md)
- [Normative budgets](../../spec/budgets.toml)
- [Language reference](language.md)
- [CLI reference](cli.md)
- [Error reference](errors.md)
