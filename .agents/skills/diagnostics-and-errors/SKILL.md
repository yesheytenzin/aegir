---
name: diagnostics-and-errors
description: Design and implement compiler and runtime diagnostics for a new language — stable error codes, spans and source rendering, JSON output for tools/agents, suggestions/fixes, error-message tests, and docs links. Use when emitting any compile/runtime error or warning, adding a diagnostic code, formatting diagnostics, or testing error cases.
license: MIT
---

# Diagnostics and Errors

Error messages are the language's most-read documentation and the primary interface for users and AI agents. Make them registered, stable, machine-readable, tested, and documented. A diagnostic that is not in the registry does not exist.

## Registry and codes

- **`spec/diagnostics.md` is normative.** Each entry: `ID` (`E####` compile error, `W####` warning, `R####`/`P####` runtime trap/panic), title, class, meaning, cause, fix, docs anchor (`docs/reference/errors.md#E####`), introduced version, status.
- **No unregistered codes**: the compiler and runtime get codes from a generated table or a checked constant list; a CI script (`lang spec-check`) compares emitted codes against the registry. Removing an ID is a breaking change (deprecate, never reuse).
- **Stable and specific:** one code per distinct failure mode (not per call site). Generic codes (`E0000 E_INTERNAL`, `E9999`) are only for compiler bugs, with a "this is a compiler bug, please report" message and span.
- **Warnings are opt-in loud:** warnings have codes and docs too; `--deny W####`/`--allow` supported; release build policy for warnings specified (never silent nondeterministic warnings).
- **Cascades suppressed:** after one error in an expression/statement, bind to `Error` type/skip safely so one mistake yields one diagnostic (plus at most clearly independent ones). Use `diagnostics-and-errors` recovery rules from parser/sema/typechecker skills.

## Message format and content

- Format: `file:line:col: error[E0123]: <message>` then optional source line + caret marker(s), then optional `help: <fix>` and `note: see <doc link>`. Colors on TTY only, disabled by `--no-color`/`NO_COLOR`, deterministic ordering (file, offset, code).
- Message rules: state what the compiler found and what it expected in plain language (no "unexpected token" without saying what was expected where); quote identifiers in backticks or clearly; avoid jargon on first use; no internal enum/function names (`would_deref_kind`); keep under ~120 chars for the headline.
- **Spans:** primary span on the offending token/expression; secondary labels for conflicts ("first borrowed here", "moved here"). Multi-span rendering aligned; tabs handled; UTF-8 column conversion correct; truncated lines for very long lines. Span tests in goldens.
- **Suggestions/fixes:** `help:` lines with actionable fixes where safe (insert `?`, add `.clone()`, import missing module, add missing match arm witness). Structured machine fixes (`--json` has `fix` with byte range + replacement) must be tested to produce compiling code; `lang fix`/`lang fmt` may use them per `compatibility-and-migration`.
- **Runtime errors** (`rt_trap`/panics): same ID scheme (`R####`), message with source location if debug info exists, code, and docs anchor; tested by runtime fault suite and documented in `docs/reference/errors.md`.

## Machine-readable output

- `lang check/build/run/test/verify --json` emits newline-delimited or array JSON: one object per diagnostic `{severity, code, message, spans:[{file,start,line,col,endLine,endCol}], notes:[...], help, fix?:{file,start,end,replacement}}`; stable schema version field. Diagnostics to stderr, machine JSON to stdout only with `--json` (or `--message-format=json`, choose one and document in `cli-and-build-system`).
- Determinism: same input + flags → identical JSON bytes and identical human text ordering (sort by file, offset, code). Parallel builds merge diagnostics deterministically.
- Agents and editors consume the JSON; `lsp-and-editors` converts the same structs — one diagnostic representation in C, multiple renderers, no duplicate message strings.

## Testing

- `tests/conformance/diagnostics/`: invalid programs declare `// expect-error: E####` and a golden snapshot of the full rendered diagnostic (message + span + helps) in `tests/golden/diagnostics/`; snapshots updated only via reviewed script; at least one test per registered code and for multi-span/cascade-suppression cases.
- Warning policy tests: `--deny`, `--json` schema, color-off output, CRLF/tabs/UTF-8 span rendering, truncated long lines, unicode column correctness.
- Runtime traps: each `R####` triggered by a test program; message + exit code + location golden.
- Fix suggestions: apply fix to failing program in a test and assert it compiles/passes.
- Performance: diagnostic subsystem does not allocate per token; error caps (`--max-errors`) respected.

## Checklist

- [ ] New/changed diagnostic registered in `spec/diagnostics.md` before emission; docs entry in `docs/reference/errors.md` with tested fix example.
- [ ] Registered ID constant used in code; no ad-hoc code strings; `lang spec-check` clean.
- [ ] Primary+secondary spans, help line, doc link; message follows style rules; no cascades.
- [ ] Golden diagnostic tests (valid input, span, message, helps) and `--json` schema test.
- [ ] `--no-color`/`NO_COLOR`/TTY handling; deterministic sorted output in parallel builds.
- [ ] Any structured `fix` compiles when applied; warning flags tested.
