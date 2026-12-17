---
name: learn-from-mistakes
description: Prevent repeating mistakes across agent sessions by consulting a persistent lessons registry before acting and appending a new lesson after every user correction, failed build/test, or self-detected error. Use at the start of any coding task, whenever the user says "no", "wrong", "again", "I already told you", before declaring work done, and immediately after fixing any bug or failed command.
license: MIT
---

# Learn From Mistakes

Agents forget between sessions and repeat the same errors: unverified claims, stale builds, ignored warnings, invented APIs, overwriting user work, skipped tests, and re-asking resolved questions. This skill makes every mistake cost once: check the registry before acting, record a rule after correcting, and verify at the end.

The registry lives next to this file at `lessons.md`. It is append-only by default and is the project's memory of how agents have failed here.

## Before any task

1. Read `lessons.md` (it is short; read all of it).
2. Read the entries whose **Phase** or **Scope** matches the task (build, edit, git, testing, language project, C, Makefile, etc.). Do not just skim the headings.
3. If the repository has its own `.agents/lessons.md`, read that too; project-specific rules override general ones when they conflict.
4. State the relevant rules to yourself before the first command — in particular the ones that would change your plan (e.g. "always run `make CONFIG=debug test` before claiming done", "never overwrite a file you have not read").

## When a mistake happens

A mistake is any of: the user corrects you; a command fails unexpectedly; a test or build you claimed would pass fails; you discover you broke something; you ignored a lesson you had read; you made a claim you could not verify; you re-did work the user had already done or asked not to do.

When it happens:

1. **Stop and fix the immediate problem first.** Do not write a lesson while guessing at the fix.
2. **Verify the fix** with the actual command/test, not by reading code.
3. **Record the lesson in `lessons.md`** using the format in `references/lesson-format.md`. Required fields: date, phase, trigger, mistake (what I actually did), root cause, rule (imperative, one line), check (a command or observable condition that proves compliance).
4. **Deduplicate.** If a similar lesson exists, tighten its rule/check instead of adding a near-duplicate. If the old rule was wrong, mark it `Superseded by L###` rather than deleting it.
5. **Tell the user** in one line that the lesson was recorded (e.g. "Recorded lesson L012: run tests before claiming done."). Do not lecture or paste the whole entry.
6. **Apply the new rule for the rest of the task**, including any remaining work you were about to do.

Do not record: one-off environment flakiness with no reusable cause, transient network errors, or vague advice like "be careful". A lesson must be specific enough that a different agent next week would act differently because of it.

## Before declaring work done

Re-read the lessons whose Phase matches what you just did and confirm each check passes:

- Build and test commands were actually run in this session, after the last edit, and their output was read — not assumed.
- Every file changed was read before editing; no user work was reverted or overwritten.
- No warnings, skipped checks, or `|| true` hidden a failure.
- Claims in your final message map to verified outputs or file paths.
- Any correction from this session produced a lesson entry.

If a check cannot be run (no toolchain, no network), say so explicitly instead of marking it done.

## Scope and curation

- Keep `lessons.md` under roughly 60 active rules. When it grows, merge related rules and drop ones that no longer apply to this project (keep them in a `## Retired` section or delete if the user agrees).
- Phases: `plan`, `edit`, `build`, `test`, `git`, `verify`, `communicate`. Use the phase that tells a future agent *when* to apply the rule.
- Project-specific lessons beat general ones. If a general rule (e.g. "run the test suite") needs project specifics ("run `make CONFIG=asan test`, not bare `make test`"), put the concrete command in the rule.
- Never let an agent mark a lesson as "not applicable" without a reason in the session; if the user waives a rule, note the waiver and date in the entry.

See `references/lesson-format.md` for the exact entry template, how to write a check that actually catches the mistake, and worked examples. The seed registry in `lessons.md` already covers the most common agent mistakes — add to it, do not replace it.
