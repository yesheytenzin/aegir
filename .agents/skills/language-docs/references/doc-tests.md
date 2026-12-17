# Executable Docs and Checks

Documentation is verified by the same gate as code. Implement these checks incrementally: doc tests first, then coverage map, then link check and doc-comment lint.

## 1. Doc tests (`lang test --docs` / `scripts/doc-tests`)

Extract fenced code blocks from `docs/`, `stdlib/` doc comments, `examples/`, and `README.md`.

Rules for fences:

- ```` ```lang ```` or ```` ```agr ```` (the language extension): **extracted and run** through the reference interpreter **and** the compiler (dev + release where available), comparing stdout/stderr/exit code.
- Optional info flags after the language name:
  - `no_run` — typecheck/compile only, do not execute (e.g. programs needing files/network); state why in an HTML comment.
  - `no_compile` — do not compile (rare; only for pseudo-code or intentionally invalid syntax already marked with `expect_error`).
  - `expect_error=E0123` — block must fail typechecking with that diagnostic code (and span checks where feasible).
  - `expect_panic` — block must trap with the documented panic code (test of unchecked/illegal state examples in guides).
  - `expect_exit=N` — expected exit code (default 0).
- Expected output for a code block: either the immediately following fenced ```` ```text ```` block, or an inline annotation `// expect: ...` for tiny snippets. The runner compares exact output after trimming the final newline. For blocks with variability, use a `// output_contains: ...` marker, not a greedy regex.
- Test names derive from file path + block line number; failures print the source location and a diff. Support `--update` only for golden outputs and require the diff to be reviewed.
- Doc tests run in the `debug` and `release` differential mode: the same block must produce the same result in both.

Stdlib doc comment examples are tested directly by the compiler's `lang doc --test` (or `lang test --docs`) using the symbol they document, without duplicating them into `tests/conformance/`.

## 2. Coverage map (`docs/reference/coverage.md` or generated)

`lang spec-check --docs` verifies every documentation-relevant "thing" has a documentation home:

- Every production in `grammar/grammar.ebnf` maps to an anchor in `docs/reference/` (a table: production → reference file#section). New production without a row → fail.
- Every keyword and builtin/operator token has a reference entry.
- Every diagnostic code in `spec/diagnostics.md` appears in `docs/reference/errors.md` (or the feature page's Diagnostics table) with a fix example that compiles/is tested.
- Every public stdlib symbol has a doc comment passing `lang doc --check` (summary, example, panics, errors, params/returns).
- Every CLI command/flag is in `docs/reference/cli.md`; `lang --help` output is checked against it (`lang spec-check --cli` or a snapshot test).
- Every feature-matrix row (from the blueprint's `spec/features.toml`) names a reference file; missing file → fail.

Keep the coverage map generated where possible (e.g. from grammar + diagnostic registry + `lang doc` symbol list) so it cannot silently drift; a checked-in snapshot makes the diff visible.

## 3. Doc comment lint (`lang doc --check`)

Fails when:

- a public declaration has no doc comment, or its first sentence does not summarize;
- a required section is missing (`# Example` for public functions, `# Panics`, `# Errors` when returning a Result, param/return tags if the project requires them);
- an example inside a doc comment fails to compile/run;
- an intra-doc link (`[`Symbol`]`, `[...](../reference/...)`) resolves to nothing;
- code fences inside doc comments use an unknown language tag;
- deprecated/renamed symbols are referenced without the deprecation marker.

Generated Markdown/HTML from `lang doc` goes to `build/docs/` (gitignored) or a published docs branch; never commit generated pages. If a docs site is published, CI builds it from the same commit and deploys after the docs gate passes.

## 4. Link and asset check

- Markdown link checker over `README.md`, `docs/`, `stdlib/**/README.md`, `CHANGELOG.md`, `spec/` where links are user-facing (`lychee --offline` for internal links, online job for external URLs with retries and a cache).
- Internal anchor validation: explicit anchors for reference headings (e.g. `<a id="E0102"></a>`) so diagnostic links from compiler messages (`docs/reference/errors.md#E0102`) are stable and checked.
- Check that image/diagram paths exist and that examples referenced by path exist and are doc-tested.

## 5. Stale/TODO check

- `grep -rn "TODO\|TBD\|FIXME\|XXX" docs/ README.md stdlib/ --include='*.md'` fails CI (allow an explicit `docs-internal/` scratch dir if needed, never published).
- Version strings: docs referencing "current version" come from a single source (`VERSION`/generated snippet), and `CHANGELOG.md` has an entry for the unreleased version when behavior changes.
- `lang spec-check --docs` also checks that every accepted RFC has status/date/feature-matrix linkage and that docs pages link to the RFC they describe.

## 6. Wiring into the gate

Add to the agent definition of done (`language-blueprint`):

```sh
lang verify && lang test && lang bench --check && lang docs --check && lang fmt --check && lang spec-check
```

`lang docs --check` runs: doc tests (ref interpreter + dev + release), doc-comment lint, coverage map check, link/anchor check, stale/TODO check, CLI help snapshot. On failure: fix the docs or the behavior (never weaken the check), then record any new failure mode in the `learn-from-mistakes` registry.

CI jobs: docs check on every push/PR; full link check + generated-docs build on the release branch and nightly.

## 7. Minimum viable docs pipeline (start here)

1. `scripts/doc-tests` extracts ```` ```agr ```` blocks from `docs/` and `stdlib/` and runs them via `lang run`/`lang build`; exits nonzero on mismatch.
2. `docs/reference/errors.md` lists diagnostic IDs; a script checks the compiler's diagnostic table against it.
3. Link checker for internal anchors.
4. Later replace scripts with `lang docs --check` / `lang doc --check` subcommands once the CLI exists; keep the script names stable so CI does not churn.
