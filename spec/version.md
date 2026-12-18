# Aegir Versions and Compatibility

This file aligns the specification, grammar, implementation, and CLI version
strings for M3 and defines the compatibility policy for pre-1.0 milestones.

## §V.1 Current version

| Artifact | Version |
|---|---|
| Aegir language version | `0.4.0-m3` |
| Specification version (`spec/`) | `0.4.0-m3` |
| Grammar version (`grammar/grammar.ebnf`) | `0.4.0-m3` |
| Compiler/CLI version (`lang version`) | `aegir 0.4.0-m3` |
| Milestone | M3 |
| Feature statuses in `spec/features.toml` | `accepted` (implemented in M3) or `deferred` (not in M3) |
| Bytecode/IR version | `4` |

`lang version` MUST print exactly one line to standard output:

```text
aegir 0.4.0-m3
```

and exit with code 0. The string is the compiler version; the language and
specification versions match it for M3. The repo root `VERSION` file is the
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

## §V.3 Compatibility policy for M3

* M3 is a **pre-release** dialect on top of M2 (`0.3.0-m2`). There are no
  cross-milestone compatibility guarantees, but M3 intentionally preserves all
  M2 programs' syntax and semantics except where M3 adds keywords, clauses,
  diagnostics, or CLI surfaces:
  * **Four new reserved keywords:** `requires`, `ensures`, `invariant`, and
    `decreases` bring the total to 29 (budget updated in
    `spec/budgets.toml` with justification). M2 programs using these words as
    identifiers must rename them. `result` and `old` remain contextual names,
    not keywords.
  * **Function/loop clauses:** defined functions may carry `requires`/
    `ensures` clauses; `while` statements may carry `invariant`/`decreases`
    clauses (`spec/contracts.md`). Existing M2 programs without clauses are
    unchanged except that contract checks are always enabled at runtime.
  * **Trap report format extended:** first line text is unchanged
    (`runtime error[R####]: <message>`) but source-located `  at ...` frame
    lines now follow, and tests validate them. Traps previously without
    location now report `file:line:col`; exact first-line expectations remain
    valid as prefix lines.
  * **New diagnostics/traps:** `E0333` (`invalid contract`) and `R0006`–`R0009`
    append to the registry. M2 codes `E0000`, `E0101`–`E0332`, `E0401`–`E0407`,
    and `R0000`–`R0005` keep their meaning.
  * **Bytecode/IR** is version 4 (v3 modules are rejected by the decoder);
    instruction records carry source line/column and the `contract_check`
    opcode is appended.
  * **CLI additions:** `lang verify` (`--list`, `--json`, `--no-cache`,
    `--timeout <ms>`, `--solver <path>`, `--allow-runtime`, `-v`), `--json`
    diagnostics on check/build/run/verify, `-v` stage timings on compiler
    commands. Warnings remain deferred.
* Within `0.4.0-m3`, implementations MUST conform exactly to this
  specification. Any divergence is an implementation bug and MUST be fixed in
  the implementation or, if the spec is defective, the spec must be amended
  with a version note in the same change.
* M3 MUST NOT add syntax or semantics not in `spec/` and
  `grammar/grammar.ebnf`. Deferred features in §00.6 MUST NOT be accepted; the
  deferred probes in `tools/spec-check/check_spec.py` verify representative
  rejections.
* Diagnostic IDs `E####` and trap IDs `R####` are stable and MUST NOT be
  repurposed. New codes append to `spec/diagnostics.md`.
* CLI surface in M3 is `lang run` (VM by default, `--release` for native),
  `lang build` (`-o`, `--emit=c|ir`, `-O0..-O3`, `--release`,
  `--no-check-elision`, `--backend=c`, `--link <input>`), `lang check`,
  `lang verify`, `lang version`, and `lang --help`, with `--json` and `-v`
  where documented (`docs/reference/cli.md`). `lang test`/`bench`/`fmt`/`doc`/
  `lint`/`lsp`, warnings (`W####`), and package/build caches remain deferred.

## §V.4 Change history

| Version | Date | Change |
|---|---|---|
| `0.1.0-m0` | M0 | Initial normative M0 specification, grammar, CLI reference, diagnostic registry, feature matrix, and documentation. |
| `0.2.0-m1` | 2026-12-17 | M1: structs and enums with Copy scalar fields/payloads, exhaustive `match` statements, `as` casts, parameter-only shared/mutable references, moves and borrow checking, 17 new diagnostic codes, bytecode v2 with type table and aggregate/reference/cast ops, spec-check/simplicity budgets, updated grammar/docs. |
| `0.3.0-m2` | 2026-12-17 | M2: verified bytecode/IR v3 with function names/flags and place-stores, native AOT C backend (`lang build`, `lang run --release`, `--emit=c|ir`, `--link`), `librt` runtime ABI, `extern "C"` value-only FFI (E0330), OS-thread concurrency (`spawn`/`Thread`/`chan`/`mutex`/`atomic`, E0331–E0332, R0004–R0005), cheap verified optimizer with identity check elision, fuzzing/property/golden/benchmark/TSan gates, 25 keywords/21 builtins/52 diagnostics/6 traps, updated grammar/spec/docs. |
| `0.4.0-m3` | 2026-12-18 | M3: contracts (`requires`/`ensures`/`invariant`/`decreases`, E0333, R0006–R0009) with source-located trap stack frames, bytecode v4 line/col tables and `contract_check`, `lang verify` with built-in/external solver, obligation IDs/hashes, waivers, cache, counterexamples, JSON output; `#line`/DWARF debug info and gdb tooling, `-v`/JSON stage timing, JSON diagnostics, security threat model/limits/regression suite, CI/release engineering and mirrored local gates; 29 keywords/58 grammar productions/53 diagnostics/10 traps, updated grammar/spec/docs. |

## §V.5 Section numbering stability

Specification sections use stable `§NN.M` identifiers (`§00`–`§08` existing
files, `§10` `spec/concurrency.md`, `§11` `spec/ffi.md`, `§12`
`spec/runtime.md`, `§13` `spec/contracts.md`, registry `§09` of
`spec/diagnostics.md`, version `§V` of this file). Do not renumber sections
within the M3 line; append new sections or mark text superseded when amending
the spec. `grammar/grammar.ebnf` production names are stable identifiers used
by `spec/02-grammar.md`, `spec/features.toml`, and conformance tests; M3
appended `contract_clause` and `loop_clause` without renaming any M0/M1/M2
production.
