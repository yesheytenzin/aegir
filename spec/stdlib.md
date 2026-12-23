# Aegir M5 — Standard Library

The standard library lives in `stdlib/` and is written in Aegir source
(`.agr`), compiled by the same compiler and prelude as user code. Only the
documented runtime primitives (`librt` and the builtins in §03.2/§03.17) are
implemented in C. Every public item carries a validated doc comment
(`aegir doc --check`), and the module import graph is an acyclic DAG enforced
by CI (`tools/docs/check_stdlib_dag.py`).

## §18.1 Module layout and stability

| Module | File | Stability | Responsibility |
|---|---|---|---|
| `prelude` (auto-imported) | `prelude.agr` | stable | `Option[T]`, `Result[T, E]`, `Error`, predicates/unwrap/combinator helpers |
| `core` | `core/mod.agr` | stable | integer `min`, `max`, `clamp`, `abs`, checked/truncating conversions |
| `collections::vec` | `collections/vec.agr` | stable | growable `Vec[T]` over explicit slot buffers |
| `collections::map` | `collections/map.agr` | stable | insertion-ordered `Map[K, V]` (linear scan) |
| `collections::set` | `collections/set.agr` | stable | `Set[T]` over explicit slot buffers |
| `collections::lockfree` | `collections/lockfree.agr` | stable | unchecked-gated raw-pointer `i64` Treiber stack and Michael-Scott queue |
| `collections::arena` | `collections/arena.agr` | stable | growable RAII region allocator `Arena` for `i64` slots |
| `text::string` | `text/string.agr` | stable | prefix/suffix/find/contains, repeat, trim, digit/from_i64/parse_i64 |
| `io` | `io/mod.agr` | stable | stdout/stderr line and label helpers |
| `math` | `math/mod.agr` | stable | `gcd_u64`, `lcm_u64`, `clamp_i64`, `isqrt_u64`, seedable `Rng` |
| `os` | `os/mod.agr` | stable | platform/path constants and channel/mutex/atomic wrappers |
| `testing` | `testing/mod.agr` | stable | assertion helpers (`testing_expect_*`) |
| `sync` | `sync.agr` | stable | RAII `MutexGuard` over `mutex` handles (`mutex_guard`) |

Dependency DAG: `prelude` has no imports; `math -> core`; all other modules
have no stdlib module imports (`sync` uses only builtins and `drop`). Importing a module outside this graph or a
non-existent module is `E0341`/`E0342` as appropriate; cycles are rejected by
the front end (`E0340`). `aegir doc --check` validates doc completeness and
generated references; `tools/docs/check_stdlib_dag.py` checks edges.

## §18.2 Prelude API

`Option[T]` = `None | Some(T)` and `Result[T, E]` = `Ok(T) | Err(E)` are
generic move-only enums (nested payloads allowed). `Error` is the non-generic
prelude enum `Message(str) | Code(i64)`; `throw Error` values propagate to
`try`/`catch` (§03.22, §05.18). `From[E]` is the prelude generic conversion
trait `pub trait From[E] { Self from(E value); }`; implementations
`impl From[Source] for Target { Target from(Source e) { ... } }` let `?`
convert differing error types statically (`E0409` when none/multiple/invalid;
§03.18, §03.22). All helpers consume their argument (move) and are generic
over `T`/`E`/`U`/`F`:

* Predicates and fallback unwrap:
  `option_is_some[T](Option[T]) -> bool`, `option_is_none[T](Option[T]) -> bool`,
  `option_unwrap_or[T](Option[T], T) -> T`,
  `result_is_ok[T, E](Result[T, E]) -> bool`,
  `result_is_err[T, E](Result[T, E]) -> bool`,
  `result_unwrap_or[T, E](Result[T, E], T) -> T`.
* `Option` combinators (combinator bodies allocate nothing; `fn` parameters
  are first-class function values §03.22, so each call may pass a defined
  top-level function name or a lambda/closure; capture-free lambdas/named
  functions allocate nothing while closures allocate only their captured
  environment at creation):
  `option_map[T, U](Option[T], fn(T) -> U) -> Option[U]` applies `f` only to
  `Some` values; `option_and_then[T, U](Option[T], fn(T) -> Option[U]) ->
  Option[U]` chains another `Option`-returning step; `option_or_else[T]
  (Option[T], fn() -> Option[T]) -> Option[T]` calls `f` only on `None`;
  `option_unwrap_or_else[T](Option[T], fn() -> T) -> T` calls `f` only on
  `None`; `option_ok_or[T, E](Option[T], E) -> Result[T, E]` converts `Some(v)`
  to `Ok(v)` and `None` to `Err(err)`; `option_ok_or_else[T, E](Option[T],
  fn() -> E) -> Result[T, E]` computes the error with `f` only on `None`.
* `Result` combinators: `result_map[T, U, E](Result[T, E], fn(T) -> U) ->
  Result[U, E]` maps `Ok`; `result_map_err[T, E, F](Result[T, E], fn(E) -> F)
  -> Result[T, F]` maps `Err`; `result_and_then[T, U, E](Result[T, E],
  fn(T) -> Result[U, E]) -> Result[U, E]` chains `Ok`; `result_or_else[T, E, F]
  (Result[T, E], fn(E) -> Result[T, F]) -> Result[T, F]` recovers `Err`;
  `result_unwrap_or_else[T, E](Result[T, E], fn(E) -> T) -> T` returns the `Ok`
  payload or calls `f` with the error; `result_ok[T, E](Result[T, E]) ->
  Option[T]` and `result_err[T, E](Result[T, E]) -> Option[E]` convert to
  `Option`, discarding the other payload. Callbacks are never invoked when the
  combinator's short-circuit branch is not taken, so side effects and moves
  follow the same rules as `match`.

## §18.3 Collections

Collections use explicit slot buffers (`buf_new`/`buf_reserve`/`slot_load`/
`slot_store`/`buf_free`) to store `i64`-encoded values; elements/keys are Copy
scalar types or `str`, and `Map`/`Set` keys must support `==` (bool,
integers, `str`). All collection functions are generic and monomorphized by
the compiler. Allocation is explicit: callers must call `vec_free`,
`map_free`, or `set_free`; operations that could exceed capacity reallocate,
and failures trap `R0013`; invalid indices/slots trap `R0010`.

* `Vec[T]`: `vec_new[T]()`, `vec_with_capacity[T](i64)`, `vec_push[T](&mut
  Vec[T], T)`, `vec_get[T](&Vec[T], i64) -> Option[T]`, `vec_set[T](&mut
  Vec[T], i64, T) -> bool`, `vec_pop[T](&mut Vec[T]) -> Option[T]`,
  `vec_clear[T](&mut Vec[T])`, `vec_len[T](&Vec[T]) -> i64`,
  `vec_is_empty[T](&Vec[T]) -> bool`, `vec_free[T](&mut Vec[T])`.
  `vec_get`/`vec_pop` return `None` for out-of-range; `vec_set` returns false
  for out-of-range and true after storing.
* `Map[K, V]`: `map_new[K, V]()`, `map_insert[K, V](&mut Map[K, V], K, V) ->
  bool` (replaces the value in place and returns false when the key already
  exists, preserving the original insertion position; returns true when a new
  entry is added),
  `map_get[K, V](&Map[K, V], K) -> Option[V]`,
  `map_contains[K, V](&Map[K, V], K) -> bool`,
  `map_remove[K, V](&mut Map[K, V], K) -> bool`,
  `map_key_at`/`map_value_at` `(…, i64) -> Option[…]`, `map_len`,
  `map_clear`, `map_free`, and `map_find_index` (public helper returning
  slot index or -1).
* `Set[T]`: `set_new[T]()`, `set_contains[T](&Set[T], T) -> bool`,
  `set_insert[T](&mut Set[T], T) -> bool` (false if present),
  `set_remove[T](&mut Set[T], T) -> bool`, `set_len`, `set_clear`,
  `set_free`, and `set_find_index`.
* `collections::lockfree` (§10.11): `LfStack` (`lf_stack_new() -> LfStack`,
  `lf_stack_push(&LfStack, i64)`, `lf_stack_pop(&LfStack) -> Option[i64]`,
  `lf_stack_destroy(&mut LfStack)`) and `LfQueue` (`lf_queue_new() ->
  LfQueue`, `lf_queue_push(&LfQueue, i64)`, `lf_queue_pop(&LfQueue) ->
  Option[i64]`, `lf_queue_destroy(&mut LfQueue)`). Nodes are raw-allocated
  immutable `i64` words linked with pointer-level seq_cst atomics;
  popped nodes remain in a retirement list until quiescent destroy (no ABA).
  `LfStack`/`LfQueue` declare explicit `impl Send`/`impl Share` so scoped
  borrows can share a handle with workers. The module's eight raw-node sites
  carry inline `unchecked` invariant annotations and are reported by
  `aegir audit`; no unsafe operation is hidden outside those sites.
* `collections::arena`: `Arena` (`arena_new(i64) -> Arena`,
  `arena_alloc_i64(&mut Arena, i64) -> i64`,
  `arena_get_i64(&Arena, i64) -> i64`,
  `arena_set_i64(&mut Arena, i64, i64)`,
  `arena_used(&Arena) -> i64`, `arena_cap(&Arena) -> i64`,
  `arena_reset(&mut Arena)`, `arena_free(Arena)`). Backed by an explicit slot
  buffer released deterministically by `drop Arena` inside a single inline
  `unchecked` invariant site. Out-of-range `idx` in `arena_get_i64`/
  `arena_set_i64` traps `R0012`; `arena_reset` resets `used` to 0 without
  freeing capacity.

## §18.4 Text, math, I/O, OS, and testing APIs

* `text::string`: `str_starts_with`, `str_ends_with`, `str_find_byte(str,
  i32) -> i64` (-1 if absent), `str_contains(str, str)`, `str_repeat(str,
  i64)` (negative count traps `R0013`), `str_trim(str)` (ASCII whitespace),
  `str_digit(i32) -> str`, `str_from_i64(i64) -> str`, `str_parse_i64(str)
  -> Option[i64]` (strict decimal with optional leading `-`, handles i64 min).
  These build on the builtin string primitives and may trap `R0013` on
  allocation/size overflow.
* `math`: `math_gcd_u64`, `math_lcm_u64`, `math_clamp_i64(value, lo, hi)`
  (requires `lo <= hi`, `R0006` otherwise), `math_isqrt_u64`, `struct Rng {
  u64 state; }`, `rng_new(u64) -> Rng`, `rng_next(&mut Rng) -> u64` (LCG),
  `rng_range_i64(&mut Rng, i64, i64) -> i64`.
* `core`: `core_min_i64`, `core_max_i64`, `core_clamp_i64`, `core_abs_i64`,
  `core_i64_to_i32(i64) -> Option[i32]`,
  `core_i64_to_i32_trunc(i64) -> i32`, `core_i64_checked_add(i64, i64) ->
  Option[i64]`.
* `io`: `io_print_line(str)`, `io_print_i64_line(i64)`,
  `io_print_i32_line(i32)`, `io_print_bool_line(bool)`,
  `io_print_label_i64(str, i64)`, `io_eprint_line(str)`; all unbuffered.
* `os`: `os_platform() -> str` (`"linux"`/`"macos"`/`"unix"`/`"unknown"` per
  compile target), `os_path_separator() -> str`, channel wrappers
  `os_channel_create/send/recv/close`, mutex wrappers
  `os_mutex_create/lock/unlock`, atomic wrappers
  `os_atomic_create/load/store/add/cas`, mirroring the builtins.
* `testing`: `testing_expect_true(bool)`, `testing_expect_false(bool)`,
  `testing_expect_eq_i32/i64/bool/str(actual, expected)`; failures trap via
  `assert` (`R0012`) with no stdout output; pass silently.

## §18.5 Tests and doc examples

* Conformance: `tests/conformance/stdlib/*.agr`, `tests/conformance/m5/combinators.agr`,
  and `tests/stdlib/stdlib_test.agr`.
* Doc tests: `aegir test --docs` compiles and runs every `@example` in
  generated `docs/reference/stdlib/*.md`; `aegir doc --check` ensures generated
  markdown matches source doc comments.
* `aegir lint` and `aegir fmt --check` are clean on the stdlib (or contain an
  explicit justified `// lint: allow(...): reason` suppression).


## §18.9 Deprecations (M5)

The `os_channel_create`, `os_channel_send`, `os_channel_recv`, and
`os_channel_close` wrappers in `stdlib/os` are deprecated in M5 in favor of the
existing `chan_create`, `chan_send`, `chan_recv`, and `chan_close` builtins.
They remain stable-accepted during the deprecation window and carry
`@deprecated 0.6.0-m5 <replacement>` doc markers, which drive lint warning
`W0200` and the structured `aegir fix --rule deprecated-item` rewrite
(`spec/compatibility.md` §20.2).

## §18.6 Synchronization (`sync`)

`import sync;` exposes:

* `struct MutexGuard { mutex m; }` — move-only RAII guard for one held
  `mutex` (field `m` public, Copy; no interior mutability or hidden threads).
* `drop MutexGuard` — calls `mutex_unlock(self.m)`; runs deterministically at
  scope exit/early return/`?` early return/temporary discard (§07.9).
* `MutexGuard mutex_guard(mutex m)` — `mutex_lock(m)` then returns
  `MutexGuard { m: m }`; `m` must not already be held by the calling thread
  (non-reentrant per §10.3), and the returned guard owns the unlock.

`MutexGuard` wraps the payload-less `mutex`; generic `mutex[T]` handles use
`mutex_get`/`mutex_swap` (under an optional explicit `mutex_lock`/
`mutex_unlock`) per §10.6. No generic guard is provided because `drop` targets
must be non-generic (`E0349`).

Example (doc-tested by `aegir doc --check`/`aegir test --docs`):
`import sync; { MutexGuard g = mutex_guard(m); ... } mutex_lock(m);
mutex_unlock(m);` demonstrates deterministic release. `sync` is independent
of the bootstrap subset dual-stdlib trio (`io`/`testing`/`os`) and does not
use `unchecked`.
