# Aegir Versions and Compatibility

This file aligns the specification, grammar, implementation, and CLI version
strings for M4 and defines the compatibility policy for pre-1.0 milestones.

## §V.1 Current version

| Artifact | Version |
|---|---|
| Aegir language version | `0.5.0-m4` |
| Specification version (`spec/`) | `0.5.0-m4` |
| Grammar version (`grammar/grammar.ebnf`) | `0.5.0-m4` |
| Compiler/CLI version (`lang version`) | `aegir 0.5.0-m4` |
| Milestone | M4 (usable language) |
| Feature statuses in `spec/features.toml` | `accepted` (implemented in M4) or `deferred` (not in M4) |
| Bytecode/IR version | `5` |
| Runtime ABI version | `3` |

`lang version` MUST print exactly one line to standard output:

```text
aegir 0.5.0-m4
```

and exit with code 0. The string is the compiler version; the language and
specification versions match it for M4. The repo root `VERSION` file is the
single source for the compiler build (`AEGIR_VERSION`), and `lang version`,
this file, the feature matrix header, and docs are kept in lockstep. There is no separate `--version` flag
(unknown flags are usage errors, exit 2).

## §V.2 Version scheme

Versions use `MAJOR.MINOR.PATCH-mN` for pre-1.0 milestone builds:

* `MAJOR.MINOR.PATCH` follows semantic versioning intent for the language and
  toolchain (`0.y.z` before 1.0 is explicitly unstable).
* `-mN` denotes the milestone lane (`-m0` for M0, `-m1` for M1, `-m2` for M2,
  `-m3` for M3).
* A change to observable language behavior or accepted syntax updates the
  language/spec/grammar version together in one change; docs state the version
  they apply to when behavior is versioned.
* `spec/features.toml` rows use status `accepted` when the feature is
  normative in the current milestone and implemented, and `deferred` when it is
  explicitly out of scope for the milestone.

## §V.3 Compatibility policy for M4

* M4 is a **pre-release** dialect on top of M3 (`0.4.0-m3`). There are no
  cross-milestone compatibility guarantees, but M4 intentionally preserves all
  M3 programs' syntax and semantics except where M4 adds keywords, syntax,
  types, builtins, diagnostics/traps, or CLI surfaces:
  * **Two new reserved keywords:** `import` and `for` bring the total to 31
    (budget updated in `spec/budgets.toml` with justification). M3 programs
    using these words as identifiers must rename them. `buf`, `Thread`,
    `Option`, and `Result` are predeclared/prelude type names, not keywords.
  * **Modules/imports and prelude:** top-level `import a::b;`, module
    resolution across entry directory/stdlib/dependency roots, cyclic import
    `E0340`, missing module `E0341`, auto-imported prelude `Option[T]`/
    `Result[T, E]` (§14).
  * **Arrays, indexing, `for`, strings, generics, nested aggregates:** fixed
    arrays `T[N]`, `[..]` literals, `a[i]` indexing/assignment, C-style
    `for (init; cond; step)`, generic declarations/calls with cached
    monomorphization, nested aggregate fields/payloads, string builtins
    (`str_len`/`str_byte`/`str_slice`/`str_concat`/`str_eq`), `assert`,
    `eprint_*`, and `buf`/`slot_*` primitives (§03.15–§03.17, §04.17–§04.18,
    §05.13, §06.12, §07.7–§07.8).
  * **New diagnostics/traps/warnings:** `E0340`–`E0346`, `R0010`–`R0013`, and
    lint warnings `W0101`–`W0106`, `W0199` append to the registry. M3 codes
    keep their meaning. Explicit cast typing of untyped literals now treats a
    literal as its target type when representable (otherwise the M1 i32
    default), preserving existing casts such as `-1 as u32`.
  * **Bytecode/IR** is version 5 (v4 modules are rejected by the decoder);
    bytecode v5 adds places for arrays/indices, generics/aggregates, buffers,
    string builtins, and the new traps. Runtime ABI is version 3.
  * **CLI additions:** `lang fmt`, `lang lint`, `lang doc`, `lang test`,
    `lang lsp`, `lang bench`, and `lang add`/`remove`/`update`/`tree`/
    `fetch`/`vendor`; package flags `--locked`, `--offline`, `--no-cache`,
    `--features`, `--update`; global color flags (`--color`, `--no-color`,
    `NO_COLOR`) and `--max-errors`; versioned JSON (`schema_version` 1) for
    all tool commands.
* Within `0.5.0-m4`, implementations MUST conform exactly to this
  specification. Any divergence is an implementation bug and MUST be fixed in
  the implementation or, if the spec is defective, the spec must be amended
  with a version note in the same change.
* M4 MUST NOT add syntax or semantics not in `spec/` and
  `grammar/grammar.ebnf`. Deferred features in §00.6 MUST NOT be accepted; the
  deferred probes in `tools/spec-check/check_spec.py` verify representative
  rejections.
* Diagnostic IDs `E####`, trap IDs `R####`, and warning IDs `W####` are
  stable and MUST NOT be repurposed. New codes append to
  `spec/diagnostics.md`.
* CLI surface in M4 is the M3 surface plus `fmt`, `lint`, `doc`, `test`,
  `lsp`, `bench`, and package commands, as documented in
  `docs/reference/cli.md` and `spec/tooling.md` §17.

## §V.4 Change history

| Version | Date | Change |
|---|---|---|
| `0.1.0-m0` | M0 | Initial normative M0 specification, grammar, CLI reference, diagnostic registry, feature matrix, and documentation. |
| `0.2.0-m1` | 2026-12-17 | M1: structs and enums with Copy scalar fields/payloads, exhaustive `match` statements, `as` casts, parameter-only shared/mutable references, moves and borrow checking, 17 new diagnostic codes, bytecode v2 with type table and aggregate/reference/cast ops, spec-check/simplicity budgets, updated grammar/docs. |
| `0.3.0-m2` | 2026-12-17 | M2: verified bytecode/IR v3 with function names/flags and place-stores, native AOT C backend (`lang build`, `lang run --release`, `--emit=c|ir`, `--link`), `librt` runtime ABI, `extern "C"` value-only FFI (E0330), OS-thread concurrency (`spawn`/`Thread`/`chan`/`mutex`/`atomic`, E0331–E0332, R0004–R0005), cheap verified optimizer with identity check elision, fuzzing/property/golden/benchmark/TSan gates, 25 keywords/21 builtins/52 diagnostics/6 traps, updated grammar/spec/docs. |
| `0.4.0-m3` | 2026-12-18 | M3: contracts (`requires`/`ensures`/`invariant`/`decreases`, E0333, R0006–R0009) with source-located trap stack frames, bytecode v4 line/col tables and `contract_check`, `lang verify` with built-in/external solver, obligation IDs/hashes, waivers, cache, counterexamples, JSON output; `#line`/DWARF debug info and gdb tooling, `-v`/JSON stage timing, JSON diagnostics, security threat model/limits/regression suite, CI/release engineering and mirrored local gates; 29 keywords/58 grammar productions/53 diagnostics/10 traps, updated grammar/spec/docs. |
| `0.5.0-m4` | 2026-12-18 | M4: modules/imports and package loader, prelude `Option`/`Result`, arrays/indexing, `for`, string builtins, `assert`, `buf`/slot primitives, generics with cached monomorphization, nested aggregates, E0340–E0346, R0010–R0013; in-language stdlib (`core`, `io`, `math`, `os`, `testing`, `text::string`, `collections::{vec,map,set}`); tools `fmt`/`lint`/`doc`/`test`/`lsp`/`bench` and package commands (`add`/`remove`/`update`/`tree`/`fetch`/`vendor`) with manifest/lock/vendor/offline and content-addressed build cache; lint warnings W0101–W0106/W0199; tree-sitter grammar + editor configs; reorganized example corpus and expanded benchmarks; docs/changelog/migration/security/CI updates. 31 keywords/63 grammar productions/34 builtins/60 compile diagnostics/14 traps/7 lint warnings, bytecode v5, runtime ABI 3. |

## §V.5 Section numbering stability

Specification sections use stable `§NN.M` identifiers (`§00`–`§08` existing
files, `§10` `spec/concurrency.md`, `§11` `spec/ffi.md`, `§12`
`spec/runtime.md`, `§13` `spec/contracts.md`, `§14` `spec/modules.md`,
`§15` `spec/packages.md`, `§16` `spec/style.md`, `§17` `spec/tooling.md`,
`§18` `spec/stdlib.md`, registry `§09` of `spec/diagnostics.md`, version
`§V` of this file). Do not renumber sections within the M4 line; append new
sections or mark text superseded when amending the spec.
`grammar/grammar.ebnf` production names are stable identifiers used by
`spec/02-grammar.md`, `spec/features.toml`, and conformance tests; M4
appended `import_decl`, `generic_params`, `type_args`, `for_stmt`, and
`array_literal` without renaming any M0–M3 production.
