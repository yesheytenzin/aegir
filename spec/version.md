# Aegir Versions and Compatibility

This file aligns the specification, grammar, implementation, and CLI version
strings for M2 and defines the compatibility policy for pre-1.0 milestones.

## §V.1 Current version

| Artifact | Version |
|---|---|
| Aegir language version | `0.3.0-m2` |
| Specification version (`spec/`) | `0.3.0-m2` |
| Grammar version (`grammar/grammar.ebnf`) | `0.3.0-m2` |
| Compiler/CLI version (`lang version`) | `aegir 0.3.0-m2` |
| Milestone | M2 |
| Feature statuses in `spec/features.toml` | `accepted` (implemented in M2) or `deferred` (not in M2) |
| Bytecode/IR version | `3` |

`lang version` MUST print exactly one line to standard output:

```text
aegir 0.3.0-m2
```

and exit with code 0. The string is the compiler version; the language and
specification versions match it for M2. There is no separate `--version` flag
(unknown flags are usage errors, exit 2).

## §V.2 Version scheme

Versions use `MAJOR.MINOR.PATCH-mN` for pre-1.0 milestone builds:

* `MAJOR.MINOR.PATCH` follows semantic versioning intent for the language and
  toolchain (`0.y.z` before 1.0 is explicitly unstable).
* `-mN` denotes the milestone lane (`-m0` for M0, `-m1` for M1, `-m2` for M2).
* A change to observable language behavior or accepted syntax updates the
  language/spec/grammar version together in one change; docs state the version
  they apply to when behavior is versioned.
* `spec/features.toml` rows use status `accepted` when the feature is
  normative in the current milestone and implemented, and `deferred` when it is
  explicitly out of scope for the milestone.

## §V.3 Compatibility policy for M2

* M2 is a **pre-release** dialect on top of M1 (`0.2.0-m1`). There are no
  cross-milestone compatibility guarantees, but M2 intentionally preserves all
  M1 programs' syntax and semantics except where M2 adds keywords, builtins,
  or declarations:
  * **Five new reserved keywords:** `extern`, `spawn`, `chan`, `mutex`, and
    `atomic` bring the total to 25 (the simplicity budget limit). M1 programs
    using these words as identifiers must rename them.
  * **`Thread` is a predeclared type name:** user `struct`/`enum` declarations
    named `Thread` are now `E0302`; `Thread` remains usable as a variable or
    function identifier where type-name resolution is not involved.
  * **New builtin function names:** the 14 concurrency builtins in §03.2 join
    the 7 print builtins; user functions declaring those names are `E0302`.
  * **`extern` declaration syntax** is now accepted at top level (`E0330` for
    non-C ABIs/types); ordinary M1 prototypes remain `E0204`.
  * **New diagnostics/traps:** `E0330`–`E0332` and `R0004`–`R0005` append to
    the registry. M1 codes `E0000`, `E0101`–`E0407`, and `R0000`–`R0003` keep
    their meaning.
  * **Bytecode/IR** is version 3 (v2 modules are rejected by the decoder).
    The VM, reference interpreter, and native backend are semantic equivalents
    for all accepted features except the documented `R0005` VM limitation for
    executing `extern` calls.
* Within `0.3.0-m2`, implementations MUST conform exactly to this
  specification. Any divergence is an implementation bug and MUST be fixed in
  the implementation or, if the spec is defective, the spec must be amended
  with a version note in the same change.
* M2 MUST NOT add syntax or semantics not in `spec/` and
  `grammar/grammar.ebnf`. Deferred features in §00.6 MUST NOT be accepted; the
  deferred probes in `tools/spec-check/check_spec.py` verify representative
  rejections.
* Diagnostic IDs `E####` and trap IDs `R####` are stable and MUST NOT be
  repurposed. New codes append to `spec/diagnostics.md`.
* CLI surface in M2 is `lang run` (VM by default, `--release` for native),
  `lang build` (`-o`, `--emit=c|ir`, `-O0..-O3`, `--release`,
  `--no-check-elision`, `--backend=c`, `--link <input>`), `lang check`,
  `lang version`, and `lang --help` (`docs/reference/cli.md`). `--json`
  diagnostics, warnings (`W####`), and other subcommands remain deferred.

## §V.4 Change history

| Version | Date | Change |
|---|---|---|
| `0.1.0-m0` | M0 | Initial normative M0 specification, grammar, CLI reference, diagnostic registry, feature matrix, and documentation. |
| `0.2.0-m1` | 2026-12-17 | M1: structs and enums with Copy scalar fields/payloads, exhaustive `match` statements, `as` casts, parameter-only shared/mutable references, moves and borrow checking, 17 new diagnostic codes, bytecode v2 with type table and aggregate/reference/cast ops, spec-check/simplicity budgets, updated grammar/docs. |
| `0.3.0-m2` | 2026-12-17 | M2: verified bytecode/IR v3 with function names/flags and place-stores, native AOT C backend (`lang build`, `lang run --release`, `--emit=c|ir`, `--link`), `librt` runtime ABI, `extern "C"` value-only FFI (E0330), OS-thread concurrency (`spawn`/`Thread`/`chan`/`mutex`/`atomic`, E0331–E0332, R0004–R0005), cheap verified optimizer with identity check elision, fuzzing/property/golden/benchmark/TSan gates, 25 keywords/21 builtins/52 diagnostics/6 traps, updated grammar/spec/docs. |

## §V.5 Section numbering stability

Specification sections use stable `§NN.M` identifiers (`§00`–`§08` existing
files, `§10` `spec/concurrency.md`, `§11` `spec/ffi.md`, `§12`
`spec/runtime.md`, registry `§09` of `spec/diagnostics.md`, version `§V` of
this file). Do not renumber sections within the M2 line; append new sections
or mark text superseded when amending the spec. `grammar/grammar.ebnf`
production names are stable identifiers used by `spec/02-grammar.md`,
`spec/features.toml`, and conformance tests; M2 appended `extern_decl` and
`spawn_expr` without renaming any M0/M1 production.
