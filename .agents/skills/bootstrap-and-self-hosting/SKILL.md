---
name: bootstrap-and-self-hosting
description: Bootstrap and self-host a new language — stage0 host compiler and stage1/stage2 compiled by the language, isolated build trees, fixpoint equality tests, dual stdlib compilation, bootstrap source layout, and host-compiler retirement criteria. Use when starting self-hosting, adding a bootstrap lane, or making the language compile its own compiler/stdlib.
license: MIT
---

# Bootstrap and Self-Hosting

Self-hosting means the language compiler is written in the language and can rebuild itself from `stage0` (host-compiled) to `stage1` (compiled by stage0) and `stage2` (compiled by stage1). Do this only after conformance is strong and the gate is automated: a self-hosted compiler without the verification gate multiplies bugs.

## Stage model and layout

```text
src/            # host-language compiler (stage0 source) — kept until retirement
bootstrap/      # compiler written in the language itself (lexer/parser/sema/ir/codegen/main)
  <files>.agr   # same package/module structure as src/ stages; may share a common driver
build/<config>/
  stage0/       # artifacts built from src/ by host (or pre-built stage0 binary)
  stage1/       # artifacts built from bootstrap/ using stage0
  stage2/       # artifacts built from bootstrap/ using stage1
```

- **Build lanes are independent and ordered:** `stage0` depends on host C compiler and `src/`; `stage1` depends on `stage0` + `bootstrap/` + `stdlib/`; `stage2` depends on `stage1` + `bootstrap/`. Directory separation guarantees no cross-contamination (`makefile` conventions: per-stage object trees, dependency tracking, parallel-safe, `.DELETE_ON_ERROR`). Cache keys include stage/compiler binary hash.
- **`stage0` is the currently shipping language version** (from the repo's host build or a pinned release binary via `bootstrap/stage0/` version file + checksum). Upgrade policy: bump stage0 deliberately, rebuild stage1/2, record in `docs/internals/bootstrap.md`. No network downloads during build by default; a `fetch-stage0` script with pinned hash may exist.
- **`bootstrap/` source** is structured like a normal package(s) — one module per compiler stage, used by stage1+; no compiler-private C helpers except runtime primitives; same diagnostics registry and message tests as the host compiler (shared `spec/diagnostics.md` codes; exact message wording parity or documented tolerated differences with golden tests).
- **Dual stdlib compilation:** during bootstrap, `stdlib/` is compiled by both the host compiler and the self-hosted compiler; both must pass the stdlib tests. Any feature used in `bootstrap/` or `stdlib/` must be implemented in the bootstrap compiler (the "self-hosting subset" is enforced in CI — no accidental dependency on unimplemented host-only features).

## Fixpoint and parity gates

- **Fixpoint test (stage1 vs stage2):** outputs of compiling `bootstrap/` with stage1 and stage2 must be byte-identical where the pipeline is deterministic (`--emit=c|ir|bytecode`, binaries with reproducible flags) or semantically identical otherwise (documented nondeterminism must be eliminated first). `stage2 == stage3` equality is the canonical proof of a stable compiler. Goldens: stage1 emitted output snapshots checked when equality fails for diagnosis; a diff is a bug (fix nondeterminism or compiler bug), never "accept new golden" blindly.
- **Parity with reference interpreter and host compiler:** run the full conformance suite, differential tests, property tests, and `lang verify` outputs with stage1 and stage2 binaries; diagnostics (codes, spans) and contract obligations status must match host compiler unless an accepted RFC changes them (update spec/tests in the same change).
- **Self-hosted compiler passes the verification gate** (`language-blueprint`): debug/release self-built compiler passes `lang test`, `lang verify` (including proof obligations in bootstrap/ where required), `lang bench --check` compile-time budget (self-hosted compile speed must stay near the host compiler; regressions tracked), ASan/UBSan configs for host binaries and dev/language-level tests.
- **Bootstrap reproducibility:** building from the same repo + pinned stage0 yields identical stage1/stage2 artifacts (reproducible flags, no timestamps/absolute paths/random names — per `cli-and-build-system`). Release tarballs include stage0 binary + source + checksums; a from-source bootstrap path documented in `docs/internals/bootstrap.md` and tested in CI (`stage0 → stage1 → stage2`, no network).
- **Host compiler retirement criteria:** all language features in `spec/`/`features.toml` are stabilized in the self-hosted compiler; stdlib/tests/tools (fmt/lint/lsp as applicable) pass with stage1/2; bootstrap reproducible from pinned stage0 with no host code; two consecutive releases built only by self-hosted compiler; rollback plan (previous stage0 binary + tag) documented. After retirement, keep `bootstrap/` as the compiler source of record; `src/` removed or archived in a git tag; build docs updated (make targets and CI run the bootstrap pipeline).

## Tooling and docs

- `make bootstrap` / `make selfhost-test` targets (via `makefile` patterns) plus CI jobs: `stage0→stage1→stage2`, fixpoint compare, conformance with stage1/2, startup/bench timing. Local dev: `make stage1` for fast iteration using changed bootstrap files (cache per stage).
- Documentation: `docs/internals/bootstrap.md` (stage graph, pinning/upgrades, fixpoint test, failure diagnosis, retirement criteria), `docs/internals/selfhosting-guide.md` ("how to add a feature to the bootstrap compiler — spec/tests first, host and bootstrap both green"), `CHANGELOG` notes on boostrap milestones.
- Debugging bootstrap failures: `--emit`/`-v` on both stages, minimal repro extraction, bisect stage commits, golden emitted diff, compare diagnostics from host vs self-hosted; keep the reference interpreter available as semantic oracle.

## Checklist

- [ ] `spec/` + `features.toml` mark self-hosting subset; every feature used in `bootstrap/` has conformance tests and parity in both compilers.
- [ ] Stage build lanes isolated (`build/<config>/stageN/`), cache keys include stage/compiler hash, parallel-safe, pinned stage0 hash.
- [ ] Fixpoint compare in CI (stage1 vs stage2 byte/semantic equality); nondeterminism eliminated or explained with bug fixed.
- [ ] Full gate (test/verify/spec-check/docs/bench) runs against stage1 and stage2; host-vs-self-hosted diagnostics parity goldens.
- [ ] Reproducible bootstrap from pinned stage0 offline; release bootstrap tarballs verified; retirement criteria tracked.
- [ ] Bootstrap docs + debugging guide updated; `bootstrap/` code follows `c-best-practices` equivalents for the language (ownership/unchecked waivers/proofs recorded).
