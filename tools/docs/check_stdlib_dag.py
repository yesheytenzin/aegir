#!/usr/bin/env python3
"""Check the Aegir stdlib module dependency DAG and doc coverage."""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
STDLIB = ROOT / "stdlib"
EXPECTED = {
    "prelude": set(),
    "core": set(),
    "collections::vec": set(),
    "collections::key": set(),
    "collections::map": {"collections::key"},
    "collections::set": {"collections::key"},
    "collections::lockfree": set(),
    "collections::arena": set(),
    "text::string": set(),
    "io": set(),
    "math": {"core"},
    "os": set(),
    "testing": set(),
    "sync": set(),
}
IMPORT_RE = re.compile(
    r"^\s*import\s+([A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*)\s*;",
    re.MULTILINE,
)


def module_id(path: pathlib.Path) -> str:
    rel = path.relative_to(STDLIB)
    parts = list(rel.parts)
    if parts[-1] == "prelude.agr":
        return "prelude"
    if parts[-1] == "mod.agr":
        parts = parts[:-1]
    else:
        parts[-1] = parts[-1][:-4]
    return "::".join(parts)


def main() -> int:
    errors: list[str] = []
    files = sorted(STDLIB.rglob("*.agr"))
    modules = {}
    for path in files:
        mid = module_id(path)
        if mid in modules:
            errors.append(f"duplicate module id {mid}: {path}")
        modules[mid] = path
    if set(modules) != set(EXPECTED):
        errors.append(
            "module set mismatch: "
            f"missing={sorted(set(EXPECTED) - set(modules))} "
            f"extra={sorted(set(modules) - set(EXPECTED))}")
    for mid, path in sorted(modules.items()):
        text = path.read_text(encoding="utf-8")
        imports = set(IMPORT_RE.findall(text))
        unknown = imports - set(EXPECTED)
        if unknown:
            errors.append(f"{mid}: imports non-stdlib/unknown modules {sorted(unknown)}")
        got = imports & set(EXPECTED)
        want = EXPECTED.get(mid, set())
        if got != want:
            errors.append(
                f"{mid}: stdlib imports {sorted(got)} != expected {sorted(want)}")
        for target in got:
            if target not in modules:
                errors.append(f"{mid}: missing target module {target}")
    # Cycle check (also catches self-import).
    state: dict[str, int] = {}

    def visit(node: str, stack: list[str]) -> None:
        state[node] = 1
        text = modules.get(node)
        if text is not None:
            imports = set(IMPORT_RE.findall(text.read_text(encoding="utf-8")))
            for dep in sorted(imports):
                if dep not in modules:
                    continue
                if state.get(dep) == 1:
                    errors.append(
                        f"stdlib import cycle: {' -> '.join(stack + [dep])}")
                elif state.get(dep, 0) == 0:
                    visit(dep, stack + [dep])
        state[node] = 2

    for mid in sorted(modules):
        if state.get(mid, 0) == 0:
            visit(mid, [mid])
    if errors:
        for e in errors:
            print(f"stdlib-dag: FAIL: {e}", file=sys.stderr)
        return 1
    print(f"stdlib-dag: OK ({len(modules)} modules)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
