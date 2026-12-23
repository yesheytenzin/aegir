# Contributor guide: where changes go and a tested first change

This guide is the deep companion to [`CONTRIBUTING.md`](../../CONTRIBUTING.md).
It explains how to make each common kind of change without breaking spec,
conformance, determinism, or bootstrap parity. The "first change" walkthrough
below is executed on a clean temporary copy by
`tests/onboarding/run_onboarding_test.sh` (`make onboarding-test`).

## Change-type outlines

### Add or change syntax/semantics
1. Read `spec-and-grammar`, `lexer-and-parser`, `simplicity-guard`, and the
   relevant skill. Decide whether an RFC is required (`docs/rfcs/`).
2. Update `spec/01-lexical.md`/`spec/02-grammar.md`/`spec/03-04-05-06` and
   `grammar/grammar.ebnf`; add a feature row in `spec/features.toml` with spec
   sections and conformance test paths; justify budget changes in
   `spec/budgets.toml`.
3. Add/update diagnostics in `src/common/diag.h/.c`, `spec/diagnostics.md`,
   `docs/reference/errors.md` (anchor + fix example), `tests/run-tests.sh`
   base message, and `tools/reference/refinterp.py` (`DIAG_BASE` + typing).
4. Implement in `src/lexer`, `src/parser`, `src/sema`, `src/ir`, `src/codegen`,
   `src/vm`/`src/runtime` as needed; keep `tests/conformance/**` self-describing
   and add cases for success, diagnostics (`// expect-error`), traps, and
   edge cases.
5. Update `bootstrap/` if the construct is in the bootstrap subset (or update
   `spec/bootstrap.md` §19 and `docs/internals/selfhosting-guide.md` if it is
   explicitly deferred). Run `make bootstrap selfhost-test`.
6. Update docs (`docs/reference/language.md`, guide, migration note if
   user-visible), `CHANGELOG.md`, and run `make gate`.

### Add a diagnostic/warning/trap
* Compile error/trap: `DiagCode`/base message in `src/common/diag.*`,
  `spec/diagnostics.md` registry row, `docs/reference/errors.md` anchor with
  triggering + fixed example, feature row `diag.<CODE>` naming the conformance
  fixture, `tests/run-tests.sh` `base_message`, reference interpreter parity.
* Lint warning: add code to `src/tools/lint.c` `LINT_CODES`, rule + structured
  fix if safe, `spec/diagnostics.md` §09.6, docs anchor, feature row, fixture
  under `tests/conformance/lint/` with `// expect-lint: W####`, tool tests for
  JSON and `--fix`/`aegir fix`.
* Update `spec/budgets.toml` and run `make spec-check`.

### Add a tool/CLI flag or JSON field
Update the command parser in `src/tools/` or `src/driver/driver.c`,
`spec/tooling.md` §17, `docs/reference/cli.md`, `tests/tools/run_tool_tests.sh`,
and `tests/agent/run_agent_tests.py` where determinism/schema matters. Every
`--json` output stays deterministic and versioned (`schema_version: 1`);
human diagnostics go to stderr; check modes never mutate; unknown flags get
suggestions. Keep `tests/golden/cli_help.txt` in sync via `aegir --help`.

### Change the standard library
Use `//` doc blocks with `@module`, summary, `@param`, `@returns`, `@example`
(fenced `agr` with `// expect:`), `@panics`/`@cost`, and `Stability:`. Run
`build/release/aegir doc build` to regenerate `docs/reference/stdlib/`, then
`aegir doc --check`, `aegir test --docs`, `aegir test tests/stdlib`, and
`tools/docs/check_stdlib_dag.py`. Deprecations need
`@deprecated <since> <replacement>` (emits `W0200` and feeds `aegir fix`).

### Change bootstrap/self-hosting
Follow [`docs/internals/selfhosting-guide.md`](selfhosting-guide.md): spec and
host conformance first, then update `bootstrap/` within the subset (or amend
the documented subset), verify `make stage0 stage1 stage2 fixpoint
selfhost-test`, and keep stage1/stage2/stage3 emission byte-identical.

## First change walkthrough (tested)

This exact walkthrough is run in a clean copy by
`tests/onboarding/run_onboarding_test.sh`:

```sh
# 1. Build the compiler
make CONFIG=debug -j"$(nproc)"

# 2. Run a trivial conformance test
build/debug/aegir test tests/conformance/syntax/hello.agr

# 3. Add a conformance test (new file under tests/conformance/m5/)
mkdir -p tests/conformance/m5
cat > tests/conformance/m5/onboarding_hello.agr <<'AGR'
// test: onboarding first change
// expect: onboarding ok
i32 main() {
    print_str("onboarding ok");
    print_nl();
    return 0;
}
AGR

# 4. Register it in the feature matrix (append an accepted row)
cat >> spec/features.toml <<'TOML'

[[feature]]
id = "walkthrough.onboarding"
summary = "Onboarding walkthrough fixture (documented first change)"
spec = ["00.8"]
grammar_rules = []
tests = ["tests/conformance/m5/onboarding_hello.agr"]
status = "accepted"
TOML

# 5. Run the new test and the spec lockstep gate
build/debug/aegir test tests/conformance/m5/onboarding_hello.agr
make CONFIG=debug spec-check

# 6. Check docs links
scripts/check-docs.sh
```

Why this works: `spec-check` requires every `tests/conformance/**/*.agr` file
to be referenced by an accepted feature row whose `spec` sections exist and
whose `tests` paths exist. The new test's `// expect:` directive is consumed by
both `aegir test` and `tests/run-tests.sh`. For a real diagnostic change,
continue with the diagnostic checklist above; `make gate` is the final gate.

## Finding your way around

* Compiler pipeline: `src/lexer` → `src/parser` → `src/sema` → `src/ir` →
  `src/codegen` (C) / `src/vm` (dev VM) / `src/runtime` (`librt`).
* Tools share the public front end (`src/driver/frontend.h`) and diagnostics
  (`src/common/diag.c`): `src/tools/{fmt,lint,doc,testcmd,lsp,pkg}.c`.
* Tests: `tests/conformance/` (runner `tests/run-tests.sh` and `aegir test`),
  `tests/tools/`, `tests/lsp/`, `tests/verify/`, `tests/security/`,
  `tests/mutation/`, `tests/debug/`, `tests/compat/`, `tests/bootstrap/`,
  `tests/agent/`, `tests/onboarding/`.
* Spec/feature matrix: `spec/features.toml`; always run
  `make spec-check` after adding a test or grammar production.
