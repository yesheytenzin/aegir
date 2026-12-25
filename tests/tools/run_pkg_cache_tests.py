#!/usr/bin/env python3
"""Package manager, manifest/lock, vendor/offline, and build-cache tests."""

from __future__ import annotations

import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())
PASS = 0
FAIL = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS pkg/{name}")
    else:
        FAIL += 1
        print(f"FAIL pkg/{name}{': ' + detail if detail else ''}")


def run(args, cwd=None, env=None, timeout=30):
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run(args, cwd=cwd, env=e, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True, timeout=timeout)


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aegir-pkg-") as tdname:
        td = pathlib.Path(tdname)
        dep = td / "dep"
        write(dep / "lang.toml", 'name = "libpkg"\nversion = "0.2.0"\n')
        write(dep / "lib.agr", "pub i32 lib_value() {\n    return 41;\n}\n")

        app = td / "app"
        write(app / "lang.toml",
              'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n'
              'compiler = ">=0.5.0"\nfeatures = ["fast"]\n\n'
              '[dependencies]\nlib = { path = "../dep" }\n\n'
              '[features]\nfast = []\n')
        write(app / "main.agr",
              'import lib;\n\ni32 main() {\n    print_i32(lib_value());\n    print_nl();\n    return 0;\n}\n')

        # 1. Build package from directory (no input argument), auto lock.
        r = run([LANG, "build"], cwd=app)
        check("build_package", r.returncode == 0, r.stderr)
        out = app / "build/release/main"
        check("build_output_exists", out.is_file())
        if out.is_file():
            rr = subprocess.run([str(out)], stdout=subprocess.PIPE, text=True)
            check("package_runtime_output", rr.stdout == "41\n", repr(rr.stdout))
        lock = app / "lang.lock"
        check("lock_generated", lock.is_file())
        if lock.is_file():
            lt = lock.read_text()
            check("lock_shape",
                  "version = 1" in lt and "[[package]]" in lt
                  and 'name = "lib"' in lt and 'source = "path"' in lt
                  and 'hash = "' in lt and 'interface = "' in lt)
        # 2. --locked works with matching lock, fails if missing.
        r = run([LANG, "build", "--locked"], cwd=app)
        check("locked_ok", r.returncode == 0, r.stderr)
        lock_saved = lock.read_text()
        lock.unlink()
        r = run([LANG, "build", "--locked"], cwd=app)
        check("locked_missing_lock", r.returncode == 1 and "E0346" in r.stderr
              and "lang.lock is missing" in r.stderr, r.stderr)
        check("locked_missing_no_lock_created", not lock.exists())
        write(lock, lock_saved)
        # 3. Lock drift detection + update.
        write(lock, lock_saved.replace('version = "0.2.0"', 'version = "9.9.9"'))
        r = run([LANG, "build"], cwd=app)
        check("lock_drift_fails", r.returncode == 1 and "E0346" in r.stderr
              and "out of date" in r.stderr, r.stderr)
        r = run([LANG, "update", "--json"], cwd=app)
        check("update_ok", r.returncode == 0 and json.loads(r.stdout)["ok"] is True, r.stdout + r.stderr)
        r = run([LANG, "build", "--locked"], cwd=app)
        check("locked_after_update", r.returncode == 0, r.stderr)
        # 4. Features validation.
        r = run([LANG, "build", "--features", "fast"], cwd=app)
        check("features_ok", r.returncode == 0, r.stderr)
        r = run([LANG, "build", "--features", "missing"], cwd=app)
        check("features_unknown", r.returncode == 1 and "E0346" in r.stderr
              and "unknown feature" in r.stderr, r.stderr)
        # 5. Tree/fetch JSON and deterministic ordering.
        r1 = run([LANG, "tree", "--json"], cwd=app)
        r2 = run([LANG, "tree", "--json"], cwd=app)
        try:
            tj = json.loads(r1.stdout)
            check("tree_json", r1.returncode == 0 and tj["schema_version"] == 1
                  and tj["packages"][0]["name"] == "lib")
        except Exception as e:
            check("tree_json", False, f"{e}: {r1.stdout!r} {r1.stderr!r}")
        check("tree_deterministic", r1.stdout == r2.stdout)
        r = run([LANG, "fetch", "--locked", "--json"], cwd=app)
        check("fetch_locked", r.returncode == 0 and json.loads(r.stdout)["fetched"] == 1,
              r.stdout + r.stderr)
        # 6. Vendor + offline + tamper detection + symlink refusal.
        r = run([LANG, "vendor", "--json"], cwd=app)
        check("vendor_ok", r.returncode == 0 and json.loads(r.stdout)["vendored"] == 1,
              r.stdout + r.stderr)
        check("vendor_tree", (app / "vendor/lib/lang.toml").is_file()
              and (app / "vendor/lib/lib.agr").is_file()
              and (app / "vendor/checksums.txt").is_file())
        r = run([LANG, "vendor", "--check", "--json"], cwd=app)
        check("vendor_check_ok", r.returncode == 0, r.stderr)
        write(app / "vendor/lib/lib.agr", "i32 lib_value() {\n    return 99;\n}\n")
        r = run([LANG, "vendor", "--check"], cwd=app)
        check("vendor_tamper_check", r.returncode == 1 and "E0346" in r.stderr, r.stderr)
        r = run([LANG, "build", "--offline"], cwd=app)
        check("vendor_tamper_build", r.returncode == 1 and "E0346" in r.stderr
              and "vendored dependency" in r.stderr, r.stderr)
        shutil.rmtree(app / "vendor")
        r = run([LANG, "vendor", "--offline"], cwd=app)
        check("vendor_offline_path", r.returncode == 0, r.stderr)
        shutil.rmtree(app / "vendor")
        # symlink in dependency tree must be refused by vendor
        os.symlink("/etc/hosts", dep / "leak.txt")
        r = run([LANG, "vendor"], cwd=app)
        check("vendor_symlink_refused", r.returncode == 1 and "E0346" in r.stderr
              and "symlink" in r.stderr, r.stderr)
        (dep / "leak.txt").unlink()
        # 7. Missing dependency path and cyclic dependency.
        bad = td / "missing_dep"
        write(bad / "lang.toml",
              'name = "bad"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              '[dependencies]\ngone = { path = "../nope" }\n')
        write(bad / "main.agr", "i32 main() {\n    return 0;\n}\n")
        r = run([LANG, "build"], cwd=bad)
        check("missing_dep", r.returncode == 1 and "E0346" in r.stderr, r.stderr)
        cyc1 = td / "cyc1"
        cyc2 = td / "cyc2"
        write(cyc1 / "lang.toml",
              'name = "cyc1"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              '[dependencies]\ncyc2 = { path = "../cyc2" }\n')
        write(cyc1 / "main.agr", "i32 main() {\n    return 0;\n}\n")
        write(cyc2 / "lang.toml",
              'name = "cyc2"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              '[dependencies]\ncyc1 = { path = "../cyc1" }\n')
        write(cyc2 / "main.agr", "i32 main() {\n    return 0;\n}\n")
        r = run([LANG, "build"], cwd=cyc1)
        check("cyclic_dep", r.returncode == 1 and "E0346" in r.stderr
              and "cyclic" in r.stderr, r.stderr)
        # 8. Conflict: two parents depend on same name with different paths.
        dep2 = td / "dep2"
        write(dep2 / "lang.toml", 'name = "libpkg2"\nversion = "0.1.0"\n')
        write(dep2 / "lib.agr", "pub i32 lib2() {\n    return 1;\n}\n")
        left = td / "left"
        right = td / "right"
        write(left / "lang.toml",
              'name = "left"\nversion = "0.1.0"\n\n'
              '[dependencies]\nlib = { path = "../dep" }\n')
        write(left / "mod.agr", "pub i32 left_fn() {\n    return 1;\n}\n")
        write(right / "lang.toml",
              'name = "right"\nversion = "0.1.0"\n\n'
              '[dependencies]\nlib = { path = "../dep2" }\n')
        write(right / "mod.agr", "pub i32 right_fn() {\n    return 1;\n}\n")
        conf = td / "conflict"
        write(conf / "lang.toml",
              'name = "conflict"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              '[dependencies]\nleft = { path = "../left" }\n'
              'right = { path = "../right" }\n')
        write(conf / "main.agr", "i32 main() {\n    return 0;\n}\n")
        r = run([LANG, "build"], cwd=conf)
        check("dependency_conflict", r.returncode == 1 and "E0346" in r.stderr
              and "conflicts" in r.stderr, r.stderr)
        # 9. Manifest diagnostics: unknown field suggestion, unknown table,
        #    build script forbidden, deferred git source, NUL/size limits.
        mdir = td / "manifest_bad"
        write(mdir / "main.agr", "i32 main() {\n    return 0;\n}\n")
        write(mdir / "lang.toml", 'nmae = "x"\n')
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_unknown_suggest", r.returncode == 1 and "E0345" in r.stderr
              and "did you mean 'name'" in r.stderr, r.stderr)
        write(mdir / "lang.toml", 'name = "x"\n[dependecies]\nlib = { path = "x" }\n')
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_table_suggest", r.returncode == 1 and "E0345" in r.stderr
              and "did you mean" in r.stderr, r.stderr)
        write(mdir / "lang.toml", 'name = "x"\nbuild = "evil.sh"\n')
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_build_forbidden", r.returncode == 1 and "E0345" in r.stderr
              and "build scripts" in r.stderr, r.stderr)
        write(mdir / "lang.toml",
              'name = "x"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              '[dependencies]\nlib = { git = "http://example.invalid/x" }\n')
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_git_insecure", r.returncode == 1 and "E0346" in r.stderr
              and "https://" in r.stderr, r.stderr)
        write(mdir / "lang.toml", 'name = "x"\nversion = "0.1.0"\nentry = "main.agr"\ncompiler = ">=99.0.0"\n')
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_compiler_constraint", r.returncode == 1 and "E0346" in r.stderr
              and "does not satisfy" in r.stderr, r.stderr)
        (mdir / "lang.toml").write_bytes(b'name = "x"\x00\n')
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_nul_rejected", r.returncode == 1 and "E0345" in r.stderr, r.stderr)
        (mdir / "lang.toml").write_text('name = "x"\n' + "a" * 1024 + " = 1\n")
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_line_limit", r.returncode == 1 and "E0345" in r.stderr, r.stderr)
        (mdir / "lang.toml").write_text('name = "x"\n' + "#" * (1024 * 1024 + 10))
        r = run([LANG, "build"], cwd=mdir)
        check("manifest_size_limit", r.returncode == 1 and "E0345" in r.stderr, r.stderr)
        # JSON error schema
        write(mdir / "lang.toml", 'nmae = "x"\n')
        r = run([LANG, "build", "--json"], cwd=mdir)
        try:
            ej = json.loads(r.stdout)
            check("manifest_json_error", r.returncode == 1 and ej["schema_version"] == 1
                  and ej["ok"] is False and ej["errors"][0]["code"] == "E0345",
                  r.stdout + r.stderr)
        except Exception as e:
            check("manifest_json_error", False, str(e))
        # 10. add/remove + package name validation.
        addpkg = td / "addpkg"
        write(addpkg / "lang.toml", 'name = "addpkg"\nversion = "0.1.0"\nentry = "main.agr"\n')
        write(addpkg / "main.agr", "i32 main() {\n    return 0;\n}\n")
        r = run([LANG, "add", "lib", "--path", "../dep", "--json"], cwd=addpkg)
        check("add_dep", r.returncode == 0 and json.loads(r.stdout)["ok"] is True,
              r.stdout + r.stderr)
        check("add_dep_manifest", "[dependencies]" in (addpkg / "lang.toml").read_text()
              and (addpkg / "lang.lock").is_file())
        r = run([LANG, "add", "lib", "--path", "../dep"], cwd=addpkg)
        check("add_duplicate", r.returncode == 1 and "E0346" in r.stderr, r.stderr)
        r = run([LANG, "add", "BadName", "--path", "../dep"], cwd=addpkg)
        check("add_bad_name", r.returncode == 1 and "E0345" in r.stderr, r.stderr)
        r = run([LANG, "remove", "lib", "--json"], cwd=addpkg)
        check("remove_dep", r.returncode == 0 and "lib" not in (addpkg / "lang.toml").read_text(),
              r.stdout + r.stderr)
        r = run([LANG, "remove", "lib"], cwd=addpkg)
        check("remove_missing", r.returncode == 1 and "E0346" in r.stderr, r.stderr)

        # 11. Build cache: hit, atomic/corruption recovery, --no-cache,
        #     body/interface invalidation, determinism.
        capp = td / "cacheapp"
        cdep = td / "cachedep"
        write(cdep / "lang.toml", 'name = "cdep"\nversion = "0.1.0"\n')
        write(cdep / "cmod.agr", "pub i32 cached_value() {\n    return 7;\n}\n")
        write(capp / "lang.toml",
              'name = "capp"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              '[dependencies]\ncmod = { path = "../cachedep" }\n')
        write(capp / "main.agr",
              'import cmod;\n\ni32 main() {\n    print_i32(cached_value());\n    print_nl();\n    return 0;\n}\n')
        cache_dir = td / "cache_store"
        env = {"LANG_CACHE": str(cache_dir)}
        r = run([LANG, "build"], cwd=capp, env=env)
        check("cache_build1", r.returncode == 0, r.stderr)
        bins = sorted(cache_dir.glob("*.bin"))
        metas = sorted(cache_dir.glob("*.meta"))
        check("cache_files_created", len(bins) == 1 and len(metas) == 1,
              f"bins={bins} metas={metas}")
        key1 = bins[0].stem if bins else ""
        r = run([LANG, "build"], cwd=capp, env=env)
        check("cache_hit_ok", r.returncode == 0 and len(list(cache_dir.glob("*.bin"))) == 1, r.stderr)
        if bins:
            # deterministic output matches fresh --no-cache build
            fresh = td / "fresh_bin"
            r2 = run([LANG, "build", "--no-cache", "-o", str(fresh)], cwd=capp,
                     env={"LANG_CACHE": str(td / "unused_cache")})
            h1 = hashlib.sha256(bins[0].read_bytes()).hexdigest()
            h2 = hashlib.sha256(fresh.read_bytes()).hexdigest() if fresh.is_file() else ""
            check("cache_deterministic_binary", r2.returncode == 0 and h1 == h2,
                  f"{h1} vs {h2} {r2.stderr}")
            check("no_cache_no_write", not (td / "unused_cache").exists()
                  or not any((td / "unused_cache").iterdir()))
            # corruption recovery: flip bytes in .bin
            original_bin = bins[0].read_bytes()
            bins[0].write_bytes(b"corrupted" + original_bin[9:])
            r = run([LANG, "build"], cwd=capp, env=env)
            check("cache_corrupt_recovered", r.returncode == 0, r.stderr)
            bin_after = sorted(cache_dir.glob("*.bin"))
            check("cache_corrupt_rewritten",
                  len(bin_after) == 1 and hashlib.sha256(bin_after[0].read_bytes()).hexdigest() == h1,
                  "cache binary not restored")
            # corrupt .meta
            meta = sorted(cache_dir.glob("*.meta"))[0]
            meta.write_text("garbage\n")
            r = run([LANG, "build"], cwd=capp, env=env)
            check("cache_meta_corrupt_recovered", r.returncode == 0, r.stderr)
            # symlinked cache binary must be rejected by the bounded nofollow
            # read and replaced after a fresh compile.
            victim = td / "cache_victim"
            victim.write_bytes(b"not-an-executable")
            victim_hash = hashlib.sha256(victim.read_bytes()).hexdigest()
            bins[0].unlink()
            os.symlink(victim, bins[0])
            r = run([LANG, "build"], cwd=capp, env=env)
            check("cache_symlink_recovered",
                  r.returncode == 0 and bins[0].is_file()
                  and not bins[0].is_symlink(), r.stderr)
            check("cache_symlink_victim_untouched",
                  hashlib.sha256(victim.read_bytes()).hexdigest() == victim_hash)
        # body-only change in dep -> lock drift, update -> new key
        write(cdep / "cmod.agr", "pub i32 cached_value() {\n    return 8;\n}\n")
        r = run([LANG, "build"], cwd=capp, env=env)
        check("cache_body_change_lock_drift", r.returncode == 1 and "out of date" in r.stderr, r.stderr)
        r = run([LANG, "update"], cwd=capp)
        check("cache_update_after_body", r.returncode == 0, r.stderr)
        r = run([LANG, "build"], cwd=capp, env=env)
        check("cache_body_rebuild", r.returncode == 0, r.stderr)
        bins2 = sorted(cache_dir.glob("*.bin"))
        check("cache_body_new_key", len(bins2) == 2 and any(b.stem != key1 for b in bins2),
              f"{[b.name for b in bins2]}")
        # interface change (rename function/signature) -> main must change too; use return type change
        write(cdep / "cmod.agr", "pub i64 cached_value() {\n    return 9 as i64;\n}\n")
        write(capp / "main.agr",
              'import cmod;\n\ni32 main() {\n    print_i64(cached_value());\n    print_nl();\n    return 0;\n}\n')
        r = run([LANG, "update"], cwd=capp)
        check("cache_update_after_iface", r.returncode == 0, r.stderr)
        r = run([LANG, "build"], cwd=capp, env=env)
        check("cache_iface_rebuild", r.returncode == 0, r.stderr)
        bins3 = sorted(cache_dir.glob("*.bin"))
        check("cache_iface_new_key", len(bins3) >= 3, f"{[b.name for b in bins3]}")
        # 11b. Cached `run --release` preserves program arguments and --link
        #      builds bypass the package executable cache.
        write(cdep / "cmod.agr", "pub i32 cached_value() {\n    return 8;\n}\n")
        write(capp / "main.agr",
              'import cmod;\n\ni32 main() {\n'
              '    print_i32(arg_count()); print_nl();\n'
              '    if (arg_count() > 0) { print_str(arg_at(0)); print_nl(); }\n'
              '    print_i32(cached_value()); print_nl();\n'
              '    return 0;\n}\n')
        r = run([LANG, "update"], cwd=capp)
        check("cache_arg_update", r.returncode == 0, r.stderr)
        r = run([LANG, "run", "--release", "--", "--hel"], cwd=capp, env=env)
        check("cache_run_release_args1", r.returncode == 0 and r.stdout == "1\n--hel\n8\n",
              repr(r.stdout) + r.stderr)
        r = run([LANG, "run", "--release", "--", "--hel"], cwd=capp, env=env)
        check("cache_run_release_args2", r.returncode == 0 and r.stdout == "1\n--hel\n8\n",
              repr(r.stdout) + r.stderr)
        # --link inputs must not reuse a cached executable.
        helper1 = td / "helper1.c"
        helper2 = td / "helper2.c"
        helper1.write_text("int addh(int a) { return a + 2; }\n")
        helper2.write_text("int addh(int a) { return a + 9; }\n")
        h1 = td / "h1.o"
        h2 = td / "h2.o"
        run(["cc", "-c", str(helper1), "-o", str(h1)])
        run(["cc", "-c", str(helper2), "-o", str(h2)])
        write(capp / "main.agr",
              'import cmod;\n\nextern "C" i32 addh(i32 v);\n\n'
              'i32 main() {\n    print_i32(addh(cached_value())); print_nl();\n'
              '    return 0;\n}\n')
        r = run([LANG, "update"], cwd=capp)
        check("cache_link_update", r.returncode == 0, r.stderr)
        lin1 = td / "lin1"
        lin2 = td / "lin2"
        r = run([LANG, "build", "--link", str(h1), "-o", str(lin1)], cwd=capp, env=env)
        check("cache_link_build1", r.returncode == 0, r.stderr)
        r = run([LANG, "build", "--link", str(h2), "-o", str(lin2)], cwd=capp, env=env)
        check("cache_link_build2", r.returncode == 0, r.stderr)
        o1 = subprocess.run([str(lin1)], stdout=subprocess.PIPE, text=True)
        o2 = subprocess.run([str(lin2)], stdout=subprocess.PIPE, text=True)
        check("cache_link_distinct", o1.stdout == "10\n" and o2.stdout == "17\n",
              f"{o1.stdout!r} {o2.stdout!r}")
        write(capp / "main.agr",
              'import cmod;\n\ni32 main() {\n    print_i32(cached_value());\n'
              '    print_nl();\n    return 0;\n}\n')
        r = run([LANG, "update"], cwd=capp)
        check("cache_restore_update", r.returncode == 0, r.stderr)
        # Two programs of one package, and one outside it, do not share a binary.
        multi = td / "multi"
        write(multi / "lang.toml", 'name = "multi"\nversion = "0.1.0"\nentry = "main.agr"\n')
        program = "i32 main() {{\n    print_i32({});\n    print_nl();\n    return 0;\n}}\n"
        write(multi / "main.agr", program.format(1))
        write(multi / "tool.agr", program.format(2))
        for target in (["main.agr"], ["tool.agr"], [], ["tool.agr"]):
            want = "2\n" if target == ["tool.agr"] else "1\n"
            r = run([LANG, "run", "--release", *target], cwd=multi)
            check(f"cache_entry_{target}", r.stdout == want, f"{r.stdout!r} {r.stderr}")
        for value in (3, 4):
            write(td / "loose.agr", program.format(value))
            r = run([LANG, "run", "--release", "../loose.agr"], cwd=multi)
            check(f"cache_outside_{value}", r.stdout == f"{value}\n", f"{r.stdout!r} {r.stderr}")
        # 12. vendor offline build with fresh tree.
        r = run([LANG, "vendor"], cwd=capp)
        check("cacheapp_vendor", r.returncode == 0, r.stderr)
        shutil.move(str(cdep / "cmod.agr"), str(td / "cmod_moved.agr"))
        r = run([LANG, "build", "--offline", "--no-cache", "-o", str(td / "offline_bin")],
                cwd=capp, env=env)
        check("offline_vendor_build", r.returncode == 0, r.stderr)

    print(f"{PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
