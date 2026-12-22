# Aegir RFCs

Requests for comments (RFCs) document normative language, stdlib, tooling,
package, or process changes before or with their implementation.

## Status values

* **Draft** — open for discussion; not normative. Drafts may leave Unresolved
  questions.
* **Accepted** — approved and normative; the matching `spec/` sections,
  `grammar/grammar.ebnf`, `spec/features.toml`, diagnostics registry, docs,
  and tests MUST land in lockstep with the implementation.
* **Rejected** — decided against; kept for history.
* **Superseded by NNNN** — replaced by a later RFC.

## Process

1. Copy [`0000-template.md`](0000-template.md) to `NNNN-slug.md` (next free
   number).
2. Fill in Motivation, Guide-level explanation, Reference-level specification
   (name changed `spec/` sections, grammar productions, diagnostics/traps,
   stdlib/CLI/package behavior), proof obligations/tests, and alternatives.
3. Update the feature matrix (`spec/features.toml`, `deferred.*` when scope is
   explicitly postponed) and budgets (`spec/budgets.toml`) justification.
4. A change is acceptable only when `make spec-check`, `make test`,
   `make CONFIG=asan test`, `make bench`, and the docs gates pass from a clean
   tree. Prefer one-way-to-do-things designs per `simplicity-guard`.
5. Record accepted decisions in `spec/version.md` change history and migration
   notes when user-visible behavior changes.

## Index

| RFC | Status | Topic |
|---|---|---|
| [0000-template](0000-template.md) | template | RFC template |
| [0001](0001-ownership-lifetimes-drop.md) | Accepted | Ownership, lifetimes, moves, references (`E0408`), stored references (lexical-origin rules), and deterministic `Drop`/RAII; deferred partial moves/allocators |
| [0002](0002-slices-pointers-unchecked.md) | Accepted | Fixed arrays, slices, raw pointers, dynamic-array literals, `unchecked` boundary, waiver registry, and `lang audit` |
| [0003](0003-error-values.md) | Accepted | Error values, prelude `Result[T, E]`/`Option[T]`/`Error`, `?` propagation, static `fn`-parameter combinators, and typed `throw`/`try`/`catch`; runtime function values/cross-thread exceptions deferred |
| [0004](0004-ffi-contract.md) | Accepted (extended) | C `extern "C"` FFI: scalars/flat structs, pointers, references, slices, `str`/C-string helpers, callbacks/trampolines, ownership/allocator helpers, `@repr(c)` layout, exports, and generated headers under the `unchecked` boundary |
| [0005](0005-generics-traits.md) | Accepted | Explicit generic declarations, cached monomorphization, generic handle payload instances, and deferred static-dispatch constraints/traits |
| [0006](0006-concurrency.md) | Accepted | 1:1 OS threads, `Send`/`Share`, channels/mutex/atomics, RAII `MutexGuard`; generic payloads, orderings/fences, `select`, scoped threads, FIFO M:N `async`/`await`, and unchecked wait/wake accepted; Send/Share opt-out traits, thread-local state/allocators, stackful preemption, and pointer lock-free nodes deferred |
| [0007](0007-packages-separate-compilation.md) | Accepted | Packages, lock/vendor/offline/audit, supply-chain hardening, separate compilation artifacts, and caches; module privacy/hosted registry deferred |
| [0008](0008-backend-strategy.md) | Accepted | Default C emitter/VM, verified optimizer/check elision, direct x86-64 machine-code backend (`--backend=native`, `--emit=obj|asm`, no C compiler), direct bytecode→LLVM IR tier (`--emit=llvm`/`--backend=llvm`), cross-package/module LTO, C PGO flags; ARM64 direct codegen and full host-C-compiler retirement deferred |

The production-scope RFC set (0001–0008) records the implemented production
semantics and their explicit deferral boundaries. Each RFC separates accepted
current behavior from deferred items and open policy decisions that require
maintainer sign-off and a future RFC before implementation.
