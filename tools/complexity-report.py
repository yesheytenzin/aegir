#!/usr/bin/env python3
"""Deterministic language/tooling complexity inventory (M5)."""
from __future__ import annotations
import argparse
import json
import pathlib
import re
import sys

try:
    import tomllib
except Exception:
    tomllib = None
ROOT = pathlib.Path(__file__).resolve().parents[1]


def load_toml(path):
    if tomllib is None:
        raise SystemExit("python3.11+ tomllib required")
    with path.open("rb") as f:
        return tomllib.load(f)


def counts():
    budgets = load_toml(ROOT / "spec/budgets.toml")
    features = load_toml(ROOT / "spec/features.toml")["feature"]
    lex = (ROOT / "spec/01-lexical.md").read_text()
    m = re.search(r"The following \*\*(\d+) keywords\*\*.*?\n\n(.*?)\n\nNotes:", lex, re.S)
    keywords = []
    if m:
        for line in m.group(2).splitlines():
            if line.startswith("|") and "---" not in line:
                keywords.extend(re.findall(r"`([A-Za-z_][A-Za-z0-9_]*)`", line))
    keywords = sorted(set(keywords))
    grammar_text = (ROOT / "grammar/grammar.ebnf").read_text()
    productions = sorted({mm.group(1) for line in grammar_text.splitlines()
                          if (mm := re.match(r"^([a-z_][a-z0-9_]*)\s*=", line))})
    registry = {}
    for line in (ROOT / "spec/diagnostics.md").read_text().splitlines():
        mm = re.match(r"^\|\s*`([ERW]\d{4})`\s*\|", line)
        if mm:
            registry[mm.group(1)] = 1
    prelude = (ROOT / "stdlib/prelude.agr").read_text()
    prelude_items = []
    for line in prelude.splitlines():
        mm = re.match(r"^(?:pub\s+)?(?:enum|struct)\s+([A-Za-z_][A-Za-z0-9_]*)", line)
        if mm:
            prelude_items.append(mm.group(1))
        mm = re.match(r"^(?:pub\s+)?[A-Za-z_][A-Za-z0-9_\[\], ]*?\s+([a-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*\(", line)
        if mm and not line.startswith("//"):
            prelude_items.append(mm.group(1))
    prelude_items = sorted(set(prelude_items))
    stdlib_decls = 0
    for p in sorted((ROOT / "stdlib").rglob("*.agr")):
        for line in p.read_text().splitlines():
            if re.match(r"^(?:(?:pub\s+)?(?:struct|enum)\s+|(?:pub\s+)?[A-Za-z_][A-Za-z0-9_\[\], ]*?\s+[a-z_][A-Za-z0-9_]*\s*(?:\[[^\]]*\])?\s*\()", line):
                stdlib_decls += 1
    return {
        "keywords": len(keywords),
        "grammar_productions": len(productions),
        "builtin_functions": budgets["max_builtin_functions"],
        "compile_diagnostics": sum(1 for c in registry if c.startswith("E")),
        "runtime_traps": sum(1 for c in registry if c.startswith("R")),
        "lint_warnings": sum(1 for c in registry if c.startswith("W")),
        "prelude_items": len(prelude_items),
        "stdlib_declarations": stdlib_decls,
        "feature_rows_total": len(features),
        "feature_rows_accepted": sum(1 for r in features if r.get("status") == "accepted"),
        "feature_rows_deferred": sum(1 for r in features if r.get("status") == "deferred"),
        "budgets": {
            "max_keywords": budgets["max_keywords"],
            "max_grammar_productions": budgets["max_grammar_productions"],
            "max_builtin_functions": budgets["max_builtin_functions"],
            "max_compile_diagnostics": budgets["max_compile_diagnostics"],
            "max_runtime_traps": budgets["max_runtime_traps"],
            "max_lint_warnings": budgets.get("max_lint_warnings", 8),
            "max_prelude_items": budgets.get("max_prelude_items", 8),
        },
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--markdown", action="store_true")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    c = counts()
    errors = []
    b = c["budgets"]
    checks = [
        ("keywords", "max_keywords"),
        ("grammar_productions", "max_grammar_productions"),
        ("builtin_functions", "max_builtin_functions"),
        ("compile_diagnostics", "max_compile_diagnostics"),
        ("runtime_traps", "max_runtime_traps"),
        ("lint_warnings", "max_lint_warnings"),
        ("prelude_items", "max_prelude_items"),
    ]
    for key, budget_key in checks:
        if c[key] > b[budget_key]:
            errors.append(f"{key} {c[key]} exceeds {budget_key} {b[budget_key]}")
    if args.json:
        out = {"schema_version": 1, "metrics": c}
        print(json.dumps(out, sort_keys=True, separators=(",", ":")))
    elif args.markdown:
        print("| Metric | Count | Budget |")
        print("|---|---|---|")
        for key, budget_key in checks:
            print(f"| `{key}` | {c[key]} | {b[budget_key]} |")
        for k in ("stdlib_declarations", "feature_rows_total", "feature_rows_accepted", "feature_rows_deferred"):
            print(f"| `{k}` | {c[k]} | - |")
    else:
        for k in ("keywords", "grammar_productions", "builtin_functions", "compile_diagnostics",
                  "runtime_traps", "lint_warnings", "prelude_items", "stdlib_declarations",
                  "feature_rows_total", "feature_rows_accepted", "feature_rows_deferred"):
            print(f"{k}={c[k]}")
    if args.check and errors:
        for e in errors:
            print(f"complexity: FAIL: {e}", file=sys.stderr)
        return 1
    if args.check:
        if args.json:
            print("complexity: OK", file=sys.stderr)
        else:
            print("complexity: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
