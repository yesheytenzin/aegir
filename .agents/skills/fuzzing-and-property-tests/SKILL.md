---
name: fuzzing-and-property-tests
description: Build fuzzing and property-based testing for a new language — libFuzzer/AFL targets for lexer/parser/typechecker/verifier/bytecode loader, random well-typed program generators, small-step reference interpreter for progress/preservation/determinism, mutation testing, and sanitizer matrices. Use when adding fuzz or property tests, hardening untrusted input paths, or proving type-system soundness on random programs.
license: MIT
---

# Fuzzing and Property Tests

Hand-written tests prove known cases; property and fuzz tests find the cases nobody thought of. Every untrusted-input path and every semantic invariant gets one. Follow `c-best-practices` for C-side safety under sanitizers and `test-and-conformance-harness` for where these run.

## Fuzz targets (`tests/fuzz/`)

| Target | Harness function | Must never |
|---|---|---|
| `fuzz_lexer` | tokenize arbitrary bytes | crash/OOM/hang; leak (ASan leak check) |
| `fuzz_parser` | lex+parse arbitrary bytes (with limits) | infinite loop, stack overflow, crash; must return errors or AST |
| `fuzz_typecheck` | parse+typecheck arbitrary bytes | crash; diagnostics must be deterministic |
| `fuzz_verify_ir` | decode/parse IR serialization or SMT/problem input | accept invalid program silently or crash |
| `fuzz_bytecode_load` | load arbitrary bytecode blob | read OOB, execute invalid op, crash |
| `fuzz_smt_emit` | arbitrary typed expression/contract → emit SMT-LIB2 | crash; invalid SMT that solver rejects as syntax error |
| `fuzz_doc_tests` / `fuzz_cli` (optional) | argument/fence parsers | crash, path escape |

- Build with `afl-clang-fast` or `-fsanitize=fuzzer,address,undefined` (Clang); MSan separately for uninitialized reads; keep seed corpus in repo (`tests/fuzz/corpus/<target>/` small), update on discoveries; CI runs short `-runs`/time-bounded jobs, nightly longer; OOM/timeouts are bugs (set `-max_len`, RSS limit, timeout).
- Every fixed crash/UB/timeout becomes a conformance regression file (and corpus entry); commit the minimized input.
- Fuzz harnesses are thin: no logic in the harness beyond calling the public stage API on `(data, size)` and returning 0; any crash is investigated with sanitizer report + stack; use `-print_final_stats` to track coverage.

## Property-based semantic tests (`tests/properties/`)

- **Random program generator** for the language subset that is semantically defined: builds random well-typed ASTs directly (typed-by-construction generator, with a type-directed term generator guided by typing rules) or generates raw and filters by typechecker (worse coverage, use only for negative testing). Outputs a program + a seed; failing seed printable/reproducible (`--seed N`).
- **Small-step reference interpreter** (or the reference interpreter with a step counter/instrumented host) evaluates generated program; assertions:
  - *Progress:* well-typed program has a next step or is a value (no stuck state, no interpreter error absent a spec-defined trap).
  - *Preservation:* each step preserves typing (run typechecker on compiled fragment/state representation or implement mirror judgment).
  - *Determinism:* same program+input yields identical stdout/exit across repeated runs, dev VM, release backend, parallel builds, and optimization levels.
  - *Trap soundness:* traps occur only at spec-defined places with defined codes; bounds/overflow/division checks match reference interpreter.
- **Contract soundness properties** (`contracts-and-proofs`): use dynamic contract checks on generated programs; `lang verify` results cross-checked (must never report `proved` when dynamic run violates); generated programs with `unchecked` require preconditions to be proved or tests assert trap behavior.
- **Memory/concurrency properties:** instrumented allocator in debug asserts no OOB/UAF/double-free/leak; generated concurrent programs run under TSan asserting zero races; compare join/channel semantics to spec/ref model.
- Run property tests in CI with fixed base seeds (fast, deterministic subset) + random seeds nightly; failure prints seed and minimized program; shrinker optional but useful for typechecker/compiler.

## Mutation testing

- Script mutates compiler/interpreter/typechecker/verifier source in small ways (flip comparison, off-by-one bounds, swap error codes, remove a verifier check, change trap code) and runs the conformance/differential/property suite; every mutant must be killed. Score reported as trend; a surviving mutant is a missing test — add the test, don't suppress the mutant. Run scheduled/weekly or per major change; keep mutant set curated and deterministic.

## Sanitizer matrix (C host code)

- `asan` (`-fsanitize=address,undefined -fno-sanitize-recover=all`) for all tests/fuzzers; `tsan` for concurrency suite; `msan` (Clang) for uninitialized-read checks on a scheduled job; `valgrind` optional fallback. Never combine TSan with ASan; separate build trees (`makefile` skill).
- Fuzz targets built with sanitizers and leak detection enabled; leak reports fail.

## Checklist

- [ ] Every untrusted-input entry point (lexer, parser, typechecker, bytecode loader, doc-test fence parser, CLI args, module path) has a fuzz target + corpus seed.
- [ ] New syntax/type/IR rule: generator produces valid programs using it; property tests cover it; reference interpreter defines its steps/traps.
- [ ] Crashes/timeouts minimized → regression files under `tests/conformance/` (or fuzz corpus); issue/lesson recorded.
- [ ] Fuzz/property jobs deterministic via seeds, bounded in CI time, no network; failure artifacts print seed + minimized input + sanitizer report.
- [ ] Mutation run scheduled; surviving mutants → new tests; verifier/typechecker soundness mutants prioritized.
- [ ] Sanitizer configs exist for every test/fuzz target and are green in CI.
