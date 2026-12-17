# Aegir Skills Inventory

All support skills from the original roadmap are created (33 custom skills), plus 44 skills imported from `mohitmishra786/low-level-dev-skills` (see `UPSTREAM-ATTRIBUTION.md`), for 77 total — all generic portable Agent Skills under `.agents/skills/<name>/SKILL.md` with `name`/`description` frontmatter. Consult the relevant skill before a task; update the custom ones whose contract changes when the language evolves.

## Foundation and meta

| Skill | Covers |
|---|---|
| `language-blueprint` | Design goals (Rust safety + C/Rust runtime + C compile speed + C-like systems syntax), CLI, proof/test/bench gates, definition of done |
| `language-project-layout` | Repository tree: `src/` stages, stdlib, tools, tests, spec, grammar, docs, examples, benchmarks, editors |
| `spec-and-grammar` | Normative `spec/`, EBNF/tree-sitter grammar, typing rules, feature matrix, diagnostics registry, RFC flow |
| `language-docs` | Guide/reference/internals/RFCs, doc comments, doc tests, `lang doc`, docs CI |
| `c-best-practices` | Memory-safe C: UB, ownership, bounds, integer checks, sanitizers, analyzers |
| `makefile` | Build system skills: per-config builds, dependency tracking, parallel/order-only, tests/fuzz targets |
| `learn-from-mistakes` | Persistent lessons registry + pre/post-task verification protocol |

## Compiler pipeline

| Skill | Covers |
|---|---|
| `lexer-and-parser` | Spans, token model, literal validation, Pratt parsing, error recovery, parser limits, AST goldens |
| `type-system` | Local inference, generics (dict debug / cached mono release), exhaustiveness, explicit conversions, soundness tests |
| `ownership-and-memory-model` | Value semantics, moves/borrows/RC/arenas, `mut` exclusivity, no-GC cost model, proof-gated `unchecked`, waivers |
| `ir-and-bytecode` | Typed IR, lowering, verifier, layout constants, versioned bytecode, disassembler, goldens |
| `native-codegen` | C emitter → `cc -O2/-O3` (LLVM/native later), ABI/runtime linking, check elision, translation validation, parity gates |
| `optimizer-and-benchmarks` | Cheap high-payoff passes, check elision proofs, pass equivalence, C/Rust baselines, compile-time budgets |
| `debug-info-and-tooling` | Spans→line info/DWARF, stack traces, trap reports, gdb/lldb workflow, counters, profiling, `-v` timing |
| `concurrency-model` | OS-thread spawn/join, Send/Share checks, channels, mutex/atomics, TSan suites, panic-in-thread policy |

## Runtime, contracts, and quality

| Skill | Covers |
|---|---|
| `runtime-and-ffi` | `librt` ABI, startup/traps, allocator hooks, strings/slices, C FFI layout/ownership, interop tests |
| `diagnostics-and-errors` | Registered codes, spans/source rendering, JSON schema, suggestions/fixes, golden diagnostic tests |
| `contracts-and-proofs` | `requires/ensures/invariant/decreases`, obligation IDs/hashes, SMT/Z3 discharging, runtime fallback, waivers, proof coverage |
| `test-and-conformance-harness` | Self-describing conformance files, golden update flow, differential ref/dev/release, feature-matrix coverage |
| `fuzzing-and-property-tests` | libFuzzer targets for every untrusted parser, random well-typed program generator, progress/preservation/determinism, mutation testing |
| `security-and-threat-model` | Threat model, resource limits, TCB, untrusted input hardening, supply chain, unsafe audit, vulnerability reporting |
| `ci-and-release` | CI matrix gates, fuzz/perf schedules, reproducible artifacts, checksums/signatures, versioning, rollback |
| `compatibility-and-migration` | Stability policy, deprecation cycles, `lang fix` codemods, migration guides, compat corpus |
| `simplicity-guard` | Keyword/grammar/production budgets, one-way-to-do-things review, escalation rules, complexity report |

## Tooling, ecosystem, and process

| Skill | Covers |
|---|---|
| `cli-and-build-system` | `lang` subcommands/flags, no-manifest flow, module resolution, content-hash cache, deterministic parallel builds |
| `stdlib-design` | Module layout, prelude, API/naming, error types, docs+doc tests, stability markers, zero-hidden-allocation rules |
| `formatter-and-lint` | Comment-preserving canonical formatter, idempotence tests, lint framework with codes/fixes/suppression |
| `lsp-and-editors` | LSP over compiler APIs, incremental re-parse, UTF-16 span handling, tree-sitter + editor packages |
| `bootstrap-and-self-hosting` | stage0/1/2 lanes, fixpoint equality, dual stdlib compile, reproducible bootstrap, retirement criteria |
| `package-manager` | Optional manifest, pinned path/git/registry deps, lockfile, vendoring/offline, extraction hardening |
| `agent-ergonomics` | JSON diagnostics, deterministic outputs, structured fixes, no hidden state, gate commands, agent evaluation harness |
| `examples-and-benchmarks-corpus` | Docs-linked runnable examples, real-program smoke tests, C/Rust benchmark pairs with verified outputs |
| `contribution-and-community` | CONTRIBUTING, change-type map, PR/issue templates, review checklist, onboarding walkthrough |

## Suggested milestone order

1. **M0 — Spec + first program:** `spec-and-grammar`, `lexer-and-parser`, `diagnostics-and-errors`, `cli-and-build-system` (minimal `lang run` on VM), `test-and-conformance-harness`, `c-best-practices`, `makefile`, `language-project-layout`.
2. **M1 — Type safety:** `type-system`, `ownership-and-memory-model`, conformance corpus, `spec-check`, `simplicity-guard`.
3. **M2 — Real speed:** `ir-and-bytecode`, `native-codegen` (C emitter), `runtime-and-ffi`, `optimizer-and-benchmarks`, `fuzzing-and-property-tests`, `concurrency-model`.
4. **M3 — Trust gate:** `contracts-and-proofs`, `debug-info-and-tooling`, `ci-and-release`, `security-and-threat-model`.
5. **M4 — Usable language:** `stdlib-design`, `formatter-and-lint`, `lsp-and-editors`, `examples-and-benchmarks-corpus`, `language-docs`, `package-manager`.
6. **M5 — Maturity:** `bootstrap-and-self-hosting`, `compatibility-and-migration`, `agent-ergonomics`, `contribution-and-community`.

## Imported upstream skills (low-level-dev-skills, MIT)

Imported unmodified; use as deep reference alongside the custom rules above (Aegir-specific rules in the custom skills take precedence when they conflict).

- **Compiler pipeline:** `compiler-frontend`, `code-generation-and-backends`, `compiler-optimizations-deep`, `llvm-ir-and-passes`, `llvm-passes`, `jit-compilation`, `interpreters`
- **Codegen/ABI/architecture:** `abi-and-calling-conventions`, `assembly-x86`, `assembly-arm`, `assembly-riscv`, `cpu-cache-opt`, `memory-hierarchy-and-caches`, `cpu-pipelines-and-hazards`
- **Debugging:** `dwarf-debug-format`, `gdb`, `lldb`, `debug-optimized-builds`, `core-dumps`, `concurrency-debugging`
- **Verification/hardening/runtime:** `formal-verification`, `sanitizers`, `fuzzing`, `binary-hardening`, `wasm-wasmtime`, `wasm-emscripten`, `memory-safe-c-cpp`, `memory-model`
- **Toolchain/binaries/build:** `gcc`, `clang`, `pgo`, `elf-inspection`, `binutils`, `linkers-lto`, `dynamic-linking`, `build-acceleration`, `static-analysis`
- **Profiling:** `linux-perf`, `flamegraphs`, `valgrind`, `heaptrack`, `hardware-counters`
- **Rust baselines/FFI:** `rust-ffi`, `cargo-workflows`

When a new skill is added: register it in this inventory, keep it generic (standard Agent Skills frontmatter, no Pi-only fields), and cross-link the existing skills it depends on.
