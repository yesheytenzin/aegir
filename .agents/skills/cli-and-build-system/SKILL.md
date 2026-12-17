---
name: cli-and-build-system
description: Design and implement the language CLI and build system — `lang run/build/test/verify/bench/fmt/doc/check`, no-manifest single-file flow, package/module resolution, content-hash caches, incremental and parallel builds, deterministic artifacts. Use when adding a CLI subcommand or flag, changing module resolution, the build/cache pipeline, or build output layout.
license: MIT
---

# CLI and Build System

The UX promise: `lang run hello.lang` works with zero setup; `lang build` and `lang test` need no manifest; incremental builds are fast and never stale-wrong. This is a C program following `c-best-practices` and the `makefile` conventions for its own build (separate from the language's build system it implements).

## Commands and flags

| Command | Contract |
|---|---|
| `lang run <file\|dir> [-- args]` | Resolve+build (cached, dev VM) and run; no manifest required; forwards args, exit code, stdio. `--release` uses native backend. |
| `lang build [dir] [--release]` | Separate compilation, deterministic artifacts at `build/<config>/<name>` (`debug` VM bundle or `release` native), diagnostics + nonzero on error. |
| `lang check [dir]` | Parse+typecheck only (contracts/verify-lite); fastest feedback. |
| `lang test [dir] [-run re] [--docs]` | Discover `*_test.lang` (+stdlib + doc tests), run with contract checks on, compare dev/release/ref interpreter per conformance harness. |
| `lang verify [dir] [--list]` | Check proof obligations; print proved/runtime-checked/failed/unknown per ID; nonzero on fail/unknown in verified mode. |
| `lang bench [--check] [--compile] [dir]` | Runtime benchmarks vs C/Rust baselines; compile-time budgets; nonzero on threshold breach with `--check`. |
| `lang fmt [--check]`, `lang lint`, `lang doc [--check]`, `lang fix` | Tool targets cross-linked to their skills (`formatter-and-lint`, `language-docs`, `compatibility-and-migration`). |
| `lang clean`, `lang version`, `lang --help` | Remove build/cache for this project only; version JSON/human; help lists all commands+flags. |
| `lang spec-check` | Coverage/feature-matrix/docs/diagnostic-registry checks (`spec-and-grammar`, `language-docs`). |

Common flags: `--json` (diagnostics/verify results, schema versioned), `--no-cache`, `-v` (stage timings), `-jN`, `--color=auto|always|never`, `--max-errors`, `--root <dir>`. Exit codes: 0 success, 1 compile/test/verify/bench failure, 2 usage/I/O error, 101 internal compiler error (emit crash report with version+backtrace). Unknown flags error with suggestion; `--` stops option parsing. Flags are shared, consistent, and documented in `docs/reference/cli.md`; help output snapshot-tested.

## Modules and packages

- **Directory = package.** Package name = lowercase dir name (validated); all `.lang` files in it belong to the package; `lang.toml` optional (`name`, `version`, `dependencies`). Single file = implicit package, no manifest. Entry point: `func main` in any file of the package, or `main.lang`/specified `--entry`.
- **Imports** are `import "path"` resolved from: package root → stdlib; no `..` traversal outside package root, no absolute paths, no cyclic imports (cycle → registered diagnostic with cycle path rendered). Stdlib modules are installed with the compiler, versioned with it, and `stdlib/` is embedded or shipped in the prefix (`PREFIX/share/lang/stdlib`); `lang` finds it relative to its binary/prefix and honors `LANG_STDLIB` for tests.
- **Separate compilation:** each package emits a typed **interface** file (`build/<config>/iface/<pkg>.iface`) containing exports, signatures, contracts, layout constants, and interface hash. Dependents compile against interfaces only; changing a body without interface change rebuilds only that package. Interface changes invalidate dependents' cache keys. No cyclic interfaces allowed.
- **Visibility:** `pub`/exported declarations; package-private internals; interfaces contain only public items. Diagnostics for referencing private items are the type checker's job.
- **Deps (later, `package-manager`):** path/git/registry with pinned hashes; vendor dir; offline flag; lock policy. Until then, workspace/relative roots via `--root` only, no network in build.

## Build pipeline, cache, and artifacts

```text
source (.lang) -> lexer -> parser -> sema(interfaces) -> IR -> verify -> [dev: bytecode VM bundle] / [release: optimize -> emit C -> cc -> link librt]
```

- **Content-addressed cache** in `~/.cache/<lang>/` (override `LANG_CACHE`) and project `build/<config>/`: key = hash(compiler version, backend version, all source contents of unit, dependency interface hashes, flags, config, generic instantiation set). Cache entries record inputs→outputs; hit only if key matches exactly (verify output file hash before hit in debug builds; `--no-cache` bypasses). Cache is correctness-neutral: deleting it changes only speed.
- **Incremental:** rebuild only changed packages + reverse dependents on interface change; within a package, per-file/fine-grained objects where cheap. Header-free single-module language keeps this simple. Never cache diagnostics across compiler/source changes.
- **Parallel:** packages compiled concurrently (`-j` default nproc, min 1), deterministic merging of outputs/diagnostics (stable sort) so artifacts and diagnostics are identical for any `-j`. Parallel codegen of independent C files, `cc` invoked in parallel with a process pool.
- **Artifacts:** never write inside source tree except `build/`; atomic writes (temp file + rename) so interrupted builds never leave half artifacts; `.DELETE_ON_ERROR` semantics; `build/<config>/` self-contained enough to run/test (`makefile` conventions). `build/docs/`, `build/verify/`.
- **Reproducibility:** no timestamps/absolute paths in outputs (`-ffile-prefix-map` for C, relative paths in debug info), deterministic name mangling/ordering, stable hashes. Two builds of the same tree byte-identical (tested).
- **Verify never trusts cache** for proofs across compiler/solver/contract changes; cache proof results keyed by all of those + axioms (`contracts-and-proofs`).
- **Config precedence:** defaults < `lang.toml` (if present) < env (`LANG_*`) < CLI flags; invalid config is a diagnostic, not ignored.

## Implementation notes (C)

- CLI parsing: own small table-driven parser (no dependency on GNU argp quirks; support `--flag=value` and `--flag value`), unknown option diagnostics, `--help`/`--version` without requiring a project. Keep `src/main.c` thin: driver library in `src/driver/` callable by tools/LSP (compile in-process, no shelling out).
- Paths: canonicalize; handle spaces/unicode; Windows path rules not required unless stated, but don't assume `/` in join logic where avoidable. Use checked path joins/limits; never `system()`, exec `cc` via fork/execvp with explicit argv.
- Subprocesses: capture stdout/stderr, propagate exit codes, kill children on interrupt (`SIGINT` cleanup), timeouts for verify solver runs. No shell interpolation anywhere.
- Concurrency: thread pool for package compilation with deterministic output collection; lock the cache with atomic rename, tolerate concurrent `lang` invocations (cache corruption detected by hashes, fall back to rebuild).
- Interrupts: Ctrl-C during build cleans temp files and exits 130; Ctrl-C during run forwards signal to child.

## Tests

- CLI contract tests (`tests/tools/cli/`): every command/flag, exit codes, `--help` snapshot, `--json` schema, no-manifest single-file flow, args forwarding, signals, spaces in paths.
- Incremental/cache tests: touch a body → only that package rebuilds (instrument with `-v` timings or a test build log); touch an interface → dependents rebuild; switch `--release`/debug ⇒ no cross-config reuse; `--no-cache` forces full rebuild; cache corrupted → detected and rebuilt; parallel `-j1` vs `-j8` byte-identical outputs.
- Build succeeds from clean checkout with only `cc` + `make` present; stdlib located relative to prefix in install tests (`DESTDIR`).
- Fuzz CLI arg parser and `.lang` module path resolution (path traversal, weird names); no path escapes package root.

## Checklist

- [ ] New command/flag documented in `docs/reference/cli.md`, help snapshot + exit codes tested.
- [ ] Module resolution rules enforced (no `..` escape, no cycles), diagnostics registered.
- [ ] Cache key includes every correctness input; hit verified or justified; atomic writes.
- [ ] Parallel determinism test green; incremental rebuild test green.
- [ ] Generated artifact runs standalone; no shell/unsafe exec; spaces/unicode paths tested.
- [ ] Reproducible build test fails CI on nondeterminism.
