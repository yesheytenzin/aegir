# Agent ergonomics and evaluation harness

Aegir's tooling is designed for both humans and automated agents: every
important operation is machine-readable, deterministic, bounded, explicit, and
checkable with one command. Normative requirements are in `spec/tooling.md`
§17.8 and the `agent-ergonomics` skill.

## Contract summary

* **One gate:** `make gate` (invokes `scripts/ci-local.sh`, mirrored by CI).
  Every check is offline and deterministic.
* **Versioned JSON:** commands with `--json` write one `schema_version: 1`
  object to stdout; human text/diagnostics/timings go to stderr; exit codes are
  0 success, 1 failure, 2 usage/environment, 101 runtime trap. Repeated runs,
  parallel runs, clean caches, and `--no-cache` produce identical bytes; no
  timestamps, absolute temp paths, locale dependence, or random ids.
* **Uniform diagnostics:** `{"severity","code","message","spans":[{"file",
  "start","end","line","col","endLine","endCol"}],"notes":[],"help",
  "fix"?}` shared by check/build/run/verify/lint/fix/fmt parse errors; lint
  adds structured `fix:{start,end,text}`; fixed code compiles and is
  behavior-preserving.
* **Safe checks:** `--check`/dry-run modes never mutate; `aegir fix` preflights
  all inputs so errors never cause partial writes; atomic temp+rename writes;
  test timeouts kill children; unknown commands/flags suggest near matches.
* **`aegir run --json`:** returns a deterministic envelope with captured
  `stdout`/`stderr`, `exit_code`, `trapped`, `ok`, and empty `diagnostics` on
  success; compile errors use the diagnostics object.
* **Bootstrap:** `make bootstrap selfhost-test` is deterministic, offline,
  pinned, and verifies fixpoint equality and subset parity.

## Evaluation harness

`tests/agent/run_agent_tests.py` (`make agent-test`) is a deterministic,
offline suite (no live LLM calls) of scenarios derived from real agent failure
modes:

| Scenario | What it measures |
|---|---|
| `gate-command` | single documented gate mirrored in README/CONTRIBUTING/CI |
| `version-json-schema` | versioned JSON, exact version, deterministic bytes |
| `uniform-diagnostics` | schema fields, byte/line spans, help, stable ordering |
| `run-json-deterministic` | run envelope captures output identically VM/native |
| `lint-json-uniform` / `fix-check-nonmutating` | diagnostics + fix metadata; dry-run never mutates |
| `fix-applies` / `fix-idempotent-compiles` | codemod applies atomically, compiles, is idempotent |
| `fix-preflight-safe` | parse error skips safely with no partial file edits |
| `check-modes-nonmutating` | check/fmt/lint/fix --check leave files untouched |
| `unknown-suggestions` | near-miss command/flag suggestions with exit 2 |
| `emit-deterministic` | repeated `--emit=c`/`--emit=ir` bytes identical |
| `cache-no-cache-equivalence` | cache hit/miss/`--no-cache` binaries identical |
| `bounded-test-timeout` | per-test timeout kills child and reports JSON reason |
| `complexity-report` | machine-readable complexity inventory within budgets |
| `lessons-coverage` | active lessons in `learn-from-mistakes/lessons.md` are mapped to checks/process |

## Improving agent outcomes

When a model or contributor hits a repeated mistake, turn it into a durable
artifact rather than a prompt tweak: add a diagnostic/fix, a deterministic
test, a JSON field, a docs checklist item, or a lesson entry in
`.agents/skills/learn-from-mistakes/lessons.md`. Add a scenario to
`tests/agent/run_agent_tests.py` when the failure mode is tool-visible so the
gate measures the improvement.
