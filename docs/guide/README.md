# Aegir user guide

1. [Getting started](getting-started.md) — build the compiler, run/check a
   program, variables/types/control flow/functions, contracts, and examples.
2. [Modules and packages](modules.md) — imports, prelude, module resolution,
   optional `lang.toml` manifests, lockfile, vendor/offline, and cache.
3. [Standard library](stdlib.md) — module layout, `Option`/`Result`, text,
   math, I/O, OS, testing, and generated API references.
4. [Collections and error handling](collections-errors.md) — `Vec`, `Map`,
   `Set`, fallible APIs, `Option`/`Result` matching, `assert`, and error
   diagnostics.
5. [Tooling](tooling.md) — `fmt`, `lint`, `doc`, `test`, `lsp`, `bench`, and
   package commands with examples.
6. [Migration notes](migration/README.md) — version-to-version changes.

The normative rules live in [`spec/`](../../spec/00-overview.md); the
[language reference](../reference/language.md) and
[CLI reference](../reference/cli.md) summarize them for users.
