# Aegir M2 unsafe / FFI / input-boundary audit

Audit date: 2026-12-17 (M2).

## Trusted computing base

- Compiler C sources under `src/` (lexer, parser, sema, IR/bytecode, verifier,
  optimizer, VM, C emitter, driver).
- Runtime `src/runtime/rt.c` / `rt.h` (C11 + libc + pthreads).
- Host C compiler (`cc`/`$CC`), libc, pthreads, and for `make bench`/fuzz the
  host `rustc`/`clang` toolchains.
- Python tooling (`tools/reference/refinterp.py`, `tools/spec-check/`,
  `tools/bench/`, property generator) used for testing/verification only; not
  linked into the compiler or compiled programs.

## Untrusted input paths

| Input | Boundary | Bounds / hardening | Fuzz/property coverage |
|---|---|---|---|
| `.agr` source bytes (file path CLI) | driver read → lexer | 16 MiB file limit (`E0205`), extension/usage checks, bounded identifiers/strings/int literals, whole-file UTF-8/BOM/NUL validation, parser nesting/aggregate limits (`E0205`) | `fuzz_lexer`, `fuzz_parser`, `fuzz_typecheck` (libFuzzer + ASan/UBSan), property generator |
| Bytecode blob (decoder/verifier) | `bc_decode`, `bc_verify` | checked lengths against remaining input, count/size limits (`BC_MAX_STRING_LEN`, function name <=255), overflow-checked allocations, trailing-byte rejection, verifier CFG/type/operand rules | `fuzz_bytecode_load`, `fuzz_verify_ir` |
| Generated C from verified IR | `emit_c.c` | C identifiers mangled (`ag_fn_N`, `ag_ty_N`, `ag_lN`, `fN`); strings emitted as numeric byte arrays (no injection); extern names are the trusted FFI contract; only verified IR reaches emission | golden determinism tests, conformance `--native` |
| FFI calls | `extern "C"` declarations | value-only FFI-safe types (bool/int/flat struct), no pointers/strings/callbacks/ownership transfer, layout `_Static_assert`s; exact C symbol name trusted by declaration | `tests/ffi/run-ffi-tests.sh` (C helper + libc `abs`) |
| CLI arguments / paths | driver | explicit table parsing; no shell; `fork`/`execvp` with explicit argv; `mkdtemp` temp dirs; `--link` bounded to 16 paths; source read with limits; output path atomic rename | CLI tests in conformance/FFI scripts |

## Unsafe / FFI / raw-pointer inventory

- Language-level `unchecked` blocks and raw pointer types do not exist in M2.
- FFI has no pointer/string/callback parameters and no ownership transfer.
- Runtime C code uses pthread/C11 atomics; all thread primitives trap or return
  defined errors; mutex/channel predicate loops guard against lost wakeups and
  close races; allocator hooks are mutex-protected; arithmetic/checked length
  helpers avoid signed overflow UB (`__builtin_*_overflow`, unsigned bit
  conversions via `memcpy`).
- No `system`, `popen`, `gets`, `strcpy`, `sprintf` on untrusted lengths, or
  shell interpolation exists in `src/` or `src/runtime/`. `snprintf` with
  fixed buffers is used for trap/print formatting with length checks.
- The C emitter writes to fixed/dynamic buffers with checked `util_add_overflow`
  / `util_mul_overflow`; fuzz corpus crashes/timeouts, if found, become
  regression files under `tests/conformance/` and seed corpus entries.

## Findings

No known unfixed memory-safety or input-boundary issues at the M2 freeze.
ASan/UBSan (`make CONFIG=asan test/unit`), TSan (`make tsan-test`),
libFuzzer smoke (`make fuzz`), and clean `-Wall -Wextra -Werror` builds are the
continuous gates; this audit should be repeated when M3 adds contracts,
debug-info tooling, network/package operations, or pointer/FFI extensions.
