---
name: type-system
description: Design and implement the type checker for a new statically typed systems language — explicit declaration types, generics via cached monomorphization, sum types/Option/Result exhaustiveness, numeric rules, type diagnostics, and soundness tests. Use when writing or changing type rules, name resolution, generic instancing, coercion/conversion rules, or type-error messages.
license: MIT
---

# Type System and Type Checker

Soundness is non-negotiable: a well-typed program must not get stuck, and every type rule in `spec/03-types.md` must map to one checker function and one or more tests. Keep the checker simple enough to run in linear time and to compile at C speed.

## Rules

1. **No global inference, no type classes, no overload resolution by return type. Explicit C-like declarations (`Type name = expr;`) everywhere; no `:=`/auto inference beyond untyped literal/constant typing.** Function signatures (params + return) are always explicit. Generic arguments may be inferred **only** at call sites from argument types and checked against the declared constraints; if inference is ambiguous, require explicit type arguments — do not search.
2. **Two representations, one semantics.** Generic functions are checked once against type-parameter constraints and instantiated with concrete types via **cached monomorphization** keyed by (generic symbol, type arguments). A compact debug instantiation is allowed only if it accepts/rejects identical programs and behaves identically — differential tests cover them.
3. **Sum types and exhaustiveness:** `Option[T]` and `Result[T, E]` are tagged values with specified layout (`Option[T]` for non-recursive T is a tagged value, no pointer). `match`/`if let` exhaustiveness is computed and checked; non-exhaustive or unreachable arms are compile errors with spans and witness examples ("missing case: Some(0)").
4. **No implicit numeric conversions, no truthiness.** Every conversion is explicit; narrowing requires a checked cast (`as` is total and defined, e.g. truncating; checked casts use a function returning Option/Result). Literals are contextually typed (untyped integer literal fits if in range; overflow is a compile error with span).
5. **Mutability and ownership in types:** type checker records `mut`/borrow/ownership info for `ownership-and-memory-model`; it enforces aliasing rules and doesn't silently insert clones. Reference/RC insertion is a lowering/IR decision and must be visible in the cost model, with a debug pass asserting where RC ops land.
6. **Scope and name resolution explicit:** packages → imports → top-level decls → locals; no forward reference of locals; shadowing rules defined in spec (recommend: forbid or require explicit marker); duplicate definitions are diagnostics. No cyclic imports.
7. **Error recovery:** after a type error, bind the offending expression to an `Error` type that is compatible with everything to avoid cascades, suppress follow-on errors in the same expression, keep checking the rest of the function/file. Emit at most one root error per expression.
8. **Diagnostics are first-class:** each error code is registered in `spec/diagnostics.md`; messages name the expected/actual types, the span, and a fix suggestion where safe ("add `?`", "use `.to_int()`"). Type errors are tested by golden diagnostics (code + span + message), not just code.
9. **Soundness tests:** property test generates well-typed programs (using the generator in `fuzzing-and-property-tests`) and runs them through the small-step reference interpreter asserting progress + preservation. The checker must match the reference typechecker on the corpus (differential). Any acceptance of a type-unsound program is a P0 bug with a regression test.
10. **Checker implementation in C** obeys `c-best-practices`: types interned in an arena or pool, immutable after creation; type equality is pointer equality after interning plus structural fallback during dev; no unbounded recursion (cycle detection on recursive types); check depth limits on deeply nested types/generics with a diagnostic.

## Data model sketch

- `Type { kind: Prim|Struct|Enum|Tuple|Func|Slice|Ref|Option/Result|Generic(param)|App(name, args)|Error|Any }` interned and hash-consed; `Error` absorbs warnings always, `Any` never in user-visible output.
- `TypedAst`: parser AST annotated with resolved symbols/type IDs; sema output is consumed by `ir-and-bytecode` lowering. Tools read it via `src/sema/sema.h` public API.
- Symbol tables: per package for exports, per scope stack for locals; exports include typed signatures (interfaces) hashed for the package cache per `cli-and-build-system`.

## Tests and goldens

- `tests/unit/test_sema.c`: table-driven accept/reject cases, inference boundaries (no cross-function inference), literal range, generic ambiguity, exhaustiveness witnesses.
- `tests/conformance/types/`: valid programs with expected output; `tests/conformance/diagnostics/`: invalid programs with `// expect-error: E####` and golden diagnostic text/spans.
- Property tests: progress/preservation, generic debug vs monomorphized equivalence, unreachable/duplicate detection, determinism of error ordering.
- Compile-time bench: generic-heavy package stays within C scale (`optimizer-and-benchmarks`).

## Checklist

- [ ] Rule implemented matches `spec/03-types.md`; spec updated first if behavior changes.
- [ ] No global/HM inference; ambiguity → explicit-argument error.
- [ ] Exhaustiveness witness present; Error type prevents cascades.
- [ ] Generic debug/release parity covered by differential tests.
- [ ] All new diagnostics registered with docs anchors and golden tests.
- [ ] Progress/preservation property tests pass; type checker differential vs reference passes.
- [ ] Recursion/depth limits guarded; ASan/UBSan clean.
