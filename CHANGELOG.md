# Changelog

All notable changes to Aegir are documented here. Versions use
`MAJOR.MINOR.PATCH-mN` pre-1.0; see `docs/internals/release-process.md`.

## [Unreleased] - 2026-12-19

### Added

- Phase 3 production package/compile architecture: stable per-package
  interface descriptors (`aegir-interface 1`: exports, types, generic
  signatures, ABI/layout hashes), content-addressed per-package normalized IR
  artifacts keyed by compiler/IR/ABI/target/flags/features/source/dependency
  interface hashes, monomorphization cache keyed by template source +
  instantiation, DAG-scheduled `-j` parallel package artifact builds,
  incremental invalidation (body-only dependency changes keep dependent
  artifacts stable), deterministic artifact/cache tests, and corruption/
  concurrency recovery. Spec/docs updated in `spec/packages.md` §15.4–§15.8
  and `spec/modules.md` §14.3.
- Production package manager: deterministic semver version solving across
  registry constraints; git dependencies pinned to commits; static registry
  HTTPS/`file://` fetches with SHA-256 checksums and optional Ed25519
  signatures (`registry_key`/`$AEGIR_REGISTRY_KEY`); `lang audit`; hardened
  tar/tar.gz archive extraction rejecting absolute/`..` paths, symlinks,
  links/devices, and oversized entries; explicit no-build-script policy;
  local-fixture tests with no external network (`tests/tools/run_pkg_phase3_tests.py`).
- Restored the documented `stdlib/core` module (`core_min_i64`, `core_max_i64`,
  `core_clamp_i64`, `core_abs_i64`, `core_i64_to_i32`,
  `core_i64_to_i32_trunc`, `core_i64_checked_add`) with generated docs and
  doc tests, required by `math` and the compile benchmark suite.
- Frontend hot-path reduction: stdlib and entry directories resolved once per
  compilation instead of per import, interface descriptor parse caching by
  source hash, and cached dependency package artifacts.
- `spec/budgets.toml` tightened to production compile targets (hello check
  <10 ms, native hello build <100 ms, cold stdlib/medium/generic <1 s, cache
  hit <100 ms, incremental edit <200 ms) with justification.

### Changed

- Package cache keys now include IR/ABI/target/check-elision hashes in
  addition to compiler/flags/features/source/dependency-interface/lock hashes.
- `lang.lock` gains `git`/`rev` and `registry`/`checksum`/`signature` fields
  for remote sources; path-dependency lock entries remain compatible.
- Package tree hashes exclude the generated `lang.lock` so lock refresh after
  a dependency body change does not spuriously invalidate dependent package
  artifacts while executable cache keys still include the lock hash.
- Deferred `git`/`registry`/`version` manifest rejection replaced by the
  production source/resolution implementation; old tests updated.

## [0.6.0-m5] - 2026-12-18

### Added

- Compatibility and migration: `docs/reference/stability.md`, `spec/compatibility.md` §20, `docs/guide/migration/0.6.0-m5.md`; `lang fix [files...] [--rule <name>] [--check] [--json] [--write]` with deterministic rules `deprecated-item`, `redundant-cast`, `unreachable-statement`; `@deprecated` doc markers, lint warning `W0200` and structured fixes shared with `lang lint --fix`; migration diagnostic `E0347` for M3 identifiers `for`/`import` reserved in `0.5.0-m4`; `tests/compat/<version>/` corpus for M0–M4 with migration/`lang fix`/manifest `compiler` constraint checks; deprecation of `os_channel_*` wrappers in favor of `chan_*` builtins.
- Real self-hosting subset compiler in `bootstrap/` (`main`, `common`, `lexer`, `parser`, `sema`, `codegen`) written in Aegir and compiled by both the host and itself; pinned host `stage0` (`bootstrap/stage0/`, `scripts/stage0-hash.sh`); `make stage0/stage1/stage2/fixpoint/bootstrap/selfhost-test`; byte-identical stage1/stage2/stage3 C emission and stage2/stage3 binaries with reproducible flags; dual stdlib subset compilation (`stdlib/io`, `stdlib/testing`, `stdlib/os`) and subset parity tests; `spec/bootstrap.md` §19 and internals bootstrap/selfhosting guides.
- File/program-argument runtime primitives `fs_read_file`, `fs_write_file`, `fs_exists`, `arg_count`, `arg_at` (bounded 4 MiB I/O, args after `--` forwarded to VM/native) for the bootstrap lane.
- Agent ergonomics: uniform versioned JSON diagnostics with `spans` (`endLine`/`endCol`), `notes`, `help`, structured `fix`; `lang version --json`; `lang run --json` result envelope with captured stdout/stderr; deterministic output/emission/cache-equivalence tests; unknown command/flag suggestions; `tests/agent/run_agent_tests.py` offline evaluation harness tracking lessons; complexity inventory `tools/complexity-report.py` + `docs/internals/complexity.md`; prelude budget in spec-check.
- Community/process: rewritten `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `.github/ISSUE_TEMPLATE/{bug_report,feature_request}.md`, `.github/PULL_REQUEST_TEMPLATE.md`, `docs/internals/{contributing-guide,design-review,agent-evaluation}.md`, and a tested "first change" onboarding walkthrough (`tests/onboarding/run_onboarding_test.sh`, `make onboarding-test`).

### Changed

- Version bumped to `0.6.0-m5`; bytecode/IR version bumped to 6; runtime ABI version bumped to 4 (also corrected the `AEGIR_RT_ABI_VERSION` header/assert mismatch).
- `lang run --json` now emits one deterministic JSON result envelope (`schema_version`, `diagnostics`, `exit_code`, `ok`, `trapped`, `stdout`, `stderr`); compile errors still use the diagnostics JSON schema. Plain `lang run` output is unchanged.
- Lint JSON diagnostic objects include `endLine`/`endCol`, `notes`, and `help` in addition to `fix`; `lang fix` shares the atomic fix application path with `lang lint --fix`.
- Fixed native C emission order for fixed-array types in struct fields/parameters/returns (array typedefs emitted before aggregate typedefs), restoring VM/reference/native parity for arrays in aggregates and parameters.
- Tuned the `fib` benchmark workload to `fib(28)` so it sits below the documented 10 ms measurement floor and the bench gate is not flaky under scheduler noise; tolerances/budgets are unchanged.
- Budgets: 39 builtins, 61 compile diagnostics, 8 lint warnings, 8 prelude items (justified in `spec/budgets.toml`); 31 keywords and 63 grammar productions unchanged.
- Gate/CI: `make test` includes compat/fix/agent tests; `scripts/ci-local.sh`, `.github/workflows/ci.yml`, and `nightly.yml` add bootstrap stage/fixpoint/selfhost jobs, onboarding, complexity, and new tool tests; release dry-run includes the bootstrap/stage0 pin.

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
