# Tooling guide

M5 commands accept `--json` where documented, `--color=auto|always|never`
(`--no-color`, `NO_COLOR`), and `--max-errors <N>`; see
[`docs/reference/cli.md`](../reference/cli.md).

## Format

```sh
aegir fmt file.agr                 # rewrite in canonical style (atomic)
aegir fmt --check stdlib examples  # diff + exit 1 on drift
aegir fmt --stdin < file.agr       # print canonical form to stdout
aegir fmt --json --check file.agr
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
`--no-config`. `aegir fmt --json` reports each file's effective `line_width`,
and LSP formatting resolves the same config.

## Lint

```sh
aegir lint file.agr
aegir lint file.agr --json
aegir lint file.agr --fix
aegir lint file.agr --allow W0101 --deny W0104
```

Rules: `W0101` unused local, `W0102` unreachable statement, `W0103` ignored
`Option`/`Result`, `W0104` redundant cast, `W0105` shadowing, `W0106` empty
block, `W0199` bad suppression. Suppress with
`// lint: allow(W0104): reason` (same or preceding line). `--fix` applies
structured fixes atomically; `--deny` reports a code as `error[W####]`.

## Docs and tests

```sh
aegir doc --check                  # generated reference matches doc comments
aegir doc build                    # regenerate docs/reference/stdlib/*.md
aegir test tests/stdlib            # run *_test/conformance .agr files
aegir test -run pattern tests/conformance
aegir test --docs                  # execute fenced agr blocks in docs/
aegir test --native tests/conformance/m4
```

Doc comments use `//` directly above a declaration, with a summary, `@param`/`@returns`, `@example` (fenced
`agr` block), and optional `@panics`/`@cost`/`@module`. Doc examples are
executed by `aegir test --docs`; add `// expect:` directives or adjacent
`Expected output:` text blocks.

## Language server

```sh
aegir lsp --stdio
LANG_LSP_LOG=/tmp/aegir-lsp.log aegir lsp --stdio
```

The server supports initialize/shutdown/exit, didOpen/didChange (full or
range)/didSave/didClose with in-memory buffers, publishDiagnostics (parity
with `aegir check --json`, UTF-16 positions), hover, definition/declaration,
completion, document/workspace symbols, formatting, and quick-fix code
actions. See editor configs under [`editors/`](../../editors/README.md) and
[`docs/internals/lsp.md`](../internals/lsp.md).

## Benchmarks

```sh
aegir bench --compile --check      # regression ceilings + compile/startup/footprint budgets
aegir bench --compile --strict     # production runtime targets (C/Rust parity)
aegir bench --json                 # JSON summary on stdout
make bench                        # release build + tools/bench/run_bench.py --check --compile
make bench-strict                 # enforce production runtime targets
```

Results are written to `benchmarks/results/summary.json` and `summary.md`; see
[`benchmarks/README.md`](../../benchmarks/README.md) for methodology.

## Packages

```sh
aegir add util --path ../util
aegir update
aegir tree --json
aegir fetch --locked
aegir vendor && aegir vendor --check
aegir build --locked --offline
aegir run --release --no-cache
```

See [modules.md](modules.md), `spec/packages.md`, and
[`docs/internals/packages.md`](../internals/packages.md).

## M5 additions

* `aegir fix [files...] [--rule <name>] [--check] [--json] [--write]` applies
  migration/codemod rules (`deprecated-item`, `redundant-cast`,
  `unreachable-statement`) shared with `aegir lint --fix`; `--check` is a
  non-mutating dry run and parse/type errors skip all writes.
* `aegir version --json` prints a versioned object; `aegir run --json` captures
  program output in a deterministic JSON envelope (compile errors keep the
  diagnostics JSON schema).
* Lint JSON includes `endLine`/`endCol`, `notes`, `help`, and structured
  `fix`; `W0200` flags deprecated items (the `os_channel_*` wrappers) and
  `aegir lint --fix`/`aegir fix` replace them with `chan_*`.
* `make gate` is the single definition-of-done command (mirrors CI and runs
  compatibility/fix/agent/onboarding/complexity/bootstrap/selfhost checks);
  `make bootstrap selfhost-test` runs the self-hosting subset lane.
