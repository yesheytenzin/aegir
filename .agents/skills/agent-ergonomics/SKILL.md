---
name: agent-ergonomics
description: Design the language and toolchain so AI agents and automation make fewer mistakes — machine-readable JSON diagnostics, deterministic behavior, unambiguous spans/fixes, small grammar, verifiable contracts, single-command gates, and no hidden state. Use when shaping agent-facing CLI/JSON outputs, error messages/fixes, project workflows, or reviewing whether an agent can reliably edit/verify this language project.
license: MIT
---

# Agent Ergonomics

An agent cannot see a GUI, guess at hidden state, or read minds. Language and tooling ergonomics for agents mean: **everything important is machine-readable, deterministic, bounded, explicit, and checkable in one command**, and an agent's edit can be verified without a human. Treat this as a first-class design constraint alongside human UX.

## Contract for agent-friendly tooling

- **One gate command per definition of done, with machine output:** `lang lane`/documented sequence (`lang verify && lang test && lang bench --check && lang docs --check && lang lint && lang fmt --check && lang spec-check`) is in `README`/`CONTRIBUTING` and CI; `--json` variants write stable-schema JSON to stdout, human output stderr. Exit codes uniform across commands (0/1/2/101 per `cli-and-build-system`). `make verify`/`make test` top-level target mirrors it so a fresh agent can run the gate from the repo root without memorizing flags.
- **JSON diagnostics schema (versioned):** `{schema_version, diagnostics:[{severity, code, message, spans:[{file,start,end,line,col}], notes, help, fix:{file,start,end,replacement}}]}`; one representation for CLI/LSP/tools (`diagnostics-and-errors`). Every diagnostic has a stable code, exact byte+line spans, and `fix` where mechanically safe (tested to compile); unknown codes cannot be emitted. `lang check --json`, `lang verify --json`, `lang test --json`, `lang bench --json`, `lang lint --json` all follow it.
- **Deterministic outputs everywhere:** identical inputs/flags → identical bytes for diagnostics ordering, build artifacts, IR/bytecode/C emit, cache behavior, formatting, JSON (`cli-and-build-system`, `ir-and-bytecode`, `formatter-and-lint`). No timestamps/absolute paths/random ids/locale-dependent messages/RNG hash iteration in outputs. Tests assert determinism.
- **Fixability by machine:** errors point at source spans; structured fixes are minimal edits; `lang fix` applies them safely; `--check` modes never mutate (except explicit `--fix`/`--update-goldens`). Agents must be able to test a hypothesis with `lang check --json` without side effects on the tree.
- **No hidden state/config:** single-file `lang run` works with no manifest; project behavior depends only on explicit files (`lang.toml`, lock, sources) and flags; env vars are documented and optional; cache cannot change semantics (delete/`--no-cache` → same results). Build never fetches network unless explicitly asked (`--fetch`/`lang fetch`).
- **Bounded failure modes:** all untrusted input paths have limits + registered diagnostics (no infinite loops/OOM/stack overflow) per `security-and-threat-model`; test timeouts always kill children; interrupted builds leave clean state (atomic writes/temp cleanup); `--max-errors` avoids flooding context; errors suppress cascades (`diagnostics-and-errors`).
- **Recoverable/complete output:** long outputs support filtering (`-q`, `--json`, `--no-color`), truncation markers, and saved logs; tool help (`--help`) lists all flags/subcommands and is snapshot-tested. Run/test commands echo the exact commands they executed in the summary so an agent can reproduce manually.

## Language design that reduces agent mistakes

- **Small orthogonal grammar, one way to do things, no hidden control flow, no macros/metaprogramming, local inference only, explicit errors/allocations/cost** (`simplicity-guard`, `spec-and-grammar`, `ownership-and-memory-model`). Fewer valid spellings → fewer hallucinated ones; every construct has one canonical form enforced by `fmt`.
- **Explicit cost and traps in the language:** safe code never has UB; traps are defined and code-tagged; `unchecked` requires proof/invariant — an agent cannot silently opt out (`contracts-and-proofs`, `ownership-and-memory-model`).
- **Contracts + `lang verify`:** stories where an agent writes `ensures`/`requires` and the solver checks them; failures show counterexamples; unknown is visible. Combined with the executable spec/reference interpreter (`language-blueprint`), agents get an oracle instead of relying on memory.
- **Type system prevents whole classes of edits from compiling wrong:** no implicit conversions/truthiness/auto-clone; exhaustiveness; moved-value/aliasing errors with dual spans; `#[must_use]`-like ignored Result lint (`formatter-and-lint`).
- **Spec + feature matrix + spec-check:** every feature has a spec section/grammar rule/tests; `lang spec-check` fails if something is undocumented/uncovered so an agent can't invent behavior — it must find a spec/diagnostic code or add one with tests (`spec-and-grammar`).
- **Docs are executable:** doc tests and `docs --check` mean examples an agent copies actually work (`language-docs`).
- **Stable identifiers for everything:** diagnostic codes, grammar production names, feature IDs, obligation IDs, symbol paths, anchors (`errors.md#E0123`) — grep-able, link-able, machine-usable.

## Repository/process ergonomics (for agents working on the compiler)

- **Conventional paths and skills:** repo layout fixed by `language-project-layout`; skill/agent instructions in `.agents/skills/`; `README` has build/test/gate commands in copy-pasteable form; `CONTRIBUTING` has "where do I add a syntax feature/type rule/backend" checklists.
- **Fast feedback loop:** `make debug` incremental, `lang check` <100ms-scale on a file, `lang test -run <area>` filters; build artifacts in `build/<config>`; no global state between runs; tests print failing file + diff + command.
- **Golden update flows are explicit and reviewable:** `--update-goldens` prints diffs; CI fails stale goldens; agents can run and see exactly what changed before committing.
- **Small reviewable commits expected:** gates run locally mirror CI (`ci-and-release`); one feature = spec+grammar+tests+docs+CHANGELOG; lesson registry for repeated failures (`learn-from-mistakes`).
- **Evaluation harness for agent-facing quality:** this project should measure (not assume) how well agents work: keep a suite of tasks/known failure modes (e.g., "write a parser feature and pass gates", "fix a diagnostic"), run it on model/tool updates, and track mistake categories from `lessons.md`; failing tasks become checklist rules, tests, diagnostics, or docs fixes — not just retraining prompts.

## Checklist

- [ ] New command/flag/output: has `--json` (stable schema, versioned), deterministic, documented in `cli.md`, exit codes uniform, `--no-color`/`--json` interplay tested.
- [ ] New diagnostic: stable code, exact spans, `fix` tested when safe, cascades suppressed, docs anchor present (`diagnostics-and-errors`).
- [ ] Output determinism test (run twice/parallel/clean cache) updated for new artifact/tool.
- [ ] No hidden state: env/flags/manifest/cache accounted for; no mutation in check modes; offline by default.
- [ ] Agent gate updated in `README`/CI/local mirror script if definition-of-done changed; MESSAGE says exact commands run.
- [ ] Language/tooling simplification review for new agent confusion paths: alternate spellings, implicit behavior, unobvious errors; addressed or documented.
- [ ] Failure-mode limits + timeout + cleanup tested; truncation/error caps keep context usable.
