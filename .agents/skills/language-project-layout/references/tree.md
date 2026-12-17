# Full Language Repository Tree

Annotated reference layout. Delete what the project does not need; add only when the section has real content.

```text
<lang>/
├── README.md                     # what the language is, 10-line example, layout table, build/test
├── LICENSE
├── CHANGELOG.md                  # Keep a Changelog style, one section per release
├── CONTRIBUTING.md               # build, test, coding rules, how to add a feature (links areas below)
├── CODE_OF_CONDUCT.md            # optional, standard text
├── Makefile                      # the single entry point (see makefile skill); or justfile
├── .gitignore                    # build/, *.o, *.d, *.gcda, *.gcno, *.tar.gz, .cache/
├── .editorconfig                 # indent style per file type (C: tabs/spaces as chosen; *.lang)
├── .clang-format                 # C formatting, used by `make format`
├── .gitattributes                # mark generated files and binary assets
├── .github/
│   └── workflows/
│       ├── ci.yml                # debug+release matrix, test, asan-test, format check
│       ├── fuzz.yml              # scheduled short fuzz runs
│       └── release.yml           # tag -> tarballs, binaries, changelog check
├── src/
│   ├── main.c                    # CLI driver: arg parsing, pipeline orchestration, exit codes
│   ├── common/                   # diagnostics, spans, arena, string intern, file I/O helpers
│   │   ├── diag.h  diag.c        # error/warning emission with spans; no stage depends on lexer here
│   │   ├── arena.h  arena.c
│   │   └── strpool.h  strpool.c
│   ├── lexer/
│   │   ├── lexer.h               # public interface: tokens, tokenize(source, diag)
│   │   └── lexer.c
│   ├── parser/
│   │   ├── parser.h              # AST entry: parse(tokens, arena, diag)
│   │   └── parser.c
│   ├── ast/
│   │   ├── ast.h                 # arena-allocated node types, spans on every node
│   │   ├── ast_print.c           # debug dump (feeds tests/golden/ast)
│   │   └── ast_walk.c
│   ├── sema/                     # resolution, type checking, const eval
│   │   ├── sema.h
│   │   ├── resolve.c  types.c  consteval.c
│   ├── ir/                       # typed IR / bytecode definitions and lowering
│   │   ├── ir.h
│   │   ├── lower.c               # AST -> IR
│   │   ├── verify.c              # IR verifier, run in debug and tests
│   │   └── ir_print.c
│   ├── codegen/                  # IR -> target (C, LLVM, native, bytecode)
│   │   ├── codegen.h
│   │   └── emit_c.c  emit_bytecode.c
│   ├── vm/                       # bytecode interpreter / JIT runtime entry
│   │   ├── vm.h  vm.c
│   │   └── gc.c                  # if GC lives with the VM; otherwise runtime/
│   ├── runtime/                  # host support linked into produced programs
│   │   ├── rt.h
│   │   └── rt_start.c  rt_io.c  rt_string.c
│   └── <optional: bootstrap/>    # stage0 driver if self-hosting
├── include/<lang>/               # public C API headers if the implementation is embeddable:
│   ├── <lang>.h                  # compile/run/setup error callbacks
│   └── version.h
├── lib/                          # shared support libs linked by src/ and tools/ (if non-trivial)
│   └── bigint/                   # own dir with header + sources, not scattered into common/
├── stdlib/
│   ├── prelude.<ext>             # auto-imported core (Option, Result, print, ...)
│   ├── core/  collections/  io/  math/  text/    # one module per dir, source in the language
│   └── README.md                 # module list, stability markers, how stdlib is tested
├── tools/
│   ├── fmt/                      # formatter: reuses lexer/parser/AST + own pretty-printer
│   ├── lint/                     # AST lints, may share sema data
│   ├── lsp/                      # JSON-RPC language server; thin wrapper over stages
│   ├── repl/                     # interactive driver (or `src/main.c repl` subcommand)
│   └── pkg/                      # package manager / build tool, if separate from CLI
├── tests/
│   ├── unit/                     # host-language unit tests (one file per stage)
│   │   ├── test_lexer.c  test_parser.c  test_sema.c  test_ir.c
│   │   └── test_util.h
│   ├── conformance/              # language behavior: the executable spec
│   │   ├── syntax/               # literals, operators, precedence, comments
│   │   ├── types/                # inference, generics, coercions, errors
│   │   ├── semantics/            # scoping, closures, evaluation order, exhaustiveness
│   │   ├── runtime/              # GC, bounds checks, panics, FFI, I/O
│   │   ├── stdlib/               # one subdir per stdlib module
│   │   ├── diagnostics/          # expected error messages/positions (// error: ...)
│   │   └── README.md             # how to write a test, expectation syntax, how to run one file
│   ├── golden/                   # snapshot outputs keyed by test path
│   │   ├── ast/  ir/  bytecode/
│   │   └── update.sh             # regenerate snapshots, reviewed like code
│   ├── fuzz/
│   │   ├── fuzz_lexer.c  fuzz_parser.c  fuzz_module_loader.c
│   │   └── corpus/<target>/      # seed corpus, tracked (small)
│   ├── tools/                    # fmt/lsp/cli tests
│   ├── benchmarks/ or ../benchmarks/  # see below; pick one, not both
│   └── run-tests.sh              # filtered runner: all | unit | conformance | golden | fuzz-smoke
├── spec/
│   ├── 00-overview.md            # model, goals, non-goals
│   ├── 01-lexical.md 02-grammar.md 03-types.md 04-evaluation.md ...
│   ├── diagnostics.md            # error code registry with stable IDs
│   └── changelog.md              # spec version history, aligned with language versions
├── grammar/
│   ├── grammar.ebnf              # normative machine-readable grammar
│   ├── tree-sitter/              # grammar.js + src/ + corpus/ (syntax highlighting/LSP)
│   └── syntax/                   # parser-vs-grammar test inputs
├── docs/
│   ├── guide/                    # tutorial, getting started, language tour
│   ├── reference/                # CLI flags, stdlib reference (may be generated from stdlib/)
│   ├── internals/
│   │   ├── pipeline.md           # source -> tokens -> AST -> sema -> IR -> target
│   │   ├── ir.md  bytecode.md    # instruction reference (generated or curated)
│   │   ├── memory.md             # GC/ownership strategy, object layout, ABI/FFI
│   │   └── dev.md                # debugging tips, how to add a node/instruction
│   ├── rfcs/
│   │   ├── 0000-template.md
│   │   └── 0001-....md           # accepted/rejected design decisions, never deleted
│   └── assets/                   # diagrams, logos
├── examples/
│   ├── hello.<ext>
│   ├── fizzbuzz.<ext>
│   ├── <tours>/                  # 01-basics/, 02-functions/ paired with docs/guide
│   └── <apps>/                   # small real programs (json parser, ray tracer) smoke-tested
├── benchmarks/
│   ├── <bench>/                  # one program per dir + expected result comment
│   ├── harness/                  # timing runner, baseline comparison
│   └── results/                  # gitignored, or summary JSON committed per release
├── scripts/
│   ├── release.sh                # tag, changelog check, tarball, checksums
│   ├── update-corpus.sh          # pull fuzz/golden corpora
│   └── vendor.sh                 # optional third-party dependency intake
├── editors/
│   ├── tree-sitter-<lang>/       # grammar (or symlink to grammar/tree-sitter), queries
│   ├── vscode/ vim/ helix/ zed/  # syntax files + minimal configs, each with README
└── build/                        # GITIGNORED: build/$(CONFIG)/..., build/fuzz/..., build/generated/
```

## Directory contracts

- **`src/` may include `common/` and `lib/` headers, never `tools/`.** Tools depend on `src/` public headers (install/copy stage headers next to objects if the project prefers).
- **`src/runtime/` is compiled into a support library** (`librt.a`) and linked into programs the compiler produces; it must not depend on the compiler's front-end code.
- **`stdlib/` sources are compiled by the language's own compiler** and are put on the default module search path; the compiler itself may embed `prelude.<ext>` at build time (generated header in `build/generated/`).
- **`tests/conformance/` files are self-describing**: header comments declare `// expect:`, `// expect-error: E0123`, `// exit: 1`, `// args: ...`. A test file with no `// run` marker is expected to typecheck only.
- **`grammar/` is the single source of truth** for syntax; any edit to `grammar.ebnf` or `grammar/tree-sitter` must update `spec/02-grammar.md` and the parser-generated code in the same change.
- **`spec/diagnostics.md` owns diagnostic codes** (e.g. `E0102`); the compiler emits those IDs and `tests/conformance/diagnostics/` references them by ID so message wording can change safely.
- **`examples/` must build and run in CI**; example outputs shown in `docs/guide/` come from running the file, not hand-copied.

## Minimal start

```text
./
├── README.md  LICENSE  .gitignore  Makefile
├── src/
│   ├── main.c  lexer.c  parser.c  ast.h  sema.c  codegen.c
├── tests/
│   ├── conformance/basic/*.lang
│   └── run-tests.sh
├── examples/hello.<ext>
└── docs/guide/getting-started.md
```

Split `src/lexer.c` into `src/lexer/` only when there is a second file for that stage. Add `spec/`, `grammar/`, `stdlib/`, `tools/`, and `editors/` as the project earns them.
