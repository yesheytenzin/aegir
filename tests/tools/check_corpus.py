#!/usr/bin/env python3
"""Validate tree-sitter grammar/queries/corpus and editor configs."""
from __future__ import annotations
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
TS = ROOT / "grammar/tree-sitter"
errors: list[str] = []


def req(path: pathlib.Path, needles: list[str] = ()) -> str:
    if not path.is_file():
        errors.append(f"missing {path.relative_to(ROOT)}")
        return ""
    text = path.read_text(encoding="utf-8", errors="replace")
    for n in needles:
        if n not in text:
            errors.append(f"{path.relative_to(ROOT)} missing {n!r}")
    return text


grammar = req(TS / "grammar.js", [
    "source_file", "import_decl", "generic_params", "type_args",
    "struct_decl", "enum_decl", "function_decl", "extern_decl",
    "for_stmt", "array_literal", "call_expr", "variant_expr",
    "struct_lit", "spawn_expr", "match_stmt", "contract_clause",
    "loop_clause", "postfix_expr", "string_literal", "line_comment",
])
for q in ("highlights.scm", "locals.scm", "folds.scm", "outline.scm"):
    qt = req(TS / "queries" / q, ["@"])
    if qt.count("(") != qt.count(")"):
        errors.append(f"queries/{q}: unbalanced parentheses")
corpus = sorted((TS / "test/corpus").glob("*.txt"))
if len(corpus) < 2:
    errors.append("tree-sitter corpus needs at least basic.txt and m4.txt")
corpus_text = "\n".join(p.read_text(encoding="utf-8") for p in corpus)
for construct in ("import", "struct", "enum", "for (", "requires",
                  "array", "[1, 2, 3]", "generic_params", "match"):
    if construct in ("array", "generic_params"):
        continue
    if construct not in corpus_text:
        errors.append(f"tree-sitter corpus missing construct {construct!r}")

# Editor configs must exist and wire `lang lsp` and tree-sitter/agr files.
editor_files = {
    "editors/README.md": ["lang lsp", "tree-sitter", "vim", "helix", "vscode", "zed"],
    "editors/vim/aegir.vim": ["lang", "lsp", "agr"],
    "editors/vim/README.md": ["lang lsp", "tree-sitter"],
    "editors/helix/languages.toml": ["name = \"aegir\"", "lang", "lsp"],
    "editors/helix/README.md": ["lang lsp", "tree-sitter"],
    "editors/vscode/package.json": ["aegir", "agr", "language-server"],
    "editors/vscode/README.md": ["lang lsp", "tree-sitter"],
    "editors/zed/extension.toml": ["aegir"],
    "editors/zed/languages/aegir/config.toml": ["lang", "lsp"],
    "editors/zed/README.md": ["lang lsp", "tree-sitter"],
}
for rel, needles in editor_files.items():
    req(ROOT / rel, needles)

# If the tree-sitter CLI is installed, generate in a temp copy and parse the
# corpus fixtures. Otherwise perform a Node syntax check if available, else
# rely on the structural checks above (documented skip policy).
node = shutil.which("node")
if node and grammar:
    r = subprocess.run([node, "--check", str(TS / "grammar.js")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0:
        errors.append(f"node --check grammar.js failed: {r.stderr.strip()}")
tree_sitter = shutil.which("tree-sitter")
if tree_sitter:
    import tempfile
    with tempfile.TemporaryDirectory(prefix="aegir-ts-") as td:
        dst = pathlib.Path(td) / "ts"
        shutil.copytree(TS, dst)
        r = subprocess.run([tree_sitter, "generate"], cwd=dst,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=120)
        if r.returncode != 0:
            errors.append(f"tree-sitter generate failed: {r.stderr.strip()[:300]}")
        else:
            parse_targets = [
                ROOT / "examples/tour/m4_tour.agr",
                ROOT / "examples/tour/m1_tour.agr",
                ROOT / "examples/tour/m3_tour.agr",
                ROOT / "examples/patterns/ffi.agr",
                ROOT / "tests/conformance/m4/generics_option_result.agr",
                ROOT / "tests/conformance/semantics/string_index.agr",
                ROOT / "tests/conformance/semantics/string_ordering.agr",
                ROOT / "tests/conformance/syntax/loop_stmt.agr",
                ROOT / "tests/conformance/syntax/do_while.agr",
            ]
            for f in parse_targets:
                r = subprocess.run([tree_sitter, "parse", str(f)], cwd=dst,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   text=True, timeout=60)
                if r.returncode != 0 or "ERROR" in r.stdout or "MISSING" in r.stdout:
                    errors.append(f"tree-sitter parse failed for {f.relative_to(ROOT)}: {r.stdout[:300]}")
            r = subprocess.run([tree_sitter, "test"], cwd=dst,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               text=True, timeout=60)
            if r.returncode != 0:
                errors.append(f"tree-sitter test failed: {(r.stdout + r.stderr)[:400]}")

if errors:
    for e in errors:
        print(f"corpus: FAIL: {e}", file=sys.stderr)
    sys.exit(1)
print("corpus: OK (tree-sitter grammar/queries/editors)")
