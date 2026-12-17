---
name: formatter-and-lint
description: Implement the canonical formatter and lint framework for a new language — comment-preserving CST/trivia AST, deterministic pretty-printing with idempotence tests, `lang fmt --check`, lint rules with codes and fix suggestions, suppression comments, and CI integration. Use when writing or changing formatting rules, `lang fmt`, lint passes, or style-related tooling.
license: MIT
---

# Formatter and Lint

A canonical formatter ends style debates, makes diffs minimal, and let agents edit code safely. It must preserve semantics and comments exactly, be idempotent, and be fast. Lints catch classes of mistakes the compiler won't reject; every lint has a registered code and doc entry.

## Formatter (`tools/fmt/`)

- **Separate from parser output when comments matter:** either the parser retains trivia (comments/blank lines) in a lossless CST, or the formatter reads the token stream + AST spans and re-attaches comments by position. Never drop comments, never reorder tokens with side effects, never change string literal contents/escapes or (only whitespace) line endings except normalizing to `\n` per config. Comments attached to leading/trailing/dangling positions are preserved.
- **Pretty-printer is width-aware and deterministic:** line width default 100 (config overridable), no trailing whitespace, final newline, indentation fixed per spec style (e.g. 4 spaces / tabs chosen once in `spec/style.md`), blank-line policy capped (collapse >1 to 1, keep intentional grouping rules defined), no tabs in output unless configured, stable across platforms (`\n`). Decisions never depend on hash iteration order/locale/time.
- **Rules documented** in `spec/style.md` or `tools/fmt/README.md` with examples per construct (blocks, chains, braces, match arms, params/args wrap, string concat, comments).
- **`lang fmt [files...]`** formats in place; `lang fmt --check` prints a diff for any file that would change and exits nonzero (used in the verification gate); `--stdin` for editors/LSP; range formatting optional later. Format on unparseable files: fail with the parse diagnostics, write nothing (or `--partial` only with explicit user flag, never in `--check`).
- **Idempotence and safety tests:** `fmt(fmt(x)) == fmt(x)` for the whole corpus (conformance + stdlib + examples + golden); formatting never changes AST/behavior — parse AST before/after and compare (ignoring spans) or run the differential suite on formatted corpus; comment preservation round-trip test; CRLF/unicode/emoji/long lines/trailing comment/dangling else tests. Formatter is idempotent on its own output and stable across runs.
- **Performance:** formatter is O(n), reuses lexer/parser, no quadratic string building; large file (stdlib) formats in well under the compile budget; `fmt --check` in CI fast.
- **Tool reuse:** LSP `textDocument/formatting` calls the same library (`lsp-and-editors`); editor configs don't reimplement formatting rules.

## Lint framework (`tools/lint/`)

- **Lint runs on typed AST** (sema output) so rules can use types/ownership info; operates per package, resolves imports via interfaces; deterministic diagnostic ordering and spans; works without failing compilation (only on valid typed code, or best-effort after type errors with suppression).
- **Rules have stable codes** (`W####`/`L####` registered in `spec/diagnostics.md` per `diagnostics-and-errors`), severity (warn/deny configurable), documentation entry with good/bad examples (doc-tested), and optional structured fix (`lang lint --fix`/`lang fix --rule`, reused by migration fixes in `compatibility-and-migration`). Fixes must be semantics-preserving and applied+recompiled in tests.
- **Initial rule set** (small, high-signal): unused imports/variables (compiler may already), unreachable code, needless clone/copy, ignored Result/Option (`must_use`-like), shadowed variables per spec policy, empty blocks/else after return, redundant `unchecked` (no checks waived), unnecessary mut, bounds check in hot pattern `for i in 0..len(a)` (suggest `for x in a`), panic in stdlib-like API? (category), missing `#[must_use]` in stdlib (internal lint). Avoid style opinions that formatter already enforces.
- **Suppression:** `// lint: allow(W0102)` with reason required for CI-clean? Define policy: comments scoped to next item/file, must include reason, valid code must exist (unknown code warning), `--deny` upgrades, `--allow` downgrades; never silently disable by default. `lang lint` runs in CI on stdlib + examples + conformance corpus; lints must be clean there or explicitly suppressed with reason in source.
- **No duplicate of compiler diagnostics:** if a mistake should always be an error, make it a compiler diagnostic/type rule instead of a lint (decide in spec/RFC).
- **Tests:** unit tests per rule (positive/negative, span, fix applies and compiles), rule doc examples doc-tested, suppression behavior tests, invalid code robustness (no crash under fuzz/ASan), determinism of fixes (no conflicting fix ordering).

## Checklist

- [ ] Formatter rule documented with example; idempotence + AST-equality + comment-preservation tests updated.
- [ ] `lang fmt --check` clean on corpus; parser error path writes nothing.
- [ ] New lint: registered code + docs entry with tested examples, severity config, structured fix tested to compile, suppression supported with reason.
- [ ] Lint clean on stdlib/examples/conformance or explicitly suppressed in source.
- [ ] LSP shares formatter/lint library; no duplicated rule logic.
- [ ] Performance within budget; deterministic output across platforms/parallel; fuzz/ASan clean.
