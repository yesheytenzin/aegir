# CLI, Module, and Build Model

The UX promise: `lang run hello.lang` works immediately; `lang build` and `lang test` need no config file; rebuilds are fast and never wrong.

## Commands

| Command | Behavior |
|---|---|
| `lang run <file.lang> [-- args...]` | Resolve package deps, build cached dev artifact, run it. No manifest required. |
| `lang run .` / `lang build .` | Build the package in the current directory; binary at `build/debug/<name>` or `build/release/<name>`. |
| `lang build [--release] [dir]` | Separate compilation with package cache; deterministic output; prints diagnostics with stable IDs and spans. Debug builds use the dev bytecode/VM path (or fast emit); `--release` compiles AOT native (C emitter via `cc -O2`/`-O3` first, LLVM/direct backend later) for C/Rust runtime speed. |
| `lang test [dir]` | Discovers `*_test.lang` in the package + stdlib; runs with contract checks on; supports `-run <regex>`. Also runs each test through dev and release backends where available and compares. |
| `lang bench [--check] [dir]` | Runs runtime benchmarks (against C/Rust baselines) and compile-time benchmarks (cold stdlib build, incremental rebuild, generic-heavy build); `--check` exits nonzero on regression/budget breach. |
| `lang verify [dir]` | Checks proof obligations, prints `proved/runtime-checked/failed/unknown` per obligation ID; nonzero on failure. |
| `lang fmt [--check]` | Canonical formatting; `--check` exits nonzero if changes needed. |
| `lang spec-check` | Validates spec/grammar/tests/diagnostic registry feature matrix. |
| `lang check [dir]` | Parse + typecheck only, fastest feedback loop. |
| `lang clean` | Removes `build/` and the package cache for this project; never touches sources. |
| `lang doc` | Generates stdlib reference from doc comments (later). |

Flag conventions: machine-readable `--json` for diagnostics/verify results; `--no-cache` for trustworthy rebuilds; `-v` for timing stages. Exit codes: 0 success, 1 compile/test/verify failure, 2 usage or I/O error.

## Packages and modules

- Directory = package. Package name = directory name (lowercase `snake_case`); all `.lang` files in a directory belong to it.
- Import path is the package path from the package root (or a stdlib module): `import "math"` / `import "mypkg/util"`. No relative `../` imports outside the package root, no cyclic imports.
- Single-file programs are implicit packages: no manifest, no directory layout required.
- `lang.toml` is optional and holds only `name`, `version`, `dependencies` (path/git/registry with pinned hashes), and compiler settings if needed. Never required to run tests or build a single package.
- The standard library ships with the compiler, is versioned with the language, and is compiled with the same compiler under the same gate; stdlib tests live in its own `tests/` inside `stdlib/`.

## Build model and cache

- Artifacts live in `build/$(CONFIG)/` (debug/release/verify) and in a content-addressed package cache (`~/.cache/<lang>/` or `$LANG_CACHE`), keyed by: compiler version hash, source file content hashes, flags, backend, generic instantiation set, and hashes of dependency **interfaces** (public signatures + contracts), not dependency bodies.
- Build steps: parse → typecheck/verify interfaces → IR → (release) generic instantiation + C/native codegen → native binary, or (debug) bytecode → VM bundle. Each cached unit records its inputs and key; a cache hit is valid only if the key matches exactly. `--no-cache` forces a rebuild.
- Release backend flags: `--backend=c|llvm|native` (default `c` initially), `-O0..-O3`, `--emit=c|asm|ir` for inspection/tests. Emitted C compiles with the system `cc` at `-O2` by default; the compile-time budget includes that `cc` step, which is why generated C stays plain and function-per-function. Debug `lang run` uses the bytecode VM so the edit-run loop is Go-fast; `lang build --release` produces the C/Rust-fast binary.
- Performance flags are opt-in only (`--lto`, aggressive inlining); default release stays predictable and fast to compile. `lang bench` records compiler timing stages with `-v` and compares runtime against checked-in C/Rust baseline binaries.
- Diagnostics are deterministic and sorted by file/offset so parallel builds output identically; warnings/errors have stable IDs registered in `spec/diagnostics.md`.
- `lang verify` never trusts cached proof results after any of: compiler version change, contract change, solver version change, or axiom file change. Re-run solver; cache only keyed by all of those.
- Package cache must not be the only place build outputs exist: `build/$(CONFIG)/` is self-contained for running/testing the package, per the makefile skill conventions.
- Clean separation of dev and verify builds: `lang run` debug artifacts have runtime contract checks and run on the VM; `--release` compiles native (C emitter/LLVM), omits runtime checks, keeps statically proved obligations' assumptions, and must match debug observable behavior on the whole conformance suite (differential gate). The language spec defines exactly what is guaranteed in each mode. No release build initializes an interpreter or GC; no tracing GC is present in the default runtime.

## Cross-linking with the repository skills

- Repo layout: `language-project-layout` (`src/` by stage, `stdlib/`, `tools/`, `tests/`, `spec/`, `grammar/`, `docs/`).
- Build files: `makefile` skill (`template.mk`, per-config trees, dependency tracking, sanitizer targets).
- Host-language correctness (compiler written in C): `c-best-practices` (bounds, ownership, integer overflow, fuzz targets).
- Agent error prevention: `learn-from-mistakes` (definition-of-done checks and lesson registry).
