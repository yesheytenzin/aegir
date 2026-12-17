---
name: test-and-conformance-harness
description: Build and maintain the test harness for a new language — self-describing conformance tests, expected diagnostics/output annotations, golden snapshot workflow, differential runs across reference interpreter/dev VM/release backend, feature-matrix coverage, and `lang test` runner semantics. Use when adding tests, running tests, updating goldens, or changing how tests declare expectations.
license: MIT
---

# Test and Conformance Harness

One command (`lang test`) must be able to prove the implementation matches the spec and the reference interpreter. Tests are self-describing files, not entries added to a code manifest; adding a test means adding a file.

## Conformance test format

A conformance file is a language program plus header comment directives (line comments, parsed before first non-comment token):

```lang
// test: <optional short name>
// args: --flag value
// stdin: (optional literal or omitted; newline-terminated as written)
// expect-exit: 0            (default 0; optional)
// expect: hello             (each line of expected stdout, in order)
// expect-error: E0123       (compile/type diagnostic code that MUST appear; file invalid)
// expect-error-span: 3:5-3:9 (optional primary span check)
// expect-stderr: ...        (for runtime stderr, e.g. trap message)
// verify: proved | runtime | failed   (optional, for contracts)
// output-file: <path>       (optional, for tool tests) -- prefer stdout
func main() { ... }
```

- **Runner (`tests/run-tests.sh` or built-in `lang test`)** discovers files by directory area: `tests/conformance/{syntax,types,semantics,runtime,stdlib,diagnostics,memory,concurrency,contracts}/`. Filters (`-run regex`, subdir) exist; default runs all.
- **Execution:** for valid programs, run through **reference interpreter** (if available), **dev VM**, and **release native backend**; compare stdout/stderr/exit code across all three; any divergence fails and prints a side-by-side diff. Valid `expect` lines compare stdout exactly (after trimming one trailing newline); optional `expect-stderr-contains` for unstable runtime addresses; `expect-error` requires compile failure with that registered code (and `--json` diagnostic checked); invalid programs are not executed.
- **No silent skips:** missing toolchain/backend → explicit skip message + nonzero unless `--allow-skip`; tests under `tests/conformance/` cannot be skipped by default in CI.
- **Golden snapshots** (`tests/golden/{ast,ir,bytecode,c,diagnostics}/`): updated only via `lang test --update-goldens`/`scripts/update-goldens.sh`, which prints every diff; CI fails on stale goldens (`git diff --exit-code` after update or `lang test --check-goldens`). Goldens are reviewed like code; test names mirror conformance paths.
- **Contract/verification annotations:** `// verify: proved` requires `lang verify --json` result proves the clause(s) in the file; `runtime`/`failed` correspond to reported status. CI cross-checks the table.
- **Feature matrix coverage:** `spec/features.toml` rows name tests; `lang spec-check` fails on missing test files, uncovered diagnostic codes, grammar productions without tests, or expected test annotations that don't exist. Also enforce minimum: every directory-area exists and has at least one "hello" test.
- **Regression rule:** every bug fix adds a test that fails before the fix (verify by reasoning/copy or running) and passes after; bug reports include the conformance file in the change.

## Other test layers (orchestrated by the same runner/CI)

| Layer | Location | What it checks |
|---|---|---|
| Unit (host C) | `tests/unit/` | Lexer/parser/typechecker/IR/runtime helpers via C test harness (CTest/TAP/simple assert runner), ASan/UBSan |
| Differential | `tests/differential/` (or runner flag) | Ref interpreter vs dev VM vs release C backend on all conformance programs + generated programs |
| Property | `tests/properties/` | Generated well-typed programs: progress, preservation, determinism (`fuzzing-and-property-tests`) |
| Fuzzing | `tests/fuzz/` | Lexer/parser/typechecker/verifier/bytecode loader; short runs in CI, long runs scheduled |
| Tools/CLI | `tests/tools/` | CLI flags, fmt idempotence, LSP, doc tests, spec-check, build cache/parallel determinism |
| Benchmarks | `benchmarks/` + `lang bench` | Runtime vs C/Rust baselines, compile-time budgets (`optimizer-and-benchmarks`) |

## Runner implementation rules

- Runner is deterministic and parallel-safe: each test gets isolated temp dir (never writes in repo except golden/tmp); output interleaving prevented (buffer per test, print summary in stable order). Timeouts per test (e.g. 10s) kill children (`SIGKILL` after `SIGTERM`), report timeout as failure with test path. No network.
- Exit status: 0 all pass; 1 failures; usage errors 2. Summary line: `N pass, M fail, K skip, T s`. `--json` machine summary (test name, status, diff, duration).
- **`lang test --docs`** runs doc-tested blocks from `language-docs` through the same execution/reporting path.
- Runner itself is tested: fixture tests for pass/fail/timeout/skip/diff formatting/golden update; ASan/UBSan build of test binaries in CI config (`CONFIG=asan`).
- Cache/incremental: test binaries built by the same build system; `lang test` should not recompile unrelated packages; test temp dirs cleaned up; never rely on wall-clock timings for correctness (bench separate).

## CI wiring

- Every push: `lang test` (debug + asan config), `lang verify`, `lang spec-check`, doc tests, CLI tests, short fuzz smoke, `lang bench --check` on release build; tasks matrix can run in parallel with per-config artifacts.
- Nightly: full fuzz/property/mutation/TSan suite; benchmark trend recorded.
- Failure artifacts: print failing test path + diff; in CI, upload build logs and golden diffs. Any flaky test is a bug: retries mask problems; add determinism fixes or quarantine with an issue link (never silently).

## Checklist

- [ ] New test: correct directives, runner area placed, runs in ref/dev/release where applicable, expected output exact (no trailing-space ambiguity).
- [ ] Invalid programs target registered codes + span checks; cascades don't break expect-error matching (runner accepts multiple codes? define exact matching = at least expected code + no cascade? spec it and test it).
- [ ] New goldens updated via script, diff reviewed; CI golden check passes.
- [ ] Feature matrix + diagnostic coverage updated; `lang spec-check` green.
- [ ] Timeouts/child cleanup/parallel isolation tested; runner unit-tested for new directive.
- [ ] Bug fix includes a failing-before/passing-after test; lesson recorded per `learn-from-mistakes` if process failed.
