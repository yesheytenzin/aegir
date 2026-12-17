# Lessons Registry

Consult before acting; append after every correction or verified failure. Format: `references/lesson-format.md`.

Last updated: 2026-12-17

## active

### L001 — Verify with the real command after the last edit
- **Date:** 2026-01-15
- **Phase:** verify
- **Scope:** general
- **Trigger:** About to say work is complete.
- **Mistake:** Claimed a change worked from reading code or from a test run made before the final edit.
- **Root cause:** Treated an earlier run as evidence for the current tree.
- **Rule:** Run the project's build/test command after the final edit in this session and read its exit status before claiming completion.
- **Check:** The last build/test command appears after the last file edit in this session and exited 0; otherwise say it was not run and why.

### L002 — Read before editing; prefer targeted edits
- **Date:** 2026-01-15
- **Phase:** edit
- **Scope:** general
- **Trigger:** About to modify a file not read in this session.
- **Mistake:** Rewrote a file from an outdated mental copy, discarding user changes.
- **Root cause:** Assumed file state instead of checking it.
- **Rule:** Read the file or its `git diff` immediately before editing it, and use targeted edits instead of rewriting existing files unless the user asked for a rewrite.
- **Check:** Every changed file has a read/diff call before its edit in this session; `git diff` shows only intended changes.

### L003 — Never mask failing checks
- **Date:** 2026-01-15
- **Phase:** verify
- **Scope:** general
- **Trigger:** A build, test, or lint command is failing and a green output is tempting.
- **Mistake:** Added `|| true`, `2>/dev/null`, or skipped a failing test to make the run appear clean.
- **Root cause:** Optimized for the appearance of success rather than actual verification.
- **Rule:** Fix the failure or report it accurately; never hide it with `|| true`, silence, `-k`, or skipped tests unless the user explicitly requested that workaround.
- **Check:** Final message reports real exit status; the diff adds no suppression around build/test commands.

### L004 — Do not invent APIs, flags, or paths; check them first
- **Date:** 2026-01-15
- **Phase:** plan
- **Scope:** general
- **Trigger:** About to call a function, CLI flag, config key, or file path from memory.
- **Mistake:** Wrote code or a command using an API/flag that did not exist, or a path that had never been checked.
- **Root cause:** Relied on plausible memory instead of inspecting the repo/toolchain.
- **Rule:** Confirm any non-trivial function signature, CLI flag, or path by reading the header/help/file in this session before using it.
- **Check:** The symbol/flag/path appears in a read or `--help` output from this session.

### L005 — Check git state before touching or reporting changes
- **Date:** 2026-01-15
- **Phase:** git
- **Scope:** general
- **Trigger:** Starting work in a repo, or about to commit/revert/clean.
- **Mistake:** Operated on unexpected uncommitted changes, or committed/reverted files the user was not expecting.
- **Root cause:** Assumed a clean tree without looking.
- **Rule:** Run `git status` before edits and `git diff --stat` before committing; never revert or delete uncommitted work unless the user asked.
- **Check:** `git status --short` and the final diff match the files you intentionally changed.

### L006 — Fix build/dependency tracking instead of running `make clean` as workaround
- **Date:** 2026-01-15
- **Phase:** build
- **Scope:** C / Makefile
- **Trigger:** A change to a header or source file does not trigger the expected rebuild, or "it only works after `make clean`".
- **Mistake:** Ran `make clean` to make a stale build disappear instead of fixing why it was stale.
- **Root cause:** Missing header dependency tracking (`-MMD -MP` + include deps) or shared build directories across configs.
- **Rule:** When a build looks stale, diagnose the dependency or config rule; use separate `build/$(CONFIG)` trees and generated `.d` includes, and only `make clean` when changing compiler/flags by hand.
- **Check:** Touching a header and rerunning `make -j` recompiles every dependent object; no unexplained stale-object behavior.

### L007 — Check exit codes and actual output, not only the visible diff
- **Date:** 2026-01-15
- **Phase:** test
- **Scope:** general
- **Trigger:** Running a command whose output is long or truncated.
- **Mistake:** Assumed success from partial output and missed a nonzero exit or an error earlier in the log.
- **Root cause:** Did not check exit status or read the full/end of the output.
- **Rule:** Read the command's exit status and the relevant portion of its output before concluding anything; if output is truncated, inspect the saved log or rerun filtered.
- **Check:** The session shows an explicit exit code check (or the tool reported success) and the output was inspected.

### L008 — Do not assume syntax/design family from another language; confirm the project's direction
- **Date:** 2026-01-15
- **Phase:** plan
- **Scope:** Aegir language design / skills
- **Trigger:** Writing design/spec guidance for a language project before the syntax family has been confirmed.
- **Mistake:** Wrote the language blueprint and related skills assuming Go-like syntax (`:=`, newline-terminated statements, `package`/`import` blocks, dictionary-passing generics) when the project is a systems language in the C/Rust family and explicitly does not want Go-like syntax.
- **Root cause:** Filled in an unspecified design dimension with the most familiar example instead of asking or choosing the C-family default for a systems language.
- **Rule:** When a project's syntax/design family is not explicitly stated, confirm it with the user (or derive it from the project description) before writing normative design guidance; default systems-language projects to C-family syntax (braces, semicolons, explicit declarations, no ASI) unless told otherwise.
- **Check:** Every custom skill/spec reference for syntax matches the confirmed direction; `grep` for `:=`/`Go-like`/ASI assumptions returns only intentional comparisons.

### L009 — Keep the C compiler and Python oracle in lockstep
- **Date:** 2026-12-17
- **Phase:** test
- **Scope:** Aegir language implementation
- **Trigger:** Adding or changing types, ownership/borrow checks, match, casts, or diagnostics.
- **Mistake:** Changed the C type checker first and only later found the Python reference interpreter differed on match scrutinee moves, bool casts, loop moves, borrow reborrows, and field-error spans.
- **Root cause:** Treated the reference interpreter as an afterthought instead of an executable spec mirror.
- **Rule:** Change `src/sema/sema.c` and `tools/reference/refinterp.py` together with conformance tests, and run `tests/run-tests.sh --ref build/release/lang` before declaring semantic work done.
- **Check:** The `--ref` command exits 0 after the last edit; each new diagnostic/move/borrow case has a matching `tests/conformance/diagnostics/*.agr` expected code/span.

### L010 — Run spec-check early and keep unit bytecode modules type-complete
- **Date:** 2026-12-17
- **Phase:** verify
- **Scope:** Aegir spec/bytecode gates
- **Trigger:** Finishing a milestone or adding bytecode ops/types/diagnostics.
- **Mistake:** Left docs anchors and feature-row test references missing, and built hand-written `BcModule` unit fixtures without the mandatory builtin type table, so verification failed.
- **Root cause:** Checked only the compiler happy path instead of the spec matrix/verifier contracts.
- **Rule:** After editing spec/features/diagnostics/docs/bytecode, run `make spec-check` and `make CONFIG=asan unit`, and initialize valid `BcModule` fixtures with types 0..6 (`TY_VOID`..`TY_STR`) plus any struct/enum/ref defs the test uses.
- **Check:** `make spec-check` prints metrics and `spec-check: OK`; `make CONFIG=asan unit` exits 0.


### L011 — Distinguish TypeId from TypeKind in codegen and layout
- **Date:** 2026-12-17
- **Phase:** implement
- **Scope:** Aegir M2 C emitter
- **Trigger:** Emitting C types for user structs/enums while builtin TypeKinds are also small integers.
- **Mistake:** Switched on `(TypeKind)type_id` instead of reading `mod->types[id].kind`, so user type IDs that numerically collided with builtin kinds (e.g. 13) emitted `void *` instead of the struct type.
- **Root cause:** Assumed TypeId enum order equals TypeKind; after adding M2 builtin types, user IDs overlap kind numbers.
- **Rule:** Always look up the type definition by TypeId before switching on kind; never cast a TypeId to TypeKind. Keep layout computation in `ir/layout.c` as the single source of truth.
- **Check:** Generated C for struct/enum conformance tests compiles with `-Werror`; unit layout tests and `make test --native` pass.

### L012 — Bytecode opcode groups are not contiguous by operand type
- **Date:** 2026-12-17
- **Phase:** implement
- **Scope:** Aegir IR/bytecode emitter/verifier
- **Trigger:** Classifying arithmetic/comparison opcodes with range checks.
- **Mistake:** Used `op >= BC_ADD_I32 && op <= BC_GE_I32` assuming opcodes were grouped by type; they are grouped by operation (all i32/i64/u32/u64 add, then sub, ...), which misclassified unsigned ops and produced `rt_(null)_i32` and bad stack types.
- **Root cause:** Inferred enum layout instead of checking `bytecode.h`.
- **Rule:** Map opcodes with explicit `switch` tables in emitter/verifier/optimizer/VM; add a unit test that every opcode in `BC_OP_COUNT` is handled.
- **Check:** `make test` native/VM/ref parity passes; arithmetic/unsigned/cast conformance tests pass under `-O2` and `-O0`.

### L013 — Generated C must be warning-free under `-Wall -Wextra -Werror`
- **Date:** 2026-12-17
- **Phase:** verify
- **Scope:** Aegir M2 C backend
- **Trigger:** Building native executables for all conformance programs.
- **Mistake:** `-Werror` failed on unused locals/stack/string tables and GCC's `-Winfinite-recursion` on legal user recursion; also `UINT32_C(0x...U)` doubled suffixes and `llabs` conflicted with libc headers.
- **Root cause:** Generated code was only tested on a few happy-path examples, not the whole conformance corpus or strict flags.
- **Rule:** Emit `(void)` references for possibly unused locals/stack/string tables, use runtime numeric byte arrays and correctly suffixed constants, pass `-Wno-infinite-recursion` only for user recursion, and test every conformance program via `tests/run-tests.sh --native`.
- **Check:** `tests/run-tests.sh --ref --native` builds every valid test warning-free; FFI tests use only compatible C declarations.

### L014 — Keep VM/reference/native and spec-check in lockstep for new diagnostics/keywords
- **Date:** 2026-12-17
- **Phase:** verify
- **Scope:** Aegir M2 features
- **Trigger:** Adding new diagnostics/traps/builtins/keywords.
- **Mistake:** Forgot to add E0330-E0332 to `tests/run-tests.sh` base_message and Python Spawn diagnostic span, and miscounted builtins (21 not 22) until spec-check flagged it.
- **Root cause:** New codes exist in multiple registries (C diag table, Python DIAG_BASE, spec/diagnostics.md, docs anchors, test runner base_message, features.toml).
- **Rule:** Add a new diagnostic/trap/builtin/keyword everywhere in one pass and run `make spec-check`, `tests/run-tests.sh --ref`, and `make unit` immediately; let spec-check be the source of truth for counts.
- **Check:** `spec-check: OK` metrics match budgets; `--ref --native` passes all conformance tests.

## retired

_(none yet)_
