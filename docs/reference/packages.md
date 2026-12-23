# Packages, manifests, and cache (M5)

Normative details are in [`spec/packages.md`](../../spec/packages.md) §15 and
[`docs/internals/packages.md`](../internals/packages.md).

A package is a directory containing `lang.toml`; single-file programs need no
manifest. M5 supports path dependencies, optional features, a `compiler`
version constraint (`>=0.6.0` etc.), deterministic `lang.lock`, `--locked`,
`--offline`, `aegir add/remove/update/tree/fetch/vendor`, vendored dependency
checksums, and a content-addressed native build cache (`LANG_CACHE`,
`--no-cache`). No build scripts, git/registry fetching, or network access exist
in M5.

```toml
name = "myapp"
version = "0.1.0"
entry = "main.agr"
compiler = ">=0.6.0"
features = ["fast"]

[dependencies]
util = { path = "../util" }

[features]
fast = []
```

* `lang.toml` errors are `E0345`; resolution/lock/vendor/compiler-constraint
  errors are `E0346` (JSON error objects use `schema_version: 1`).
* The manifest `compiler` constraint is checked at package preparation; an
  incompatible compiler version is rejected with `E0346` (see the compatibility
  corpus manifest test in `tests/compat/run_compat_tests.sh`).
* Build cache keys include compiler version/options/source tree/dependency
  interfaces/lock/features; cached binaries are byte-identical to uncached
  builds (`--no-cache` equivalence is tested by the agent harness and tool
  suite).
