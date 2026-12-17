---
name: ir-and-bytecode
description: Design and implement the typed IR and bytecode for a new language — lowering from typed AST, IR nodes/instructions, structural verifier, bytecode encoder/disassembler, and golden snapshot tests. Use when adding IR instructions, lowering rules, bytecode opcodes, verifier checks, or IR dumps consumed by backends, debug info, and optimizers.
license: MIT
---

# IR and Bytecode

One typed IR feeds three consumers: the dev bytecode VM (`lang run`), the release native/C backend (`native-codegen`), and the verifier/optimizer/tooling. Keep it explicit, typed, verifiable, and printable; every mutation of IR is checked by `verify` before any backend sees it.

## IR shape

- **Typed, low-level, control-flow explicit.** Instructions operate on typed slots/values; `if`/`match` lower to tested branch + join; loops lower to block + backedge; short-circuit and `?` propagation lower to explicit branches. No AST-level constructs survive lowering.
- **Blocks + instruction list, names/ids stable.** `IrModule { funcs, globals, types }`, `IrFunc { params, locals (with type), blocks }`, `IrBlock { instrs, terminator }`. Every instruction carries a `Span` derived from AST for debug info/stack traces.
- **Side effects are explicit in opcodes and metadata.** `call`, `alloc`, `free`, `rc_inc/dec`, `bounds_check`, `overflow_check`, `trap`, `load/store` distinct. Lowering from `ownership-and-memory-model` determines where drop/clone/RC occur; IR makes them visible and countable.
- **Lowering is total and deterministic.** `lower(ast, sema) -> IrModule` either succeeds or reports a registered internal error (never silently drops nodes). Same input → byte-identical IR. Ir dump format is stable enough for goldens.
- **Constants and types in a pool** (interning), no per-instruction allocation leaks; arena-owned per module, freed as a unit. Checked allocation/size math per `c-best-practices`.
- **Layout decisions in one place:** struct offsets, enum tag + payload alignment, slice {ptr,len}, string layout, `Option` tagging. Backends read layout from the IR module, never recompute independently; golden layout tests assert sizes/alignment match `spec/memory.md`.

## Verifier (`src/ir/verify.c`)

Runs after lowering, after every optimizer pass, and on bytecode load. Fails closed (nonzero, diagnostic) on any violation:

- types of every instruction match operand/result types; branch targets exist and are in-function; terminator ends every block; no fallthrough past terminator;
- locals initialized before use (definite assignment), no duplicate definitions; parameter count/types match calls and declarations;
- stack/register/slot balance (if slot-based, each slot assigned before read; if stack-based, stack depth computed per CFG join);
- call arity/types, generic instantiation consistency, drop/RC pairing per spec invariants (e.g. every owned value dropped on all paths or returned);
- no invalid casts/trap markers; span metadata present.

The verifier has its own tests and is part of translation validation in `native-codegen`: any IR accepted by the verifier must be safe to execute; any verifier acceptance of malformed IR is P0 with a regression test.

## Bytecode

- **Encoding:** versioned header (magic, version, flags, checksum/hash of source? optional), constant/type pools, function table with names (for stack traces), instruction stream with fixed-length or LEB128 operands (specified), line/span table, no raw host pointers. Deterministic byte-for-byte output for the same module.
- **Decoder is bounds-checked and total** on any byte input: never trusts lengths/counts; validate against remaining bytes with checked arithmetic; limits on pool counts, code size, nesting; reject with a registered diagnostic. Fuzz the loader.
- **Disassembler** (`ir_print.c` / `bytecode_print.c`) is shared between goldens and `--emit=ir|bytecode`; stable formatting, includes offsets and spans.
- **VM instructions mirror IR**; any IR op that the dev VM cannot execute must be rejected at lowering to dev mode with a clear diagnostic, never fail at runtime as "unimplemented". Dev/release behavior parity is tested per `test-and-conformance-harness`.

## Tests and goldens

- `tests/golden/ir/` and `tests/golden/bytecode/`: one per feature/lowering case; regenerate via a reviewed script; diffs reviewed as code.
- Unit tests: layout sizes/alignment vs spec; lowering of each construct; verifier negative cases (one test per rejection rule, mutate a known-good IR program).
- Property test: random well-typed programs (generator from `fuzzing-and-property-tests`) lower → verify → run on dev VM; never verifier-fail on valid programs, never accept invalid mutants.
- Fuzz: IR verifier and bytecode decoder with libFuzzer/AFL; ASan/UBSan clean.
- Performance: lowering + verification linear in AST/IR size; bytecode size benchmark tracked; verifier passes included in compile-time budget (`lang bench --compile`).

## Checklist

- [ ] New instruction/opcode: spec/IR reference doc, lowering rule, verifier rule, disassembler, dev VM execution, backend emission, golden test.
- [ ] Layout changes update `spec/memory.md` + golden layout tests + backends from shared layout module.
- [ ] Verifier rule for every new invariant; runs after every pass; negative test for it.
- [ ] Deterministic IR/bytecode outputs; `--emit` flag works and matches goldens.
- [ ] Bytecode decoder hardened (limits, checked lengths); fuzz clean.
- [ ] Spans flow through lowering for debug info/stack traces.
