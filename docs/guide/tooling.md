# Tooling guide

M5 commands accept `--json` where documented, `--color=auto|always|never`
(`--no-color`, `NO_COLOR`), and `--max-errors <N>`; see
[`docs/reference/cli.md`](../reference/cli.md).

## Format

```sh
lang fmt file.agr                 # rewrite in canonical style (atomic)
lang fmt --check stdlib examples  # diff + exit 1 on drift
lang fmt --stdin < file.agr       # print canonical form to stdout
lang fmt --json --check file.agr
```

Formatting is idempotent, comment-preserving, width-aware (`--line-width=N`,
default 100), and parse-only; files with parse errors are never modified. The
same formatter powers LSP `textDocument/formatting`. See `spec/style.md`.

### Formatter configuration

A project may add `lang.fmt.toml` (nearest ancestor of each file; current
directory for `--stdin`) with a required schema version and optional width:

```toml
schema = 1
line_width = 80
```

The canonical style stays fixed; only `line_width` is configurable. Missing
`lang.fmt.toml` keeps the width-100 default. Unknown/duplicate keys, wrong
types, unsupported schemas, malformed or oversized files, and symlinked
configs fail with exit 2 before any source is touched. Precedence is defaults
< config < `LANG_FMT_LINE_WIDTH` < `--line-width=N`; select an explicit file
with `--config <path>` (or `LANG_FMT_CONFIG`) or ignore discovery with
`--no-config`. `lang fmt --json` reports each file's effective `line_width`,
and LSP formatting resolves the same config.

## Lint

```sh
lang lint file.agr
lang lint file.agr --json
lang lint file.agr --fix
lang lint file.agr --allow W0101 --deny W0104
```

Rules: `W0101` unused local, `W0102` unreachable statement, `W0103` ignored
`Option`/`Result`, `W0104` redundant cast, `W0105` shadowing, `W0106` empty
block, `W0199` bad suppression. Suppress with
`// lint: allow(W0104): reason` (same or preceding line). `--fix` applies
structured fixes atomically; `--deny` reports a code as `error[W####]`.

## Docs and tests

```sh
lang doc --check                  # generated reference matches doc comments
lang doc build                    # regenerate docs/reference/stdlib/*.md
lang test tests/stdlib            # run *_test/conformance .agr files
lang test -run pattern tests/conformance
lang test --docs                  # execute fenced agr blocks in docs/
lang test --native tests/conformance/m4
```

Doc comments use `///` with a summary, `@param`/`@returns`, `@example` (fenced
`agr` block), and optional `@panics`/`@cost`/`@module`. Doc examples are
executed by `lang test --docs`; add `// expect:` directives or adjacent
`Expected output:` text blocks.

## Language server

```sh
lang lsp --stdio
LANG_LSP_LOG=/tmp/aegir-lsp.log lang lsp --stdio
```

The server supports initialize/shutdown/exit, didOpen/didChange (full or
range)/didSave/didClose with in-memory buffers, publishDiagnostics (parity
with `lang check --json`, UTF-16 positions), hover, definition/declaration,
completion, document/workspace symbols, formatting, and quick-fix code
actions. See editor configs under [`editors/`](../../editors/README.md) and
[`docs/internals/lsp.md`](../internals/lsp.md).

## Benchmarks

```sh
lang bench --compile --check      # regression ceilings + compile/startup/footprint budgets
lang bench --compile --strict     # production runtime targets (C/Rust parity)
lang bench --json                 # JSON summary on stdout
make bench                        # release build + tools/bench/run_bench.py --check --compile
make bench-strict                 # enforce production runtime targets
```

Results are written to `benchmarks/results/summary.json` and `summary.md`; see
[`benchmarks/README.md`](../../benchmarks/README.md) for methodology.

## Packages

```sh
lang add util --path ../util
lang update
lang tree --json
lang fetch --locked
lang vendor && lang vendor --check
lang build --locked --offline
lang run --release --no-cache
```

See [modules.md](modules.md), `spec/packages.md`, and
[`docs/internals/packages.md`](../internals/packages.md).

## M5 additions

* `lang fix [files...] [--rule <name>] [--check] [--json] [--write]` applies
  migration/codemod rules (`deprecated-item`, `redundant-cast`,
  `unreachable-statement`) shared with `lang lint --fix`; `--check` is a
  non-mutating dry run and parse/type errors skip all writes.
* `lang version --json` prints a versioned object; `lang run --json` captures
  program output in a deterministic JSON envelope (compile errors keep the
  diagnostics JSON schema).
* Lint JSON includes `endLine`/`endCol`, `notes`, `help`, and structured
  `fix`; `W0200` flags deprecated items (the `os_channel_*` wrappers) and
  `lang lint --fix`/`lang fix` replace them with `chan_*`.
* `make gate` is the single definition-of-done command (mirrors CI and runs
  compatibility/fix/agent/onboarding/complexity/bootstrap/selfhost checks);
  `make bootstrap selfhost-test` runs the self-hosting subset lane.
