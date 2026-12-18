# M4 tools (`src/tools`)

M4 adds tool subcommands that share the compiler front end, lexer, AST, and
diagnostics rather than reimplementing language rules. All tool entry points
are dispatched from `src/driver/driver.c` and documented normatively in
`spec/tooling.md` and `spec/style.md`.

| Module | Responsibility | Tests |
|---|---|---|
| `src/tools/fmt.c` | `aegir_format_buffer` token/comment-preserving canonical formatter + `lang fmt` CLI; also used by `textDocument/formatting` in LSP | `tests/tools/run_tool_tests.sh` (fmt cases), `tests/lsp` formatting |
| `src/tools/lint.c` | Typed-AST lint analysis (`W0101`–`W0106`, bad suppression `W0199`), structured fixes, suppressions, JSON/human output | `tests/conformance/lint/*.agr`, tool tests (rules/--fix/--allow/--deny), LSP codeAction |
| `src/tools/doc.c` | Doc-comment parser/validator and deterministic Markdown generator for `docs/reference/stdlib/` | `lang doc --check`, tool doc drift/missing-tag tests, `lang test --docs` |
| `src/tools/testcmd.c` | Self-describing test runner (`lang test`): discovery, `-run`, `--docs`, `--native`, JSON, isolation/timeouts, lint/error/native-only directives | tool runner fixtures, `make test` |
| `src/tools/lsp.c` | JSON-RPC 2.0 stdio server, UTF-8↔UTF-16 position conversion, in-memory buffers, diagnostics/hover/definition/completion/symbols/formatting/codeAction | `tests/lsp/run_lsp_tests.py` golden transcript suite |
| `src/tools/pkg.c` | Manifest/lock/vendor/resolver/cache plus `add`/`remove`/`update`/`tree`/`fetch`/`vendor` commands and fuzzable manifest checker | `tests/tools/run_pkg_cache_tests.py`, `tests/security`, `fuzz_pkg_manifest` |
| `src/common/sha256.{c,h}` | Self-contained SHA-256 for lock hashes, tree/interface hashes, cache keys/verification | package/cache tests, security |
| `tools/bench/run_bench.py` | Benchmark corpus runner (called by `lang bench`) and compile/startup/footprint budgets | `make bench`, tool tests |
| `tools/spec-check/check_spec.py` | Spec/feature/grammar/diagnostic/docs/budget lockstep gate with deferred probes and optional `--docs` mode | `make spec-check` |
| `tools/docs/check_stdlib_dag.py` | Enforces the stdlib module DAG (prelude, math→core, others leaf) | `make test`, security, CI |
| `grammar/tree-sitter/` + `editors/` | Tree-sitter grammar/queries/corpus and minimal editor wirings | `tests/tools/check_corpus.py` (tree-sitter CLI if present, structural fallback) |

## Design rules

* Tools operate on untrusted paths/inputs with bounded reads and explicit
  errors; no shell invocation (`fork`/`execvp` only, e.g. `lang bench` calls
  the Python runner and `lang build` calls `cc`).
* `lang fmt` and LSP formatting share `aegir_format_buffer`; `lang lint` and
  LSP code actions share `aegir_lint_analyze` structured fixes; JSON schemas
  use `schema_version: 1` and deterministic ordering.
* Tool tests are offline and deterministic; package tests use temporary
  directories and never access the network.
