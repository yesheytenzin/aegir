---
name: contribution-and-community
description: Set up contribution guides, review checklists, RFC/issue/PR templates, and community process for a new language — CONTRIBUTING, "how to add a syntax feature/type rule/backend" guides, code review checklist tied to gates, onboarding, and release communication. Use when writing or updating CONTRIBUTING/CODE_OF_CONDUCT/templates, reviewing a PR, onboarding contributors, or documenting how to make changes to the compiler/stdlib.
---

# Contribution and Community Process

A language project scales only if a new contributor (human or AI agent) can find where a change goes, make it, and know whether it's correct without asking. Document the path once, make CI enforce it, and keep the checklists short and linked to the skills that define the details.

## Files to maintain

```text
CONTRIBUTING.md            # start here: setup, build, gate, workflow, where things live
CODE_OF_CONDUCT.md         # Contributor Covenant or equivalent
README.md                  # links CONTRIBUTING, docs, layout, license
.github/
  ISSUE_TEMPLATE/bug_report.md      # includes repro, version, `lang --version --json`, expected/actual
  ISSUE_TEMPLATE/feature_request.md # asks problem, alternatives, simplicity-guard questions
  PULL_REQUEST_TEMPLATE.md          # checklist: spec/tests/docs/changelog/gate run
  CODEOWNERS / labels docs (in CONTRIBUTING)
docs/internals/
  contributing-guide.md   # deep guide by change type (links below)
  release-process.md      # from ci-and-release
  design-review.md        # simplicity-guard checklist + RFC pointers
SECURITY.md                # security-and-threat-model
docs/rfcs/0000-template.md # language-docs
```

## `CONTRIBUTING.md` contents (keep it scannable, < ~200 lines)

1. **Quick start:** clone, prerequisites (host C compiler, make, python optional for scripts, Z3 for verify), `make debug && make test`, `make gate`/`make ci-local` (mirrors CI), where build artifacts go. Exact copy-pasteable commands verified in CI/docs.
2. **Non-negotiable rules:** run the gate on the final tree; every behavior change = spec+grammar+tests+docs+CHANGELOG; no unregistered diagnostic codes; no `unchecked` without proof/invariant; no `|| true`/skipped checks; no editing generated files; read `learn-from-mistakes/lessons.md`.
3. **Where changes go (table):** syntax/grammar → `spec/`, `grammar/`, `src/lexer|parser/` (`spec-and-grammar`, `lexer-and-parser`); type rules → `src/sema/` (`type-system`); memory/ownership → `src/sema/`+`spec/memory.md` (`ownership-and-memory-model`); IR → `src/ir/` (`ir-and-bytecode`); codegen → `src/codegen/` (`native-codegen`); runtime/FFI → `src/runtime/` (`runtime-and-ffi`); diagnostics → `spec/diagnostics.md` (`diagnostics-and-errors`); CLI/build → `src/driver/` (`cli-and-build-system`); stdlib → `stdlib/` (`stdlib-design`); tooling/editor → `tools/`, `editors/`; tests → `tests/`; docs → `docs/`, `spec/`; CI/release → `.github/`, `scripts/` (`ci-and-release`); layout/dirs → `language-project-layout`.
4. **How to add a feature (checklist):** RFC if non-trivial (`simplicity-guard` review, accepted) → spec/grammar/features.toml → diagnostics registry → reference interpreter + conformance tests → compiler stages (host, then bootstrap if self-hosting) → dev/release parity + verification (`contracts-and-proofs`) → docs (reference/guide/CHANGELOG) → gate green → bootstrap fixpoint if applicable. Each step links the skill.
5. **How to fix a bug:** reproduce with failing conformance test first → fix → run gate → add lesson if process failed.
6. **How to add/change a stdlib API / benchmark / example / RFC / release** — short pointer to the corresponding skill and checklist.
7. **Review standards:** PR size guidance (one logical change = feature+spec+tests+docs), commit/PR message expectations (what/why, gate output), review checklist (below), response time/process labels (`good first issue`, `needs-rfc`, `needs-tests`, `question`), how to request design feedback (RFC discussions issue).
8. **AI/agent contributors:** allowed; must follow `.agents/skills/`, run gates, never fake/skip verification, record lessons, keep diffs minimal, disclose automated generation policy for contributions? Keep to practical rules (no policy essays).

## Review checklist (used in PR template and reviews)

- [ ] Scope matches issue/RFC; no drive-by unrelated changes; `simplicity-guard` considered for new syntax/API/flags.
- [ ] Spec/grammar/features.toml updated first or together; feature matrix row complete (if language feature).
- [ ] Diagnostics registered with docs anchors and golden tests; no ad-hoc codes/messages.
- [ ] Tests: conformance/differential/property/fuzz as applicable; bug fix has failing-before test; goldens updated via script and reviewed.
- [ ] Verification/proofs: runtime contracts/tests or proof obligations/waivers recorded; no unsupported `unchecked`.
- [ ] Gate run on final tree and output read: `lang verify && lang test && lang bench --check && lang docs --check && lang fmt --check && lang lint && lang spec-check` (or `make gate`); CI green.
- [ ] Runtime/compile-time budgets not regressed (or justified); no hidden alloc/copy/lock/GC; determinism tests pass.
- [ ] Docs (`docs/reference`, guide, stdlib README, `CHANGELOG`, migration if breaking) updated and doc-tested.
- [ ] Bootstrap parity/fixpoint green if applicable; layout/files in right place per `language-project-layout`.
- [ ] Lessons learned recorded (`learn-from-mistakes`) if review found a repeated/process failure; no TODO/TBD left.

## Issue triage and community hygiene

- Templates include required fields: version (`lang --version --json`), OS/arch, minimal repro file, expected/actual, gate output; label scheme documented in CONTRIBUTING (`bug`, `spec-change`, `needs-rfc`, `stdlib`, `docs`, `good first issue`, `security` -> SECURITY.md path). Bug reports with crash/miscompile invite a conformance file.
- Milestones follow the blueprint work order (spec/parser → types/memory → IR/codegen/runtime/bench → proofs/gate → stdlib/tools/bootstrap); `ROADMAP.md` (`.agents/skills/ROADMAP.md`) kept in sync or a public roadmap doc links it.
- Code of conduct standard; enforcement contact in SECURITY/COC; no private info in issues.
- Release communication (`ci-and-release`): changelog excerpt, migration command, docs link, contributor thanks; deprecation announcements ahead of removals.
- **Onboarding smoke test:** a new contributor (or agent) with only the repo and README should be able to build, run tests, and add a trivial diagnostic+test within a documented walkthrough (`docs/internals/contributing-guide.md` includes a "first change" tutorial actually tested in CI on a clean checkout). If the guide is wrong, fix it in the same PR that discovers it.
- Keep `CONTRIBUTING.md` links valid (link checker covers it per `language-docs`) and commands exercised by CI (`make gate` target).

## Checklist

- [ ] CONTRIBUTING quick start commands verified from clean checkout; gate command matches CI and definition of done.
- [ ] Change-type table/skills links current; "add feature" checklist matches `spec-and-grammar` + `language-blueprint` order.
- [ ] PR/issue templates present with gate + spec/test/docs/changelog checkboxes; every checkbox backed by a real CI gate or script.
- [ ] Review checklist updated when process/gates change; lessons registry referenced and updated on repeated failures.
- [ ] `SECURITY.md`, `CODE_OF_CONDUCT.md`, labels, RFC template, release process linked; link checker passes.
- [ ] Onboarding "first change" walkthrough exists and stays tested; new contributors' blockers turned into doc/checklist fixes.
