#!/usr/bin/env python3
"""Build or check the prebuilt file/symbol index for the Aegir repository.

Usage:
    python3 tools/index/build_index.py          # build/update index
    python3 tools/index/build_index.py --check  # exit 0 if CURRENT, 1 if STALE

Writes generated files under `.agents/skills/aegir-index/data/`.
Zero external dependencies; deterministic sorted output.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
from collections import defaultdict

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT_DIR = ROOT / ".agents" / "skills" / "aegir-index" / "data"
STAMP_PATH = OUT_DIR / "STAMP.json"

SKIP_DIRS = {
    ".git",
    "build",
    "dist",
    ".pi",
    "__pycache__",
    ".lake",
}
SKIP_PREFIXES = (
    ".agents/skills/aegir-index/data/",
)
SKIP_SUFFIXES = (
    ".o",
    ".d",
    ".a",
    ".so",
    ".pyc",
    ".swp",
    ".tmp",
)

# Directories / filenames where we extract symbols in detail.
C_EXTS = {".c", ".h"}
AGR_SYMBOL_DIRS = ("stdlib/", "bootstrap/")
PY_SYMBOL_FILES = {
    "tools/reference/refinterp.py",
    "tools/spec-check/check_spec.py",
    "tools/bench/run_bench.py",
    "tools/bench/run_realworld.py",
    "tools/index/build_index.py",
}


def list_project_files() -> list[str]:
    """Return sorted repo-relative POSIX paths of all project files."""
    # Prefer git ls-files (tracked + non-ignored untracked) for exact repo scope.
    try:
        tracked = subprocess.check_output(
            ["git", "-C", str(ROOT), "ls-files"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).splitlines()
        untracked = subprocess.check_output(
            ["git", "-C", str(ROOT), "ls-files", "--others", "--exclude-standard"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).splitlines()
        candidates = set(tracked) | set(untracked)
    except (OSError, subprocess.SubprocessError):
        candidates = set()
        for dirpath, dirnames, filenames in os.walk(ROOT):
            dirnames[:] = sorted(d for d in dirnames if d not in SKIP_DIRS)
            rel_dir = pathlib.Path(dirpath).relative_to(ROOT)
            for fn in filenames:
                rel = (rel_dir / fn).as_posix()
                candidates.add(rel)

    files: list[str] = []
    for rel in sorted(candidates):
        if any(rel.startswith(p) for p in SKIP_PREFIXES):
            continue
        if rel.endswith(SKIP_SUFFIXES):
            continue
        parts = rel.split("/")
        if any(part in SKIP_DIRS for part in parts[:-1]):
            continue
        full = ROOT / rel
        if full.is_file():
            files.append(rel)
    return files


def compute_fingerprint(files: list[str]) -> tuple[str, int]:
    """Compute a deterministic SHA-256 over all indexed file paths + contents."""
    h = hashlib.sha256()
    total_bytes = 0
    for rel in files:
        data = (ROOT / rel).read_bytes()
        total_bytes += len(data)
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        h.update(hashlib.sha256(data).digest())
        h.update(b"\n")
    return h.hexdigest(), total_bytes


def clean_cell(text: str, max_len: int = 120) -> str:
    text = re.sub(r"\s+", " ", text).strip().replace("\t", " ")
    if len(text) > max_len:
        return text[: max_len - 3] + "..."
    return text


def area_of(rel: str) -> str:
    parts = rel.split("/")
    if len(parts) == 1:
        return "root"
    if parts[0] in ("src", "tests", "docs", "benchmarks", "examples", "stdlib"):
        return f"{parts[0]}/{parts[1]}" if len(parts) > 2 else parts[0]
    return parts[0]


def extract_summary(rel: str, lines: list[str]) -> str:
    """Extract a concise one-line summary from the top of a file."""
    ext = pathlib.Path(rel).suffix.lower()
    if ext == ".md":
        for line in lines[:20]:
            s = line.strip()
            if s.startswith("#"):
                return clean_cell(s.lstrip("#").strip())
        for line in lines[:10]:
            s = line.strip()
            if s and not s.startswith("---"):
                return clean_cell(s)
        return ""
    if ext in (".c", ".h"):
        for line in lines[:25]:
            s = line.strip()
            if s.startswith("/*"):
                body = s[2:].replace("*/", "").strip(" *")
                if body:
                    return clean_cell(body)
            elif s.startswith("//"):
                body = s[2:].strip()
                if body:
                    return clean_cell(body)
            elif s.startswith("*") and not s.startswith("*/"):
                body = s.lstrip("* ").strip()
                if body:
                    return clean_cell(body)
        return ""
    if ext == ".agr":
        for line in lines[:15]:
            s = line.strip()
            if s.startswith("//"):
                body = s[2:].strip()
                if body and not body.startswith(("expect:", "expect-error:", "expect-trap:", "@")):
                    return clean_cell(body)
                if body.startswith("@module"):
                    return clean_cell(body)
        return ""
    if ext in (".py", ".sh"):
        in_doc = False
        for line in lines[:20]:
            s = line.strip()
            if s.startswith("#!"):
                continue
            if ext == ".py" and s.startswith(('"""', "'''")):
                q = s[:3]
                body = s[3:]
                if body.endswith(q):
                    body = body[:-3]
                body = body.strip()
                if body:
                    return clean_cell(body)
                in_doc = True
                continue
            if in_doc:
                if s.endswith(('"""', "'''")):
                    body = s[:-3].strip()
                    if body:
                        return clean_cell(body)
                    break
                if s:
                    return clean_cell(s)
            if s.startswith("#"):
                body = s.lstrip("# ").strip()
                if body:
                    return clean_cell(body)
        return ""
    if ext in (".toml", ".json", ".ebnf", ".js"):
        for line in lines[:10]:
            s = line.strip()
            if s.startswith(("#", "//")):
                body = s.lstrip("#/ ").strip()
                if body:
                    return clean_cell(body)
        return ""
    return ""


# Regexes for C symbol extraction (Aegir's consistent C11 style).
C_TYPEDEF_STRUCT_RE = re.compile(
    r"^\s*typedef\s+(struct|enum|union)\s+([A-Za-z_][A-Za-z0-9_]*)\b"
)
C_STRUCT_RE = re.compile(
    r"^\s*(struct|enum|union)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{"
)
C_TYPEDEF_SIMPLE_RE = re.compile(
    r"^\s*typedef\s+[^;{}]+\b([A-Za-z_][A-Za-z0-9_]*)\s*;"
)
C_DEFINE_RE = re.compile(r"^\s*#\s*define\s+([A-Z][A-Z0-9_]{2,})\b")
C_FUNC_RE = re.compile(
    r"^(?:static\s+)?(?:inline\s+)?(?:const\s+)?(?:unsigned\s+|signed\s+)?"
    r"(?:struct\s+|enum\s+)?[A-Za-z_][A-Za-z0-9_]*(?:\s*\*+\s*|\s+)"
    r"(\**[A-Za-z_][A-Za-z0-9_]*)\s*\("
)
C_SKIP_NAMES = {"if", "for", "while", "switch", "return", "sizeof", "else", "do"}

AGR_FN_RE = re.compile(
    r"^(pub\s+)?(?:extern\s+\"[^\"]+\"\s+)?(?:[A-Za-z_&\*\[\],\s<>0-9]+?)\s+"
    r"([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]+\])?\s*\("
)
AGR_TYPE_RE = re.compile(
    r"^(pub\s+)?(struct|enum|trait|const)\s+([A-Za-z_][A-Za-z0-9_]*)\b"
)
PY_DEF_RE = re.compile(r"^(?:async\s+)?(def|class)\s+([A-Za-z_][A-Za-z0-9_]*)\b")


def extract_c_symbols(rel: str, lines: list[str], out: list[tuple[str, str, str, int, str]]) -> None:
    is_header = rel.endswith(".h")
    for idx, raw in enumerate(lines, 1):
        if not raw or raw[0].isspace():
            continue
        s = raw.strip()
        if s.startswith(("//", "/*", "*")):
            continue
        m = C_DEFINE_RE.match(raw)
        if m and is_header:
            name = m.group(1)
            if not name.startswith("AEGIR_") or not name.endswith("_H"):
                out.append((name, "macro", rel, idx, clean_cell(s)))
            continue
        m = C_TYPEDEF_STRUCT_RE.match(raw)
        if m:
            out.append((m.group(2), m.group(1), rel, idx, clean_cell(s)))
            continue
        m = C_STRUCT_RE.match(raw)
        if m:
            out.append((m.group(2), m.group(1), rel, idx, clean_cell(s)))
            continue
        m = C_TYPEDEF_SIMPLE_RE.match(raw)
        if m and is_header:
            out.append((m.group(1), "typedef", rel, idx, clean_cell(s)))
            continue
        m = C_FUNC_RE.match(raw)
        if m:
            name = m.group(1).lstrip("*")
            if name in C_SKIP_NAMES:
                continue
            # Distinguish declarations in .h from definitions in .c
            is_static = s.startswith("static ")
            if is_header:
                if s.endswith(";") or "{" in s or ")" not in s:
                    out.append((name, "c_decl", rel, idx, clean_cell(s)))
            else:
                # In .c, skip pure forward declarations ending with ';'
                if not s.endswith(";"):
                    kind = "c_static_fn" if is_static else "c_fn"
                    out.append((name, kind, rel, idx, clean_cell(s)))


def extract_agr_symbols(rel: str, lines: list[str], out: list[tuple[str, str, str, int, str]]) -> None:
    for idx, raw in enumerate(lines, 1):
        if not raw or raw[0].isspace():
            continue
        s = raw.strip()
        if s.startswith(("//", "/*", "*", "import ", "drop", "impl", "@")):
            continue
        m = AGR_TYPE_RE.match(raw)
        if m:
            vis = "pub_" if m.group(1) else ""
            out.append((m.group(3), f"agr_{vis}{m.group(2)}", rel, idx, clean_cell(s)))
            continue
        m = AGR_FN_RE.match(raw)
        if m:
            name = m.group(2)
            if name in C_SKIP_NAMES:
                continue
            vis = "pub_" if m.group(1) else ""
            out.append((name, f"agr_{vis}fn", rel, idx, clean_cell(s)))


def extract_py_symbols(rel: str, lines: list[str], out: list[tuple[str, str, str, int, str]]) -> None:
    for idx, raw in enumerate(lines, 1):
        m = PY_DEF_RE.match(raw)
        if m:
            out.append((m.group(2), f"py_{m.group(1)}", rel, idx, clean_cell(raw)))


def extract_diagnostics() -> list[tuple[str, str, str, int, str]]:
    """Extract E0xxx, W0xxx, and R0xxx codes with messages and definitions."""
    rows: list[tuple[str, str, str, int, str]] = []
    # E0xxx messages from src/common/diag.c
    diag_c = ROOT / "src/common/diag.c"
    if diag_c.is_file():
        lines = diag_c.read_text(encoding="utf-8", errors="replace").splitlines()
        in_msg = False
        cur_code: str | None = None
        for idx, line in enumerate(lines, 1):
            if "diag_base_message(" in line:
                in_msg = True
            if in_msg:
                cm = re.search(r"case\s+(E\d{4})\s*:", line)
                if cm:
                    cur_code = cm.group(1)
                rm = re.search(r'return\s+"([^"]+)"', line)
                if cur_code and rm:
                    rows.append((cur_code, "compile_error", "src/common/diag.c", idx, rm.group(1)))
                    cur_code = None
                if line.startswith("}"):
                    in_msg = False
    # R0xxx traps from src/vm/vm.h
    vm_h = ROOT / "src/vm/vm.h"
    if vm_h.is_file():
        for idx, line in enumerate(vm_h.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            m = re.search(r"\b(VM_TRAP_(R\d{4})[A-Z0-9_]*)\b", line)
            if m:
                rows.append((m.group(2), "runtime_trap", "src/vm/vm.h", idx, m.group(1)))
    # W0xxx lint warnings from src/tools/lint.c
    lint_c = ROOT / "src/tools/lint.c"
    if lint_c.is_file():
        lines = lint_c.read_text(encoding="utf-8", errors="replace").splitlines()
        seen_w: set[str] = set()
        for idx, line in enumerate(lines, 1):
            if "lint_push(" not in line and "res, \"W0" not in line:
                continue
            window = line + " " + (lines[idx] if idx < len(lines) else "")
            m = re.search(r'"(W\d{4})"\s*,\s*(?:"([^"]+)"|([a-zA-Z_][a-zA-Z0-9_]*))', window)
            if m and m.group(1) not in seen_w:
                seen_w.add(m.group(1))
                msg = m.group(2) if m.group(2) else f"dynamic ({m.group(3)})"
                rows.append((m.group(1), "lint_warning", "src/tools/lint.c", idx, msg))
    rows.sort(key=lambda r: (r[0], r[2], r[3]))
    return rows


def extract_enum_members(rel: str, enum_name: str, prefix: str, kind: str) -> list[tuple[str, str, str, int, str]]:
    path = ROOT / rel
    if not path.is_file():
        return []
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    in_enum = False
    out: list[tuple[str, str, str, int, str]] = []
    pat = re.compile(rf"\b({prefix}[A-Z0-9_]+)\b")
    for idx, line in enumerate(lines, 1):
        if f"enum {enum_name}" in line:
            in_enum = True
            continue
        if in_enum:
            if re.match(r"^\s*\}\s*" + re.escape(enum_name) + r"\s*;", line):
                break
            code_part = line.split("/*")[0].split("//")[0]
            comment = ""
            if "/*" in line:
                comment = clean_cell(line.split("/*", 1)[1].replace("*/", ""))
            elif "//" in line:
                comment = clean_cell(line.split("//", 1)[1])
            for m in pat.finditer(code_part):
                out.append((m.group(1), kind, rel, idx, comment))
    return out


def extract_make_targets() -> list[tuple[str, int, str]]:
    mk = ROOT / "Makefile"
    if not mk.is_file():
        return []
    out: list[tuple[str, int, str]] = []
    pat = re.compile(r"^([A-Za-z0-9_.-]+):[^#\n]*##\s*(.+)$")
    for idx, line in enumerate(mk.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        m = pat.match(line)
        if m:
            out.append((m.group(1), idx, clean_cell(m.group(2))))
    return out


def extract_tests(files: list[str]) -> list[tuple[str, str, str]]:
    rows: list[tuple[str, str, str]] = []
    for rel in files:
        if not (
            rel.startswith(("tests/conformance/", "tests/bootstrap/cases/", "tests/unit/", "benchmarks/realworld/", "examples/projects/"))
            and rel.endswith((".agr", ".c"))
        ):
            continue
        lines = (ROOT / rel).read_text(encoding="utf-8", errors="replace").splitlines()
        tags: list[str] = []
        summary = ""
        for line in lines[:20]:
            s = line.strip()
            if s.startswith("// expect-error:"):
                tags.append(s[3:].strip())
            elif s.startswith("// expect-trap:"):
                tags.append(s[3:].strip())
            elif s.startswith("// expect:") and len(tags) < 2:
                tags.append(s[3:].strip())
            elif s.startswith("//") and not summary and not s.startswith("// expect"):
                summary = s[2:].strip()
        info = "; ".join(tags) if tags else summary
        rows.append((area_of(rel), rel, clean_cell(info, 140)))
    return rows


def write_tsv(path: pathlib.Path, header: list[str], rows: list[tuple]) -> None:
    lines = ["\t".join(header)]
    for row in rows:
        lines.append("\t".join(str(x) for x in row))
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def build_index_md(
    files: list[str],
    file_rows: list[tuple[str, str, int, str]],
    sym_count: int,
    diag_count: int,
    builtin_count: int,
    opcode_count: int,
    test_count: int,
    make_targets: list[tuple[str, int, str]],
) -> str:
    dir_files: dict[str, int] = defaultdict(int)
    dir_lines: dict[str, int] = defaultdict(int)
    for rel, _area, nlines, _summ in file_rows:
        top = rel.split("/")[0] if "/" in rel else "<root>"
        dir_files[top] += 1
        dir_lines[top] += nlines

    src_modules: dict[str, list[tuple[str, int, str]]] = defaultdict(list)
    for rel, _area, nlines, summ in file_rows:
        if rel.startswith("src/"):
            parts = rel.split("/")
            sub = parts[1] if len(parts) > 2 else "<root>"
            src_modules[sub].append((rel, nlines, summ))

    lines: list[str] = [
        "# Aegir Repository Index",
        "",
        "Generated by `python3 tools/index/build_index.py`. Do not edit by hand.",
        "",
        "## Totals",
        "",
        f"- Indexed files: **{len(files)}**",
        f"- Indexed symbols (`src/`, `stdlib/`, `bootstrap/`, core tools): **{sym_count}**",
        f"- Diagnostics & traps (`E0xxx`, `W0xxx`, `R0xxx`): **{diag_count}**",
        f"- Builtins (`BI_*`): **{builtin_count}**",
        f"- Bytecode / NIR / AST opcodes & kinds: **{opcode_count}**",
        f"- Tests, benchmarks & project files: **{test_count}**",
        "",
        "## Top-Level Layout",
        "",
        "| Directory | Files | Lines |",
        "|---|---:|---:|",
    ]
    for top in sorted(dir_files, key=lambda k: (-dir_files[k], k)):
        lines.append(f"| `{top}` | {dir_files[top]} | {dir_lines[top]} |")

    lines += [
        "",
        "## Compiler & Runtime Modules (`src/`)",
        "",
        "| Module | Files | Lines | Key Files |",
        "|---|---:|---:|---|",
    ]
    for sub in sorted(src_modules):
        mods = src_modules[sub]
        tot_l = sum(x[1] for x in mods)
        names = ", ".join(f"`{pathlib.Path(x[0]).name}`" for x in mods[:8])
        if len(mods) > 8:
            names += f" (+{len(mods) - 8})"
        lines.append(f"| `src/{sub}` | {len(mods)} | {tot_l} | {names} |")

    lines += [
        "",
        "## Key Make Targets",
        "",
        "| Target | Line | Description |",
        "|---|---:|---|",
    ]
    for name, lineno, desc in make_targets:
        lines.append(f"| `make {name}` | {lineno} | {desc} |")

    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify index freshness; exit 0 if CURRENT, 1 if STALE.",
    )
    args = parser.parse_args()

    files = list_project_files()
    fingerprint, total_bytes = compute_fingerprint(files)

    if args.check:
        if not STAMP_PATH.is_file():
            print("STALE (missing STAMP.json)")
            return 1
        try:
            stamp = json.loads(STAMP_PATH.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            print(f"STALE (unreadable STAMP.json: {exc})")
            return 1
        if stamp.get("fingerprint") != fingerprint or stamp.get("file_count") != len(files):
            print(
                f"STALE (indexed {stamp.get('file_count')} files, repo has {len(files)}; "
                f"run `python3 tools/index/build_index.py`)"
            )
            return 1
        print(f"CURRENT ({len(files)} files, sha256={fingerprint[:12]})")
        return 0

    OUT_DIR.mkdir(parents=True, exist_ok=True)

    file_rows: list[tuple[str, str, int, str]] = []
    symbols: list[tuple[str, str, str, int, str]] = []

    for rel in files:
        full = ROOT / rel
        text = full.read_text(encoding="utf-8", errors="replace")
        lines = text.splitlines()
        file_rows.append((rel, area_of(rel), len(lines), extract_summary(rel, lines)))

        ext = full.suffix.lower()
        if rel.startswith("src/") and ext in C_EXTS:
            extract_c_symbols(rel, lines, symbols)
        elif rel.startswith(AGR_SYMBOL_DIRS) and ext == ".agr":
            extract_agr_symbols(rel, lines, symbols)
        elif rel in PY_SYMBOL_FILES:
            extract_py_symbols(rel, lines, symbols)

    symbols.sort(key=lambda r: (r[0], r[2], r[3]))
    diagnostics = extract_diagnostics()
    builtins = extract_enum_members("src/sema/sema.h", "BuiltinId", "BI_", "builtin")
    opcodes = (
        extract_enum_members("src/ir/bytecode.h", "BcOp", "BC_", "bc_op")
        + extract_enum_members("src/codegen/nir.h", "NirOp", "N_", "nir_op")
        + extract_enum_members("src/ast/ast.h", "TypeKind", "TY_", "type_kind")
        + extract_enum_members("src/ast/ast.h", "ExprKind", "EX_", "expr_kind")
        + extract_enum_members("src/ast/ast.h", "StmtKind", "ST_", "stmt_kind")
    )
    tests = extract_tests(files)
    make_targets = extract_make_targets()

    write_tsv(OUT_DIR / "files.tsv", ["path", "area", "lines", "summary"], file_rows)
    write_tsv(OUT_DIR / "symbols.tsv", ["name", "kind", "file", "line", "signature"], symbols)
    write_tsv(OUT_DIR / "diagnostics.tsv", ["code", "kind", "file", "line", "message"], diagnostics)
    write_tsv(OUT_DIR / "builtins.tsv", ["name", "kind", "file", "line", "comment"], builtins)
    write_tsv(OUT_DIR / "opcodes.tsv", ["name", "kind", "file", "line", "comment"], opcodes)
    write_tsv(OUT_DIR / "tests.tsv", ["area", "path", "info"], tests)
    write_tsv(OUT_DIR / "make_targets.tsv", ["target", "line", "description"], make_targets)

    index_md = build_index_md(
        files,
        file_rows,
        len(symbols),
        len(diagnostics),
        len(builtins),
        len(opcodes),
        len(tests),
        make_targets,
    )
    (OUT_DIR / "INDEX.md").write_text(index_md, encoding="utf-8")

    stamp = {
        "fingerprint": fingerprint,
        "file_count": len(files),
        "total_bytes": total_bytes,
        "symbols": len(symbols),
        "diagnostics": len(diagnostics),
        "builtins": len(builtins),
        "opcodes": len(opcodes),
        "tests": len(tests),
    }
    STAMP_PATH.write_text(json.dumps(stamp, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(
        f"aegir-index: wrote {len(files)} files, {len(symbols)} symbols, "
        f"{len(diagnostics)} diagnostics/traps, {len(builtins)} builtins, "
        f"{len(opcodes)} opcodes, {len(tests)} tests -> {OUT_DIR.relative_to(ROOT)}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
