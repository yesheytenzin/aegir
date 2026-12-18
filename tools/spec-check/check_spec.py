#!/usr/bin/env python3
"""Aegir M3 spec/feature/grammar/diagnostic/version coverage and simplicity gate."""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

try:
    import tomllib
except Exception:  # pragma: no cover
    tomllib = None


ROOT = pathlib.Path(__file__).resolve().parents[2]


def load_toml(path):
    if tomllib is None:
        raise SystemExit("python3.11+ tomllib is required for spec-check")
    with path.open("rb") as f:
        return tomllib.load(f)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lang", default=None, help="compiler binary for deferred probes")
    ap.add_argument("--docs", action="store_true",
                    help="also verify generated stdlib docs and required docs files exist")
    args = ap.parse_args()
    errors = []

    features_doc = load_toml(ROOT / "spec/features.toml")
    budgets = load_toml(ROOT / "spec/budgets.toml")
    features = features_doc.get("feature", [])
    if features_doc.get("schema") != 1:
        errors.append("spec/features.toml schema must be 1")
    version_file = ROOT / "VERSION"
    if not version_file.is_file():
        errors.append("missing VERSION file")
        version = None
    else:
        version = version_file.read_text().strip()
        if not re.match(r"^\d+\.\d+\.\d+-m\d+$", version):
            errors.append(f"VERSION has invalid format: {version!r}")
        if features_doc.get("version") != version:
            errors.append(
                f"spec/features.toml version {features_doc.get('version')!r} != VERSION {version!r}"
            )
        version_md = (ROOT / "spec/version.md").read_text()
        if version not in version_md:
            errors.append("spec/version.md does not mention VERSION")
        grammar_header = (ROOT / "grammar/grammar.ebnf").read_text()
        if f"Version: {version}" not in grammar_header:
            errors.append("grammar/grammar.ebnf header version does not match VERSION")
        readme = (ROOT / "README.md").read_text()
        if version not in readme:
            errors.append("README.md does not mention VERSION")
    if budgets.get("schema") != 1:
        errors.append("spec/budgets.toml schema must be 1")

    # Grammar productions.
    grammar_text = (ROOT / "grammar/grammar.ebnf").read_text()
    productions = []
    for line in grammar_text.splitlines():
        m = re.match(r"^([a-z_][a-z0-9_]*)\s*=", line)
        if m:
            productions.append(m.group(1))
    production_set = set(productions)
    if len(production_set) != len(productions):
        errors.append("duplicate grammar production definition")
    if len(productions) > budgets["max_grammar_productions"]:
        errors.append(
            f"grammar production budget exceeded: {len(productions)} > "
            f"{budgets['max_grammar_productions']}"
        )

    # Keywords from spec/01-lexical.md §01.5 table.
    lex = (ROOT / "spec/01-lexical.md").read_text()
    m = re.search(r"The following \*\*(\d+) keywords\*\*.*?\n\n(.*?)\n\nNotes:", lex, re.S)
    keywords = []
    if not m:
        errors.append("could not locate keyword table in spec/01-lexical.md")
    else:
        declared = int(m.group(1))
        for line in m.group(2).splitlines():
            if line.startswith("|") and "---" not in line:
                keywords.extend(re.findall(r"`([A-Za-z_][A-Za-z0-9_]*)`", line))
        keywords = sorted(set(keywords))
        if declared != len(keywords):
            errors.append(
                f"keyword count mismatch: header says {declared}, table has {len(keywords)}"
            )
        if len(keywords) > budgets["max_keywords"]:
            errors.append(
                f"keyword budget exceeded: {len(keywords)} > {budgets['max_keywords']}"
            )

    # Spec section headings.
    sections = set()
    for sp in (ROOT / "spec").glob("*.md"):
        for line in sp.read_text().splitlines():
            sm = re.match(r"^#{2,3}\s+§(\d+)\.(\d+)", line)
            if sm:
                sections.add(f"{int(sm.group(1)):02d}.{int(sm.group(2))}")

    # Diagnostics registry from spec/diagnostics.md table rows.
    diag_md = (ROOT / "spec/diagnostics.md").read_text()
    registry = {}
    for line in diag_md.splitlines():
        m = re.match(r"^\|\s*`([ERW]\d{4})`\s*\|", line)
        if m:
            registry[m.group(1)] = line
    compile_codes = sorted(c for c in registry if c.startswith("E"))
    trap_codes = sorted(c for c in registry if c.startswith("R"))
    warning_codes = sorted(c for c in registry if c.startswith("W"))
    if len(compile_codes) > budgets["max_compile_diagnostics"]:
        errors.append(
            f"compile diagnostic budget exceeded: {len(compile_codes)} > "
            f"{budgets['max_compile_diagnostics']}"
        )
    if len(trap_codes) > budgets["max_runtime_traps"]:
        errors.append(
            f"runtime trap budget exceeded: {len(trap_codes)} > "
            f"{budgets['max_runtime_traps']}"
        )
    max_warnings = budgets.get("max_lint_warnings", 8)
    if len(warning_codes) > max_warnings:
        errors.append(
            f"lint warning budget exceeded: {len(warning_codes)} > {max_warnings}"
        )

    # Error docs anchors.
    errors_md = (ROOT / "docs/reference/errors.md").read_text()
    anchors = set(re.findall(r'<a id="([ERW]\d{4})"></a>', errors_md))
    for code in sorted(registry):
        if code not in anchors:
            errors.append(f"missing docs/reference/errors.md anchor for {code}")
    for code in sorted(anchors):
        if code not in registry:
            errors.append(f"docs/reference/errors.md has unregistered anchor {code}")

    # Builtins table in spec/03-types.md §03.2.
    types_md = (ROOT / "spec/03-types.md").read_text()
    bm = re.search(r"## §03\.2.*?\n(.*?)\n## §03\.3", types_md, re.S)
    if not bm:
        errors.append("could not locate §03.2 builtin table in spec/03-types.md")
        builtins = []
    else:
        builtins = sorted(set(re.findall(
            r"^\|\s*`([a-z][a-z0-9_]*)`\s*\|", bm.group(1), re.M)))
    expected_builtins = budgets.get("max_builtin_functions", 34)
    if len(builtins) != expected_builtins:
        errors.append(
            f"expected {expected_builtins} builtins in spec/03-types.md, "
            f"found {len(builtins)}")
    if len(builtins) > expected_builtins:
        errors.append("builtin budget exceeded")
    sema_c = (ROOT / "src/sema/sema.c").read_text()
    sema_builtins = sorted(set(re.findall(
        r'^\s*\{"([a-z][a-z0-9_]*)",\s*\d+,', sema_c, re.M)))
    if sema_builtins and sema_builtins != builtins:
        errors.append(
            "builtin list mismatch between spec/03-types.md and src/sema/sema.c: "
            f"only-in-spec={sorted(set(builtins) - set(sema_builtins))} "
            f"only-in-sema={sorted(set(sema_builtins) - set(builtins))}")

    # Prelude surface budget: count top-level declarations in stdlib/prelude.agr.
    prelude_text = (ROOT / "stdlib/prelude.agr").read_text()
    prelude_items = []
    for line in prelude_text.splitlines():
        mm = re.match(r"^(?:enum|struct)\s+([A-Za-z_][A-Za-z0-9_]*)", line)
        if mm:
            prelude_items.append(mm.group(1))
        mm = re.match(r"^[A-Za-z_][A-Za-z0-9_\[\], ]*?\s+([a-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*\(", line)
        if mm and not line.startswith("//"):
            prelude_items.append(mm.group(1))
    prelude_items = sorted(set(prelude_items))
    max_prelude = budgets.get("max_prelude_items", 8)
    if len(prelude_items) > max_prelude:
        errors.append(f"prelude item budget exceeded: {len(prelude_items)} > {max_prelude}")

    # Feature rows.
    accepted_ids = set()
    deferred_ids = set()
    grammar_covered = set()
    diag_rows = {}
    referenced_tests = set()
    spec_required = {"id", "summary", "spec", "grammar_rules", "tests", "status"}
    for row in features:
        fid = row.get("id", "<missing id>")
        for key in spec_required:
            if key not in row:
                errors.append(f"feature {fid}: missing key {key}")
        status = row.get("status")
        if status not in ("accepted", "deferred"):
            errors.append(f"feature {fid}: invalid status {status!r}")
        for sec in row.get("spec", []):
            if sec not in sections:
                errors.append(f"feature {fid}: unknown spec section {sec}")
        for gr in row.get("grammar_rules", []):
            if gr not in production_set:
                errors.append(f"feature {fid}: unknown grammar rule {gr}")
        tests = row.get("tests", [])
        if status == "accepted":
            accepted_ids.add(fid)
            if fid.startswith("deferred."):
                errors.append(f"accepted row has deferred id {fid}")
            if not tests and not row.get("note"):
                errors.append(f"accepted feature {fid}: empty tests without note")
            grammar_covered.update(row.get("grammar_rules", []))
            if fid.startswith("diag."):
                code = fid.split(".", 1)[1]
                diag_rows[code] = row
                if code not in registry:
                    errors.append(f"feature {fid}: code not in spec/diagnostics.md")
                no_conformance = ("E0000", "E0345", "E0346",
                                  "R0000", "R0004", "R0005")
                if code not in no_conformance and not tests:
                    errors.append(f"feature {fid}: diagnostic has no conformance test")
                if not tests and not row.get("note"):
                    errors.append(f"feature {fid}: diagnostic without tests needs a note")
                for tp in tests:
                    p = ROOT / tp
                    if not p.is_file():
                        errors.append(f"feature {fid}: missing test {tp}")
                        continue
                    text = p.read_text(errors="replace")
                    if code.startswith("E"):
                        if f"// expect-error: {code}" not in text:
                            errors.append(f"feature {fid}: {tp} does not expect {code}")
                    elif code.startswith("W"):
                        if f"// expect-lint: {code}" not in text:
                            errors.append(f"feature {fid}: {tp} does not expect lint {code}")
                    else:
                        if (code not in text) or ("expect-exit: 101" not in text):
                            errors.append(f"feature {fid}: {tp} is not a {code} trap test")
        else:
            deferred_ids.add(fid)
            if tests:
                errors.append(f"deferred feature {fid}: must not list tests")
            if row.get("grammar_rules"):
                errors.append(f"deferred feature {fid}: must not list grammar_rules")
            if "00.6" not in row.get("spec", []):
                errors.append(f"deferred feature {fid}: must point to spec 00.6")
            if not fid.startswith("deferred."):
                errors.append(f"deferred feature {fid}: id must start with deferred.")
        for tp in tests:
            referenced_tests.add(tp)
            if not (ROOT / tp).is_file():
                errors.append(f"feature {fid}: missing test {tp}")
            if not tp.startswith("tests/conformance/") or not tp.endswith(".agr"):
                errors.append(f"feature {fid}: test path must be tests/conformance/**/*.agr: {tp}")

    if accepted_ids & deferred_ids:
        errors.append("feature id appears as both accepted and deferred")

    for prod in sorted(production_set - grammar_covered):
        errors.append(f"grammar production not covered by any accepted feature: {prod}")

    for code in compile_codes + trap_codes + warning_codes:
        row = diag_rows.get(code)
        if row is None:
            errors.append(f"registered diagnostic {code} has no accepted diag row")
        elif row.get("status") != "accepted":
            errors.append(f"registered diagnostic {code} row is not accepted")

    for code in sorted(diag_rows):
        if code not in registry:
            errors.append(f"diag row {code} not registered in spec/diagnostics.md")

    # All conformance files should be referenced (no orphan fixtures).
    for p in sorted((ROOT / "tests/conformance").rglob("*.agr")):
        rel = str(p.relative_to(ROOT))
        if rel not in referenced_tests:
            errors.append(f"orphan conformance test not in spec/features.toml: {rel}")

    # Deferred probes against the compiler when supplied.
    probes = {
        "match_expression": "enum E { A } i32 main() { E e = E::A; i32 x = match (e) { E::A => { 1 } }; return x; }",
        "floats": "i32 main() { f32 x = 1; return 0; }",
        "bitwise": "i32 main() { i32 x = 1 & 2; return x; }",
        "compound_assign": "i32 main() { i32 x = 1; x += 1; return x; }",
        "global_var": "i32 g = 1; i32 main() { return 0; }",
        "reference_local": "i32 main() { i32 x = 1; &i32 r = &x; return 0; }",
        "string_index": "i32 main() { str s = \"ab\"; return s[0] as i32; }",
        "slice_type": "i32 main() { i32[] a = [1]; return 0; }",
        "pointer_type": "i32 main() { *i32 p = 0; return 0; }",
        "extern_str": 'extern "C" str f(); i32 main() { return 0; }',
        "ffi_pointer": "extern \"C\" *u8 f(); i32 main() { return 0; }",
        "spawn_nonvoid": "i32 f() { return 1; } i32 main() { Thread t = spawn f(); join(t); return 0; }",
        "thread_field": "struct S { Thread t; } i32 main() { return 0; }",
        "unchecked_block": "i32 main() { unchecked { return 0; } }",
        "refinement_type": "i32 main() { NonZero x = 1; return 0; }",
    }
    if args.lang:
        lang = pathlib.Path(args.lang)
        if not lang.is_file():
            errors.append(f"spec-check --lang binary not found: {lang}")
        else:
            with tempfile.TemporaryDirectory(prefix="aegir-spec-check-") as td:
                for name, src in probes.items():
                    probe = pathlib.Path(td) / f"{name}.agr"
                    probe.write_text(src + "\n")
                    r = subprocess.run(
                        [str(lang), "check", str(probe)],
                        stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE,
                        text=True,
                    )
                    if r.returncode == 0:
                        errors.append(f"deferred probe unexpectedly accepted: {name}")

    if args.docs:
        required_docs = [
            "spec/modules.md", "spec/packages.md", "spec/style.md",
            "spec/tooling.md", "spec/stdlib.md",
            "docs/guide/migration/0.5.0-m4.md",
            "docs/guide/migration/0.6.0-m5.md",
            "docs/reference/stability.md",
            "docs/internals/bootstrap.md",
            "docs/internals/selfhosting-guide.md",
            "docs/internals/contributing-guide.md",
            "docs/internals/design-review.md",
            "docs/internals/agent-evaluation.md",
            "docs/internals/complexity.md", "bootstrap/main.agr",
            "tests/compat/run_compat_tests.sh",
            "tests/bootstrap/run_selfhost_tests.sh",
            "tests/agent/run_agent_tests.py",
            "tests/onboarding/run_onboarding_test.sh",
            "docs/reference/stdlib/index.md",
            "docs/internals/tools.md", "docs/internals/packages.md",
            "docs/internals/lsp.md", "docs/rfcs/README.md",
            "grammar/tree-sitter/grammar.js",
            "editors/README.md",
        ]
        for rel in required_docs:
            if not (ROOT / rel).is_file():
                errors.append(f"missing required docs file: {rel}")
        for src in sorted((ROOT / "stdlib").rglob("*.agr")):
            rel = str(src.relative_to(ROOT / "stdlib"))
            if rel == "prelude.agr":
                stem = "prelude"
            else:
                parts = rel.split("/")
                if parts[-1] == "mod.agr":
                    parts = parts[:-1]
                else:
                    parts[-1] = parts[-1][:-4]
                stem = "/".join(parts)
            if not (ROOT / "docs/reference/stdlib" / (stem + ".md")).is_file():
                errors.append(
                    f"missing generated stdlib doc docs/reference/stdlib/{stem}.md")
        for doc in ("README.md", "CHANGELOG.md", "CONTRIBUTING.md", "SECURITY.md"):
            text = (ROOT / doc).read_text(errors="replace")
            if "TODO" in text or "TBD" in text:
                errors.append(f"{doc} contains TODO/TBD")
        for doc in sorted((ROOT / "docs").rglob("*.md")):
            text = doc.read_text(errors="replace")
            if "TODO" in text or "TBD" in text:
                errors.append(f"{doc.relative_to(ROOT)} contains TODO/TBD")

    metrics = (
        f"spec-check metrics: keywords={len(keywords)}/{budgets['max_keywords']} "
        f"grammar_productions={len(productions)}/{budgets['max_grammar_productions']} "
        f"builtins={len(builtins)}/{budgets['max_builtin_functions']} "
        f"compile_diagnostics={len(compile_codes)}/{budgets['max_compile_diagnostics']} "
        f"runtime_traps={len(trap_codes)}/{budgets['max_runtime_traps']} "
        f"lint_warnings={len(warning_codes)}/{budgets.get('max_lint_warnings', 8)} "
        f"prelude_items={len(prelude_items)}/{max_prelude} "
        f"features={len(features)}"
    )
    print(metrics)
    if errors:
        for e in errors:
            print(f"spec-check: FAIL: {e}", file=sys.stderr)
        print(f"spec-check: {len(errors)} failure(s)", file=sys.stderr)
        return 1
    print("spec-check: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
