# Aegir M5 unsafe / FFI / input-boundary audit

Audit date: 2026-12-21 (M5 + production-track Phase 1 slices/pointers). This
audit covers the M5 toolchain extensions (modules/prelude,
arrays/strings/buffers/generics, in-language stdlib, fmt/lint/doc/test/LSP
tools, packages/vendor/cache) plus production-track slices/raw pointers and
the M0–M3 surfaces (lexer/parser/sema, bytecode, runtime/FFI, verifier,
benchmarks/queries).

## Scope and rules

* Production-track Phase 1 adds the explicit `unchecked "annotation" {
  ... }` boundary (`E0350`) with required non-empty printable invariant/proof
  or `waiver: <id>` annotation. Every site is reported by `lang audit` and
  validated against `spec/unchecked-waivers.toml`; waiver paths match only the
  exact normalized file or its `realpath` (no suffix spoofing), and annotation
  bytes must be printable (`\n`/control bytes are invalid). The stdlib uses documented buffer-release boundaries
  (`stdlib-vec-free-001` in `stdlib/collections/vec.agr` plus inline
  invariants in `stdlib/collections/map.agr` and
  `stdlib/collections/set.agr`). Language-level raw pointers (`*T`/`*mut T`)
  now exist but every raw pointer creation cast, dereference, write, and
  pointer arithmetic operation must occur inside a lexical `unchecked` block
  (`E0368` outside); null dereference/arithmetic traps `R0014`, and dangling/
  out-of-bounds non-null dereference is the documented `unchecked` UB
  boundary. The stdlib uses raw pointers only in the eight annotated
  `collections::lockfree` node operations. The extended C FFI (pointers,
  references, slices, `str`, callbacks, and allocator/ownership helpers) is
  accepted only under the same audited `unchecked` boundary: FFI calls with
  pointer/slice/string/callback signatures, callback invocation, and taking a
  function pointer are `E0368` outside `unchecked`; value-only calls remain
  safe. Unchecked blocks never disable runtime checks; safe code cannot enter
  unchecked behavior without the explicit keyword and annotation, and no
  implicit unsafe surface exists.
* `drop` destructors and `Result` `?` propagation are checked/type-safe
  memory operations with hidden boolean drop flags (no new raw operations);
  `@repr(c)`/exported functions use the C ABI with `_Static_assert` layout
  checks and generated headers for scalar, pointer, reference, slice, `str`,
  and callback fields/parameters; FFI calls with those types require
  `unchecked`.
* All `unsafe` C surface is confined to `src/runtime/rt.c` (pthreads, C11
  atomics/fences with explicit memory orders, allocation, string/buffer
  handles, generic payload byte storage, select/scope/task runtime) and host
  subprocess calls (`fork`/`execvp` with explicit argv, never a shell).
  `atomic_wait`/`atomic_wake_one`/`atomic_wake_all` are exposed only inside
  `unchecked` blocks (`E0350` outside, detail "atomic wait/wake is only
  allowed inside an unchecked boundary"), appear in `lang audit`, and
  implement a futex-style value/generation condition protocol with optional
  timeout; stores/adds/CAS never implicitly wake waiters. All other atomic
  operations/CAS/fences remain checked, typed, and allowed in safe code.
* All external input paths are bounded: source 16 MiB, manifests 1 MiB, locks
  8 MiB, dependency trees (depth/entries/files/bytes), LSP frames 8 MiB,
  doc/test/bench inputs, and bytecode decode limits.
* Package fetching: path dependencies remain local; git and static registry
  sources are fetched only through argv-only `git`/`curl` over `https://` or
  local `file://` fixtures, with bounded downloads, hardened tar/tar.gz
  extraction, SHA-256 checksums, and optional Ed25519 signatures pinned by
  `registry_key`/`$AEGIR_REGISTRY_KEY`. No package build scripts exist.

## Phase 0 safety baseline (production track, 2026-12-21)

This section is the Phase 0 item 5 inventory of `unchecked`/unsafe surfaces,
the sanitizer/fuzzer/property/mutation coverage record, and the commands for
each gate. It is a point-in-time baseline; update it when a new `unchecked`
site, C runtime primitive, FFI surface, or safety gate is added.

### Unchecked and unsafe surface inventory

| Surface | Sites / code | Boundary and validation |
|---|---|---|
| Aegir `unchecked` blocks | Exactly 11 sites in `stdlib/`: `vec_free` in `stdlib/collections/vec.agr` (waiver `stdlib-vec-free-001`), `map_free` in `stdlib/collections/map.agr` (inline `invariant:` annotation), `set_free` in `stdlib/collections/set.agr` (inline `invariant:` annotation), and the eight raw-node operations in `stdlib/collections/lockfree.agr` (`lf_stack_new/push/pop/destroy`, `lf_queue_new/push/pop/destroy`, each carrying an inline `unchecked` invariant annotation). | `lang audit stdlib --json` reports `count=11`, `annotated=10`, `waived=1`, `invalid=0`, `ok=true`; `lang audit` rejects missing/unprintable/NUL/empty annotations (`E0350`), validates waiver paths exactly against [`spec/unchecked-waivers.toml`](../../spec/unchecked-waivers.toml), and reports every site. The three buffer sites only call `buf_free` at the single-owner ownership boundary; the eight lockfree sites allocate/atomically link/free raw `i64` node words with a retirement list and never disable runtime checks. Raw pointer/raw allocation operations and pointer/slice/string/callback FFI calls/invocations are gated by lexical `unchecked` (`E0368` outside); the stdlib uses none of those FFI forms, so safe code cannot reach unchecked behavior implicitly. Unchecked-gated `atomic_wait`/`atomic_wake_one`/`atomic_wake_all` are permitted only inside `unchecked` blocks (E0350 outside; none are used in stdlib) and are recorded by `lang audit`. Coverage: `tests/conformance/safety/unchecked_block.agr`, `tests/conformance/safety/pointers_unchecked.agr`, `tests/conformance/diagnostics/e0350_*.agr`, `tests/conformance/diagnostics/e0360_format_*.agr`, `tests/conformance/diagnostics/e0368_*.agr`, `tests/conformance/concurrency/unsafe_wait_wake.agr`, `tests/conformance/runtime/trap_null_pointer*.agr`, `tests/tools/run_tool_tests.sh` (`audit-*` cases plus the stdlib `buf_free`-inside-`unchecked` scan). |
| Raw pointer operations in Aegir | Conformance `unchecked` sites in `tests/conformance/safety/pointers_unchecked.agr`, `tests/conformance/optimizer/slices_pointers.agr`, `tests/conformance/concurrency/raw_pointer_atomics.agr`, and the 8 annotated `collections::lockfree` stdlib sites. | Every pointer cast (`&x as *T`/`&mut x as *mut T`, slice cast, `0 as *T`), dereference/store (`*p`, `*p = v`), pointer arithmetic (`p ± n`, `+=`/`-=`), raw allocation/free (`raw_alloc`/`raw_free`), address round-trip (`ptr_addr`/`ptr_from_addr`), and pointer-level atomics (`ptr_atomic_load`/`store`/`cas`/`add`) outside `unchecked` is `E0368`; FFI calls with pointer/reference/slice/string/callback types, callback invocation, and function-pointer references are `E0368` outside `unchecked`; null deref/arithmetic/atomic traps `R0014`, invalid raw free traps `R0000`, allocation failure traps `R0013`; non-null OOB/dangling deref is the documented `unchecked` UB boundary confirmed by ASan/UBSan/TSan runs. `lang audit stdlib` reports 11 sites (`count=11 annotated=10 waived=1 invalid=0 ok=true`). |
| Runtime C unsafe surface | `src/runtime/rt.c` and `src/runtime/rt.h`: libc allocator wrappers (`malloc`/`calloc`/`free`), raw memory/string copies (`memcpy`/`memset`/`memcmp`), POSIX file-descriptor I/O (`open`/`read`/`write`/`close`), pthreads (`pthread_mutex_t`, `pthread_cond_t`, `pthread_once`, `pthread_create`/`join`/`detach`, `pthread_self`/`equal`, worker pool), C11 `__atomic_*` operations and fences with explicit relaxed/acquire/release/acq_rel/seq_cst orders, timed waits (`nanosleep`/`sched_yield`), process-global select fairness/wakeup and task queue, scope/select TLS frames, and `atexit` tracked-object cleanup. | All C unsafe primitives are confined to the runtime library; generated C calls inline checked helpers in `rt.h` (overflow-checked i32/i64/u32/u64 arithmetic and non-trapping IEEE f32/f64 helpers, division/modulo-by-zero and min/-1 traps, array/string/buffer bounds `R0010`/`R0011`, call-depth `R0003`, assertion `R0012`, allocation `R0013`, contract traps `R0006`–`R0009`). Allocation/string/buffer sizes are overflow-checked and NULL-checked; `rt_slice_checked`/`rt_cstr`/buffer cap-and-slot checks validate lengths; interpolation scalar conversion formats into a fixed 64-byte stack buffer and allocates an exact-length buffer (`R0013` on failure), with total interpolation results capped at 65,535 bytes; file paths are bounded to 4096 bytes with embedded-NUL rejection and reads capped at 4 MiB; args are capped at 65535 bytes; runtime objects are mutex-protected and tracked buffers are released at process exit. ABI version 7 (`AEGIR_RT_ABI_VERSION`). There is no `system`/`popen`/shell use. Coverage: unit tests, ASan/UBSan, TSan concurrency suite, security suite, conformance VM/reference/native parity, property differential, and mutation harness trap/source mutants. |
| FFI and C exports | `extern "C"` declarations and exported definitions with `@repr(c)` layout covering scalars, flat structs, `str` (`ag_str`), pointers/references (`const T *`/`T *`), slices (`ag_slice`), callback function pointers (`ag_cbtype_*`), and explicit allocator/ownership helpers (`ag_alloc`/`ag_free`/C-string helpers); C↔Aegir ownership transfer is explicit and never implicit. | `E0330` rejects handles/enums/arrays/`void` params/non-FFI structs/non-C ABIs; `@repr(c)` emits `_Static_assert` layout checks (including pointer/slice/str/callback fields) and generated headers with C11/C++ compatibility; generated wrappers/trampolines enforce callback/thread rules and trap defensively (`R0014`/`R0015`); FFI calls with pointer/reference/slice/string/callback types, callback invocation, and function-pointer references require audited `unchecked` (`E0368`); throwing exported/callback functions are `E0369`; `lang verify` records every `extern "C"` declaration as a waiver. Linked C libraries are trusted once linked (see [`trusted-core.md`](trusted-core.md)); FFI conformance/C-interop tests are in `tests/conformance/ffi/`, `tests/ffi/`, and `tests/security/`. |
| FFI ownership/allocator transfer | Generated-header/runtime helpers (`rt_ffi_alloc`/`rt_ffi_free`/`rt_ffi_strlen`/`rt_ffi_str_copy`/`rt_ffi_str_to_cstr`, inline `ag_alloc`/`ag_free`/`ag_str_from_cstr`/`ag_str_from_cstr_copy`/`ag_str_to_cstr`) plus explicit C callback/allocator helper contracts in `tests/ffi/`. | Borrowed `str`/reference/slice/pointer views never transfer ownership; `ag_alloc` returns zeroed C-owned bytes (`NULL` on overflow/OOM) released by `ag_free`; `ag_str_to_cstr` returns a caller-owned NUL-terminated copy (`NULL` on embedded NUL/OOM) released by `ag_free`; `ag_str_from_cstr_copy` copies into process-lifetime tracked storage (max 65,535; `R0013` on oversize/OOM). Null callback invocation traps `R0014`; exceptions cannot cross C (`E0369`/`R0015`). |
| Compiler trusted core (C) | `src/lexer`, `src/parser`, `src/ast`, `src/sema`, `src/ir`, `src/codegen`, `src/vm`, `src/verify`, `src/driver/frontend.c`, `src/driver/driver.c`, `src/tools/{fmt,lint,doc,testcmd,lsp,pkg,pkg_archive,pkg_artifact,pkg_semver}.c`, `src/common/*`; bootstrap subset `bootstrap/*.agr` pinned by `bootstrap/stage0/SOURCES.sha256`. | C memory handling in the compiler core is trusted and exercised by the gates below rather than a sandbox: ASan/UBSan + unit/conformance/security/tool/LSP/package suites, libFuzzer targets, typed property differential, deterministic conformance mutation harness, `lang verify` soundness mutations, and `scripts/check-forbidden.sh` (no `system`, `popen`, `gets`, `strcpy`, `strcat`, shell exec variants; native subprocesses use `fork`+`execvp` with explicit argv). Untrusted inputs are bounded per [`security.md`](security.md) (source 16 MiB, manifest 1 MiB, lock 8 MiB, formatter config 64 KiB/1023-byte lines with no symlinks, LSP frames 8 MiB, bytecode/module/package limits). Bootstrap files use fixed tables, length/bounds checks, bounded `fs_read_file`, and no network/shell. |
| Tooling/test scripts (outside compiled TCB) | `tools/reference/refinterp.py`, `tools/spec-check/check_spec.py`, `tools/bench/run_bench.py`, `tests/properties/gen.py`, `tests/mutation/*`, fuzz harnesses, corpus/security/verify/release/platform harnesses. | Test infrastructure only; failures block gates, but these scripts are not compiled into user programs. `make mutation` self-tests (`tests/mutation/test_harness.py`) verify the mutation harness catches seeded program/diagnostic mutants, detects survivors, and reports usage/baseline errors. |

### Sanitizer, fuzzer, property, and mutation coverage

| Gate | Run command | Coverage and bounds | Cadence |
|---|---|---|---|
| ASan + UBSan | `make CONFIG=asan -j"$(nproc)"`, `make CONFIG=asan unit`, `make CONFIG=asan test`, `make CONFIG=asan security` | Compiler/runtime built with `-fsanitize=address,undefined -fno-sanitize-recover=all`; unit, full conformance (VM/reference/native), FFI, goldens, properties, verify, security, debug/examples/tools/LSP/compat/fix/agent/docs, and security suite under sanitizers. | CI `build-test` ASan matrix every push/PR; nightly `security-asan` runs unit, security, and full ASan test gate. |
| TSan | `make CONFIG=tsan tsan-test` | Builds `build/tsan/lang` with `-fsanitize=thread` and runs `tests/run-tests.sh --native -run 'concurrency/'` (concurrency conformance, including spawn/join/detach, generic payload channels/mutexes/atomics, ordered atomics/fences and litmus protocols, select fairness/closed cases, scoped threads, FIFO M:N async tasks/cancellation, unchecked wait/wake handshakes, traps in threads, Send/move negative tests). Separate build tree from ASan. | CI `tsan` job every push/PR and `scripts/ci-local.sh`. |
| libFuzzer | `make fuzz` (requires `clang`) | 6 targets with ASan/UBSan + libFuzzer: `fuzz_lexer`, `fuzz_parser`, `fuzz_typecheck`, `fuzz_bytecode_load`, `fuzz_verify_ir`, `fuzz_pkg_manifest`; seeds in `tests/fuzz/corpus/<target>/`; smoke uses `-runs=150 -max_len=4096 -timeout=5`; input sizes capped in harnesses (64 KiB source/bytecode, 1 MiB manifest). | CI `fuzz` job runs `make fuzz` every push/PR; nightly `fuzz-nightly` runs `-runs=5000 -max_len=8192` per target. |
| Property differential | `make property` (or `PROPERTY_COUNT=50 tests/properties/run-properties.sh build/release/lang`; `PROP_SEEDS` is accepted as an alias) | `tests/properties/gen.py` generates deterministic typed programs (arithmetic, loops, branches, structs, enums/match, casts, unsigned wrap) for seeds `1..N`; compares VM, `tools/reference/refinterp.py`, and native `-O2` stdout/stderr/exit. Default 10 seeds in `make test`; nightly uses 50 seeds. | `make test` every push/PR; nightly `properties-nightly`. |
| Verify soundness | `make verify` | Contract annotation corpus plus `tests/verify/run_verify_tests.py` soundness mutations (`requires`/`ensures`/`invariant` weakened or changed must not report `proved`), `?`/compound-assignment soundness fragments, solver protocol/timeout, proof-cache corruption/symlink handling, waiver/registry and JSON schema checks. | `make test` every push/PR and CI; host unit tests (`tests/unit/test_verify.c`). |
| Security regression | `make security` | `scripts/check-forbidden.sh`, `tests/security/run_security_tests.sh` (`run_security_tests.py` under 90 s timeout: size/nesting/byte limits, hostile token soup, invalid bytecode, emitted-C injection, path/module/vendor/cache symlink safety, proof-cache tamper, manifest/lock limits, build-script rejection, dependency path validation, corrupt cache, stray files), and `tools/docs/check_stdlib_dag.py`. Nightly runs under ASan/UBSan. | `make test`, CI, and `scripts/ci-local.sh`; nightly `security-asan`. |
| Conformance mutation | `make mutation`; `tests/mutation/run-mutation-tests.sh build/release/lang [--full]` | Deterministic mutation harness for `tests/run-tests.sh`: baseline control + 55 focused mutants in default mode and 414 mutants with `--full` at the 2026-12-21 baseline. Mutates program source (stdout changes, trap removal, diagnostic fixes that make negative programs compile) and expectations (`expect`, `expect-exit`, `expect-error` code/span, `expect-stderr`, trap location/frames); each mutant must make the runner fail for the expected reason. Harness self-tests (`tests/mutation/test_harness.py`) cover deterministic ordering, mutation application, classification, seeded fixture end-to-end detection, survivor detection, baseline failure, and CLI usage errors. | Optional `make mutation`; nightly `mutation-nightly` runs `make mutation-full`; intentionally excluded from default `make gate` to bound gate time. |

### Safety-baseline residual gaps

* Mutation testing currently targets the conformance/negative corpus runner
  (`tests/run-tests.sh`) with directive mutants across the full corpus and
  curated program mutants; it does not yet mutate compiler C source, `lang
  test`, `lang verify`, or the security harness. Compiler/source mutation
  campaigns remain scheduled follow-up work.
* Fuzzing covers the six parser/typechecker/bytecode/manifest entry points
  above. `fuzz_verify_ir` currently shares the bytecode decode/verify entry
  path with `fuzz_bytecode_load`; there is no dedicated SMT-emitter, doc-test,
  CLI, or LSP fuzz target, and no MSan/AFL/valgrind lane in the repository.
* TSan currently runs the concurrency conformance subset only (VM + native),
  not unit, fuzz, security, or tool suites. The nightly fuzzer jobs are
  bounded runs on hosted runners, not a long-running dedicated campaign.
* `lang audit` scans Aegir `unchecked` blocks and waiver files; it does not
  statically inventory C runtime `malloc`/pthread/syscall sites. Those are
  tracked by this document, `scripts/check-forbidden.sh`, ASan/UBSan/TSan,
  fuzzing, and the security suite.
* Full-language self-hosting, external independent audit, and the long-running
  dedicated fuzzing cluster remain Phase 1/Phase 4 work as tracked in
  [`production-plan.md`](production-plan.md).

## M5 input boundaries and defenses

| Surface | Input | Defenses / tests |
|---|---|---|
| Modules (`src/driver/frontend.c`) | Import paths, module files, prelude | Identifier-only segments (max segments/depth), cycle detection `E0340`, missing `E0341`, per-module size cap, prelude override only via `AEGIR_STDLIB`, namespace duplicate `E0302`, deterministic order. |
| Generics/arrays/strings/buffers (`src/sema`, `src/ir`, `src/vm`, `src/runtime`) | Generic arity/depth, array lengths, indices, string slices/bytes, allocation sizes, slot indices | `E0342`–`E0344` compile checks; VM/native/ref parity; traps `R0010`–`R0013`; overflow-checked size math (`util_add_overflow`/`util_mul_overflow`), slot bounds, ASan/UBSan. |
| Slices/raw pointers (`src/sema`, `src/ir`, `src/vm`, `src/codegen`, `src/runtime`) | Slice element types/counts (<=65,536), index/range bounds, pointer casts/deref/arithmetic, null/offset checks, pointer field Copy values | `E0306`/`E0314`/`E0319`/`E0324`/`E0327`/`E0329`/`E0343`/`E0344`/`E0368`/`E0402`–`E0408` compile checks; VM/reference/native parity incl. `-O0`/`-O2`/`--no-check-elision`/`--trap-frames`; `R0010` slice bounds, `R0013` allocation, `R0002` offset overflow, `R0014` null pointer; ASan/UBSan; documented unchecked UB boundary for non-null OOB/dangling deref. |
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
  monomorphization caching are implemented; default native code emission and
  linking remain whole-program C, while the direct x86-64 Linux machine-code
  backend (`--backend=native`, `--emit=obj|asm`; ELF64 in-process, system `ld`
  link with no C compiler or shell), opt-in direct verified-bytecode→LLVM IR
  lowering (`--emit=llvm`/`--backend=llvm`), cross-package/module package LTO
  (`--lto` multi-unit C or LLVM IR compilation + full bitcode/object link), and
  C PGO `--pgo-*` flags are isolated in cache keys. ARM64 direct machine-code
  codegen remains deferred. Native subprocesses use explicit argv (`ld`, `cc`,
  optional solver/bench tools), no shell. Cache/artifact hits are content-hash
  verified and corrupt entries rebuild.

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
  reject unsupported input with non-zero exit and no emitted C. Stage1 uses
  stage0 `build --backend=native` (direct ELF64 + system `ld`, no C compiler);
  stage2/fixpoint compile emitted C with `cc` via explicit argv; no network or
  shell interpolation.
* **Reviewed (concurrency extension):** generic `chan[T]`/`mutex[T]`/
  `atomic[T]` payload storage is bounded by runtime element-size checks and
  caller-provided compile-time widths; select descriptors are TLS-bounded with
  process-global wakeup generation; FIFO M:N workers (1..64) use mutex/cond
  synchronization, cancellation flags, and bounded sleep chunks; wait/wake
  requires explicit `unchecked` proof annotations and never disables runtime
  checks.
* **Reviewed (allocator fast path):** the no-hook allocator path uses C11
  atomic counters without the runtime mutex; hook installation switches to the
  mutex-serialized hook path while preserving NULL/size/counter semantics.
* **Open/deferred:** full-language self-hosting, full host C compiler
  retirement (default C backend/stage0 source build/stage2 C compile), and
  ARM64 direct codegen (x86-64 direct machine-code backend, direct
  verified-bytecode→LLVM IR lowering, opt-in clang/llc/LTO toolchain use,
  cross-package/module package LTO, and C LTO/PGO flags are accepted),
  custom/non-C calling-convention FFI (language-level raw pointers and
  pointer/slice/string/callback/ownership FFI are accepted under `unchecked`),
  non-Copy generic collections, user-defined/generic exception types,
  trait objects/dynamic dispatch/blanket impls/unsupported higher-order HKT
  forms (associated types, generic traits and `From`, practical HKT constructor
  parameters, inherent methods, static-dispatch traits, implementations,
  bounds, supertraits, generic methods, method calls, first-class function
  values/closures/lambdas, and cross-thread exception propagation/backtraces
  are accepted), forced preemption of pure-compute task loops, and remaining
  deferred features in `spec/features.toml`. Accepted concurrency surfaces
  include generic payload handles, ordered atomics, `select`, scoped threads,
  stackful work-stealing M:N async tasks/timers, Send/Share marker impls/
  opt-out, thread-local state/allocators, unchecked wait/wake, and raw-pointer
  lock-free nodes (host-accepted reference storage in fields/payloads/arrays/
  generic aggregates follows the lexical-origin rules of §07.2 and is outside
  the bootstrap subset); the bootstrap subset limitations are documented in
  `spec/bootstrap.md` §19 rather than silently accepted. `lang audit` reports
  all unchecked sites and the checked-in waiver registry is validated by tool
  tests.
