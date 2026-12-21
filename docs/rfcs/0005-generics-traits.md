# 0005: Generic Constraints, Traits, and Monomorphization Caching

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `syntax.generics`, `types.prelude`, `types.recursive_aggregates`, `packages.separate_compilation`, `memory.drop_raii`, `concurrency.send_share`; deferred rows `deferred.generic_constraints`, `deferred.recursive_aggregates` (trait/interface bounds on recursive aggregates only), `deferred.concurrency_advanced` (generic concurrency payload handles are accepted via the type table/cache key encoding in §03.16; Send/Share opt-out traits, thread-local state/allocators, stackful/preemptive async tasks, and pointer-level lock-free nodes remain deferred)
- **Affects:** syntax / types / semantics / stdlib / packages / internals

## Summary

Aegir generics are explicit, monomorphized templates for structs, enums, and
functions with at most 8 type parameters and no type inference; instances are
cached by `(template, resolved argument types)` in-process and by a
content-addressed `.mono` artifact cache for package builds. Type parameters
are currently unconstrained; there is no trait/interface syntax. This RFC
freezes the accepted generics and monomorphization-cache contract in
[`spec/03-types.md`](../../spec/03-types.md) §03.16,
[`spec/06-declarations.md`](../../spec/06-declarations.md) §06.12,
[`spec/modules.md`](../../spec/modules.md) §14.3, and
[`spec/packages.md`](../../spec/packages.md) §15.5, and records the planned
minimal static-dispatch constraint/trait mechanism (and its deferrals) for
future RFC sign-off.

## Motivation

Generic collections, `Option[T]`/`Result[T, E]`, and library APIs need
monomorphized specialization with deterministic compile time and no runtime
metadata or hidden dispatch. Production libraries will eventually need
constraints (for example ordering/equality or arithmetic capabilities) in a
small static-dispatch form that does not add HM inference, user operator
overloading, macros, or dynamic dispatch. The current implementation already
supports generic declarations, recursive `Send`/aggregate checks, prelude
generics, and a per-instantiation monomorphization cache; this RFC records
those accepted semantics and separates them from the still-deferred
trait/constraint design.

## Guide-level explanation

Generic declarations use bracket type parameters and explicit type arguments
at every use:

```agr
struct Box[T] {
    T value;
}

T bump[T](Box[T] b) {
    return b.value + 1;
}

i32 main() {
    Box[i64] a = Box[i64] { value: 5 };
    Box[u64] b = Box[u64] { value: 7 as u64 };
    print_i64(bump[i64](a));
    print_nl();
    print_u64(bump[u64](b));
    print_nl();
    return 0;
}
```

Expected output:

```text
6
8
```

The prelude uses the same mechanism for `Option[T]` and `Result[T, E]`; no
compiler special cases are needed beyond monomorphization. Rules to remember:

* At most 8 type parameters per declaration (`E0205` on the 9th); duplicate
  type parameters are `E0302`. Type parameters are in scope in the
  declaration's field/payload types, function signature/contracts/body, and
  shadow top-level types within that definition.
* Always supply explicit type arguments (`Option[i32]`, `bump[i64](a)`,
  `Option[i32]::Some(v)`, `Box[i32] { ... }`). Missing, extra, or wrong
  arguments are `E0342`; unknown names remain `E0303`. There is no inference.
* Instantiation depth is capped at 32 (`E0343`); recursive generic aggregates
  with a terminating enum base case are accepted with boxed pointer-sized
  layout, while uninhabited by-value cycles are rejected (`E0328`); `Thread`
  and `buf` take no type arguments (`E0342`).
* Generic `extern` declarations are rejected at parse time (`E0202`);
  generic `drop` declarations and drop-managed types in generic aggregates are
  `E0349`.
* `slot_load[T]`/`slot_store[T]`/`slot_get_opt[T]`/`slot_try_push[T]` require
  exactly one explicit type argument `T` that is a Copy scalar or `str`;
  collection elements/keys use the same restriction today.
* Repeated instantiations share one concrete definition; package builds cache
  normalized instantiation IR in `build/<config>/artifacts/mono/<key>.mono`.
* Type parameters have no constraints yet: a generic body may only use
  operations valid for every substitution it is instantiated with (for
  example field access, moves, `match`), and `==`/`+` are usable only where
  the concrete type supports them. Traits/constraints are not accepted
  syntax; the planned direction is a minimal static-dispatch constraint
  mechanism monomorphized through the same cache.

## Reference-level specification

### Accepted current semantics

Normative rules: [`spec/03-types.md`](../../spec/03-types.md) §03.16,
[`spec/06-declarations.md`](../../spec/06-declarations.md) §06.12,
[`spec/modules.md`](../../spec/modules.md) §14.2–§14.3,
[`spec/packages.md`](../../spec/packages.md) §15.5,
[`spec/stdlib.md`](../../spec/stdlib.md) §18.2–§18.3,
[`spec/07-memory.md`](../../spec/07-memory.md) §07.8–§07.9, and
[`spec/concurrency.md`](../../spec/concurrency.md) §10.1. Grammar:
`generic_params`/`type_args` in
[`grammar/grammar.ebnf`](../../grammar/grammar.ebnf). Diagnostics `E0342` and
`E0343` in [`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2 and
[`docs/reference/errors.md`](../reference/errors.md#E0342).

1. **Declarations and limits.** Structs, enums, and functions may carry at
   most 8 type parameters (9th is `E0205`); duplicate type parameters are
   `E0302`. Type parameters are identifiers scoped to that declaration's field
   or payload types (struct/enum) or to parameter/return types, contracts, and
   body (function), shadowing top-level types within the definition. A generic
   `extern` declaration is rejected at parse (`E0202` on `[`).
2. **Instantiation and typing.** Generic definitions are templates
   instantiated only through explicit type arguments in type positions, calls,
   variant constructors, struct literals, or as a type argument of another
   instantiation. Using a generic without arguments, wrong arity, or arguments
   on a non-generic name is `E0342`; unknown names are `E0303`. `Thread` and
   `buf` accept no type arguments (`E0342`). Type arguments may be arrays,
   references where references are otherwise allowed (parameters), or
   instantiated user types, subject to existing field/array/aggregate
   restrictions. Instantiating recursively substitutes type arguments and
   interns a unique concrete declaration; recursion deeper than 32 is `E0343`.
   Recursive generic aggregate definitions are accepted when their concrete
   instantiation's SCC is inhabited by a terminating enum base case (for
   example `Option[Node[T]]::None` or `List[T]::Nil`) and use boxed
   pointer-sized values; uninhabited cycles are `E0328`.
3. **Instance cache and diagnostics.** Instances are cached by
   `(template, resolved argument TypeIds)` so repeated uses share one
   definition; each concrete instance's body is typechecked once and
   diagnostics report the originating template source span. Monomorphization
   is deterministic and allocates no runtime metadata. Prelude `Option[T]` /
   `Result[T, E]` and slot builtins use the same mechanism; `Option`/`Result`
   are move-only generic enums with nested payloads allowed.
4. **Interactions.** `Send` derivation is recursive over fields, payloads, and
   arrays for concrete instantiations; a generic instantiation containing a
   non-Send field (for example `buf`, `Thread`, or a reference) is `E0332` at
   a `spawn` argument. Drop-managed types cannot be aggregate/generic fields
   (`E0349`). Generic structs/enums follow the ordinary user-aggregate
   value/move rules of §07.1 (every user struct/enum is move-only; reading a
   Copy scalar field does not move the aggregate). Generic functions may
   return references under the non-escaping rules of §07.2 (for example
   `&T ident[T](&T p)`).
5. **On-disk monomorphization cache (package builds).** Generic function
   instances are keyed by SHA-256 over compiler version, IR version, runtime
   ABI, target, flags, template source slice hash, concrete instantiation
   signature, and concrete type arguments; entries live at
   `<root>/build/<config>/artifacts/mono/<key>.mono` and contain normalized
   instance IR with a self-describing header recording key, byte length, and
   body SHA-256. Malformed/corrupted entries are rejected and re-emitted;
   unrelated source edits reuse entries; template body or type-argument changes
   produce new keys. Package interface descriptors include generic parameters
   and generic signatures so interface changes invalidate dependents
   ([`spec/packages.md`](../../spec/packages.md) §15.5).
6. **Compile-time bounds.** Generic instantiation must remain bounded and
   cached with no superlinear explosion; the generic-heavy probe enforces
   check/build budgets in [`spec/budgets.toml`](../../spec/budgets.toml)
   (`max_generic_check_ms`, `max_generic_build_ms`, plus hello/stdlib/medium/
   incremental/cached budgets). Cache/artifact keys and outputs are
   deterministic and independent of `-j`.

### Deferred items and open policy decisions

Trait/interface constraints are **not accepted** today
(`deferred.generic_constraints` in [`spec/features.toml`](../../spec/features.toml);
[`spec/00-overview.md`](../../spec/00-overview.md) §00.6). The production
plan's direction (Phase 1 item 5) is a minimal static-dispatch generic
constraint/trait mechanism for production stdlib and user libraries,
monomorphized through the monomorphization cache; it must reject HM inference,
user operator overloading, macros, and dynamic dispatch by default and respect
`spec/budgets.toml`. Its design requires a future RFC and maintainer
sign-off. Deferred items and policy decisions include:

* Constraint/trait syntax and declaration forms (`interface`/`trait`/bounds),
  conformance checking, coherence/overlap rules, and static dispatch lowering.
* Generic methods, associated types, higher-kinded generics, and any
  constraint-based error conversion (RFC [0003](0003-error-values.md)).
* Non-Copy generic collection storage (current collections accept Copy scalar
  or `str` elements/keys), generic destructors (`E0349`), and trait
  objects/dynamic dispatch (rejected by default). Generic concurrency payload
  handles (RFC [0006](0006-concurrency.md)) are accepted via type-table
  interning and serialized `(kind, payload TypeId)` cache keys; Send/Share
  opt-out traits remain deferred.
* Whether constraints are purely static and erased/monomorphized, and how
  diagnostics and cache keys represent constraint instantiations. There is no
  accepted `where` clause, `impl` block, trait keyword, or operator overloading
  syntax; none should be assumed by users until an RFC is accepted.

## Proof obligations and tests

Invariants: instances are unique per `(template, concrete arguments)` and
deterministic; recursion/depth and aggregate cycles are rejected before layout;
generic diagnostics point at the origin template span; cache keys cover every
correctness-affecting input; corrupted caches rebuild; no runtime type metadata
is emitted.

* Conformance: `tests/conformance/m4/generics_option_result.agr`,
  `tests/conformance/m4/struct_nested.agr`,
  `tests/conformance/stdlib/vec.agr` / `map_set.agr` (generic collections),
  `tests/conformance/memory/ref_returns.agr` (generic identity reference
  function), `tests/conformance/concurrency/e0332_spawn_generic_buf.agr`.
* Diagnostics: `tests/conformance/diagnostics/e0342_generic_args.agr`,
  `e0343_array_type.agr`, `e0328_indirect_cycle.agr` /
  `e0328_indirect_enum_cycle.agr`, `e0349_generic_drop_aggregate.agr`.
* Package/cache tests: `tests/tools/run_pkg_phase3_tests.py` checks
  deterministic interface/artifact/mono keys, `mono_cache_entries`,
  `mono_unrelated_edit_reuses`, `mono_template_edit_invalidates`,
  `mono_corrupt_recovered`/`mono_corrupt_repaired`, and interface invalidation;
  `tests/tools/run_pkg_cache_tests.py`, `run_native_cache_tests.py`, and
  `tests/unit/test_core.c` cover cache/hash/frontend helpers.
* Compile/runtime benchmarks: `benchmarks/generics` and the generic-heavy
  compile probe in `tools/bench/run_bench.py` enforce
  `max_generic_check_ms`/`max_generic_build_ms` under `make bench-strict`.
* Parity/properties/fuzzing: `tests/run-tests.sh --ref --native`,
  `tests/optimizer/run-optimizer-tests.sh`, `make property`, `make mutation`,
  `make fuzz` (`fuzz_typecheck`/`fuzz_verify_ir`/`fuzz_bytecode_load`), and
  the Phase 0 coverage matrix in [`unsafe-audit.md`](../internals/unsafe-audit.md)
  §"Phase 0 safety baseline".

## Alternatives considered

* **HM type inference / implicit type arguments** — rejected: conflicts with
  explicit types/error messaging and determinism; explicit `[...]` arguments
  make instantiations and cache keys straightforward.
* **Dynamic dispatch / trait objects by default** — rejected: vtable and
  object-safety machinery would add hidden indirection; static monomorphized
  dispatch is the default direction.
* **Macros or user operator overloading** — rejected: no macro/build-script
  escape hatch in core; operator semantics stay fixed and explicit.
* **Erasure-only generics** — rejected: current value layout needs concrete
  monomorphized layouts and no runtime type metadata; cached monomorphization
  gives predictable codegen.
* **Traits accepted now** — rejected as premature: the current generic
  surface is useful without constraints, and a trait design must be coherence-
  checked, budgeted, and integrated with diagnostics/cache keys/monomorphization
  before acceptance.
* **Unbounded monomorphization** — rejected: depth/cell limits and the `.mono`
  cache bound compile time; the generic-heavy budget prevents explosion.

## Compatibility and migration

Explicit generic syntax and prelude generics are unchanged from M4/M5; no
keywords or grammar productions are added by this RFC. `E0342`/`E0343` retain
their codes and meanings. The accepted monomorphization cache is an internal
artifact format keyed by compiler/IR/ABI/target/flags; compiler or IR changes
invalidate entries automatically, and corrupted entries are rebuilt, so no
user migration is required. The pre-1.0 lane follows
[`spec/version.md`](../../spec/version.md) §V.3 and
[`spec/compatibility.md`](../../spec/compatibility.md) §20; adding traits or
constraints later is a syntax/typing change and requires a new RFC, updated
spec/grammar/diagnostics/budgets, and migration notes.
