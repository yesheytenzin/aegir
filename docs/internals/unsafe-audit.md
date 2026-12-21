# Aegir M5 unsafe / FFI / input-boundary audit

Audit date: 2026-12-18 (M5). This audit covers the M5 toolchain extensions
(modules/prelude, arrays/strings/buffers/generics, in-language stdlib, fmt/
lint/doc/test/LSP tools, packages/vendor/cache) plus the M0–M3 surfaces
(lexer/parser/sema, bytecode, runtime/FFI, verifier, benchmarks/queries).

## Scope and rules

* Production-track Phase 1 adds the explicit `unchecked "annotation" {
  ... }` boundary (`E0350`) with required non-empty printable invariant/proof
  or `waiver: <id>` annotation. Every site is reported by `lang audit` and
  validated against `spec/unchecked-waivers.toml`; waiver paths match only the
  exact normalized file or its `realpath` (no suffix spoofing), and annotation
  bytes must be printable (`\n`/control bytes are invalid). The stdlib uses documented buffer-release boundaries
  (`stdlib-vec-free-001` in `stdlib/collections/vec.agr` plus inline
  invariants in `stdlib/collections/map.agr` and
  `stdlib/collections/set.agr`); raw pointers
  and pointer/string/callback FFI remain absent, so unchecked blocks do not
  disable runtime checks. Safe code cannot enter unchecked behavior without
  the explicit keyword and annotation; no implicit unsafe surface exists.
* `drop` destructors and `Result` `?` propagation are checked/type-safe
  memory operations with hidden boolean drop flags (no new raw operations);
  `@repr(c)`/exported functions remain value-only C ABI with `_Static_assert`
  layout checks and generated headers.
* All `unsafe` C surface is confined to `src/runtime/rt.c` (pthreads, atomics,
  allocation, string/buffer handles) and host subprocess calls (`fork`/
  `execvp` with explicit argv, never a shell).
* All external input paths are bounded: source 16 MiB, manifests 1 MiB, locks
  8 MiB, dependency trees (depth/entries/files/bytes), LSP frames 8 MiB,
  doc/test/bench inputs, and bytecode decode limits.
* Package fetching: path dependencies remain local; git and static registry
  sources are fetched only through argv-only `git`/`curl` over `https://` or
  local `file://` fixtures, with bounded downloads, hardened tar/tar.gz
  extraction, SHA-256 checksums, and optional Ed25519 signatures pinned by
  `registry_key`/`$AEGIR_REGISTRY_KEY`. No package build scripts exist.

## M5 input boundaries and defenses

| Surface | Input | Defenses / tests |
|---|---|---|
| Modules (`src/driver/frontend.c`) | Import paths, module files, prelude | Identifier-only segments (max segments/depth), cycle detection `E0340`, missing `E0341`, per-module size cap, prelude override only via `AEGIR_STDLIB`, namespace duplicate `E0302`, deterministic order. |
| Generics/arrays/strings/buffers (`src/sema`, `src/ir`, `src/vm`, `src/runtime`) | Generic arity/depth, array lengths, indices, string slices/bytes, allocation sizes, slot indices | `E0342`–`E0344` compile checks; VM/native/ref parity; traps `R0010`–`R0013`; overflow-checked size math (`util_add_overflow`/`util_mul_overflow`), slot bounds, ASan/UBSan. |
| Stdlib (`stdlib/`) | User calls using stdlib APIs | Written in Aegir; contracts/documented panics; stdlib tests/conformance; DAG check; doc tests; fmt/lint clean; corrupt/negative/OOM paths trap. |
| Formatter (`src/tools/fmt.c`) | Arbitrary `.agr`/stdin buffers | Lexer-driven trivia/comment preservation; bounded output growth; parse errors write nothing; atomic writes; idempotence + AST-equivalence tests; CRLF/unicode/long-line tests; LSP shares API. |
| Linter (`src/tools/lint.c`) | Source files + fix edits | Typed AST only; suppressions require reason; rule codes validated (`W0199`, unknown `--allow/deny` usage exit 2); structured fixes tested to compile; atomic `--fix`; JSON schema deterministic. |
| Doc tool/tests (`src/tools/doc.c`, `testcmd.c`) | Stdlib doc comments, markdown, test directives, regex | Bounded markdown/code extraction, no shell interpolation, expected-output parsing, temp-dir isolation, per-test timeout, regex compile checked, JSON schema, doc drift check (`lang doc --check`), `--docs` only reads docs/README. |
| LSP (`src/tools/lsp.c`) | JSON-RPC frames, URIs, edit ranges, in-memory buffers | Content-Length/header/frame bounds (8 MiB), malformed JSON `-32700`, unknown method `-32601`, bad params `-32602`, UTF-16 validation/clamping, incomplete input safe, per-request diagnostics parity with `lang check --json`, stdout protocol-only, logs `$LANG_LSP_LOG`, shared compiler/formatter/lint APIs (no shelling), incremental reparse equality tests. |
| Packages/cache (`src/tools/pkg.c`, `pkg_artifact.c`, `pkg_archive.c`, `pkg_semver.c`) | `lang.toml`, `lang.lock`, path/git/registry deps, archives, registry indexes, `vendor/`, artifacts/cache dir/env | Bounded parsers (1 MiB manifests/indexes, 64 MiB archives/downloads, 10k entries, 16 MiB entries), unknown/duplicate fields (`E0345`), path/name validation, deterministic semver, cycle/conflict handling, `--locked`/`--offline`, SHA-256 checksum + optional Ed25519 signature verification, tar path-escape/symlink/device rejection, symlink refusal in vendor, atomic concurrent-safe writes, bounded `O_NOFOLLOW` cache reads/hashes (package compiler/CC/`rt.h` identity in cache keys, `--link` cache bypass, cached `run` argument forwarding, monomorphization body SHA-256 validation, compiler-aware interface cache keys), artifact/executable corruption recovery, no build scripts, argv-only `git`/`curl`/`gzip`/`openssl`, adversarial/local-fixture tests in `tests/security` and `tests/tools/run_pkg_phase3_tests.py`. |
| Security suite (`tests/security/run_security_tests.py`) | Malicious inputs across boundaries | Runs with timeouts under ASan/UBSan: limits, deep nesting, array/string traps, invalid bytecode, emitted-C injection, path/module sanitization, proof-cache tamper/symlink, manifest/lock limits, build-script rejection, dependency path validation, vendor symlink refusal, corrupt cache hash hard fail, stray-file checks. |

## Findings (M5)

* **Reviewed and fixed during M5:** JSON output fragment string literals had
  hardcoded lengths prone to truncation; replaced with explicit `memcmp`/
  `strlen` based builders and covered by tool tests. Formatter CRLF and
  comment-preservation issues fixed (LF canonical output, trivia kept) with
  idempotence/AST tests. Nested-block var slot assignment and generic/array
  indexing parity fixed across VM/reference/native. LSP diagnostics aligned
  with `lang check --json`. Package label/line handling and atomic lock/vendor
  writes hardened; vendor symlink escape and corrupt-cache hard fail tested.
* No known unfixed memory-safety, injection, or input-boundary issues at the
  M5 cut. The security suite requires ASan/UBSan-clean execution and no leaks
  by default (`LANG_SECURITY_ALLOW_LEAKS=1` skips leak checking).

## Residual limitations / deferred

* Static signed registry index only (no hosted registry API/transparency log);
  registry signature verification requires a pinned `registry_key` and uses
  the host `openssl` binary for Ed25519 verification.
* Tree-sitter CLI validation is optional (fallback structural validator when
  the CLI is not installed); the fallback is test infrastructure, not part of
  the compiled toolchain.
* Host C compiler, libc/pthreads, linked FFI libraries, and optional external
  SMT solver remain trusted/out of scope per [`trusted-core.md`](trusted-core.md).
* Package-level interface descriptors, per-package IR artifacts, and
  monomorphization caching are implemented; native code emission and linking
  remain whole-program C (cross-package inlining/LTO and LLVM/direct backends
  remain deferred). Cache/artifact hits are content-hash verified and corrupt
  entries rebuild.

## Reporting

See [`SECURITY.md`](../../SECURITY.md) and
[`docs/internals/security.md`](security.md).

## M5 findings

* **Reviewed:** `rt_fs_read_file`/`rt_fs_write_file`/`rt_fs_exists`/`rt_arg_at`
  use length-delimited spans, reject embedded NUL/oversized paths, bound reads
  to 4 MiB, check every open/read/write/close result, and route allocations
  through tracked runtime allocation. `lang fix` preflights all files before
  writes, uses atomic temp+rename with preserved mode, and bounds rule/file
  counts; `--check` does not write. `lang run --json` captures child/VM output
  into temp files with bounded reads and restores fds even on traps.
* **Reviewed:** bootstrap `bootstrap/*.agr` uses only explicit fixed tables,
  bounds-checked `buf` slots, and bounded `fs_read_file`; parser/sema/codegen
  reject unsupported input with non-zero exit and no emitted C. Stage builds
  invoke `cc` via explicit argv; no network or shell interpolation.
* **Open/deferred:** full-language self-hosting, LLVM/direct backends, raw
  pointer/string/callback/ownership-transfer FFI, non-Copy generic
  collections, trait/interface constraints, reference locals/fields/returns,
  generic concurrency payloads/scoped threads, and remaining deferred features
  in `spec/features.toml`; the bootstrap subset limitations are documented in
  `spec/bootstrap.md` §19 rather than silently accepted. `lang audit` reports
  all unchecked sites and the checked-in waiver registry is validated by tool
  tests.
