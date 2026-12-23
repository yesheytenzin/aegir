# Internals: `aegir lsp`

`src/tools/lsp.c` implements a JSON-RPC 2.0 language server over stdio
(`Content-Length` framing, maximum message size guarded) with no third-party
dependencies and no shelling out. Normative contract: `spec/tooling.md` §17.5.

## Architecture

* **Transport/JSON:** a bounded recursive-descent JSON parser (`LSP_MAX_JSON_DEPTH`),
  compact deterministic serializers, explicit `send_result`/`send_error`/
  `send_notification` writers with `Content-Length` headers. Logs only go to
  `$LANG_LSP_LOG`; stdout carries only protocol frames.
* **Documents:** an in-memory list of open documents keyed by URI. `didOpen`
  and full/range `didChange` replace or splice the text (UTF-16 ranges converted
  to byte offsets), then re-run `aegir_compile_load_text` (with prelude/import
  resolution) and `sema_check`. `didClose` removes the buffer and publishes
  an empty diagnostics array; `didSave` re-analyzes (updating text if supplied).
* **UTF-16 positions:** helpers decode UTF-8, count UTF-16 code units (handling
  surrogate pairs for astral code points), and clamp out-of-range positions.
  All LSP ranges are 0-based lines + UTF-16 characters; compiler diagnostics
  are converted to these ranges and preserve code/message wording parity with
  `aegir check --json` (byte offsets/1-based columns in JSON; line/UTF-16 in
  LSP).
* **Features:** hover (types/signatures/docs), definition/declaration across
  loaded modules, completion (locals, params, functions, types, keywords),
  document/workspace symbols, formatting via `aegir_format_buffer` (minimal
  edit; line width resolved from the nearest `lang.fmt.toml` for the document
  path, invalid config logs to `$LANG_LSP_LOG` and returns no edits), and
  codeAction using `aegir_lint_analyze` structured fixes.
* **Robustness:** malformed JSON replies `-32700`, unknown requests `-32601`,
  missing/invalid params `-32602`; incomplete/malformed source never crashes
  (diagnostics are published or cleared), and `$/cancelRequest` is accepted.
  `shutdown` then `exit` exits 0; EOF without shutdown exits 1.

Tests: `tests/lsp/run_lsp_tests.py` drives real JSON-RPC transcripts covering
initialize/capabilities, didOpen/didChange/didSave/didClose, hover/definition/
declaration/completion/symbols, formatting, code actions, UTF-16 diagnostic
parity with `aegir check --json`, malformed messages, and clean shutdown.
