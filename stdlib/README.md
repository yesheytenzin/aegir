# Aegir standard library (`stdlib/`)

The standard library is written in Aegir and compiled by the same compiler as
user code (only documented runtime primitives live in `src/runtime/`). Every
public item carries a doc comment validated by `aegir doc --check`, and the
module graph is acyclic and checked in CI (`tools/docs/check_stdlib_dag.py`).

## Modules and stability

| Module | File | Stability | Responsibility |
|---|---|---|---|
| `prelude` (auto-imported) | `prelude.agr` | stable | `Option<T>`, `Result<T, E>`, unwrap/predicate helpers |
| `core` | `core/mod.agr` | stable | numeric min/max/clamp/abs, checked conversions |
| `collections::vec` | `collections/vec.agr` | stable | growable `Vec<T>` over explicit slot buffers |
| `collections::map` | `collections/map.agr` | stable | insertion-ordered `Map<K, V>` (linear scan) |
| `collections::set` | `collections/set.agr` | stable | `Set<T>` over explicit slot buffers |
| `collections::lockfree` | `collections/lockfree.agr` | stable | unchecked-gated raw-pointer Treiber stack and Michael-Scott queue |
| `collections::arena` | `collections/arena.agr` | stable | growable RAII region allocator `Arena` for `i64` slots |
| `text::string` | `text/string.agr` | stable | byte-string prefix/search/trim/format/parse |
| `io` | `io/mod.agr` | stable | stdout/stderr line helpers |
| `math` | `math/mod.agr` | stable | unsigned gcd/lcm/isqrt, clamp, seedable LCG `Rng` |
| `os` | `os/mod.agr` | stable | platform constants, channel/mutex/atomic wrappers |
| `testing` | `testing/mod.agr` | stable | assertion helpers (explicit import) |
| `sync` | `sync.agr` | stable | RAII `MutexGuard` over `mutex` handles |

## Dependency graph (enforced)

Declared imports between stdlib modules must match this DAG:

```text
prelude      (no imports; auto-imported by every compilation)
math     -> core
sync     (builtins + drop only; no stdlib imports)
all other modules: no stdlib module imports
```

`tools/docs/check_stdlib_dag.py` parses every `stdlib/**/*.agr` import and
fails if an edge is missing/extra, if a module imports a non-stdlib module,
or if the graph has a cycle.

## Conventions

- Functions `snake_case`, types `PascalCase`, constructors `*_new`, checked
  fallible APIs return `Option<T>` or `Result<T, E>`.
- Public functions/types have doc comments with a summary, `@param` for each
  parameter, `@returns` for non-void results, `@panics` when a trap is
  possible, `@cost` when allocation or non-trivial work occurs, and an
  `@example` fenced `agr` block that is compiled and run by `aegir test --docs`.
- Allocation is explicit: `Vec`/`Map`/`Set` use runtime slot buffers and
  provide `*_free` functions; `str_concat` allocates tracked process-lifetime
  storage. No hidden allocation, locking, or global mutable state.
- Type parameters (`T`, `K`, `V`, `E`) are monomorphized by the compiler.
  Collection elements must be Copy scalar types or `str` (enforced by the
  compiler intrinsic used for slot storage); `Map`/`Set` keys must support
  `==` (`bool`, integer types, or `str`).
- The stdlib uses explicit documented `unchecked` buffer-release sites
  (`collections::vec`, `collections::map`, `collections::set`, and
  `collections::arena`), with `stdlib-vec-free-001` recorded in
  `spec/unchecked-waivers.toml` and inline invariant annotations for
  map/set/arena; `aegir audit` reports them and all other stdlib source avoids
  `unchecked`.

## Tests

- Conformance: `tests/conformance/stdlib/<module>/*.agr`
- Doc examples: `aegir test --docs`
- Hot-path benchmarks: `benchmarks/vec/`, `benchmarks/strings/`
- `aegir verify` runs over stdlib contracts; `aegir lint` and `aegir fmt --check`
  are clean on all stdlib sources.
