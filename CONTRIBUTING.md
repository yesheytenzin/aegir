# Contributing to Aegir

Aegir is a C11 systems language/toolchain with a normatively specified surface,
machine-checkable verification, and a gate-heavy process. Read
[`spec/00-overview.md`](spec/00-overview.md), the
[`agent skills`](.agents/skills/ROADMAP.md) for the area you touch, and
[`docs/internals/contributing-guide.md`](docs/internals/contributing-guide.md)
before changing syntax, semantics, or the bootstrap lane.

## Quick start (verified from a clean checkout)

Prerequisites: a C11 compiler (`cc`/GCC 16 or clang), `make`, `python3` (3.11+
for `tomllib`), and optionally `gdb` for debug tests. No network is required.

```sh
make CONFIG=debug -j"$(nproc)"       # build build/debug/aegir + librt
make CONFIG=debug unit               # host unit tests
make CONFIG=debug test               # spec-check + conformance/ref/native + tools/compat/fix/agent
make spec-check                      # spec/grammar/features/diagnostics/budget lockstep
make mutation                        # deterministic conformance mutation harness + self-tests (optional)
make gate                            # single definition-of-done command (mirrors CI)
```

`make gate` runs `scripts/ci-local.sh` (debug/release/asan/tsan builds,
unit/tests, docs, tools, LSP, compat/fix/agent/onboarding, complexity, fuzz,
bench, release dry-run, and `bootstrap`/`selfhost-test`). Build artifacts live
under `build/<config>/`; bootstrap stage lanes are isolated under
`build/<config>/stage{0,1,2}` and `fixpoint/`. `make mutation` runs the
focused conformance mutation harness and its self-tests; nightly CI runs
`make mutation-full` over the whole corpus, so the default gate stays bounded.

## Non-negotiable rules

1. **Run the gate on the final tree.** Never use `|| true`, skipped checks, or
   stale results to mask a failure. Report what you ran.
2. **Spec in lockstep.** Every behavior change updates `spec/`, grammar if
   syntax changes, `spec/features.toml` (accepted rows and conformance paths),
   `spec/diagnostics.md` for new codes, docs, CHANGELOG, and tests.
3. **No unregistered diagnostics.** Compile errors use `E####`, traps `R####`,
   warnings `W####`, with base messages, docs anchors in
   `docs/reference/errors.md`, and fix examples. New codes require budget
   justification in `spec/budgets.toml`.
4. **Keep parity.** Well-typed programs agree across VM, reference interpreter
   (`tools/reference/refinterp.py`), and native backend; update all three with
   conformance tests (`make test`).
5. **Determinism and agent ergonomics.** Every command/flag/output has
   deterministic `schema_version: 1` JSON where documented; no timestamps,
   absolute temp paths, randomness, or hidden config; check modes never mutate.
6. **Simplicity and security.** Respect keyword/grammar/builtin/diagnostic
   budgets; no shell invocation (argv-only exec); bounded untrusted input with
   registered limits; `-Werror` builds and sanitizers stay clean.
7. **Bootstrap parity.** If you change syntax/semantics, update host and
   `bootstrap/` (or explicitly document a subset/deferred row in
   `spec/bootstrap.md` + `docs/internals/selfhosting-guide.md`), then run
   `make bootstrap selfhost-test`.

## Where changes go

| Change | Files / gate areas | Skill |
|---|---|---|
| Syntax/grammar/tokens | `spec/01-lexical.md`, `spec/02-grammar.md`, `grammar/grammar.ebnf`, `src/lexer/`, `src/parser/`, tests | `spec-and-grammar`, `lexer-and-parser` |
| Type rules/name resolution | `src/sema/`, `spec/03-types.md`, conformance | `type-system` |
| Ownership/memory/arrays | `src/sema/`, `spec/07-memory.md` | `ownership-and-memory-model` |
| IR/bytecode/optimizer | `src/ir/`, bytecode version, goldens | `ir-and-bytecode`, `optimizer-and-benchmarks` |
| Native codegen/runtime/FFI | `src/codegen/`, `src/runtime/`, `spec/runtime.md`, `spec/ffi.md` | `native-codegen`, `runtime-and-ffi` |
| Diagnostics/traps/warnings | `src/common/diag.c`, `src/parser|sema`, `spec/diagnostics.md`, `docs/reference/errors.md`, conformance | `diagnostics-and-errors` |
| CLI/build/cache/packages | `src/driver/`, `src/tools/pkg.c`, `spec/packages.md`, `spec/tooling.md` | `cli-and-build-system`, `package-manager` |
| Stdlib | `stdlib/`, generated `docs/reference/stdlib/`, `aegir doc build`, doc tests | `stdlib-design` |
| Tools (fmt/lint/fix/doc/test/lsp/bench) | `src/tools/`, `spec/tooling.md`, `tests/tools|agent` | `formatter-and-lint`, `lsp-and-editors`, `agent-ergonomics` |
| Compatibility/migration | `docs/reference/stability.md`, `spec/compatibility.md`, `tests/compat/`, migration guides | `compatibility-and-migration` |
| Bootstrap/self-hosting | `bootstrap/`, `scripts/bootstrap-build.sh`, `scripts/stage0-hash.sh`, `tests/bootstrap/`, `spec/bootstrap.md` | `bootstrap-and-self-hosting` |
| Docs/process/CI | `docs/`, `README.md`, `CONTRIBUTING.md`, `.github/`, `scripts/ci-local.sh`, `Makefile` | `language-docs`, `ci-and-release`, `contribution-and-community` |

## Adding a feature / diagnostic / bug fix

* **Feature:** RFC if non-trivial (`docs/rfcs/`, `simplicity-guard` review) →
  update `spec/`, grammar, `spec/features.toml`, budgets if needed →
  diagnostics registry/docs → reference interpreter + conformance tests →
  compiler stages (host and bootstrap subset or documented deferral) →
  parity/verify/bench gates → docs/migration/CHANGELOG → `make gate` (and
  `make bootstrap selfhost-test` when bootstrap-affecting).
* **Diagnostic:** add `E####`/`R####`/`W####` to `src/common/diag.c` (or
  lint registry), `spec/diagnostics.md`, anchor + tested fix in
  `docs/reference/errors.md`, feature row `diag.<CODE>`, conformance fixture
  (`tests/conformance/...`), `tests/run-tests.sh` base message for E/R codes,
  reference interpreter parity; run `make mutation` when adding or changing
  directives/traps/diagnostics; update `spec/budgets.toml` with justification.
* **Bug:** reproduce with a failing conformance/tool test first, fix the root
  cause, run the affected gate, and record a lesson in
  `.agents/skills/learn-from-mistakes/lessons.md` if the process missed it.
* **Stdlib API:** doc comment block (`//`, `@param`, `@returns`, `@example`,
  `@panics`/`@cost` as needed, `Stability:`), contracts where appropriate,
  `aegir doc build`, doc tests, `tests/stdlib`; deprecated items need
  `@deprecated <since> <replacement>` and `W0200` coverage.
* **Benchmark/example:** add under `benchmarks/<name>/` or
  `examples/{tour,apps,patterns,solutions}/` with verified expected output,
  run `make bench`/`tests/examples`.
* **Migration:** follow `spec/compatibility.md` §20 and
  `docs/guide/migration/README.md`: stability note, deprecation or removal
  diagnostic, `aegir fix` rule when mechanical, compat corpus fixture, guide,
  CHANGELOG Breaking link.
* **Release:** follow `docs/internals/release-process.md`; `scripts/release.sh
  --dry-run` must pass.

## Review checklist

- [ ] Scope matches the issue/RFC; no unrelated drive-bys; simplicity budget
      and `docs/internals/design-review.md` considered.
- [ ] Spec/grammar/features/diagnostics/docs/tests/CHANGELOG updated together.
- [ ] New diagnostics registered with docs anchors, fix examples, and golden
      diagnostic tests; no ad-hoc codes/messages.
- [ ] Tests cover the behavior (conformance/differential/property/fuzz/tool as
      applicable); bug fix has a failing-before test; goldens updated via
      script and reviewed.
- [ ] Contracts/runtime checks or waivers recorded; no unsupported `unchecked`.
- [ ] `make gate` run on the final tree and output read; CI green.
- [ ] Determinism/JSON schemas, budgets, cache/`--no-cache`, and failure limits
      preserved or updated with tests.
- [ ] Docs/migrations/stdlib reference regenerated and doc-tested; no unfinished markers.
- [ ] Bootstrap parity/fixpoint checked when syntax/semantics/runtime change.

## AI/agent contributors

Automated and AI-assisted contributions are welcome under the same rules:
read the relevant skills and lessons registry first, use the machine-readable
`--json` modes and `make gate`, never fabricate verification or skip checks,
keep diffs minimal, add regression tests, and follow the PR template. Disclose
substantial automated generation in the PR description.

## Labels, triage, and community

Use labels `bug`, `spec-change`, `needs-rfc`, `stdlib`, `docs`,
`good first issue`, `question`, `security` (do not file public issues for
vulnerabilities; use [SECURITY.md](SECURITY.md)). Issues need the version
(`aegir version --json`), OS/arch, minimal repro, expected/actual, and gate
output. Feature requests should answer the simplicity-guard questions in the
template. Process is described in
[`docs/internals/contributing-guide.md`](docs/internals/contributing-guide.md),
[`docs/internals/design-review.md`](docs/internals/design-review.md), and
[`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md). Release communication follows
[`docs/internals/release-process.md`](docs/internals/release-process.md).

## Code style

Follow existing C11 style in `src/` (explicit sizes, checked arithmetic, no
VLAs, no implicit conversions under `-Wconversion`, static/dynamic helpers).
Prefer boring deterministic code and small pure helpers. Do not introduce
shell invocations; use `fork`/`execvp` with explicit argv. Keep generated C free
of user-controlled identifier injection (mangle names, emit strings as byte
arrays).
