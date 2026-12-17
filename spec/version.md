# Aegir Versions and Compatibility

This file aligns the specification, grammar, implementation, and CLI version
strings for M0 and defines the compatibility policy for pre-1.0 milestones.

## §V.1 Current version

| Artifact | Version |
|---|---|
| Aegir language version | `0.1.0-m0` |
| Specification version (`spec/`) | `0.1.0-m0` |
| Grammar version (`grammar/grammar.ebnf`) | `0.1.0-m0` |
| Compiler/CLI version (`lang version`) | `aegir 0.1.0-m0` |
| Milestone | M0 |
| Feature statuses in `spec/features.toml` | `accepted` (implemented in M0) or `deferred` (not in M0) |

`lang version` MUST print exactly one line to standard output:

```text
aegir 0.1.0-m0
```

and exit with code 0. The string is the compiler version; the language and
specification versions match it for M0. There is no separate `--version` flag
in M0 (unknown flags are usage errors, exit 2).

## §V.2 Version scheme

Versions use `MAJOR.MINOR.PATCH-mN` for pre-1.0 milestone builds:

* `MAJOR.MINOR.PATCH` follows semantic versioning intent for the language and
  toolchain (`0.y.z` before 1.0 is explicitly unstable).
* `-mN` denotes the milestone lane (`-m0` for M0).
* A change to observable language behavior or accepted syntax updates the
  language/spec/grammar version together in one change; docs state the version
  they apply to when behavior is versioned.
* `spec/features.toml` rows use status `accepted` when the feature is
  normative in the current milestone and implemented, `deferred` when it is
  explicitly out of scope for the milestone, and `stabilized` once the
  language reaches a post-M0 stabilization policy (none in M0). `draft` is not
  used for M0 accepted features; M0 itself is the draft milestone and all
  accepted behavior is normative for M0 implementations.

## §V.3 Compatibility policy for M0

* M0 is a **pre-release** dialect. There are no compatibility guarantees
  between M0 and later milestones: names, syntax details, diagnostic codes, and
  runtime behavior MAY change in later milestones.
* Within a single M0 specification version (`0.1.0-m0`), implementations MUST
  conform to this specification exactly. Any divergence is an implementation
  bug and MUST be fixed in the implementation or, if the spec is defective,
  the spec must be amended with a version note in the same change.
* M0 MUST NOT add syntax or semantics that are not in `spec/` and
  `grammar/grammar.ebnf`. Deferred features listed in §00.6 MUST NOT be
  accepted or silently implemented; attempting to use their syntax yields the
  M0 diagnostics (typically `E0101`/`E0201`/`E0202`/`E0303`) unless the tokens
  happen to be valid M0 identifiers in expression positions.
* Future reserved keywords are not added in M0 (§01.5 lists only 15 reserved
  words). Introducing a new keyword later is a breaking change documented in
  the migration notes for that milestone.
* Diagnostic IDs `E####` and trap IDs `R####` are stable within M0 and MUST NOT
  be repurposed. New codes in later milestones append to the registry; existing
  codes keep their meaning unless a superseding spec section explicitly retires
  them.
* The CLI surface in M0 is exactly `lang run`, `lang check`, `lang version`,
  `lang --help` (`docs/reference/cli.md`). `--json` diagnostics, warnings
  (`W####`), and additional subcommands are deferred (§00.6); accepting them
  is not conforming for M0.

## §V.4 Change history

| Version | Date | Change |
|---|---|---|
| `0.1.0-m0` | M0 | Initial normative M0 specification, grammar, CLI reference, diagnostic registry, feature matrix, and documentation. |

## §V.5 Section numbering stability

Specification sections use stable `§NN.M` identifiers within M0
(`§00`–`§08`, registry `§09` of `spec/diagnostics.md`, version `§V` of this
file). Do not renumber sections within the M0 line; append new sections or
mark text superseded when amending the M0 spec. `grammar/grammar.ebnf`
production names are stable identifiers used by `spec/02-grammar.md`,
`spec/features.toml`, and conformance tests.
