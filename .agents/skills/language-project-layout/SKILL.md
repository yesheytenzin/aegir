---
name: language-project-layout
description: Design and lay out the repository folder structure for a new programming language — compiler, interpreter, bytecode VM, standard library, tooling, tests, docs, and release assets. Use when starting a language project, reorganizing an existing repo, deciding where a new module/spec/test/example belongs, or setting up the initial tree before writing code.
license: MIT
---

# Language Project Layout

A new language repo has to hold more than source files: the language spec and grammar, the implementation stages, the runtime and standard library, conformance tests, golden outputs, tooling (formatter, linter, language server, package manager), examples, docs, and release/CI assets. Get the skeleton right once and every later decision — where does the type checker go, where do prelude files live, where does the formatter share code — becomes obvious.

Start from `references/tree.md` (annotated full tree) and delete the parts the project does not need yet. When adding to an existing repo, find the closest matching stage in `references/tree.md` and follow its convention instead of inventing a parallel one. Read `references/decisions.md` before restructuring: it explains which splits are worth it and which are cargo cult.

## Core principles

1. **Organize by pipeline stage, not by file kind.** `src/lexer/`, `src/parser/`, `src/sema/`, `src/ir/`, `src/codegen/`, `src/vm/`, `src/runtime/`. Each stage has a narrow public header (`lexer.h`) and keeps internals `static` or private. A file named `types.c` at the root tells a reader nothing.
2. **One binary's worth of `src/`; tools and libraries are siblings, not subdirs of `src/`.** `tools/` holds the formatter, linter, LSP, and REPL wrapper; `lib/` holds reusable non-language libraries (arena allocator, bigint, diagnostics formatting) that both the driver and tools link. Tools link the compiler stages; the compiler does not include tool code.
3. **The standard library is separate from the runtime.** `stdlib/` is written in the language being built (source the compiler compiles). `src/runtime/` is host C/asm support (GC, I/O, startup) the compiled program links against. Keeping them in separate trees prevents "is this written in the language or the host?" confusion and keeps the bootstrap boundary visible.
4. **Tests are organized by what they verify, not by source file.** `tests/unit/` (host-side C tests per stage), `tests/conformance/` (language-level programs with expected output/errors, one directory per language area), `tests/golden/` (input → expected compiler output such as AST/bytecode/disassembly), `tests/fuzz/` (libFuzzer targets), `tests/tools/` (formatter/LSP/CLI tests). Conformance tests are the language's executable spec: every language feature and diagnostic gets one.
5. **Every test has a runnable entry point and a stable extension.** Language test files use a distinct extension (`*.lang`, `*.agr`) and carry expectations in the file header (`// expect: 42`, `// error: type mismatch`), so adding a test means adding a file, not editing a manifest. The runner is a script in `tests/` driven by one Make/just target.
6. **Specs, grammar, and docs live at the root and are versioned with the code.** `spec/` owns the prose specification and `grammar/` the machine-readable grammar (EBNF, tree-sitter grammar). The parser is generated from or tested against the grammar; a grammar change and the spec change land in the same commit.
7. **Build outputs and generated files never live in the source tree.** All build products go in `build/$(CONFIG)/` (see the `makefile` skill). Generated tables/parsers go in `build/generated/` unless the generator is not available at build time, in which case they live in `gen/` marked `@generated` and are verified by CI.
8. **Top level stays small.** After the skeleton exists, the root should contain only: `README.md`, `LICENSE`, `CHANGELOG.md`, build entry (`Makefile`), config/CI dotfiles, and the named directories above. If a new top-level directory appears, it needs a one-line justification in the README's Layout section.
9. **Docs are for three audiences in three places.** `docs/` for users (tutorial, language guide, CLI reference), `docs/internals/` for contributors (pipeline diagram, IR/bytecode reference, ABI/FFI contract, memory/GC design), `docs/rfcs/` (numbered design proposals, including rejected ones) plus `docs/adr/` only if the project prefers ADRs to RFCs — pick one, not both. `README.md` links to all three.
10. **Examples are showcased, benchmarks are measured, editors/assets are shipped.** `examples/` contains small complete programs referenced by the docs and smoke-tested; `benchmarks/` contains benchmark programs and the harness; `editors/` contains syntax definitions (tree-sitter, VS Code, Vim, Helix, Zed) with a README per editor; `scripts/` contains repo-maintenance scripts (release, corpus update, vendoring) and nothing else.

## Tree at a glance

```text
.
├── README.md  LICENSE  CHANGELOG.md  CONTRIBUTING.md  CODE_OF_CONDUCT.md
├── Makefile               # or justfile; single build entry point
├── .gitignore .editorconfig .clang-format .gitattributes
├── .github/workflows/     # ci.yml, release.yml, fuzz.yml
├── src/                   # the implementation, one dir per pipeline stage
│   ├── main.c             # CLI driver only
│   ├── common/            # diagnostics, source spans, arena, string interning
│   ├── lexer/  parser/  ast/  sema/  ir/  codegen/  vm/  runtime/
├── include/<lang>/        # public API headers, if embeddable/linkable
├── lib/                   # reusable support libraries shared by src/ and tools/
├── stdlib/                # prelude + standard modules written in the language
├── tools/                 # fmt/ lint/ lsp/ repl/ pkg/ (each subdir standalone)
├── tests/
│   ├── unit/              # host-language unit tests per stage
│   ├── conformance/       # language-level programs + inline expectations
│   ├── golden/            # expected AST/IR/bytecode/disassembly snapshots
│   ├── fuzz/              # libFuzzer/AFL entry points + corpus/
│   ├── tools/             # formatter, LSP, CLI tests
│   └── run-tests.sh       # single entry point invoked by `make test`
├── spec/                  # prose specification (sections numbered)
├── grammar/               # EBNF, tree-sitter grammar, syntax test corpus
├── docs/
│   ├── guide/  reference/ internals/  rfcs/
├── examples/              # small complete programs used in docs/CI
├── benchmarks/            # benchmark programs + harness + results/
├── scripts/               # release, corpus, vendoring maintenance
├── editors/               # syntax highlighting / language server clients
└── build/                 # generated, gitignored: build/$(CONFIG)/...
```

`references/tree.md` expands this with file-level examples and what belongs in each leaf; `references/decisions.md` covers when to add a directory, naming, module boundaries, and how the layout evolves from an MVP to a self-hosting compiler.

## Evolution

- **Day 1 (MVP):** `src/` flat-ish (`src/lexer.c`, `src/parser.c`, `src/main.c`), `tests/conformance/`, `examples/`, `README.md`, `Makefile`, `.gitignore`. Only create stage directories once a stage has more than one file.
- **Growing:** split each stage into its own directory with a public header, add `tests/unit/`, `spec/`, `grammar/`, `docs/internals/`, `tools/fmt/`.
- **Self-hosting:** add `stage0/` (host-built bootstrap) and `stage1/` (built by the language) lanes, or a `bootstrap/` tree, and make `tests/conformance/` runnable against both. The standard library becomes a real subproject with its own versioning; `examples/` doubles as its acceptance suite.
- **Ecosystem:** add `tools/lsp/`, `tools/pkg/`, `editors/`, `stdlib/<module>/README.md`, release artifacts and `CHANGELOG.md` discipline.

## Do not

- Do not create empty `src/foo/` directories "for later"; they attract unrelated files.
- Do not put the standard library inside `src/` or the runtime inside `stdlib/`.
- Do not let tools reach into stage internals with private headers; give the stage a header, or move the shared piece to `lib/`.
- Do not mix conformance tests, unit tests, and golden snapshots in one flat `tests/` directory.
- Do not commit `build/`, generated parsers/tables (except bootstrap files verified in CI), editor binaries, or benchmark result files that regenerate.
- Do not keep a second build system alongside the root `Makefile`; tools and stdlib get their own Makefiles only if they are independent subprojects with real build isolation.
