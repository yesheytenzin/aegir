# Aegir M3 unsafe / FFI / input-boundary audit

Audit date: 2026-12-18 (M3).

## Trusted computing base

- Compiler C sources under `src/` (lexer, parser, sema, IR/bytecode, verifier,
  optimizer, VM, C emitter, driver, and contract verifier `src/verify/`).
- Runtime `src/runtime/rt.c` / `rt.h` (C11 + libc + pthreads).
- Host C compiler (`cc`/`$CC`), libc, pthreads, and for `make bench`/fuzz the
  host `rustc`/`clang` toolchains.
- Python tooling (`tools/reference/refinterp.py`, `tools/spec-check/`,
  `tools/bench/`, property generator) used for testing/verification only; not
  linked into the compiler or compiled programs.

## Untrusted input paths

| Input | Boundary | Bounds / hardening | Fuzz/property coverage |
|---|---|---|---|
| `.agr` source bytes (file path CLI) | driver read → lexer | 16 MiB file limit (`E0205`) with fixed no-double-free oversized path and 512-byte diagnostic line cap; extension/usage checks; bounded identifiers/strings/int literals; whole-file UTF-8/BOM/NUL validation; parser block/expression nesting and aggregate limits (`E0205`) | `fuzz_lexer`, `fuzz_parser`, `fuzz_typecheck` (libFuzzer + ASan/UBSan), property generator, `tests/security/` limits and byte tests |
| Contract expressions / verify inputs | parser/sema → `src/verify/` | pure-fragment restriction (`E0333`); obligation hashes and bounded term solver; external solver `fork`/`execvp` argv `["-smt2","-in"]`, stdin pipe, per-obligation timeout; strict `unsat`/`sat`/`unknown` parsing; reports/cache only under `build/verify`; `O_NOFOLLOW` on cache/report open; corrupt/oversized cache entries ignored | `tests/verify/` soundness mutations + solver/cache/waiver tests, `tests/security/` cache symlink/tamper tests, unit solver tests |
| Proof cache / report files | verifier reads cache, writes obligations/waivers/cache | fixed key/hash/version validation; bounded read; symlink refusal (`O_NOFOLLOW`); write failure returns clean verify error (`exit 2`) or cache miss (never crashes) | security suite cache symlink/tamper; verify cache tests |
| Bytecode blob (decoder/verifier) | `bc_decode`, `bc_verify` | checked lengths against remaining input, count/size limits (`BC_MAX_STRING_LEN`, function name <=255), overflow-checked allocations, trailing-byte rejection, verifier CFG/type/operand rules | `fuzz_bytecode_load`, `fuzz_verify_ir` |
| Generated C from verified IR | `emit_c.c` | C identifiers mangled (`ag_fn_N`, `ag_ty_N`, `ag_lN`, `fN`, `ag_pN`); strings emitted as numeric byte arrays (no injection); `#line` paths emitted as escaped C string literals; extern names are the trusted FFI contract; only verified IR reaches emission; source line display capped | golden determinism tests, conformance `--native`, `tests/security/` injection tests (`__attribute__`, `volatile`, `asm`, string with quotes/backslashes/newlines/NUL/C directives) |
| FFI calls | `extern "C"` declarations | value-only FFI-safe types (bool/int/flat struct), no pointers/strings/callbacks/ownership transfer, layout `_Static_assert`s; exact C symbol name trusted by declaration | `tests/ffi/run-ffi-tests.sh` (C helper + libc `abs`) |
| CLI arguments / paths | driver | explicit table parsing; no shell; `fork`/`execvp` with explicit argv; `mkdtemp` temp dirs; `--link` bounded to 16 paths; source read with limits; output path atomic rename; verify module IDs sanitized; no stray source files | CLI tests in conformance/FFI/verify/security scripts; forbidden-call static check |

## Unsafe / FFI / raw-pointer inventory

- Language-level `unchecked` blocks and raw pointer types do not exist in M3.
- FFI has no pointer/string/callback parameters and no ownership transfer.
  `lang verify` enforces a waiver registry: every `extern "C"` declaration
  appears in `waivers.json` with its signature and safety category; waivers
  failing the value-only FFI shape are `E0330` in sema or unjustified in verify
  (failing verification).
- Contract clauses are pure expressions validated by sema (`E0333`) and
  re-extracted by the verifier; no arbitrary calls or memory operations.
  Runtime checks trap via the same trap path (`R0006`–`R0009`) with fixed
  output buffers.
- Runtime C code uses pthread/C11 atomics; all thread primitives trap or return
  defined errors; mutex/channel predicate loops guard against lost wakeups and
  close races; allocator hooks are mutex-protected; arithmetic/checked length
  helpers avoid signed overflow UB (`__builtin_*_overflow`, unsigned bit
  conversions via `memcpy`). Trap reports use a fixed thread-local frame array
  and fixed formatting buffers (no heap allocation/OOB on unwind).
- No `system`, `popen`, `gets`, `strcpy`, `strcat`, exec variants other than
  `execvp`, or shell interpolation exists in `src/`. `snprintf` with fixed
  checked buffers is used for trap/print/path formatting; `sprintf` only writes
  into fixed size-checked buffers for trusted internal paths (driver option
  buffers, cache filenames under build/verify, obligation descriptions) and is
  documented as bounded by prior length checks.
- The C emitter writes to fixed/dynamic buffers with checked `util_add_overflow`
  / `util_mul_overflow`; fuzz corpus crashes/timeouts, if found, become
  regression files under `tests/conformance/` or `tests/security/` and seed
  corpus entries.
- Verifier cache/report file paths are constructed only under `build/verify/`;
  opens use `O_NOFOLLOW`; reads reject non-regular/oversized/corrupt files and
  mismatched keys; cache writes are best-effort (never a soundness source).

## Findings (M3)

1. **Fixed — oversized-file E0205 double free and unbounded diagnostic line.**
   The initial M3 resource-limit test found a SIGSEGV/double-free in the
   oversized-source diagnostic path and that a 16 MiB single-line source would
   dump the whole line to stderr. Fixed by removing the double free, capping
   displayed source lines at 512 bytes with `...`, and adding security tests
   (`limit-file-ok`, `limit-file-over`).
2. **Fixed — verify cache symlink follow.** Cache/report writes used plain
   `O_CREAT|O_TRUNC`, allowing a pre-created symlink under `build/verify` to
   redirect writes. Fixed with `O_NOFOLLOW` on cache/report reads/writes; the
   cache symlink test verifies the victim file is untouched and verify still
   succeeds via cache miss.
3. **Verified — emitted-C injection hardening.** Identifiers such as
   `__attribute__`, `volatile`, `asm`, `system`, and strings containing quotes,
   backslashes, newlines, NUL, and C directives compile and run correctly; the
   emitted C contains only mangled names and hex string arrays. Tested under
   `tests/security/`.
4. **Verified — resource limits.** Boundary tests cover 16 MiB source ±1
   byte, identifier 255/256, string 65,535/65,536 bytes, integer max/overflow,
   block depth 256/257, expression depth, and malformed bytecode; all fail
   cleanly with registered diagnostics/traps and no crash/hang under ASan/UBSan.

No known unfixed memory-safety, injection, or input-boundary issues at the M3
freeze. ASan/UBSan (`make CONFIG=asan test/unit`), TSan (`make tsan-test`),
libFuzzer smoke (`make fuzz`), security suite (`make CONFIG=asan security`),
and clean `-Wall -Wextra -Werror` builds are continuous gates; repeat this
audit when adding pointer/FFI/unchecked/network/package features.
