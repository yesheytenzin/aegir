# Internals: modules, imports, generics, and the standard library

Normative contracts: `spec/modules.md` §14 and `spec/stdlib.md` §18.

## Loading (`src/driver/frontend.c`)

`aegir_compile_load_path` / `aegir_compile_load_text` load the entry `.agr`,
optionally auto-import `stdlib/prelude.agr`, then recursively process
`import a::b;` declarations. For each import the loader constructs
`a/b.agr` or `a/b/mod.agr` under:

1. the entry file's directory,
2. the stdlib root (`$AEGIR_STDLIB` or paths relative to the `aegir` binary),
3. dependency package roots supplied by `pkg_prepare` (sorted by name).

Canonical paths (`realpath`) deduplicate modules; a module already in the
loading state closes a cycle (`E0340`); missing/unreadable modules are
`E0341` at the `import` keyword. Every module is lexed/parsed into the shared
arena and source map; all top-level declarations share one namespace, so
duplicates across modules are `E0302`. Lex/syntax errors report the module's
path and local span. The source map maps global offsets for diagnostics and
LSP.

## Visibility (`pub`)

Top-level declarations carry `is_pub` parsed from an optional `pub` prefix
(`TK_KW_PUB`) and remain single-namespace. Sema derives a declaration's module
from its name/span offset via `prog->srcmap` (`sema_module_of_offset`); generic
instances copy `is_pub` and their template offset. The checker tracks the
current module per top-level item/function body/initializer (`cur_mod`) and
rejects cross-module references to non-`pub` functions, types, constants,
globals, traits, and impls with `E0368` (`require_visible`). Generic
instantiation temporarily switches to the template's module while resolving
signatures/fields, and impl dispatch skips non-visible impls. Same-module
private helpers remain accessible; prototypes must match definition
visibility (`E0359`). `pkg_interface_describe` emits only `pub` declarations,
so private edits leave the package interface hash and dependent artifact keys
stable while changing the package source hash.

## Semantic model (`src/sema/sema.c`)

* **Generics:** struct/enum/function templates carry up to 8 type parameters
  with optional trait bounds. Use sites with explicit type arguments
  instantiate a concrete clone (`origin` points to the template) cached by
  (template, resolved TypeId tuple). The body pass typechecks each concrete
  instance with its parameter bindings (`sema_push_bind`); recursion depth is
  capped at 32. Bounds are checked at each concrete instantiation (`E0363`).
* **Traits/impls:** top-level `TraitDecl`/`ImplDecl` metadata is validated
  structurally before type/field resolution (supertrait cycles, method sets/
  signatures, coherence overlap by target pattern unification), then concrete
  implementations resolve targets and instantiate method bodies; generic
  implementation/method instances use the same `InstMap` cache keyed by
  `(method template, Self + impl args + method args)`. Method calls resolve
  statically to an implementation method instance and lower to direct calls.
* **Arrays/nested aggregates:** `TY_ARRAY` types are interned by
  (element TypeId, length); arrays are Copy only for Copy scalar elements.
  Struct fields and enum payloads may contain nested aggregates/arrays but not
  by-value recursion or `Thread`. Layout is computed in `src/ir/layout.c`.
* **Prelude:** `Option[T]`/`Result[T, E]` and helpers are ordinary source
  functions compiled with the program; no special compiler cases are needed
  beyond generic monomorphization.
* **Bytecode v8:** lowered modules include the globals table and global load/store ops, array/place ops, generic aggregate
  layouts, string/buf/slot builtins, and the new trap paths; verifier/decoder
  reject mismatched versions.

## Standard library (`stdlib/`)

Modules are plain Aegir source with validated `//` docs (`aegir doc --check`)
and a DAG enforced by `tools/docs/check_stdlib_dag.py`: `prelude` has no
imports, `math -> core`, all other modules are leaves. Collections use the
`buf_*`/`slot_load[T]`/`slot_store[T]` intrinsics with explicit `*_free`
ownership. `make test` compiles stdlib conformance tests, `tests/stdlib`,
doc examples (`aegir test --docs`), and checks `aegir fmt --check`/`aegir lint`
cleanliness.
