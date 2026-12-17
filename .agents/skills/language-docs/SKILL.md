---
name: language-docs
description: Write, organize, test, and generate documentation for a new programming language — README, language guide, reference manual, standard library docs, compiler internals, RFCs, and doc-tested examples. Use when documenting a language feature, writing or updating a tutorial/reference/stdlib page, adding doc comments and `lang doc` generation, fixing stale docs, or wiring docs checks (doc tests, link check, spec sync) into CI.
license: MIT
---

# Language Documentation

Docs for a language are part of the implementation: if a syntax rule, diagnostic, or stdlib function is not documented, users (and AI agents) will invent how it works. Treat documentation as a build artifact with tests, not as prose written after the fact.

Read `references/templates.md` for page templates and doc-comment syntax, and `references/doc-tests.md` for the executable-docs pipeline and CI checks. Keep the doc tree aligned with the repository layout (`docs/guide/`, `docs/reference/`, `docs/internals/`, `docs/rfcs/`, `stdlib/*/README.md`, `spec/`).

## The four kinds of pages (do not mix them)

| Kind | Directory | Answers | Style |
|---|---|---|---|
| **Tutorial / Guide** | `docs/guide/` | "How do I learn this step by step?" | Narrative, one working path, every step runnable |
| **How-to** | `docs/howto/` | "How do I do a specific task?" | Recipe, goal first, minimal explanation |
| **Reference** | `docs/reference/` + `stdlib/` | "What exactly does this syntax/function/flag do?" | Complete, terse, exhaustive, uniform structure per entry |
| **Explanation / Internals** | `docs/internals/` | "Why is it designed this way? How does the pipeline work?" | Prose, diagrams, trade-offs, invariants |

Each page is one kind. A reference page that reads like a tutorial is harder to scan; a guide that dumps every option is harder to learn. Cross-link instead of duplicating. The **specification** (`spec/`) is the normative source; `docs/reference/` is the user-friendly presentation of it and must never contradict it — when they diverge, the spec wins and the reference is fixed.

## Documentation set a language needs

- **`README.md`**: what the language is, a 10-line taste, why it exists (one paragraph), install, `lang run hello.lang`, links to guide/reference/internals, repo layout table, build/test commands, license. Keep it under ~200 lines.
- **`docs/guide/`**: getting started (install → run → build), language tour by concept, one page per chapter (basics, types, functions, structs/enums, errors/options, generics, collections, modules, concurrency, FFI/unchecked), and a "coming from C/C++/Rust" page.
- **`docs/reference/`**: lexical rules (keywords, identifiers, literals, comments, newlines), grammar summary linking to `grammar/grammar.ebnf`, one page per feature covering syntax → typing rules → runtime behavior → cost model → diagnostics IDs → examples; compiler CLI reference (every `lang` subcommand and flag); grammar appendix.
- **`stdlib/`**: every module has a `README.md` (or generated page) listing its public types/functions with signatures, semantics, cost, example, panics/errors; source files carry doc comments that `lang doc` compiles into the reference. Undocumented public stdlib symbols fail the docs check.
- **`docs/internals/`**: pipeline (`source → tokens → AST → sema → IR → backend`), memory model, IR/bytecode reference, ABI/FFI contract, diagnostics system, trusted core, how to add a syntax construct/type rule/backend, debugging tips.
- **`docs/rfcs/`**: numbered proposals with status (Draft/Accepted/Rejected/Superseded) and the `0000-template.md`; feature docs link to the RFC that decided them.
- **`CHANGELOG.md`**: user-visible changes per release grouped Added/Changed/Deprecated/Removed/Fixed; each breaking change links to the migration note in `docs/guide/migration/`.
- **`examples/`**: every tutorial chapter has a runnable file matching its code blocks; docs reference examples by path rather than pasting orphan code.

## Rules for accurate, testable docs

1. **Code samples are tested or they are wrong.** Every fenced code block in docs/examples that claims to run is extracted by `lang test --docs` (or `scripts/doc-tests`) and executed against the reference interpreter and compiler; expected output comes from an annotation (`// expect: 42`, `// output: ...`) and is compared. Code blocks that are intentionally partial use `lang,no_run` / `lang,ignore` fences, which the doc-test tool lists and minimizes.
2. **No version drift.** Docs state the language/compiler version they apply to where behavior is versioned; `docs/` is built from the same commit as the compiler; never hand-edit generated files (`docs/reference/stdlib/` when generated) — edit the source doc comment and regenerate.
3. **Every syntax construct and diagnostic has a doc home.** Map each grammar production to a reference anchor, and each diagnostic code from `spec/diagnostics.md` to its explanation + fix example. `lang spec-check --docs` fails when a grammar rule, keyword, syntax form, or diagnostic code has no referenced doc entry (maintain the map in `docs/reference/coverage.md` or generate it).
4. **Examples are minimal and realistic.** Show the smallest program that demonstrates the feature; avoid placeholder names like `foo`; always include imports and a `main`/entry point; show the actual output or error message.
5. **Explain the cost model where users choose.** Performance-relevant features (value copy vs `clone`, bounds checks, `unchecked`, RC, generics monomorphization, concurrency) state the cost in the reference and compare in internals.
6. **Errors are part of the UX docs.** For each diagnostic: code, what happened, why the compiler rejected it, at least one fix example (tested), and a link to the relevant reference section. Error messages in the compiler and docs must use the same registered code.
7. **Consistent voice and formatting.** Present tense, second person ("you"), active voice, sentence case headings, one idea per paragraph, code identifiers in backticks, no unexplained jargon on first use. Every page has a one-line summary at the top and a "Next" link or See also.
8. **Links are checked, anchors are stable.** Run a link checker in CI (`lychee`, `markdown-link-check`, or a script); reference headings use stable explicit anchors so deep links from error messages (`docs/reference/errors.md#E0102`) never rot.
9. **Generated API docs have committed inputs.** `lang doc` generates HTML/Markdown from doc comments in `stdlib/` and exported compiler symbols; the generated site is a build artifact (gitignored or published to a docs branch), never edited by hand. Doc comments follow the format in `references/templates.md` and are type-checked by `lang doc --check` (missing `params`/`returns`/`example`, unknown symbol links, malformed sections fail).
10. **Docs are updated in the same change as behavior.** A PR/commit adding or changing a language feature, diagnostic, CLI flag, stdlib function, or the build/run flow updates the corresponding guide/reference/stdlib/internals page, tests, and CHANGELOG. The `language-blueprint` verification gate plus docs check covers this: `lang docs --check` (doc tests + link check + coverage map + doc comment lint) runs in CI and in the agent definition of done.

## Workflow when documenting a feature

1. Read `spec/` and the grammar rule; if either is missing or unclear, fix the spec first (the docs can then quote it).
2. Write/refresh the **reference** entry from the template: syntax, typing/semantics, cost, diagnostics IDs, tested examples. Keep it terse and uniform.
3. Add or update the **guide** explanation if users must learn a concept, with a runnable example file in `examples/` referenced by path and tested.
4. Add/refresh the **internals** note when the implementation design is non-obvious or has invariants (memory model, IR lowering, optimizer rule).
5. Add stdlib doc comments and regenerate reference (`lang doc`), update `docs/reference/coverage.md`/diagnostic docs.
6. Update `CHANGELOG.md`; add migration note if breaking.
7. Run `lang docs --check` and the full gate from `language-blueprint`; read the output; only then call it done.

## Do not

- Do not write a spec or reference from memory of how another language does it — check this language's `spec/` and tests.
- Do not paste code that only "looks right"; if a snippet cannot be run, mark it `no_run` and say why.
- Do not duplicate the spec verbatim into reference pages when a link plus a summary works better; do not let reference pages contradict the spec.
- Do not leave TODO placeholders in published docs (`search for TODO/TBD/XXX` in CI).
- Do not document a feature before its semantics are stable and its diagnostic codes exist; document the implemented behavior, not intentions.
