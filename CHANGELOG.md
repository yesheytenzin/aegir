# Changelog

All notable changes to Aegir are documented here. Versions use
`MAJOR.MINOR.PATCH-mN` pre-1.0; see `docs/internals/release-process.md`.

## [0.5.0-m4] - 2026-12-18

### Added

- Modules/imports (`import a::b;`), prelude auto-import, package manifests/lockfiles, content-addressed build cache, and path dependencies with features, `--locked`, `--offline`, `lang add/remove/update/fetch/vendor/tree`.
- Arrays `T[N]` with literals/indexing/bounds traps, `for (init; cond; step)` loops, string/assert/eprint/buffer primitives (`str_*`, `assert`, `eprint_*`, `buf_*`/`slot_*`), and monomorphized generics for structs/enums/functions; nested aggregates and prelude `Option`/`Result`.
- In-language standard library (`stdlib/`: prelude, core, io, math, os, testing, text::string, collections::{vec,map,set}) with contracts, explicit allocation, DAG check, and generated reference docs.
- Tools: `lang fmt` (comment-preserving idempotent canonical style), `lang lint` (typed AST rules W0101–W0106/W0199 with suppressions and fixes), `lang doc` (+ doc tests via `lang test --docs`), `lang test` (conformance/docs/native runner), `lang lsp` (JSON-RPC 2.0 stdio with UTF-16 diagnostics/formatting/symbols/completion/fixes), `lang bench` (Aegir/C/Rust baseline harness + compile/startup budgets).
- `spec/modules.md` §14, `spec/packages.md` §15, `spec/style.md` §16, `spec/tooling.md` §17, `spec/stdlib.md` §18; new diagnostics `E0340`–`E0346`, runtime traps `R0010`–`R0013`, lint warnings `W0101`–`W0106`/`W0199`; updated budgets (31 keywords, 63 grammar productions, 34 builtins, 60 compile diagnostics, 14 traps, 7 warnings).
- New conformance areas `m4`, `stdlib`, `lint`, runtime traps, tool/LSP/package/cache/stdlib/security/debug suites; tree-sitter grammar/queries + editors configs; reorganized `examples/` (`tour/apps/patterns/solutions`) and expanded `benchmarks/` with stdlib hot paths; docs, migration guide, and CI/local gates.

### Changed

- Version bumped to `0.5.0-m4`; bytecode/IR version bumped to 5; runtime ABI version 3.
- CLI help/version and per-command `--help`; versioned JSON outputs for tools/packages; `--color`/`NO_COLOR`, `--max-errors` accepted.
- Example paths (`examples/hello.agr` → `examples/tour/hello.agr`, etc.).
- Runtime allocation/string/buffer primitives and trap frames for new traps.

### Fixed

- Formatter CRLF/comment preservation, var slot assignment in nested blocks, LSP UTF-16 diagnostics parity, JSON fragment length bugs in tool outputs, array indexing codegen/VM parity.

## [0.4.0-m3] - 2026-12-18


### Added

- Contract surface (`requires`, `ensures`, `invariant`, `decreases`; `result`
  and `old(x)` in ensures), pure-syntax validation (`E0333`), always-on runtime
  checks (`R0006`–`R0009`), and `spec/contracts.md` (§13).
- `lang verify` with deterministic obligation IDs/hashes
  (`V<module>.<func>.<kind>.<n>`), built-in linear-arithmetic/bool solver,
  optional external SMT-LIB2 solver (`--solver`), per-obligation timeout,
  `--list`, `--json`, `--no-cache`, `--allow-runtime`, proof cache, waiver
  registry for `extern "C"`, and `build/verify/obligations.json` /
  `waivers.json` reports.
- Debug info and tooling: bytecode v4 line/column tables, native `#line`
  directives with `cc -g`, source-located trap frames (innermost→outermost,
  capped), `rt_set_loc`/`rt_frame_enter` runtime support, stable-order stage
  timings (`-v`/`--json -v`), versioned `--json` diagnostics schema, internal
  error context lines, and `docs/internals/debugging.md`.
- Security and CI/release engineering: `docs/internals/security.md`,
  `trusted-core.md`, `release-process.md`, updated `unsafe-audit.md`,
  `SECURITY.md`, `CONTRIBUTING.md`, `scripts/ci-local.sh`, `scripts/release.sh`
  (reproducible tarballs + SHA-256 + `--dry-run`), forbidden-call static
  check, security regression suite (`tests/security/`), debug/gdb suite
  (`tests/debug/`), verify suite (`tests/verify/`), examples check, GitHub
  CI and nightly workflows, and `make gate`/`ci-local`.
- New example `examples/m3_tour.agr`; new reference interpreter contract,
  frame, and verification-aware execution support.
- 4 new keywords (`requires`, `ensures`, `invariant`, `decreases`; 29 total),
  2 new grammar productions, 1 new compile diagnostic (`E0333`), 4 new runtime
  traps (`R0006`–`R0009`), 3 new conformance areas, new unit/security/verify/
  debug/golden tests; budgets updated and justified in `spec/budgets.toml`.

### Changed

- Version bumped to `0.4.0-m3`; bytecode/IR version bumped to 4; runtime ABI
  version bumped to 2.
- Trap stderr now includes source-located Aegir frames after the unchanged
  first `runtime error[R####]: <message>` line.
- Diagnostics render source lines longer than 512 bytes with `...` (headers,
  columns, and JSON spans unaffected).
- `lang verify` cache/report I/O uses `O_NOFOLLOW`, bounded reads, and ignores
  tampered/corrupt cache entries.
- `--json` is supported on `check`, `build`, `run`, and `verify`; `--json`
  with `--emit` is a usage error.
- Existing M2 behavior preserved: conformance (VM/ref/native), FFI, goldens,
  properties, fuzz, TSan, and benchmarks remain green.

### Fixed

- Oversized-file `E0205` path no longer double-frees input bytes and no longer
  writes unbounded source lines to stderr.
- `spec-check` and feature matrix updated for M3: removed
  `deferred.contracts_verify`, added accepted contract/verify/debug/security
  rows, and kept deferred probes rejecting unimplemented features.

## [0.3.0-m2] - 2026-12-17

- M2: native C backend, bytecode IR v3, runtime/FFI (value-only `extern "C"`),
  OS-thread concurrency (spawn/channels/mutex/atomics), optimizer, fuzz/
  property/golden/benchmark/TSan gates, spec/grammar/features/docs updates.

## [0.2.0-m1] - 2026-12-17

- M1: user structs/enums, match, casts, ownership/moves/references, reference
  checking and diagnostic registry expansion.

## [0.1.0-m0] - 2026-12-17

- M0: initial compiler, lexer/parser/typechecker, bytecode VM, conformance
  suite, normative spec/grammar, docs, fuzz/verification scaffolding.
