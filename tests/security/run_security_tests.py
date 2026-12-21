#!/usr/bin/env python3
"""Adversarial/security regression suite for Aegir M4.

Runs under timeouts (and under the selected ASan/UBSan build when invoked via
make security CONFIG=asan): huge/deeply nested inputs, malformed encodings,
invalid bytecode via the harness, emitted-C injection attempts, path/cache
symlink and traversal hygiene, and duplicate/unsafe diagnostics.
"""
from __future__ import annotations

import json
import os
import pathlib
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LANG = pathlib.Path(sys.argv[1]).resolve()
HARNESS = pathlib.Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None

passed = 0
failed = 0


def check(name, cond, detail=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS security/{name}")
    else:
        failed += 1
        print(f"FAIL security/{name}" + (f": {detail}" if detail else ""))


def run(args, cwd, timeout=30, env=None):
    return subprocess.run([str(a) for a in args], cwd=str(cwd),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout, env=env)


def check_rejected(name, path, code, work, expect_rc=1):
    r = run([LANG, "check", path], work)
    ok = r.returncode == expect_rc and len(r.stdout) == 0 and code.encode() in r.stderr
    check(name, ok, f"rc={r.returncode} stderr={r.stderr[:160]!r}")


def main():
    with tempfile.TemporaryDirectory(prefix="aegir-security-") as td:
        work = pathlib.Path(td)
        # 1. Source size and parser limits (limit-1 passes, limit fails cleanly).
        lim = 16_777_216
        big_ok = work / "big_ok.agr"
        big_ok.write_bytes(b" " * lim)
        r = run([LANG, "check", big_ok], work, timeout=60)
        check("limit-file-ok", r.returncode == 1 and b"E0315" in r.stderr and
              b"E0205" not in r.stderr, f"rc={r.returncode} stderr={r.stderr[:80]!r}")
        big_bad = work / "big_bad.agr"
        big_bad.write_bytes(b" " * (lim + 1))
        r = run([LANG, "check", big_bad], work, timeout=60)
        check("limit-file-over", r.returncode == 1 and
              r.stderr.startswith(str(big_bad).encode() + b":1:1: error[E0205]:"),
              f"rc={r.returncode} stderr={r.stderr[:100]!r}")
        big_bad.unlink()
        big_ok.unlink()

        ident255 = "a" * 255
        ident256 = "a" * 256
        p = work / "id255.agr"
        p.write_text(f"i32 main() {{ i32 {ident255} = 1; return {ident255} - 1; }}\n")
        check_rejected_or_ok = run([LANG, "check", p], work)
        check("limit-ident-255", check_rejected_or_ok.returncode == 0,
              check_rejected_or_ok.stderr[:100].decode(errors="replace"))
        p.write_text(f"i32 main() {{ i32 {ident256} = 1; return 0; }}\n")
        check_rejected("limit-ident-256", p, "E0105", work)

        s65 = "x" * 65535
        p.write_text(f'i32 main() {{ print_str("{s65}"); return 0; }}\n')
        r = run([LANG, "check", p], work)
        check("limit-string-65535", r.returncode == 0, r.stderr[:100].decode(errors="replace"))
        s66 = "x" * 65536
        p.write_text(f'i32 main() {{ print_str("{s66}"); return 0; }}\n')
        check_rejected("limit-string-65536", p, "E0107", work)

        p.write_text("i32 main() { u64 x = 18446744073709551615; x = x - x; return 0; }\n")
        r = run([LANG, "check", p], work)
        check("limit-int-max", r.returncode == 0)
        p.write_text("i32 main() { u64 x = 18446744073709551616; x = x - x; return 0; }\n")
        check_rejected("limit-int-over", p, "E0106", work)

        for n, expected in ((256, 0), (257, 1)):
            body = "{" * n + "return 0;" + "}" * n
            p.write_text(f"i32 main() {body}\n")
            r = run([LANG, "check", p], work)
            ok = (r.returncode == expected and
                  (expected == 0 or b"E0205" in r.stderr))
            check(f"limit-block-{n}", ok,
                  f"rc={r.returncode} stderr={r.stderr[:100]!r}")

        p.write_text("i32 main() { return " + "(" * 300 + "0" + ")" * 300 + "; }\n")
        check_rejected("limit-expr-depth", p, "E0205", work)

        # 2. Invalid bytes/UTF-8/NUL/escapes/comments.
        cases = [
            ("nul", b"i32 main() { return 0; }\x00\n", "E0101"),
            ("utf8", b"i32 main() { return 0; }\xff\n", "E0101"),
            ("ctrl-string", b'i32 main() { print_str("a\x01b"); return 0; }\n', "E0101"),
            ("unterminated-string", b'i32 main() { print_str("abc); return 0; }\n', "E0102"),
            ("unterminated-comment", b"/* abc\ni32 main() { return 0; }\n", "E0103"),
            ("bad-escape", b'i32 main() { print_str("\\q"); return 0; }\n', "E0104"),
        ]
        for name, data, code in cases:
            p = work / f"bad_{name}.agr"
            p.write_bytes(data)
            check_rejected(f"byte-{name}", p, code, work)

        # 3. Deterministic random/hostile token soup (no crash/hang).
        rng = random.Random(1234567)
        alphabet = b"abcXYZ_019(){};,&|!<>=+-*/.:\"\\\n\r\t"
        ok = True
        for i in range(30):
            data = bytes(rng.choice(alphabet) for _ in range(2048))
            p = work / f"soup_{i}.agr"
            p.write_bytes(data)
            try:
                r = run([LANG, "check", p], work, timeout=10)
                if r.returncode not in (0, 1):
                    ok = False
                    break
            except subprocess.TimeoutExpired:
                ok = False
                break
        check("hostile-token-soup", ok)

        # 4. Invalid bytecode/IR through harness (if built).
        if HARNESS is not None and HARNESS.is_file():
            corpus = ROOT / "tests/fuzz/corpus/fuzz_bytecode_load/minimal.agrm"
            base = corpus.read_bytes() if corpus.is_file() else b""
            samples = [
                ("empty", b""),
                ("magic-only", b"AGRM"),
                ("wrong-version", base[:4] + b"\x03\x00\x00\x00" + base[8:] if len(base) >= 8 else b"AGRM\x03\x00\x00\x00"),
                ("truncated", base[: max(1, len(base) // 2)] if base else b"AGRM\x04"),
                ("trailing", base + b"\x00" if base else b"AGRM\x04\x00\x00\x00"),
                ("huge-counts", b"AGRM" + b"\x04\x00\x00\x00" + b"\xff\xff\xff\x7f" * 5),
            ]
            for i in range(60):
                if base:
                    b = bytearray(base)
                    for _ in range(rng.randint(1, 6)):
                        if b:
                            b[rng.randrange(len(b))] = rng.randrange(256)
                    if i % 3 == 0 and len(b) > 2:
                        b = b[: rng.randrange(len(b))]
                    samples.append((f"mut{i}", bytes(b)))
                else:
                    samples.append((f"rand{i}", bytes(rng.randrange(256) for _ in range(rng.randrange(0, 64)))))
            ok = True
            for name, data in samples:
                p = work / f"bc_{name}.bin"
                p.write_bytes(data)
                try:
                    r = run([HARNESS, p], work, timeout=10)
                    if r.returncode != 0 or r.stdout.strip() not in (b"accepted", b"rejected"):
                        ok = False
                        print(f"  harness failure {name}: rc={r.returncode} out={r.stdout[:60]!r}")
                        break
                except subprocess.TimeoutExpired:
                    ok = False
                    break
            check("invalid-bytecode-harness", ok)
        else:
            check("invalid-bytecode-harness", False, "harness binary not provided")

        # 5. Emitted-C injection via adversarial identifiers and string bytes.
        pwn = work / "pwned"
        hostile = (
            'i32 __attribute__(i32 system, i32 popen) {\n'
            '    print_str("\\"]; system(\\"touch ' + str(pwn) + '\\"); /* \\\\ #include <stdlib.h> */");\n'
            '    print_nl();\n'
            '    return system + popen;\n'
            '}\n'
            'i32 main() {\n'
            '    i32 volatile = 2;\n'
            '    i32 asm = 3;\n'
            '    i32 puts = __attribute__(volatile, asm);\n'
            '    print_i32(puts);\n'
            '    print_nl();\n'
            '    print_str("a\\0b\\n\\t\\\\\\"");\n'
            '    print_nl();\n'
            '    return 0;\n'
            '}\n'
        )
        p = work / "inject.agr"
        p.write_text(hostile)
        r = run([LANG, "build", p, "--emit=c"], work)
        cgen = r.stdout.decode("utf-8", "replace")
        check("inject-c-emit", r.returncode == 0 and "system(" not in cgen and
              "#include <stdlib.h>" not in cgen and "ag_fn_" in cgen,
              cgen[:120])
        outbin = work / "inject_bin"
        r = run([LANG, "build", p, "-O0", "-o", outbin], work)
        check("inject-build", r.returncode == 0, r.stderr[:160].decode(errors="replace"))
        if r.returncode == 0:
            rr = run([outbin], work)
            expected = b'"]; system("touch ' + str(pwn).encode() + b'"); /* \\ #include <stdlib.h> */\n5\na\x00b\n\t\\"\n'
            check("inject-run", rr.returncode == 0 and rr.stdout == expected and
                  not pwn.exists(),
                  f"rc={rr.returncode} out={rr.stdout[:120]!r}")

        # 6. Path/cache hygiene: verify writes only under build/verify; symlink
        # cache/report targets must not be followed.
        sub = work / "sub"
        sub.mkdir()
        src = sub / 'evil"name.agr'
        src.write_text("i32 f(i32 x) requires x >= 0; ensures result == x; { return x; }\n"
                       "i32 main() { return f(1); }\n")
        vcwd = work / "vcwd"
        vcwd.mkdir()
        r = run([LANG, "verify", src, "--json", "--no-cache"], vcwd)
        d = json.loads(r.stdout) if r.stdout else None
        check("path-module-sanitized", r.returncode == 0 and d is not None and
              all("/" not in o["id"] and '"' not in o["id"]
                  for o in d["obligations"]))
        check("path-report-under-build", (vcwd / "build/verify/obligations.json").is_file() and
              not list(sub.glob("obligations*")) and not list(sub.glob("waivers*")))
        # Cache symlink attack: precreate cache symlink to a victim file, then verify.
        victim = work / "victim.txt"
        victim.write_text("VICTIM\n")
        bdir = vcwd / "build/verify"
        r = run([LANG, "verify", src, "--json"], vcwd)
        cache_files = list((bdir / "cache").glob("*.txt")) if (bdir / "cache").is_dir() else []
        if cache_files:
            cf = cache_files[0]
            cf.unlink()
            try:
                cf.symlink_to(victim)
            except OSError:
                pass
            r2 = run([LANG, "verify", src, "--json"], vcwd)
            check("cache-symlink-safety",
                  victim.read_text() == "VICTIM\n" and r2.returncode in (0, 1) and
                  (not cf.is_file() or cf.is_symlink()),
                  f"victim={victim.read_text()[:40]!r} rc={r2.returncode}")
        else:
            check("cache-symlink-safety", False, "no cache file created")

        # 7. Duplicate/unsafe diagnostics remain clean (no crash).
        dup_cases = [
            ("dup-fn", "i32 f() { return 1; } i32 f() { return 2; } i32 main() { return 0; }", "E0302"),
            ("dup-local", "i32 main() { i32 x = 1; i32 x = 2; return 0; }", "E0302"),
            ("use-after-move", "struct S { i32 x; } i32 main() { S a = S { x: 1 }; S b = a; return a.x; }", "E0401"),
            ("borrow-conflict", "void f(&mut i32 a, &mut i32 b) { } i32 main() { i32 x = 1; f(&mut x, &mut x); return 0; }", "E0402"),
        ]
        for name, src_text, code in dup_cases:
            p = work / f"{name}.agr"
            p.write_text(src_text + "\n")
            check_rejected(f"diag-{name}", p, code, work)

        # 8. Package security: manifest limits, forbidden build scripts,
        #    path/name validation, symlink refusal in vendor, no network.
        pkg = work / "secpkg"
        dep = work / "secdep"
        dep.mkdir()
        (dep / "lang.toml").write_text('name = "secdep"\nversion = "0.1.0"\n')
        (dep / "lib.agr").write_text("pub i32 sec_value() {\n    return 1;\n}\n")
        pkg.mkdir()
        (pkg / "main.agr").write_text(
            "import lib;\n\ni32 main() {\n    print_i32(sec_value());\n"
            "    print_nl();\n    return 0;\n}\n")
        (pkg / "lang.toml").write_text(
            'name = "secpkg"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
            '[dependencies]\nlib = { path = "../secdep" }\n')
        r = run([LANG, "build", pkg], work)
        check("pkg-build-ok", r.returncode == 0, r.stderr[:160].decode(errors="replace"))
        victim = work / "victim-secret.txt"
        victim.write_text("SECRET\n")
        os.symlink(victim, dep / "link.txt")
        r = run([LANG, "vendor"], pkg, timeout=20)
        check("pkg-vendor-symlink-refused",
              r.returncode == 1 and b"E0346" in r.stderr
              and victim.read_text() == "SECRET\n",
              f"rc={r.returncode} stderr={r.stderr[:160]!r}")
        (dep / "link.txt").unlink()
        bad_manifest_cases = [
            ("nul", b'name = "x"\n\x00\n', "E0345"),
            ("oversize", b'name = "x"\n' + b'#' * (1024 * 1024 + 8), "E0345"),
            ("line-limit", b'name = "x"\n' + b'a' * 1024 + b" = 1\n", "E0345"),
            ("build-script", b'name = "x"\nbuild = "sh"\n', "E0345"),
            ("build-table", b'name = "x"\n[build]\ncmd = "sh"\n', "E0345"),
            ("build-script-key", b'name = "x"\nbuild_script = "sh"\n', "E0345"),
            ("scripts-key", b'name = "x"\nscripts = ["sh"]\n', "E0345"),
            ("hooks-key", b'name = "x"\nhooks = []\n', "E0345"),
            ("dep-build", b'name = "x"\n[dependencies]\nl = { path = "../dep", build = "sh" }\n', "E0345"),
            ("bad-name", b'name = "../escape"\n', "E0345"),
            ("git-source", b'name = "x"\n[dependencies]\nl = { git = "http://invalid" }\n', "E0346"),
        ]
        for name, content, code in bad_manifest_cases:
            mdir = work / f"badman_{name}"
            mdir.mkdir()
            (mdir / "main.agr").write_text("i32 main() {\n    return 0;\n}\n")
            (mdir / "lang.toml").write_bytes(content)
            r = run([LANG, "build"], mdir, timeout=20)
            check(f"pkg-manifest-{name}",
                  r.returncode == 1 and code.encode() in r.stderr
                  and not list(mdir.glob("evil*")),
                  f"rc={r.returncode} stderr={r.stderr[:140]!r}")
        # A dependency manifest that requests build/script hooks is rejected
        # even via path resolution and never executes anything.
        evil_dep = work / "evil_build_dep"
        evil_dep.mkdir()
        marker = work / "build_script_ran"
        (evil_dep / "lang.toml").write_text(
            'name = "evil_build_dep"\nversion = "0.1.0"\n'
            'build = "touch ' + str(marker) + '"\n')
        (evil_dep / "lib.agr").write_text("pub i32 evil_value() { return 1; }\n")
        evil_app = work / "evil_build_app"
        evil_app.mkdir()
        (evil_app / "lang.toml").write_text(
            'name = "evil_app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
            '[dependencies]\nevil_dep = { path = "../evil_build_dep" }\n')
        (evil_app / "main.agr").write_text(
            "import lib;\ni32 main() { return evil_value(); }\n")
        r = run([LANG, "build"], evil_app, timeout=20)
        check("pkg-dependency-build-script-rejected",
              r.returncode == 1 and b"E0345" in r.stderr
              and not marker.exists(),
              f"rc={r.returncode} stderr={r.stderr[:160]!r}")

        missing = work / "missingpkg"
        missing.mkdir()
        (missing / "main.agr").write_text("i32 main() {\n    return 0;\n}\n")
        (missing / "lang.toml").write_text(
            'name = "missingpkg"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
            '[dependencies]\nx = { path = "../does-not-exist" }\n')
        r = run([LANG, "build"], missing, timeout=20)
        check("pkg-missing-dep", r.returncode == 1 and b"E0346" in r.stderr,
              r.stderr[:140].decode(errors="replace"))

        # 9. Output path: compiler leaves no temp files in source directory.
        p = work / "clean.agr"
        p.write_text("i32 main() { return 0; }\n")
        d2 = work / "clean_dir"
        d2.mkdir()
        p2 = d2 / "prog.agr"
        p2.write_text("i32 main() { return 0; }\n")
        outbin = work / "clean_out"
        r = run([LANG, "build", p2, "-O0", "-o", outbin], work)
        check("no-stray-source-files", r.returncode == 0 and
              sorted(x.name for x in d2.iterdir()) == ["prog.agr"])

    print(f"security: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
