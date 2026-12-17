# Makefile Gotchas for Language Projects

## The classic bugs, and their fixes

| Symptom | Cause | Fix |
|---|---|---|
| Works after `make clean`, fails otherwise | Header changes don't rebuild dependents | `-MMD -MP` + `-include $(DEPS)` |
| Debug and release objects mixed | One `build/` dir for all configs | Per-config `build/$(CONFIG)/` tree |
| `make -j` randomly fails | Rule needs dir that doesn't exist yet | Order-only prereq `\| $(dir)` or `mkdir -p` in recipe |
| Object has wrong flags after switching config | Object names don't include config | Object path under `$(OBJDIR)` |
| Half-written `.o`/generated file poisons next build | Recipe failed mid-write | `.DELETE_ON_ERROR:` |
| Target `test` never runs | File `test` exists | `.PHONY: test` |
| Paths with spaces break | Unquoted `$@`/`$<` | Quote automatic variables |
| `-n` / `-j` breaks in subdirs | `make -C` hardcoded | `$(MAKE) -C` |
| Rebuilds everything every time | `FORCE`/phony as real prerequisite, or unstable order | Make `FORCE` only an order-only prereq, sort wildcards |
| Generated source not rebuilt when grammar changes | Generator output not a real target | Grammar + generator as prerequisites of generated file |
| Changing a flag doesn't recompile | Objects don't depend on the flags | Put flags in a stamp file or accept `make clean` after flag changes; simplest: separate config dirs for debug/release/asan |

## Recipe shell semantics

- Each recipe line runs in its own shell: `cd foo && make` works, `cd foo` on one line then `make` on the next does not.
- Use `.ONESHELL:` only when necessary; it changes error handling behavior.
- `=$(shell ...)` runs at parse time (every invocation, including `make clean`). Avoid `shell` for anything slow or requiring build outputs; use `!=` or explicit rules instead.
- `$(wildcard ...)` is evaluated every time the Makefile is parsed — fine, but do not let it silently pick up generated or backup files (`*.c` matching `src/foo.c.orig`). Filter or name generated files with a distinct extension/directory.

## Flags and linking

- `-I` paths belong in `CPPFLAGS`; `CFLAGS` is for compilation behavior; `-lfoo` belongs in `LDLIBS`; `-L/-Wl` in `LDFLAGS`.
- `pkg-config`: put the results in project variables, not in user-overridable `CFLAGS` directly:
  ```make
  OPENSSL_CFLAGS := $(shell pkg-config --cflags openssl 2>/dev/null && pkg-config --cflags openssl)
  ```
  Better: use `$(shell pkg-config --cflags openssl)` and let it fail visibly in CI rather than silently dropping TLS.
- Link order matters: `$(CC) ... $(OBJS) $(LDLIBS)` with objects before libraries; static libraries in dependency order.
- Static libraries need `ranlib` (or `ar rcs`), and code linking a static lib must be in the right order: `libb.a liba.a` when b uses a.

## Bootstrap / self-hosting

- Stage0 (host compiler) must not depend on anything built by Stage1.
- Use separate directories: `build/$(CONFIG)/stage0/`, `build/$(CONFIG)/stage1/`.
- `stage1-test` should run the full test suite with the stage1 binary; `selfhost` can compare `stage0` and `stage1` outputs on the test corpus (byte-for-byte diff) to catch nondeterminism.
- If the bootstrap generator is checked in, treat it as a host tool with its own `tools` target, not a source dependency of the runtime.
- Never let the Makefile modify tracked bootstrapped files in place during a normal build.

## Generated code

- Prefer generating into the build tree (`build/$(CONFIG)/generated/`) so `clean` removes it and no stale generated source is committed.
- If generated files must be checked in (no generator available at build time), verify them in `make check-generated` with a diff in CI rather than regenerating on every build.
- Make the generator a prerequisite of its output and use `-MP`-style phantom rules for the generated files' own headers if you emit `.d` files.

## Portability notes

- GNU make is assumed. If BSD make support is required, avoid GNU-only constructs (`$(shell ...)` works in BSD too, but `ifeq`, `$(patsubst)` are GNU; `$(shell)`/`!=`, `:=` vs `=`, `.PHONY`, `.DELETE_ON_ERROR` are mostly common). State the requirement in the README.
- `nproc` is GNU coreutils; use `sysctl -n hw.ncpu` fallback or leave parallelism to the caller.
- Do not rely on `cc` being GCC or Clang; guard compiler-specific flags (e.g., `-fstack-protector-strong`, `-fsanitize=*`) with a compile test or document the toolchain.
- `find` in `make format` can match files in `build/`; exclude it: `-path ./$(BUILDDIR) -prune -o`.

## `make help` pattern

```make
.PHONY: help
help: ## Show this help
	@awk 'BEGIN{FS=":.*##"} /^[a-zA-Z0-9_.-]+:.*##/{printf "  %-12s %s\n",$$1,$$2}' $(MAKEFILE_LIST)
```

Every public target gets a `## description`; internal targets do not, so the list stays honest.
