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

`lang build`/`lang run` in that directory resolve dependencies, verify or
generate `lang.lock`, and cache native builds by content hash. Useful
commands: `lang add util --path ../util`, `lang remove util`, `lang update`,
`lang tree --json`, `lang fetch --locked`, `lang vendor`, `lang vendor
--check`, `lang build --locked --offline --no-cache`.

`lang.lock` pins dependency names, versions, paths, raw tree hashes, interface
signature hashes, and features. Editing a dependency tree or manifest makes
the lock out of date (`E0346`) until `lang update` (or `add`/`remove`/`fetch`/
`vendor`) regenerates it. `--locked` refuses missing or stale locks; `--offline`
uses `vendor/<name>` when source paths are unavailable and verifies vendored
tree hashes. Manifests reject build scripts and deferred remote sources
(`git`/`registry`/`version`) with `E0345`/`E0346`; no network access is
performed.

See [`spec/modules.md`](../../spec/modules.md),
[`spec/packages.md`](../../spec/packages.md), and
[`docs/internals/packages.md`](../internals/packages.md).
