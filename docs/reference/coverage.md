# Specification, grammar, diagnostics, and documentation coverage

This map links normative surfaces to their implementation, tests, and user
documentation. `make spec-check` enforces the machine-checkable portions
(`spec/features.toml`, grammar production coverage, keyword/builtin/diagnostic/
trap/warning budgets, error-doc anchors, deferred probes, and `--docs` mode).

## Spec files

| Spec | Normative scope | Docs |
|---|---|---|
| `spec/00-overview.md` | goals, M5 model, deferred §00.6, conformance | README, guide index |
| `spec/01-lexical.md` | bytes, keywords (51), integer/float/string/interpolated literals, punctuation (`..` range, `->`), limits | language reference |
| `spec/02-grammar.md` | grammar conventions, expressions, M2–M5 additions | language reference, `grammar.ebnf` |
| `spec/03-types.md` | types, builtins (82, incl. `slice_len` and concurrency/timer/raw/allocator APIs), arrays/slices/raw pointers, generics, traits/bounds/generic traits/`From`, associated types, practical higher-kinded constructor parameters, inherent methods, generic concurrency payload handles/builtins, Send/Share marker impls, thread-local globals/allocators, first-class function values/lambdas/closures and combinators, typed exceptions with cross-thread propagation/backtraces, casts, match (statements/expressions, patterns, guards), scopes, production safety typing (§03.22) | language reference, stdlib |
| `spec/04-expressions.md` | evaluation, arithmetic/bitwise/shift operators and traps, aggregates, arrays, strings, interpolation/format specifiers, slice/pointer and error-value evaluation (§04.23) | language reference |
| `spec/05-statements.md` | blocks, assignment, control flow, `for`, match | language reference |
| `spec/06-declarations.md` | functions, structs, enums, generics, traits/impls, extern, main, module and block constants | language reference |
| `spec/07-memory.md` | Copy/move, borrows, cost model, Send/Share, heap, aggregates, slices/pointers/dynamic-array storage (§07.12) | language reference, internals/memory |
| `spec/08-errors.md` | phases, diagnostics, traps, exit codes, JSON | errors, CLI |
| `spec/concurrency.md` §10 | threads/channels/mutex/atomics, generic payload handles, ordered atomics/fences, `select`, scoped threads, stackful work-stealing `async` tasks/timers, Send/Share marker impls, thread-local state/allocators, raw-pointer lock-free nodes | language reference |
| `spec/ffi.md` §11 | `extern "C"` ABI: values, pointers, references, slices, `str`/C strings, callbacks, ownership helpers, `@repr(c)`, exports/headers, `unchecked` boundary | language reference |
| `spec/runtime.md` §12 | native pipeline, bytecode v9, optimizer, librt, timing, security | internals/pipeline, optimizer, abi |
| `spec/contracts.md` §13 | contracts, obligations, solvers, waivers, verify, traps | guide/tooling, errors |
| `spec/modules.md` §14 | imports/resolution, prelude, `pub` visibility/E0371, module limits | guide/modules, internals/modules |
| `spec/packages.md` §15 | manifest, lock, resolver, vendor/offline, cache | guide/modules, internals/packages |
| `spec/style.md` §16 | canonical formatter rules | guide/tooling |
| `spec/tooling.md` §17 | fmt/lint/doc/test/lsp/bench/audit/color CLI contracts | CLI reference, guide/tooling |
| `spec/stdlib.md` §18 | stdlib modules, APIs, conventions | generated stdlib reference, guide/stdlib |
| `spec/diagnostics.md` §09 | 100 E codes, 16 R traps, 8 W warnings | errors reference (anchors for every code) |
| `spec/version.md` §V | version alignment, compatibility, history | CHANGELOG, migration notes |
| `spec/features.toml` | accepted/deferred feature matrix + conformance paths | spec-check |
| `spec/budgets.toml` | simplicity/compile budgets | spec-check, bench |

## Diagnostics, traps, and warnings

* Every registered code has an `<a id="CODE"></a>` entry in
  [`docs/reference/errors.md`](errors.md) with meaning, fix example, and spec
  sections; `check_spec.py` verifies both directions of the registry/anchor
  mapping.
* Compile diagnostics have conformance fixtures (`tests/conformance/
  diagnostics/` and `tests/conformance/runtime/`) or, for package codes
  `E0345`/`E0346` and runtime paths `E0000`/`R0004`/`R0005`, targeted tests in
  `tests/tools/`, unit tests, and `tests/ffi/`.
* Lint warnings have fixtures under `tests/conformance/lint/` and rule/fix
  tests in `tests/tools/run_tool_tests.sh`.

## Standard library and tooling coverage

| Surface | Generated docs / guide | Tests |
|---|---|---|
| `stdlib/**/*.agr` | `docs/reference/stdlib/` (must match `aegir doc --check`) | `tests/conformance/stdlib`, `tests/stdlib`, `aegir test --docs`, DAG checker |
| `examples/` | `examples/README.md`, guide/reference references | `tests/examples/run-examples.sh`, `aegir fmt --check`, `aegir lint` |
| `benchmarks/` | `benchmarks/README.md`, `benchmarks/results/summary.md` | `make bench`, `aegir bench --check --compile` |
| Tree-sitter/editors | `grammar/tree-sitter/`, `editors/README.md` (Vim syntax, Helix, VS Code TextMate fallback, Zed, Emacs) | `tests/tools/check_corpus.py` (CLI when installed, structural validation + editor syntax surface checks) |
| Formatter config | `spec/style.md` §16.1, `spec/tooling.md` §17.1, CLI/tooling guide | `tests/tools/run_tool_tests.sh` fmt-config cases, `tests/lsp/run_lsp_tests.py` formatting config cases |
| Packages/cache | `docs/internals/packages.md`, guide/modules | `tests/tools/run_pkg_cache_tests.py`, `tests/tools/run_pkg_phase3_tests.py`, `tests/tools/run_pkg_registry_tests.py`, `tests/security` |
| LSP | `docs/internals/lsp.md`, editors | `tests/lsp/run_lsp_tests.py` |
| `spec/compatibility.md` | M5 stability tiers, deprecation, `aegir fix`, compat corpus, removed syntax (§20) | `docs/reference/stability.md`, migration guide, `aegir fix` docs |
| `spec/bootstrap.md` | M5 bootstrap subset, stage graph, fixpoint, dual stdlib, retirement (§19) | `docs/internals/bootstrap.md`, selfhosting guide |
