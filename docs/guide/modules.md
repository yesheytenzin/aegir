# Modules, imports, and packages

## Modules and imports

A file is a module. Top-level `import` declarations load other `.agr` files
before type checking; all declarations share one program namespace. Module
resolution searches the entry file's directory, the stdlib root, then package
dependency roots.

```agr
import text::string;
import math;

i32 main() {
    print_str(str_from_i64(21 as i64)); print_nl(); // expect: 21
    print_bool(str_starts_with("aegir", "ae")); print_nl(); // expect: true
    print_u64(math_gcd_u64(48, 18)); print_nl(); // expect: 6
    return 0;
}
```

* `import a;` loads `a.agr` or `a/mod.agr`; `import a::b;` loads `a/b.agr` or
  `a/b/mod.agr`.
* Missing modules are `E0341`; cyclic imports are `E0340`; duplicate
  top-level names across modules are `E0302`.
* `stdlib/prelude.agr` is auto-imported, giving `Option[T]`, `Result[T, E]`,
  `option_is_some`/`option_is_none`/`option_unwrap_or`, and
  `result_is_ok`/`result_is_err`/`result_unwrap_or`.

## Generics across modules

Generic structs/enums/functions are declared with bracket type parameters and
instantiated with explicit type arguments; repeated instantiations are cached.

```agr
// no_run: generic declarations overview
struct Pair[T] { T first; T second; }
T first_of[T](Pair[T] p) { return p.first; }
```

## Optional packages (`lang.toml`)

Single-file programs need no manifest. For multi-file projects and path
dependencies, create `lang.toml`:

```toml
name = "demo"
version = "0.1.0"
entry = "main.agr"
compiler = ">=0.5.0"
features = ["fast"]

[dependencies]
util = { path = "../util" }

[features]
fast = []
```

`aegir build`/`aegir run` in that directory resolve dependencies, verify or
generate `lang.lock`, and cache native builds by content hash. Useful
commands: `aegir add util --path ../util`, `aegir remove util`, `aegir update`,
`aegir tree --json`, `aegir fetch --locked`, `aegir vendor`, `aegir vendor
--check`, `aegir build --locked --offline --no-cache`.

Dependencies can be local `path`s, `git = "https://..."` (with optional
`rev`), or static `registry = "https://..."` (with a semver `version`
constraint); local `file://` fixtures exercise the same fetch/verification
code in tests. Registry indexes provide per-version archive URLs, `sha256`
digests, optional Ed25519 `signature`s verified through `registry_key` (PEM),
and `yanked` flags; version resolution is deterministic and picks the highest
non-yanked version satisfying all transitive constraints.

`lang.lock` pins dependency names, versions, sources, pinned git commits or
archive checksums/signatures, tree hashes, interface hashes, and features.
Editing a dependency tree or manifest makes the lock out of date (`E0346`)
until `aegir update` (or `add`/`remove`/`fetch`/`vendor`) regenerates it.
`--locked` refuses missing or stale locks; `--offline` uses the local source
cache or `vendor/<name>` with lock verification. `aegir audit` verifies the
lock and vendor checksums/symlinks. Manifests never allow build scripts; git
and registry fetches require HTTPS (or `file://` local fixtures), checksums,
and optional signatures, and archives are hardened against path escapes and
symlinks.

Package builds emit deterministic per-package interface descriptors and IR
artifacts, cache generic monomorphizations by instantiation key, and schedule
independent dependency packages in parallel with `-j N`; changing a dependency
body rebuilds that package and the final executable without invalidating
unchanged dependent artifacts, while interface changes invalidate dependents.

See [`spec/modules.md`](../../spec/modules.md),
[`spec/packages.md`](../../spec/packages.md), and
[`docs/internals/packages.md`](../internals/packages.md).
