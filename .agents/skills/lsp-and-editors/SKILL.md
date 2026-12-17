---
name: lsp-and-editors
description: Build language server, editor support, and syntax highlighting for a new language — JSON-RPC LSP over compiler public APIs (diagnostics, hover, goto-def, completion, formatting, symbols), incremental re-parse API, tree-sitter grammar/queries, and editor configs. Use when implementing or changing the LSP server, editor package, tree-sitter grammar, or IDE-facing APIs.
license: MIT
---

# Language Server and Editor Support

Editors are where the language is actually typed. The LSP must reuse the compiler's real front end (never a parallel parser), be incremental for large files, and behave identically to `lang check` for diagnostics. Keep the stack small: JSON-RPC over stdio, no external LSP framework dependencies in C beyond what the project vendors (or a tiny C JSON lib with tests).

## Compiler API for tools

- Tools link the compiler stages through public headers (`src/lexer/lexer.h`, `src/parser/parser.h`, `src/sema/sema.h`, `src/diagnostics/...`) and driver library in `src/driver/`. No shelling out to the `lang` binary for normal requests (except if compiling/running tasks in CLI tools); no reaching into private `static` functions — add a proper API + unit tests when the LSP needs something.
- **Incremental re-parse capability in `src/parser`** (public API): reparse a file given previous tokens/AST and changed byte range; fall back to full parse when complex; must be verified equal to full parse on corpus/property tests. Cache per-document typed AST/symbol table; recompute dependents lazily via interfaces (`cli-and-build-system`), not whole workspace on every keystroke.
- **Cancellation and limits:** requests carry ids; superseded analysis cancelled at safe checkpoints (lex/parse/sema loops); memory per document bounded (drop AST on close); never crash on malformed/incomplete input — partial ASTs + diagnostics are the normal editing state. Timeouts for long analysis, graceful fallback.
- One diagnostic representation shared with `lang check --json` (`diagnostics-and-errors`), converted to LSP `Diagnostic` (ranges with UTF-16 code units per LSP spec — convert correctly from byte spans; test non-ASCII/emoji lines).

## LSP surface (`tools/lsp/`)

- **Transport/lifecycle:** JSON-RPC 2.0 over stdio, Content-Length framing; `initialize`/`initialized`/`shutdown`/`exit`; capabilities accurately declared. Support both `file://` URIs and untitled/in-memory docs (editors open unsaved buffers): document store keyed by URI with text + version; edits applied incrementally or full per `textDocument/didChange`. Position encoding: UTF-16 (default), correctly handling multibyte chars; test.
- **Minimum capabilities (Phase 1):** `textDocument/didOpen|didChange|didClose|didSave`, `publishDiagnostics` (debounced, same codes/spans/help as CLI), `hover` (type of expression + doc summary/signature + cost line from stdlib docs), `definition`/`declaration` (symbol resolution across packages via interfaces, stdlib included), `completion` (locals in scope, fields/methods by type, imports, keywords; sorted/ranked deterministic; snippets minimal), `documentSymbol`/`workspaceSymbol`, `formatting` (delegates to formatter library, `textEdit`s minimal), `codeAction` (from diagnostic structured fixes + lint fixes), `semanticTokens` optional later.
- **No hidden state drift:** server diagnostics must match `lang check` for the same buffer content; if configuration/import resolution differs, report the same errors as CLI with same project root discovery (`--root`/manifest/nearest package). Workspace folders; multiple packages; paths with spaces/unicode tested.
- **Structured logs** under `LANG_LSP_LOG` env var; never print to stdout outside protocol (stdout is protocol channel); crash recovery: log + exit, don't corrupt client stream; response latency budget on test corpora.
- **Testing:** golden JSON-RPC transcript tests (drive server via stdin/stdout script with deterministic ordering; normalize timings); capability tests for each method; incremental-vs-full diagnostics equivalence property tests on edit sequences; fuzz malformed JSON-RPC/messages and incomplete source files under ASan/UBSan; integration smoke with a real client script if available (CI optional).

## Tree-sitter and editors (`editors/`, `grammar/tree-sitter/`)

- **`grammar/tree-sitter/` is normative for highlighting queries** and must parse the same surface as `grammar/grammar.ebnf` (generated parser checked against `grammar/syntax/` corpus: valid programs parse without ERROR, invalid do not silently accept). Keep grammar.js simple; no external scanner unless truly needed; test corpus files for every construct.
- **Queries:** `highlights.scm`, `injections.scm` (doc comments), `locals.scm`, `folds.scm`, `outline.scm` as needed; highlight captures consistent across themes (types, functions, variables, keywords, operators, strings, comments, escape sequences, errors). AST node names stable.
- **Editor packages** (`editors/vscode|vim|helix|zed/`): minimal README + config wiring tree-sitter + LSP (for vim: lspconfig snippet; helix: languages.toml; vscode: package.json syntax/lsp client; zed: extension config). No binaries committed; document install from PATH (`lang lsp`). Syntax files generated/copied from queries are marked; keep per-editor config minimal and tested by syntax smoke (parse sample file) where CI allows.
- **CLI support:** `lang lsp` subcommand (stdio); `lang fmt --stdin`; `lang check --json` for generic clients. Document in `docs/reference/cli.md`.

## Checklist

- [ ] New LSP feature uses public compiler APIs; incremental re-parse verified equal to full parse on corpus/property tests.
- [ ] Diagnostics match `lang check --json` (codes, spans, UTF-16 conversion, ordering); golden transcript test added.
- [ ] Malformed/incomplete input handled with partial results; cancellation/bounds respected; no stdout pollution; ASan/UBSan clean on fuzz.
- [ ] Hover/docs pull from generated stdlib doc data; completion deterministic and type-guided; formatting equals `lang fmt`.
- [ ] Tree-sitter grammar agrees with `grammar.ebnf` + syntax corpus; highlight queries updated for new syntax; editor samples parse.
- [ ] Latency/memory budget on medium project met; multi-package workspace root detection tested; paths with spaces/unicode tested.
