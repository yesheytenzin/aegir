---
name: makefile
description: Write and maintain Makefiles for a new programming language project — compiler, interpreter, bytecode VM, type checker, or runtime. Use when creating a Makefile from scratch, adding source files or build targets, separating debug/release/sanitizer/test builds, fixing incremental or parallel build bugs, adding code generation steps, or defining install/clean/dist targets.
license: MIT
---

# Makefiles for Building a Language

A language implementation has a predictable shape: lexer, parser/AST, resolver/type checker, IR or bytecode, optimizer, codegen or VM, runtime, and a CLI driver — plus tests, fuzzers, and often a bootstrap or self-hosting stage. The Makefile should make all of those build incrementally, in parallel, in isolated configurations, and without ever rebuilding things that did not change.

Start from `references/template.mk`: copy it, rename the binary and source tree to match the project, and delete what does not apply. Read the comments before changing a flag. When the project already has a Makefile, fix it in place against the rules in *Rules that prevent broken builds* rather than replacing it wholesale.

## Shape

```text
Makefile                  entry point: includes config + fragments
build/
  debug/  release/  asan/  tsan/       one object tree per configuration
src/
  lexer/ parser/ ast/ sema/ ir/ codegen/ vm/ runtime/   sources
  main.c
include/<lang>/           public headers, if the project is a library too
tests/  fuzz/  tools/  examples/
```

- Source discovery is explicit or `wildcard`-based, never a shell `find`; new files must not require editing the Makefile when avoidable.
- Object files live under `build/$(CONFIG)/...` mirroring `src/...`, so switching configs never reuses stale objects or dependency files.
- The default goal is the project binary (`all` is not required to be first, but the first target must be the real build).

## Rules that prevent broken builds

1. **Generate dependencies.** Compile with `-MMD -MP` and `include $(DEPS)` (or `-include`). Without header deps, editing a `.h` leaves stale `.o` files and produces impossible bugs. Include `.d` files before any target that uses them, or at the end guarded by `-include`.
2. **One config, one build tree.** `CONFIG ?= release` selects `build/$(CONFIG)`; all flags and object paths derive from it. Never mix debug and release objects in one directory. Sanitizer builds must be separate trees too (`CONFIG=asan`, `CONFIG=tsan`, `CONFIG=msan`).
3. **Parallel-safe.** `make -j$(nproc)` must work. Every rule creates its output only. Use order-only prerequisites (`| $(OBJDIR)`) for directory creation; `mkdir -p` is idempotent. No command depends on another directory's side effect.
4. **Fail loudly and clean up.** Set `.DELETE_ON_ERROR:` so a failed compile or codegen step does not leave a half-written file with a newer mtime than its inputs. Put `set -e` in any multi-command recipe (each recipe line runs in its own shell by default — chain with `&&` or `.ONESHELL`).
5. **Always `.PHONY`.** `all`, `debug`, `release`, `asan`, `test`, `fuzz`, `format`, `clean`, `distclean`, `install`, `uninstall`, `help` are phony. A file named `test` must not disable the target.
6. **Quote and escape.** `"$@"`, `"$<"`, `"$^"` in every recipe; paths can contain spaces. Do not build shell commands from untrusted filenames.
7. **No recursive make inside the same tree** unless there are genuinely independent subprojects (e.g., bootstrap compiler vs. host compiler); prefer one Makefile with explicit rules. If a nested `$(MAKE) -C dir` is needed, always invoke it as `$(MAKE)` so jobserver and `-n` work.
8. **Keep flags in variables, one place per flag set.** `CFLAGS`, `CPPFLAGS`, `LDFLAGS`, `LDLIBS` are user-overridable; project flags go in `EXTRA_CFLAGS` appended after, or in `CFLAGS +=` only if the project owns them. Never put `-I` in `CFLAGS` when `CPPFLAGS` exists, and library names belong in `LDLIBS`.
9. **`CC`/`AR`/`LD` overridable.** Respect `CC ?= cc`, `AR ?= ar`, and `$(CC)` everywhere; never hardcode `gcc` or `clang` in recipes.
10. **Deterministic outputs.** Sort source lists (`$(sort ...)`), avoid embedding timestamps or absolute paths (`-ffile-prefix-map=$(CURDIR)=.`), so rebuilds and reproducible builds behave.

## Configurations a language project needs

- `debug`: `-O0 -g3`, assertions and `DEBUG` enabled, no LTO. This is the edit-compile-run loop.
- `release`: `-O2` (or `-O3`) `-g -DNDEBUG`, hardening flags from the `c-best-practices` skill, no assertions that abort on user input — diagnostics must report errors instead.
- `asan` / `ubsan`: `-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all`. Run the whole test suite under this.
- `tsan`: for threaded runtimes/GC; separate tree. `msan` (Clang) for uninitialized-read hunts.
- `coverage`: `-O0 -g --coverage`, linked with `--coverage`; `test` under it produces `.gcda`.
- `fuzz`: libFuzzer/AFL builds of each parser/loader entry point, with `-fsanitize=fuzzer,address,undefined`.

A single `CONFIG` variable switches between them; `make test` runs the default debug build and an `asan` smoke run. Sanitizer buildings must never reuse release objects.

## Sources, headers, and generated code

- Declare sources with `wildcard` on subdirectories, or an explicit list grouped by stage (`LEXER_SRCS`, `PARSER_SRCS`, ...). Object names are `$(patsubst %.c,$(OBJDIR)/%.o,$(SRCS))`.
- Use pattern rules (`$(OBJDIR)/%.o: %.c`) and `vpath` so `src/foo/bar.c` maps to `build/$(CONFIG)/foo/bar.o` without per-file rules.
- Generated sources (Bison/Flex, a table generator, a self-hosted bootstrap, tree-sitter grammar) are normal targets with real file prerequisites; generate into `build/generated/` (or a tracked `gen/` if the generator is not a build dependency), add `-I` for the generated dir, and list the generator binary as a prerequisite. Mark generated files with `# @generated` and do not commit build outputs.
- If the language has a bootstrap stage (language X written in language X), model it as two phases: `stage0` built by the host compiler, `stage1` built by `stage0`, and a `selfhost-test` that diffs/fixes and runs the test suite with `stage1`. Keep each stage in its own `build/$(CONFIG)/stageN/` tree so bootstrapping is reproducible and cyclic dependency is impossible.
- Shared library builds (if the language exposes `lib<lang>`) use `-fPIC` in a separate object tree or always, a soname `-Wl,-soname,lib<lang>.so.$(SOVERSION)`, and `install`/`uninstall` that respect `DESTDIR` and `PREFIX`.

## Tests, fuzzing, and tooling

- `make test` builds the binary, then runs the test runner (shell script, `prove`, `pytest`, whatever the project uses) against `examples/` and `tests/`. Fail on the first failing stage; do not let `test` pass when the build failed.
- Make every test executable depend on the binary and test files as prerequisites; a `.PHONY` `test` target with prerequisites is fine, but a test directory target must not cache stale results.
- Add `make asan-test`, `make fuzz` (short CI runs), `make format` (clang-format/clang-tidy over sources), `make tidy`, `make dist` (versioned tarball), `make clean` (objects only) and `make distclean` (everything under `build/`). `clean` must never delete source or user files.
- Provide `make help` that greps comments (`## description`) from the Makefile; it costs five lines and pays for itself on a compiler repo with many targets.
- CI should build `debug` and `release` with `-j`, run `test`, run `asan-test`, and run a short `fuzz` smoke.

## Reading the existing Makefile

When auditing one, check in this order: (1) header dependency tracking, (2) per-config object dirs, (3) parallel/order-only directory creation, (4) `.DELETE_ON_ERROR` and `.PHONY`, (5) quoted automatic variables, (6) generated-source prerequisites, (7) bootstrap stage isolation. Most "make only works after `make clean`" reports are one of 1, 2, 3, or 6.
