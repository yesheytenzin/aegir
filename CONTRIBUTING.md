# Contributing to Aegir

Aegir is a C11 systems language/toolchain with a normatively specified surface,
machine-checkable verification, and a gate-heavy development process. Read
[`spec/00-overview.md`](spec/00-overview.md) and the relevant skill contracts
under `.agents/skills/` before changing syntax or semantics.

## Ground rules

1. **Spec in lockstep.** Syntax/semantics changes update `spec/` (including
   `spec/contracts.md` for M3 contracts), `grammar/grammar.ebnf`,
   `spec/features.toml`, `spec/diagnostics.md` (for new codes/traps),
   `spec/version.md`, docs, and tests in the same change.
2. **No unregistered diagnostics.** Every compile error uses an `E####` code
   with a base message in the registry and a documented fix in
   `docs/reference/errors.md`; runtime traps use registered `R####` codes.
3. **Keep parity.** Well-typed programs must agree across VM, reference
   interpreter, and native backend (stdout bytes, stderr trap report, exit
   code); update `tools/reference/refinterp.py` and conformance tests together.
4. **Simplicity and budgets.** Respect `spec/budgets.toml` (29 keywords,
   grammar productions, builtins, diagnostics, traps). Budget increases need
   explicit justification in the budget file and spec/simplicity-guard review.
5. **Untrusted input discipline.** Bound every new input path, use explicit
   argv (`fork`/`execvp`, never a shell or `system`/`popen`), register limits,
   add boundary/security tests, and audit under ASan/UBSan.
6. **Warnings are errors.** All `src/` and tests compile with `-Werror` in
   debug/release/asan/tsan configs.

## Local workflow

```sh
make CONFIG=debug -j"$(nproc)"      # build
make CONFIG=debug unit              # host unit tests
make CONFIG=debug test              # spec-check + conformance/ref/native + FFI + goldens + properties + verify + security + debug + examples
make verify                         # lang verify suite + example gate
make security                       # adversarial/security suite (+ forbidden-call check)
make CONFIG=release test            # release gate
make CONFIG=asan test               # ASan/UBSan gate
make CONFIG=tsan tsan-test          # concurrency under TSan
make CONFIG=release fuzz            # libFuzzer smoke (clang)
make CONFIG=release bench           # benchmark + compile budget gate
make gate                           # scripts/ci-local.sh; mirrors CI matrix
scripts/release.sh --dry-run        # version consistency + reproducible tarball/checksum
```

CI (`.github/workflows/ci.yml`) calls these same targets/scripts; the local
`scripts/ci-local.sh` runs the full gate sequence. If you add a gate, update
both workflows and `scripts/ci-local.sh`.

## Pull request checklist

- [ ] Spec/grammar/features/diagnostics/docs/tests updated together (or the
      change is purely internal and covered by tests).
- [ ] `make spec-check`, unit tests, and affected conformance/golden tests pass.
- [ ] Debug, release, ASan, and TSan builds pass; no new warnings.
- [ ] Security limits/fuzz/forbidden-call checks pass when touching parsers,
      IR/bytecode, runtime, FFI, verifier, CLI, or scripts.
- [ ] New runtime/trap/JSON/timing behavior has exact output/schema tests.
- [ ] No unfinished markers, stubs, or placeholders; no stray generated files outside `build/`.

## Adding syntax, a diagnostic, or an obligation

* Syntax: update `grammar/grammar.ebnf` and `spec/02-grammar.md`, lexer/parser
  AST and sema, `spec/features.toml` grammar_rules, and conformance tests.
  New keywords require budget review.
* Diagnostic: add `E####` to `src/common/diag.c`, `spec/diagnostics.md`
  (§09.3 base message, summary), `docs/reference/errors.md` anchor + tested fix
  example, feature row `diag.<CODE>`, and a `tests/conformance/diagnostics/`
  invalid program. Runtime traps also need runtime/VM/ref/native parity and
  conformance tests.
* Proof obligation: update `spec/contracts.md` §13, extractor/solver in
  `src/verify/`, obligation tests, mutation/soundness cases, and
  `tests/verify`; update `trusted-core.md`/`unsafe-audit.md` if verifier trust
  changes.
* JSON/diagnostic fields: update `docs/reference/cli.md` schema version and
  tests for deterministic ordering; keep a single diagnostic representation
  with human/JSON renderers.

## Reporting bugs and vulnerabilities

Ordinary bugs: include compiler version (`lang version`), command line, input,
and observed output/exit code. Security vulnerabilities: follow
[`SECURITY.md`](SECURITY.md) and do not open a public issue first.

## Code style

Follow existing C11 style in `src/` (explicit sizes, checked arithmetic,
no VLAs, no implicit conversions under `-Wconversion`, static/dynamic buffer
helpers). Prefer boring, deterministic code and small pure helpers. Do not
introduce shell invocations; use `fork`/`execvp` with explicit argv. Keep
generated C free of user-controlled identifier injection (mangle names, emit
strings as byte arrays).
