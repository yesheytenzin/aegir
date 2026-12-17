# Documentation Templates

Copy and adapt. Every page starts with a one-line summary and ends with See also / Next.

## README.md

```markdown
# <Lang>

<One sentence: what it is and who it is for.>

<Lang> is a statically typed language with Rust-level memory safety, C/Rust native speed,
C-level compile speed, and C-like systems syntax. It has a built-in proof/contract gate so
programs and compiler changes are machine-checked.

```lang
func main() {
    println("hello, world");
}
```

## Quick start

    $ lang run hello.lang

## Why <Lang>

- <3-5 bullets tied to design goals, no marketing filler>

## Documentation

- [Getting started](docs/guide/getting-started.md)
- [Language reference](docs/reference/index.md)
- [Standard library](stdlib/README.md)
- [Compiler internals](docs/internals/pipeline.md)

## Repository layout

| Path | What it holds |
|---|---|
| `src/` | compiler, one dir per pipeline stage |
| `stdlib/` | standard library in <Lang> |
| `tools/` | fmt, lint, lsp |
| `tests/` | unit, conformance, golden, fuzz |
| `spec/` `grammar/` | normative specification and grammar |
| `docs/` | guide, reference, internals, RFCs |
| `examples/` `benchmarks/` | runnable examples and perf baselines |

## Building and testing

    make debug && make test
    make CONFIG=asan test
    make bench

## License

<license and link>
```

## Guide / tutorial page (`docs/guide/<chapter>.md`)

```markdown
# <Chapter title>

<One-line outcome: by the end you can ...>

## Prerequisites

- Previous chapter link / concepts needed.

## <Step 1: verb-led title>

<Short explanation of the concept.>

```lang
// examples/guide/<chapter>-<step>.lang
func main() {
    ...;
}
```

Expected output:

```text
...
```

## <Step 2 ...>

...

## Common mistakes

- <Mistake> — <why> — <error code / fix>.

## Exercises

1. <small task with a hidden-but-tested solution in examples/guide/solutions/>

## Next

[Next chapter](...) · [Reference for <feature>](../reference/<feature>.md)
```

Rules: one concept per page; every snippet runs; no forward references to tools or syntax not yet introduced.

## Reference page (`docs/reference/<feature>.md`)

```markdown
# <Feature / syntax construct>

<One-line normative summary.>

## Syntax

```ebnf
<production copied from grammar/grammar.ebnf, never hand-retold>
```

## Semantics

- Typing rule in plain words (and link to `spec/<section>.md` / typing rules).
- Evaluation order, side effects, short-circuiting.
- Runtime behavior and cost in `--release` (copies, allocations, bounds checks, RC).
- Safety rules and what `unchecked` waives.

## Examples

```lang
// runs; expected output annotated
```

```lang
// invalid program; diagnostic E0123 shown and explained
```

## Diagnostics

| Code | Meaning | Fix |
|---|---|---|
| `E0123` | ... | ... |

## See also

- [Spec section](../spec/...)
- [RFC NNNN](...)
```

Rules: uniform section order across all reference pages; complete for the construct; no prose tutorial detours; anchors stable (`## Syntax`, `## Diagnostics`).

## Standard library doc comments

Doc comments attach to the declaration they document and use a fixed tag set; `lang doc --check` validates them.

```lang
/// Returns the index of the first occurrence of `needle` in `haystack`,
/// or `None` when it is absent.
///
/// Cost: O(n * m) worst case, O(n) typical; no allocation in `--release`.
///
/// # Example
/// ```lang
/// let i = str_find("hello", "ll");
/// assert i == Some(2);
/// ```
///
/// # Panics
/// Never.
///
/// # Errors
/// Returns `Err(E_INVALID_UTF8)` if `haystack` is not valid UTF-8.
pub func find(haystack: String, needle: String) -> Result[Option[Int], Utf8Error] { ... }
```

Required sections: summary sentence (first line, ends with a period), `# Example` (tested), `# Panics` (or "Never"), `# Errors` (when the return is a Result), cost line when non-obvious. Links to other symbols use `[`Name`]` reference syntax resolved by `lang doc --check`.

## Internals page (`docs/internals/<topic>.md`)

```markdown
# <Topic>

<What question this page answers, one line.>

## Invariants

- <List of properties the implementation must preserve; each links to a test/obligation.>

## Design

<Diagram or pipeline description; data structures; why this design over alternatives.>

## Algorithm

<Steps, with complexity and edge cases.>

## Failure modes and debugging

- <Symptom> — <cause> — <how to inspect/verify>.

## Tests and proofs

- <Test/obligation files that enforce the invariants above.>

## See also

- <Spec section, RFC, related internals page>
```

## RFC template (`docs/rfcs/0000-template.md`)

```markdown
# NNNN: <Title>

- **Status:** Draft | Accepted | Rejected | Superseded by NNNN
- **Author(s):** <name>
- **Date:** YYYY-MM-DD
- **Feature matrix row:** <id or "n/a">
- **Affects:** syntax / types / semantics / memory model / stdlib / CLI / internals

## Summary

<One paragraph: what changes for users.>

## Motivation

<Problem, user scenario, why now.>

## Guide-level explanation

<How you would teach this to a user; include concrete programs and their output.>

## Reference-level specification

<Normative rules: grammar additions, typing rules, evaluation, runtime cost,
diagnostics codes, backward compatibility, migration.>

## Proof obligations and tests

- <Contracts/invariants and their obligation IDs>
- <Conformance/property/fuzz tests this adds>
- <Benchmarks this affects and expected cost>

## Alternatives considered

- <Option> — pros/cons/why rejected.

## Unresolved questions

<Only for Drafts; clear before Accepted.>
```

Accepted RFCs are immutable apart from status/corrections noted in a "Changes" section; follow-on work links back to the RFC.

## Migration note (`docs/guide/migration/<version>.md`)

```markdown
# Migrating to <version>

## Breaking changes

### <Change>

Before:

```lang
<old code>
```

After:

```lang
<new code>
```

Automatic fix available: `lang fix --rule <name>` (or "manual").

## Deprecations

| Feature | Deprecated in | Removal planned | Replacement |
|---|---|---|---|
```

## CHANGELOG entry

```markdown
## [0.x.0] - YYYY-MM-DD

### Added
- `feature` syntax for ... ([#123](...), [RFC 0007](docs/rfcs/0007-...md))
### Changed
- **Breaking:** ... — see [migration](docs/guide/migration/0.x.0.md)
### Fixed
- ... ([#456](...))
```
