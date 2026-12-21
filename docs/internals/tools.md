# M5 tools (`src/tools`)

M4 added tool subcommands that share the compiler front end, lexer, AST, and; M5 extends them with
diagnostics rather than reimplementing language rules. All tool entry points
are dispatched from `src/driver/driver.c` and documented normatively in
`spec/tooling.md` and `spec/style.md`.

| Module | Responsibility | Tests |
|---|---|---|
| `src/tools/fmt.c` | `aegir_format_buffer` token/comment-preserving canonical formatter + `lang fmt` CLI; also used by `textDocument/formatting` in LSP | `tests/tools/run_tool_tests.sh` (fmt cases), `tests/lsp` formatting |
| `src/tools/lint.c` | Typed-AST lint analysis (`W0101`–`W0106`, `W0199`, deprecation `W0200`), structured fixes shared with `lang fix`, suppressions, JSON/human output | `tests/conformance/lint/*.agr`, `tests/tools/run_fix_tests.sh`, tool tests, LSP codeAction |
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

## M5 additions

* `lang fix` lives in `src/tools/lint.c` alongside the structured-fix
  application path: rule selection (`deprecated-item`, `redundant-cast`,
  `unreachable-statement`), all-file preflight, atomic writes, `--check`
  dry-run, and deterministic `--json`.
* `@deprecated` doc tags drive `W0200` with a structured callee replacement;
  `E0347` is emitted by the parser for prior-milestone identifiers that became
  reserved keywords (`for`, `import`) and for identifiers named `const`; module
  constants are visible to LSP hover/definition/completion/symbols (block-scope
  constants to hover/definition/completion in their function) and package
  interface descriptors include module constants.
* `lang version --json` and `lang run --json` result envelopes are in
  `src/driver/driver.c`; unknown option suggestions use the same Levenshtein
  helper as command suggestions.
* `tools/deprecations.py --json` lists documented `@deprecated` items
  deterministically (dashboard/report for users and CI).
* `tools/complexity-report.py` reports the language/tooling surface inventory
  and checks budgets; `tests/agent/run_agent_tests.py` is the deterministic
  agent-workflow harness; `tests/onboarding/run_onboarding_test.sh` exercises
  the contributor guide on a clean temp copy.
* `scripts/stage0-hash.sh` pins the host compiler source;
  `scripts/bootstrap-build.sh` drives stage1/stage2/fixpoint; the self-hosted
  compiler source is `bootstrap/*.agr`.
