# Documentation coverage map (M3)

This page maps every documentation-relevant M3 construct to its documentation
home so a missing entry is visible. The normative sources are
[`spec/`](../../spec/00-overview.md) and
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf); the user-facing
reference is [language.md](language.md), [cli.md](cli.md), and
[errors.md](errors.md). `make spec-check` enforces the machine-checkable parts
(feature rows, grammar productions, diagnostics, anchors, simplicity and
compile budgets).

## Grammar productions

Every production in `grammar/grammar.ebnf` is documented in
[language.md](language.md) and specified in `spec/01`–`spec/08`,
`spec/concurrency.md`, `spec/ffi.md`, and `spec/runtime.md`, with tests named
in `spec/features.toml`.

| Production group | Productions | Documentation |
|---|---|---|
| Program/declarations | `program`, `top_decl`, `extern_decl`, `struct_decl`, `field_decl`, `enum_decl`, `variant_decl`, `function_decl`, `contract_clause`, `param_list`, `param`, `type`, `builtin_type` | [Grammar summary](language.md#grammar-summary), [Declarations and functions](language.md#declarations-and-functions), `spec/ffi.md`, `spec/contracts.md` |
| Statements/blocks | `block`, `block_item`, `statement`, `local_decl`, `if_stmt`, `while_stmt`, `loop_clause`, `match_stmt`, `match_arm`, `pattern`, `return_stmt`, `break_stmt`, `continue_stmt`, `assign_stmt`, `lvalue`, `expr_stmt`, `empty_stmt` | [Grammar summary](language.md#grammar-summary), [Statements](language.md#statements), `spec/contracts.md` |
| Expressions | `expression`, `or_expr`, `and_expr`, `equality_expr`, `relational_expr`, `additive_expr`, `multiplicative_expr`, `cast_expr`, `unary_expr`, `postfix_expr`, `primary_expr`, `call_expr`, `variant_expr`, `spawn_expr`, `struct_lit`, `field_init`, `argument_list` | [Grammar summary](language.md#grammar-summary), [Expressions and evaluation](language.md#expressions-and-evaluation), `spec/concurrency.md` |
| Lexical | `identifier`, `letter`, `digit`, `int_literal`, `bool_literal`, `string_literal`, `string_char`, `escape`, `whitespace`, `line_comment`, `block_comment` | [Lexical structure](language.md#lexical-structure), `spec/01-lexical.md` |

Production names are stable and checked against `spec/features.toml`
`grammar_rules` by `spec-check`.

## Keywords, literals, operators, and types

| Item | Documentation |
|---|---|
| 29 keywords (`void` `bool` `i32` `i64` `u32` `u64` `str` `chan` `mutex` `atomic` `true` `false` `if` `else` `while` `return` `break` `continue` `struct` `enum` `match` `mut` `as` `extern` `spawn` `requires` `ensures` `invariant` `decreases`) | [Lexical structure](language.md#lexical-structure), `spec/01-lexical.md` §01.5 |
| Predeclared `Thread` type name and handle types | [Types and typing](language.md#types-and-typing), `spec/03-types.md` §03.13, `spec/concurrency.md` §10.1 |
| Integer literals (`[0-9](_?[0-9])*`, range, contextual typing) | [Lexical structure](language.md#lexical-structure), [Types and typing](language.md#types-and-typing) |
| String literals and escapes (`\n` `\t` `\\` `\"` `\0`) | [Lexical structure](language.md#lexical-structure) |
| Boolean literals (`true`, `false`) | [Lexical structure](language.md#lexical-structure) |
| Operators/punctuation `( ) { } ; , . : :: = => + - * / % ! == != < <= > >= && \|\| &` | [Lexical structure](language.md#lexical-structure), [Precedence and associativity](language.md#precedence-and-associativity) |
| Struct/enum/match/cast/reference constructs | [Structs and enums](language.md#structs-and-enums), [Casts](language.md#casts), [Ownership, moves, and references](language.md#ownership-moves-and-references) |
| FFI `extern "C"` declarations and FFI-safe types | [M2 additions](language.md#m2-additions), `spec/ffi.md` |
| `spawn`, `Thread`, `chan`, `mutex`, `atomic`, Send/Share | [M2 additions](language.md#m2-additions), `spec/concurrency.md` |
| Contracts `requires`/`ensures`/`invariant`/`decreases`, `result`, `old` | [M3 additions](language.md#m3-additions), `spec/contracts.md` §13 |
| Debug frames, `#line`/DWARF, JSON diagnostics, `-v` timing | [M3 additions](language.md#m3-additions), [Debugging](../internals/debugging.md), `spec/runtime.md` §12.7–§12.8, `spec/08-errors.md` §08.9 |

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
| `chan_create` / `chan_send` / `chan_recv` / `chan_close` | channel primitives | [Builtin functions](language.md#builtin-functions), `spec/concurrency.md` §10.2 |
| `mutex_create` / `mutex_lock` / `mutex_unlock` | mutex primitives | [Builtin functions](language.md#builtin-functions), `spec/concurrency.md` §10.3 |
| `atomic_create` / `atomic_load` / `atomic_store` / `atomic_add` / `atomic_cas` | seq_cst atomic i64 primitives | [Builtin functions](language.md#builtin-functions), `spec/concurrency.md` §10.3 |
| `join` / `detach` | consume `Thread` handle | [Builtin functions](language.md#builtin-functions), `spec/concurrency.md` §10.1 |

## CLI commands, flags, and backends

| CLI/backend surface | Documentation |
|---|---|
| `lang run <file.agr> [--release] [-- args...]` | [CLI reference](cli.md), `spec/runtime.md` §12.1 |
| `lang build <file.agr> [-o] [--emit=c\|ir] [-O0..-O3] [--release] [--no-check-elision] [--backend=c] [--link <input>]` | [CLI reference](cli.md), `spec/runtime.md` §12.1 |
| `lang check <file.agr> [--json] [-v]` | [CLI reference](cli.md) |
| `lang verify <file.agr> [--list] [--json] [--no-cache] [--timeout <ms>] [--solver <path>] [--allow-runtime] [-v]` | [CLI reference](cli.md), `spec/contracts.md` §13.9 |
| `lang version` / `lang --help` | [CLI reference](cli.md), `spec/version.md` |
| Exit codes and diagnostic/trap formats | [CLI reference](cli.md), [Error reference](errors.md), `spec/08-errors.md` |
| Native C backend, bytecode v4, optimizer, librt ABI/layout | [Backend internals](../internals/pipeline.md), [ABI](../internals/abi.md), [Optimizer](../internals/optimizer.md), `spec/runtime.md` §12 |
| Test/verify/security/debug/fuzz/property/bench/gate targets | [Pipeline](../internals/pipeline.md), [Security](../internals/security.md), [Release process](../internals/release-process.md), [Benchmarks](../../benchmarks/README.md), `spec/runtime.md` §12.6 |

## Diagnostic and trap codes

Every code from `spec/diagnostics.md` has an explicit anchor and a tested fix
example in [errors.md](errors.md). The registry contains 53 compile-time codes
(`E0000`, `E0101`–`E0107`, `E0201`–`E0205`, `E0301`–`E0333`,
`E0401`–`E0407`) and 10 runtime trap codes (`R0000`–`R0009`), for 63
documented codes total.

| Group | Anchors |
|---|---|
| Internal | [`E0000`](errors.md#E0000) |
| Lexical | [`E0101`](errors.md#E0101) … [`E0107`](errors.md#E0107) |
| Syntax/limits | [`E0201`](errors.md#E0201) … [`E0205`](errors.md#E0205) |
| Semantic (M0/M1) | [`E0301`](errors.md#E0301) … [`E0329`](errors.md#E0329), [`E0401`](errors.md#E0401) … [`E0407`](errors.md#E0407) |
| FFI/spawn/Send (M2) | [`E0330`](errors.md#E0330) [`E0331`](errors.md#E0331) [`E0332`](errors.md#E0332) |
| Contracts (M3) | [`E0333`](errors.md#E0333) |
| Runtime traps | [`R0000`](errors.md#R0000) … [`R0009`](errors.md#R0009) |

## Simplicity and budgets

`make spec-check` prints budgets from [`spec/budgets.toml`](../../spec/budgets.toml):
keywords 29/29, grammar productions 58/80, builtins 21/21, compile-time
diagnostics 53/53, runtime traps 10/10. Compile-time budgets
`max_hello_build_ms` and `max_hello_check_ms` are enforced by `make bench`
(`tools/bench/run_bench.py --check --compile`).

## See also

- [Normative feature matrix](../../spec/features.toml)
- [Normative diagnostic registry](../../spec/diagnostics.md)
- [Normative budgets](../../spec/budgets.toml)
- [Language reference](language.md)
- [CLI reference](cli.md)
- [Error reference](errors.md)
