---
name: lexer-and-parser
description: Implement and test the lexer and parser of a new language in C — spans and diagnostics, token streams, literals/escapes, Pratt expression parsing, error recovery, parser limits, and AST/golden testing. Use when writing or changing tokenization, grammar productions, AST construction, parse errors, or syntax highlighting grammar tests.
license: MIT
---

# Lexer and Parser

The front end must be fast, total (never crashes or loops on any input), and helpful on bad input. It follows `spec-and-grammar` and `c-best-practices` strictly: hostile input is the default assumption.

## Lexer

- **Inputs are `(const uint8_t *src, size_t len)` + a source-manager for filenames.** Never use NUL-terminated APIs on untrusted input; support embedded NUL, CRLF, BOM, invalid UTF-8 per `spec/01-lexical.md`.
- **Spans everywhere.** Every token and AST node carries `Span { file_id, start, len }` in byte offsets; convert to line/column only when printing diagnostics (keep a line-offset table from the source manager). 1-based lines, 0- or 1-based columns — pick one, document it, test it.
- **Token structs are plain values.** `Token { kind, span, number/string payload }`; string/int literal payloads point into the arena or source and are validated during lexing (invalid escapes, overflow, unterminated literals produce diagnostics with spans, not crashes). Check `strtoull` range manually or write a checked parser.
- **Return a token array from the arena**, not a linked list. Preallocate capacity from source length; check multiplication overflow (`len * sizeof(Token)`) and never `realloc` into your own pointer without the temp-variable pattern.
- **Lexing rules:** maximal munch, single-pass, no backtracking (except trivial peek). Newline handling follows the spec; keywords are a perfect-hash or sorted table lookup. Comments (including doc comments) are attached as trivia or tokens per the spec so the formatter can preserve them.
- **Limits:** cap identifier length, literal length, comment nesting depth (if nested), and token count with a registered diagnostic. A 10 GB file must fail cleanly, not OOM.

## Parser

- **Recursive descent for statements/declarations, Pratt/precedence climbing for expressions**, driven by the single precedence table shared with `spec/02-grammar.md`. No backtracking beyond bounded lookahead (1–2 tokens); if a construct needs unbounded lookahead, change the grammar (LL(1)-ish is a design rule).
- **Parser state is a struct by value/pointer**, no globals; the entry point is `parse(tokens, arena, diag, opts) -> Ast*` with a clear error convention and `MaxErrors` limit.
- **Every parse function either returns a node or an error sentinel + diagnostic.** Never return NULL without a diagnostic, never emit two diagnostics for one token unless the spec says so.
- **C-family syntax:** semicolon-terminated statements, braces for blocks, explicit C-like declarations; newlines are whitespace and carry no semantic meaning (no ASI). Keep declaration syntax and precedence table explicit in `spec/02-grammar.md`.
- **Error recovery:** synchronize on statement boundaries (`;`, closing brace, top-level keywords), skip to a known token, produce at most one error per line in a burst, and continue so multiple independent errors are reported. Record recovery tokens to advance guaranteed (no infinite loops). Test malformed inputs.
- **AST nodes are arena-allocated, tagged unions, never freed individually.** Every node has a span; constructors go through checked allocation helpers (`c-best-practices`). Validate recursion depth (nesting limit) before recursing to avoid stack overflow on `((((...))))`; return a diagnostic.
- **No semantic checks in the parser** beyond syntax/spec lexical rules. Name resolution, types, exhaustiveness live in `src/sema/` (`type-system`). Parser only records spans and trivia.
- **Deterministic output** regardless of errors: never emit tokens/AST dump with unstable ordering.

## Tests and goldens

- **AST golden dumps** (`src/ast/ast_print.c` → `tests/golden/ast/`): deterministic textual form `(Node span ... children)`; update via a reviewable script, never by hand.
- **Parser-vs-grammar suite:** `grammar/syntax/` inputs marked valid/invalid, run against both hand-written parser and tree-sitter; any disagreement is a bug in one of them.
- **Malformed corpus:** truncated files, unterminated strings/comments, random bytes, deeply nested brackets, huge identifiers/numbers, invalid UTF-8 — all must produce diagnostics and nonzero exit, zero crashes under ASan/UBSan. Fuzz targets live per `fuzzing-and-property-tests`.
- **Unit tests** in `tests/unit/test_lexer.c` / `test_parser.c` for token positions, precedence/associativity tables, recovery cases, and limits.
- **Loops must terminate:** every `while` in lexer/parser either advances the cursor or errors; add a debug invariant/counter test and fuzz with `-max_len`.

## Performance and shape

- Single pass, no regex/tables generated at runtime, inline hot token checks. Lexer/parser is O(n) in bytes; parser allocates only AST/arena and token array.
- `src/lexer/lexer.h` exposes tokens/lex entry; `src/parser/parser.h` exposes parse entry/options; internals `static` or in `src/parser/*.c`. Tools (fmt/lsp) reuse these headers, never private internals.
- CLI-level syntax errors print `file:line:col: error[E####]: message`, optional source line + caret, doc link (see `diagnostics-and-errors`).

## Checklist

- [ ] Function signatures take `(buf, len)` and return explicit errors; allocation sizes overflow-checked.
- [ ] Every token/node has a span; diagnostic positions match `spec/01-lexical.md`.
- [ ] Precedence table matches spec and is table-driven.
- [ ] Recursion/nesting limits and MaxErrors enforced and tested.
- [ ] Recovery never infinite-loops; malformed corpus + fuzz clean under ASan/UBSan.
- [ ] AST golden snapshots updated and reviewed; `grammar/syntax/` agrees with tree-sitter.
- [ ] No semantic logic in parser; new syntax has spec + tests + diagnostics registry entries.
