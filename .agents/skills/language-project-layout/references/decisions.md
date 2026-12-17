# Layout Decisions: When to Split and Where Things Go

## When to create a directory

Create it when the third file (or first file needing a public header) arrives. Two-file stages are fine flat, but once a stage has its own header plus two implementations (`types.c`, `resolve.c`), it deserves `src/sema/`.

Rule of thumb by size:

| Project size | Structure |
|---|---|
| Toy / first month | `src/` flat, `tests/conformance/`, `examples/` |
| Real implementation | one dir per pipeline stage, `src/common/`, `tests/unit/`, runner script |
| With stdlib & tools | `stdlib/`, `tools/<tool>/`, `spec/`, `grammar/`, `docs/internals/` |
| Ecosystem | `editors/`, `benchmarks/`, `lib/`, `include/<lang>/`, `scripts/`, RFCs |

## Where does X go?

- **Diagnostics / spans / arena / interned strings** → `src/common/`, because lexer, parser, sema, and tools all need them and none of those stages owns them.
- **A reusable data structure (hash map, bigint, bitset)** → `lib/` if tools and runtime use it too; `src/common/` if only the compiler does. Don't keep a second copy in `tools/`.
- **AST pretty-printer / IR disassembler** → with the thing it prints (`src/ast/ast_print.c`, `src/ir/ir_print.c`); its output goes to `tests/golden/`.
- **The VM's GC** → `src/vm/gc.c` while GC is internal; move to `src/runtime/gc.c` once GC is a library the generated code links and calls directly. Rule: if the generated program needs symbols from it, it is runtime.
- **The prelude / built-in functions** → prelude *source* in `stdlib/prelude.<ext>`; small host intrinsics it calls in `src/runtime/<lang>_core.c`. Never embed language source as a giant C string in a header; generate an embedded copy at build time or load from the installed stdlib path.
- **The formatter** → `tools/fmt/`, consuming the lexer/parser/AST and owning the pretty-printing rules. It does not modify `src/parser` to serve formatting; add a CST or comment-preserving AST in the parser if formatting needs trivia.
- **The language server** → `tools/lsp/`, which calls the same stage APIs the CLI calls. If LSP needs incremental re-parse, that capability belongs in `src/parser` (as a public API) and is tested in `tests/unit/`.
- **Parser generator output** → `build/generated/` (gitignored). If the project cannot depend on the generator at build time, commit it under `gen/` marked `@generated` and verify regeneration in CI.
- **Syntax highlighting grammars** → `editors/tree-sitter-<lang>/`, sharing tests with `grammar/tree-sitter/`; neither lives in `docs/`.
- **The spec** → `spec/`, numbered sections; `spec/02-grammar.md` must match `grammar/grammar.ebnf`. Do not let the README become the spec.
- **Design decisions** → `docs/rfcs/NNNN-title.md`. Rejected proposals stay with status Rejected. If you use ADRs instead, `docs/adr/NNNN-title.md` and delete `docs/rfcs/`; don't run both.
- **Reference docs for stdlib** → `docs/reference/stdlib/`, generated from doc comments in `stdlib/` when available; the generator goes in `tools/` or `scripts/`.
- **Benchmark results** → regenerate into `benchmarks/results/` (gitignored). Commit only a small `summary.md` per release if the project publishes numbers.
- **Third-party code** → `vendor/<name>/` with a README recording version, source URL, license, and the patch (if any). Never copy vendor files directly into `src/`.

## Naming conventions

- Directories and files: lowercase `snake_case`; stage headers match the stage (`lexer.h`, not `lex.h` — pick one and keep it).
- Source extension for the language's own test/example files: a short unique extension (`*.agr`, `*.lang`, `*.myl`). Reserve `.txt` and `.out` for expected-output fixtures.
- Test names describe behavior, not file position: `tests/conformance/types/generic_inference_nested.lang`, not `test_12.lang`.
- Golden files mirror the test tree: `tests/golden/ast/syntax/binary_precedence.expected.txt` for `tests/conformance/syntax/binary_precedence.lang`.
- RFC files are zero-padded and immutable once accepted: `0007-closure-capture-semantics.md`.

## Module boundary rules

1. A stage's public header exposes types and functions, not internal structs. If tools need a field, add an accessor or a dedicated inspection API in the header.
2. Include direction is one-way: `lexer` → `common`; `parser` → `lexer`, `ast`, `common`; `sema` → `ast`, `common`; `ir` → `sema`, `ast`; `codegen`/`vm` → `ir`, `runtime`. Cycles mean a shared type belongs in `ast/` or `common/`.
3. `src/main.c` should be thin: parse flags, read files, call `compile(...)` / `run(...)`, map diagnostics to exit codes. Anything re-usable by `tools/` belongs in a library-ish stage header or a small `src/driver/` module.
4. `runtime/` headers must not include compiler headers. The ABI between generated code and runtime is public, documented in `docs/internals/memory.md` or `abi.md`, and versioned.
5. stdlib modules may only import documented stdlib modules and core intrinsics; tests in `tests/conformance/stdlib/` enforce that.

## Evolving into self-hosting

When the language starts compiling itself:

```text
src/            # host-language compiler (stage0 source)
bootstrap/      # or self/ — compiler source written in the language itself
  lexer.<ext> parser.<ext> sema.<ext> codegen.<ext> main.<ext>
build/$(CONFIG)/stage0/  stage1/  stage2/
```

- Stage0 builds from the host source, stage1 from `bootstrap/` using stage0, stage2 from `bootstrap/` using stage1. Tests run against every stage; stage1 and stage2 outputs must match (fixpoint test).
- The stdlib gains its own version and is compiled by both the host compiler and the self-hosted one during bootstrap; keep it in `stdlib/` so both consume the same source.
- Keep the host implementation alive until the self-hosted one passes conformance; deleting it early strands the project with a compiler it cannot rebuild.

## What not to add

- No top-level `util/`, `misc/`, `helpers/`, or `common/` at the repo root — root `common/` competes with `src/common/`; use `lib/` or `src/common/`.
- No per-stage test directories (`src/lexer/tests/`); all tests live under `tests/`.
- No `src/stdlib/` duplicate of `stdlib/` for "efficiency"; fix the build/embedding instead.
- No `docs/README.md` redundant with the root README; docs index can live in `docs/index.md`.
- No generated files in git unless a contributor without the generator must build the project; then mark and verify them.
