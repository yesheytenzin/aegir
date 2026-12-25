---
name: aegir-index
description: Prebuilt index of the Aegir repository (C11 compiler, VM, C/NIR/LLVM backends, runtime, stdlib, bootstrap self-hosting compiler, Python reference interpreter, specs, tests, benchmarks, examples). Use it before searching the repo to find where any file, C/Aegir/Python symbol, diagnostic code (E0xxx/W0xxx/R0xxx), builtin (BI_*), opcode (BC_*/N_*/EX_*/ST_*/TY_*), conformance test, or Make target lives, and update it after making changes.
---

# Aegir Project Index

Look things up in `.agents/skills/aegir-index/data/` first, then open only the source files you need.

- Index data: `.agents/skills/aegir-index/data/`
- Builder script: `tools/index/build_index.py` (Python 3 stdlib only, < 1 s)
- Make targets: `make index` (rebuild) and `make index-check` (verify freshness)

## Steps

1. **Check freshness before searching** (takes < 0.3 s, no network):
   ```bash
   python3 tools/index/build_index.py --check
   ```
   If it prints `STALE`, rebuild it right away:
   ```bash
   python3 tools/index/build_index.py
   ```
2. **Look up what you need** using the table below. Grep the `*.tsv` files; do not read whole `*.tsv` files into context.
3. **Update the index after making changes.** Whenever you add, rename, delete, or change files, symbols, diagnostics, builtins, opcodes, tests, or Make targets, run:
   ```bash
   python3 tools/index/build_index.py
   ```
   so the next agent session starts with an accurate index.

## Where to Look

Run these from the repository root (`.agents/skills/aegir-index/data/`):

| Question | Command |
|---|---|
| Repo overview, directory sizes, `src/` modules, Make targets | read `.agents/skills/aegir-index/data/INDEX.md` |
| Find files by path, area, or description | `grep -i '<term>' .agents/skills/aegir-index/data/files.tsv` |
| Find a C function, struct, enum, macro, stdlib/bootstrap decl, or `refinterp.py` def | `grep -P '^<name>\t' .agents/skills/aegir-index/data/symbols.tsv` or `grep -i '<part>' .agents/skills/aegir-index/data/symbols.tsv` |
| Find a compile error (`E0xxx`), lint warning (`W0xxx`), or runtime trap (`R0xxx`) | `grep -i '<code-or-msg>' .agents/skills/aegir-index/data/diagnostics.tsv` |
| Find a builtin (`BI_*`) | `grep -i '<name>' .agents/skills/aegir-index/data/builtins.tsv` |
| Find a bytecode (`BC_*`), NIR (`N_*`), or AST (`EX_*`/`ST_*`/`TY_*`) opcode/kind | `grep -i '<name>' .agents/skills/aegir-index/data/opcodes.tsv` |
| Find a conformance, bootstrap, unit, project, or benchmark test | `grep -i '<topic>' .agents/skills/aegir-index/data/tests.tsv` |
| Find a `Makefile` target | `grep -i '<name>' .agents/skills/aegir-index/data/make_targets.tsv` |

## How Aegir Fits Together

Compilation flows through these layers (all under `src/`):

1. **Lexer & Parser:** `src/lexer/lexer.c`, `src/parser/parser.c`, `src/ast/ast.{h,c}`
2. **Sema (types, ownership, borrows, drops, traits, generics):** `src/sema/sema.{h,c}`
3. **Bytecode IR, Lowering, Optimizer, Verifier:** `src/ir/{bytecode,builtins,lower,analyze,cfg,optimize,proof,verify,layout}.{h,c}`
4. **Execution Backends (keep in lockstep!):**
   - Bytecode VM: `src/vm/vm.{h,c}`
   - C backend (split-C parallel units): `src/codegen/emit_c.{h,c}`
   - Direct machine-code backend (NIR SSA + x86-64/ARM64): `src/codegen/{nir*,emit_native,native_abi,native_x64,native_arm64}.{h,c}`
   - LLVM IR backend: `src/codegen/llvm.{h,c}`
   - Reference interpreter: `tools/reference/refinterp.py`
   - Runtime library (`librt.a`): `src/runtime/rt.{h,c}`
5. **CLI, Tooling & Packages:** `src/main.c`, `src/driver/{driver,frontend}.{h,c}`, `src/tools/{fmt,lint,doc,lsp,testcmd,pkg*}.{h,c}`, `src/verify/verify.{h,c}`
6. **Stdlib, Bootstrap & Specs:**
   - Standard library: `stdlib/` (`prelude`, `core`, `io`, `math`, `os`, `text`, `testing`, `collections/{vec,map,set,arena,key}`)
   - Self-hosting compiler: `bootstrap/{main,common,lexer,parser,sema,codegen}.agr` (stage0 hash pinned in `bootstrap/stage0/SOURCES.sha256`; run `scripts/stage0-hash.sh update` after editing `src/`)
   - Normative specs & grammar: `spec/`, `spec/features.toml`, `grammar/`

## Limits

- Generated files under `.agents/skills/aegir-index/data/` are machine-generated; do not edit them by hand — edit `tools/index/build_index.py` instead.
- Symbol extraction uses fast regex parsing of C11, Aegir, and Python top-level declarations; for call-site cross-references or macros expanded by the preprocessor, follow up with `git grep <name>`.
- `build/`, `dist/`, `.git/`, and `verification/lean/.lake/` are excluded from the index.
