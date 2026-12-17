# Lesson Format

## Entry template

```markdown
### L### — <short imperative title>
- **Date:** YYYY-MM-DD
- **Phase:** plan | edit | build | test | git | verify | communicate
- **Scope:** general | <project/file/area>
- **Trigger:** <when this rule fires — the situation that lures the agent into the mistake>
- **Mistake:** <what was actually done, concretely>
- **Root cause:** <why it happened: wrong assumption, skipped step, stale state, ...>
- **Rule:** <one imperative sentence a future agent can follow without context>
- **Check:** <command to run, or observable condition that proves compliance>
```

Rules for writing entries:

- **Rule is one sentence, imperative, and actionable.** Bad: "Be careful with builds." Good: "Run `make CONFIG=asan test` after editing any file under `src/`."
- **Check must be mechanical where possible.** A command, a grep, a file read, a diff inspection. If no command exists, state an observable fact ("the final message lists the test command and its exit code").
- **Name the trigger.** The rule is useless if a future agent cannot tell when it applies. Triggers are concrete situations ("before editing a file you have not read", "after a user correction", "when a build works locally but failed in a previous run").
- **One lesson per failure mode.** If the correction revealed two independent errors (e.g. wrong API and unverified claim), write two entries.
- **Keep numbers stable.** Continue numbering from the highest `L###`; never renumber.
- **Mark superseded rules** with `- **Status:** superseded by L###` and leave the text in place so history is visible.

## How to find the real root cause

Ask "what would have prevented this?" three times:

1. "I claimed tests pass without running them." → Why? → "The binary was already built and looked current." → Why was that wrong to assume? → "Header changes do not rebuild objects without dependency tracking." → Real fix has two parts: run tests after edits, and the Makefile lesson about `-MMD -MP`.
2. "I used `strncpy` to copy the string." → Why? → "I wanted a bounded copy." → Why wrong? → "It does not NUL-terminate and pads the rest." → Rule names the right tool (`snprintf` with `sizeof` or explicit `memcpy` after a length check), not just "avoid strncpy".
3. "The user said I reverted their edit." → Why? → "I wrote the whole file from my draft." → Rule: read the file and use targeted edits; check `git diff` before overwriting.

If the lesson only says "don't do X" without saying what to do instead, rewrite it until it does.

## Worked examples

### L001 — Run the test suite after the last edit before claiming done
- **Date:** 2026-01-15
- **Phase:** verify
- **Scope:** general
- **Trigger:** About to tell the user the change works, or about to stop after editing code.
- **Mistake:** Reported the fix as complete based on reading the code and an earlier test run made before the final edit.
- **Root cause:** Treated a previous run as evidence for the current tree; no verification step tied to the last edit.
- **Rule:** Run the project's build and test command after the final edit in this session and read its exit status before saying the work is complete.
- **Check:** The last build/test command appears in this session after the last file edit and exited 0; if it could not run, say so explicitly.

### L002 — Read a file before editing or rewriting it
- **Date:** 2026-01-15
- **Phase:** edit
- **Scope:** general
- **Trigger:** About to call write/edit on a file that was not read in this session.
- **Mistake:** Overwrote an existing file with a rewritten version, discarding user changes that were not in the visible diff.
- **Root cause:** Assumed the file contents matched the task description without checking current state.
- **Rule:** Read the file (or `git diff` it) in this session immediately before modifying it; for existing files prefer targeted edits over full rewrites.
- **Check:** Every modified file has a read or diff call before its edit call in this session; `git diff` shows only intended changes.

### L003 — Do not suppress failing checks to make output look clean
- **Date:** 2026-01-15
- **Phase:** verify
- **Scope:** general
- **Trigger:** Tempted to append `|| true`, `2>/dev/null`, `-k`, or delete/comment a failing test to get a green run.
- **Mistake:** Added `|| true` to a failing command so the task appeared to succeed; the underlying error stayed hidden.
- **Root cause:** Treated the visible pass output as the goal instead of the real verification.
- **Rule:** Fix the failure or report it; never mask a test, warning, or exit code with `|| true`, silence, or skipping, unless the user explicitly asked for that exact workaround.
- **Check:** Final message states the real exit code/pass status; no new `|| true` or suppression around build/test commands in the diff.

## Anti-patterns to reject when adding lessons

| Weak entry | Why | Better |
|---|---|---|
| "Be careful with file paths." | Not observable | "Quote `$@`/`$<`; test a target with a space in the path." |
| "Always write good code." | Unfalsifiable | A check exists or it is not a lesson |
| "I should have asked." | Not actionable next time | "Before deleting files, list them and confirm with the user." |
| Duplicate of L001 with different wording | Registry bloat | Tighten L001's check instead |
| "The tool was slow." | Environment, not a mistake | Drop unless a workaround is needed |
