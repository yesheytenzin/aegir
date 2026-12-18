# Aegir

Aegir is a C-family systems programming language with explicit types,
deterministic semantics, and no undefined behavior in well-typed code.
**M4 ("usable language", version `0.5.0-m4`)** builds on the verified
bytecode/native pipeline, contracts/verification, debug info, concurrency, and
FFI with modules, an in-language standard library, arrays and `for` loops,
strings/assert/heap primitives, generics, nested aggregates, a complete tool
chain (`fmt`, `lint`, `doc`, `test`, `lsp`, `bench`), packages with
manifest/lock/vendor/offline and a content-addressed build cache, a
tree-sitter grammar + editor configs, a reorganized example corpus, and
expanded benchmarks.

The normative specification is [`spec/`](spec/00-overview.md) and the grammar
is [`grammar/grammar.ebnf`](grammar/grammar.ebnf); this README is explanatory
and defers to the specification.

## Quick start

```sh
make CONFIG=release -j"$(nproc)"     # builds build/release/lang and librt
build/release/lang version           # aegir 0.5.0-m4
build/release/lang run examples/tour/hello.agr
build/release/lang fmt --check examples/tour/hello.agr
build/release/lang lint examples/tour/hello.agr
build/release/lang test tests/stdlib
build/release/lang doc --check
build/release/lang verify examples/tour/m3_tour.agr --list
build/release/lang build examples/tour/hello.agr -o /tmp/hello_native
build/release/lang build --emit=ir examples/tour/hello.agr
build/release/lang build --emit=c examples/tour/hello.agr
build/release/lang run --release examples/tour/hello.agr
build/release/lang check examples/tour/hello.agr
make spec-check                      # spec/grammar/features/diagnostics/budget lockstep
make test                            # full VM/ref/native/tools/LSP/package/doc gates
make bench                           # Aegir/C/Rust benchmarks + compile/startup/footprint budgets
make gate                            # local CI mirror (debug/release/asan/tsan + all gates)
```

Health output for the hello program:

```agr
// Aegir quick-start program
i32 main() {
    print_str("hello, world!");
    print_nl(); // expect: hello, world!
    return 0;
}
```

Parse/typecheck with `lang check` (exit 0, no output) or inspect the JSON
diagnostics schema with `--json`. Runtime traps exit 101 with source frames.

## A taste of Aegir

```agr
// no_run: standard M4 feature tour; see examples/tour/m4_tour.agr
import collections::vec;

enum Option[T] {
    None,
    Some(T)
}

T get_or[T](Option[T] o, T dflt) {
    match (o) {
        Option::Some(v) => { return v; }
        Option::None => { return dflt; }
    }
}

i32 main() {
    i32[3] nums = [1, 2, 3];
    i64 sum = 0;
    for (i64 i = 0; i < 3; i = i + 1) {
        sum = sum + (nums[i] as i64);
    }
    print_i64(sum);
    print_nl();
    Option[i32] value = Option[i32]::Some(7);
    print_i32(get_or[i32](value, 0));
    print_nl();
    return 0;
}
```

(Note: the prelude already provides `Option`/`Result`; defining them as above
would be `E0302` in a real program. The runnable version is
[`examples/tour/m4_tour.agr`](examples/tour/m4_tour.agr).)

Statements end with semicolons, declarations put the type before the name,
newlines are whitespace (no ASI and no `:=`), and every local has an explicit
type and initializer. Structs/enums are move-only; `Thread` is move-only;
`chan`/`mutex`/`atomic`/`buf` are Copy handles; fixed arrays of Copy scalars
are Copy values; references `&T`/`&mut T` are parameter-only views.

## Language surface (M4)

* **Modules:** top-level `import a::b;` resolves under the entry directory,
  stdlib root, then package dependency roots; cycles are `E0340`, missing
  modules `E0341`. `stdlib/prelude.agr` is auto-imported and provides
  `Option[T]`, `Result[T, E]`, and predicates/unwraps.
* **Types:** `void`, `bool`, `i32`, `i64`, `u32`, `u64`, `str`, `chan`,
  `mutex`, `atomic`, predeclared `Thread`/`buf`, generic nested structs/enums,
  fixed arrays `T[N]` (1..65,536 Copy-scalar elements), and parameter-only
  references.
* **Expressions/statements:** `for (init; cond; step)`, `while`, `if`/`else`,
  `match`, arrays/indexing (`a[i]`), string builtins (`str_len`, `str_byte`,
  `str_slice`, `str_concat`, `str_eq`), `assert`, `eprint_*`, `buf_*`/`slot_*`
  primitives, contracts (`requires`/`ensures`/`invariant`/`decreases`),
  `spawn`/channels/mutex/atomics, and value-only `extern "C"` FFI.
* **Standard library (in Aegir source):** `prelude`, `core`, `io`, `math`,
  `os`, `testing`, `text::string`, `collections::{vec,map,set}` — validated
  doc comments, generated references in
  [`docs/reference/stdlib/`](docs/reference/stdlib/index.md), and executable
  doc examples.
* **Diagnostics:** 60 compile codes (`E0000`–`E0346`), 14 traps
  (`R0000`–`R0013`), 7 lint warnings (`W0101`–`W0106`, `W0199`), all
  registered in [`spec/diagnostics.md`](spec/diagnostics.md) with entries in
  [`docs/reference/errors.md`](docs/reference/errors.md).

## Tooling

| Command | Purpose |
|---|---|
| `lang run <file> [--release] [--json] [-v]` | compile/execute (VM default, native `--release`) |
| `lang build [<file>] [-o P] [--emit=c\|ir] [-O0..-O3] ...` | native C backend build; package-aware cache |
| `lang check [<file>] [--json] [-v]` | parse + typecheck only |
| `lang verify <file> [--list] [--json] [--no-cache] [--solver P]` | contract proof obligations, waivers, proof cache |
| `lang fmt [files...] [--check] [--stdin] [--json] [--line-width=N]` | canonical comment-preserving formatter |
| `lang lint <files...> [--json] [--fix] [--allow W####] [--deny W####]` | typed-AST lint rules + structured fixes |
| `lang doc [check\|build] [--check] [--json]` | validate/generate `docs/reference/stdlib/` |
| `lang test [paths...] [-run <re>] [--docs] [--native] [--json]` | conformance/stdlib/example + doc-example runner |
| `lang lsp [--stdio]` | JSON-RPC 2.0 language server (UTF-16 positions, diagnostics/hover/definition/completion/symbols/formatting/code actions) |
| `lang bench [--check] [--compile] [--json]` | benchmark corpus + compile/startup/footprint budgets |
| `lang add/remove/update/tree/fetch/vendor` | path-dependency package management, lockfile, vendor/offline |
| `lang version`, `lang --help` | version and command help |

Common flags: `--color=auto|always|never`, `--no-color`, `NO_COLOR`,
`--max-errors <N>` (single-diagnostic pipeline), and `--json` versioned
(`schema_version: 1`) output for every tool. Run `lang <command> --help` for
exact usage; see [`docs/reference/cli.md`](docs/reference/cli.md).

## Packages and build cache

Single-file programs need no manifest. A directory with `lang.toml` forms a
package with path dependencies, optional features, a `compiler` constraint, a
deterministic `lang.lock`, `--locked`/`--offline`, `lang vendor`/`fetch`/`tree`,
and a content-addressed native build cache under `build/<config>/cache`
(override `LANG_CACHE`; bypass `--no-cache`). No build scripts, git/registry
fetching, or network access exist in M4. See
[`spec/packages.md`](spec/packages.md) and
[`docs/internals/packages.md`](docs/internals/packages.md).

```toml
# lang.toml
name = "myapp"
version = "0.1.0"
entry = "main.agr"
compiler = ">=0.5.0"
features = ["fast"]

[dependencies]
util = { path = "../util" }

[features]
fast = []
```

## Repository layout

| Path | Contents |
|---|---|
| `src/` | C11 compiler (`lexer`, `parser`, `sema`, `ir`, `codegen`, `vm`, `runtime`, `verify`, `driver`, `tools`, `common`) |
| `stdlib/` | in-language standard library + validated doc comments |
| `spec/` | normative specification (`00`–`08`, `10`–`18`, diagnostics/features/version/budgets) |
| `grammar/` | `grammar.ebnf` + `tree-sitter/` grammar, queries, corpus |
| `docs/` | guide, reference (incl. generated stdlib), internals, RFCs, migrations |
| `tools/` | spec-check, benchmark runner, stdlib DAG checker |
| `tests/` | conformance corpus, host unit tests, fuzz targets/corpus, properties, verify, security, debug, tools, LSP, examples, golden |
| `examples/` | runnable `tour/`, `apps/`, `patterns/`, `solutions/` corpus ([README](examples/README.md)) |
| `benchmarks/` | Aegir/C/Rust benchmark pairs + committed results ([README](benchmarks/README.md)) |
| `editors/` | minimal vim/helix/vscode/zed configs wiring tree-sitter + `lang lsp` |
| `scripts/` | CI/release/docs/forbidden-call gates |

## Documentation

* [Getting started](docs/guide/getting-started.md) and [guide index](docs/guide/README.md)
* [Language reference](docs/reference/language.md)
* [CLI reference](docs/reference/cli.md)
* [Error and warning reference](docs/reference/errors.md)
* [Standard library reference](docs/reference/stdlib/index.md)
* [Feature/coverage maps](docs/reference/coverage.md)
* [Internals](docs/internals/pipeline.md) (pipeline, modules, memory, tools, LSP, packages/cache, security, TCB, debugging, release)
* [Migration notes](docs/guide/migration/README.md) (including [0.5.0-m4](docs/guide/migration/0.5.0-m4.md))
* [Changelog](CHANGELOG.md), [Contributing](CONTRIBUTING.md), [Security](SECURITY.md)

## Verification and gates

`make spec-check` validates the feature matrix, grammar productions, keyword/
builtin/diagnostic/trap/warning budgets, docs anchors, deferred probes, and
`--docs` mode. `make test` runs conformance parity (VM/reference/native), FFI,
goldens, properties, verify, security (including package manifest/vendor
hardening), debug/gdb, examples, tool/package/cache tests, LSP transcripts,
`lang test --docs`, `lang doc --check`, and docs link checks. `make unit`,
`make fuzz`, `make tsan-test`, `make bench`, `make release-dry-run`, and
`make gate`/`scripts/ci-local.sh` cover host tests, fuzzing, TSan, benchmark
budgets, reproducible release artifacts, and the full CI mirror.

## Deferred beyond M4

Match expressions/wildcards/guards, floats, slices/raw pointers, string
indexing/ordering operators, reference locals/fields, globals/constants,
compound assignment, bitwise/shift operators, error values/`?`, exceptions,
`unchecked`, refinement types, pointer/string/callback FFI, generic concurrency
payloads/RAII/async/select, git/registry package sources/version solving,
incremental separate compilation/parallel package builds, LLVM/direct
backends/self-hosting, and compatibility codemods remain explicitly deferred
in [`spec/features.toml`](spec/features.toml) and `spec/00-overview.md` §00.6.
