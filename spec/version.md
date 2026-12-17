# Aegir Versions and Compatibility

This file aligns the specification, grammar, implementation, and CLI version
strings for M1 and defines the compatibility policy for pre-1.0 milestones.

## §V.1 Current version

| Artifact | Version |
|---|---|
| Aegir language version | `0.2.0-m1` |
| Specification version (`spec/`) | `0.2.0-m1` |
| Grammar version (`grammar/grammar.ebnf`) | `0.2.0-m1` |
| Compiler/CLI version (`lang version`) | `aegir 0.2.0-m1` |
| Milestone | M1 |
| Feature statuses in `spec/features.toml` | `accepted` (implemented in M1) or `deferred` (not in M1) |

`lang version` MUST print exactly one line to standard output:

```text
aegir 0.2.0-m1
```

and exit with code 0. The string is the compiler version; the language and
specification versions match it for M1. There is no separate `--version` flag
in M1 (unknown flags are usage errors, exit 2).

## §V.2 Version scheme

Versions use `MAJOR.MINOR.PATCH-mN` for pre-1.0 milestone builds:

* `MAJOR.MINOR.PATCH` follows semantic versioning intent for the language and
  toolchain (`0.y.z` before 1.0 is explicitly unstable).
* `-mN` denotes the milestone lane (`-m0` for M0, `-m1` for M1).
* A change to observable language behavior or accepted syntax updates the
  language/spec/grammar version together in one change; docs state the version
  they apply to when behavior is versioned.
* `spec/features.toml` rows use status `accepted` when the feature is
  normative in the current milestone and implemented, `deferred` when it is
  explicitly out of scope for the milestone, and `stabilized` once the
  language reaches a post-M1 stabilization policy (none in M1). `draft` is not
  used for M1 accepted features; M1 itself is the draft milestone and all
  accepted behavior is normative for M1 implementations.

## §V.3 Compatibility policy for M1

* M1 is a **pre-release** dialect on top of M0 (`0.1.0-m0`). There are no
  cross-milestone compatibility guarantees, but M1 intentionally preserves all
  M0 programs' syntax and semantics except where M1 adds keywords/operators
  (`struct`, `enum`, `match`, `mut`, `as`, `.`, `:`, `::`, `=>`, `&`): existing
  M0 programs that use those words as ordinary identifiers or those bytes as
  invalid punctuation may need updates, as recorded in
  `docs/guide/migration/0.2.0-m1.md`. M0 behavior (evaluation order, arithmetic
  traps, print formats, diagnostics for M0 conditions, CLI) is retained.
* Within a single M1 specification version (`0.2.0-m1`), implementations MUST
  conform to this specification exactly. Any divergence is an implementation
  bug and MUST be fixed in the implementation or, if the spec is defective,
  the spec must be amended with a version note in the same change.
* M1 MUST NOT add syntax or semantics that are not in `spec/` and
  `grammar/grammar.ebnf`. Deferred features listed in §00.6 MUST NOT be
  accepted or silently implemented; attempting to use their syntax yields the
  M1 diagnostics (typically `E0101`/`E0201`/`E0202`/`E0303`/`E0327`) unless
  the tokens are valid M1 identifiers in expression positions.
* Future reserved keywords are not added in M1 (§01.5 lists only 20 reserved
  words). Introducing new keywords later is a breaking change documented in
  the migration notes for that milestone.
* Diagnostic IDs `E####` and trap IDs `R####` are stable within M1 and MUST
  NOT be repurposed. M0 codes `E0000`, `E0101`–`E0107`, `E0201`–`E0205`,
  `E0301`–`E0319`, `R0000`–`R0003` keep their meaning; M1 appended
  `E0320`–`E0329` and `E0401`–`E0407`. New codes append to the registry.
* The CLI surface in M1 is still exactly `lang run`, `lang check`,
  `lang version`, `lang --help` (`docs/reference/cli.md`). `--json`
  diagnostics, warnings (`W####`), and additional subcommands remain deferred
  (§00.6); accepting them is not conforming for M1.

## §V.4 Change history

| Version | Date | Change |
|---|---|---|
| `0.1.0-m0` | M0 | Initial normative M0 specification, grammar, CLI reference, diagnostic registry, feature matrix, and documentation. |
| `0.2.0-m1` | 2026-12-17 | M1: structs and enums with Copy scalar fields/payloads, exhaustive `match` statements, `as` casts, parameter-only shared/mutable references, moves and borrow checking, 17 new diagnostic codes, bytecode v2 with type table and aggregate/reference/cast ops, spec-check/simplicity budgets, updated grammar/docs. |

## §V.5 Section numbering stability

Specification sections use stable `§NN.M` identifiers (`§00`–`§08`, registry
`§09` of `spec/diagnostics.md`, version `§V` of this file). Do not renumber
sections within the M1 line; append new sections or mark text superseded when
amending the spec. `grammar/grammar.ebnf` production names are stable
identifiers used by `spec/02-grammar.md`, `spec/features.toml`, and
conformance tests; M1 appended new productions (`top_decl`, `struct_decl`,
`field_decl`, `enum_decl`, `variant_decl`, `match_stmt`, `match_arm`,
`pattern`, `lvalue`, `cast_expr`, `postfix_expr`, `variant_expr`, `struct_lit`,
`field_init`) without renaming M0 productions.
