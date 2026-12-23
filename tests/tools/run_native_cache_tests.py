#!/usr/bin/env python3
"""Single-file native object cache tests: hit/miss, invalidation, corruption,
--no-cache, emit bypass, output/debug semantics, and concurrent builds."""

from __future__ import annotations

import hashlib
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())

PASS = 0
FAIL = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS native-cache/{name}")
    else:
        FAIL += 1
        print(f"FAIL native-cache/{name}{': ' + detail if detail else ''}")


def sha256_file(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def write_cc_wrapper(path: pathlib.Path, real_cc: str, log: pathlib.Path,
                     version_tag: str = "cc-wrapper-v1") -> None:
    script = f"""#!/bin/sh
# {version_tag}
if [ "$1" = "--version" ]; then
    printf '%s\\n' "{version_tag}"
    exec {shlex_quote(real_cc)} "$@"
fi
for a in "$@"; do
    if [ "$a" = "-c" ]; then
        printf '%s\\n' "$*" >> {shlex_quote(str(log))}
        break
    fi
done
exec {shlex_quote(real_cc)} "$@"
"""
    path.write_text(script, encoding="utf-8")
    path.chmod(0o755)


def shlex_quote(s: str) -> str:
    return "'" + s.replace("'", "'\"'\"'") + "'"


def main() -> int:
    real_cc = shutil.which("cc") or "/usr/bin/cc"
    librt = None
    for cand in (pathlib.Path(LANG).parent / "librt.a",
                 ROOT / "build/release/librt.a",
                 ROOT / "build/debug/librt.a"):
        if cand.is_file():
            librt = cand
            break

    with tempfile.TemporaryDirectory(prefix="aegir-native-cache-") as tdname:
        td = pathlib.Path(tdname)
        cache = td / "cache"
        tmpdir = td / "tmp"
        tmpdir.mkdir()
        log = td / "cc.log"
        wrapper = td / "cc-wrapper.sh"
        write_cc_wrapper(wrapper, real_cc, log)

        base_env = os.environ.copy()
        base_env.pop("AEGIR_RUNTIME_DIR", None)
        base_env.pop("AEGIR_RT_LIB", None)
        base_env.pop("AEGIR_STDLIB", None)
        base_env["LANG_CACHE"] = str(cache)
        base_env["TMPDIR"] = str(tmpdir)
        base_env["CC"] = str(wrapper)

        def run(args, env=None, cwd=None, timeout=60):
            e = dict(base_env if env is None else env)
            return subprocess.run(args, cwd=cwd, env=e, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, text=True,
                                  timeout=timeout)

        def env_with(**kw):
            e = dict(base_env)
            for k, v in kw.items():
                if v is None:
                    e.pop(k, None)
                else:
                    e[k] = str(v)
            return e

        def compile_count() -> int:
            if not log.exists():
                return 0
            return sum(1 for line in log.read_text(encoding="utf-8").splitlines()
                       if " -c " in f" {line} ")

        def cache_entries(cdir: pathlib.Path):
            if not cdir.is_dir():
                return [], []
            return sorted(cdir.glob("*.o")), sorted(cdir.glob("*.meta"))

        work = td / "work"
        work.mkdir()
        hello = work / "hello.agr"
        write(hello, 'i32 main() {\n    print_str("native-cache-v1");\n'
                     '    print_nl();\n    return 0;\n}\n')

        # 1. First build populates the cache, compiles, and produces a runnable
        #    executable.
        out1 = td / "out1"
        r = run([LANG, "build", str(hello), "-o", str(out1)])
        check("first_build_ok", r.returncode == 0, r.stderr)
        objs, metas = cache_entries(cache)
        check("first_build_cache_files", len(objs) == 1 and len(metas) == 1,
              f"objs={objs} metas={metas}")
        check("first_build_compiled", compile_count() == 1)
        if out1.is_file():
            rr = subprocess.run([str(out1)], stdout=subprocess.PIPE, text=True)
            mode = stat.S_IMODE(out1.stat().st_mode)
            check("first_build_runs", rr.stdout == "native-cache-v1\n", repr(rr.stdout))
            check("first_build_executable", bool(mode & 0o111), oct(mode))
        else:
            check("first_build_exists", False)

        # 2. Second build hits the cache: no compile, no cache rewrite, identical
        #    binary bytes and behavior.
        obj_path = objs[0] if objs else None
        meta_path = metas[0] if metas else None
        obj_mtime = obj_path.stat().st_mtime_ns if obj_path else 0
        cc_before = compile_count()
        out2 = td / "out2"
        r = run([LANG, "build", str(hello), "-o", str(out2)])
        check("cache_hit_ok", r.returncode == 0, r.stderr)
        check("cache_hit_no_compile", compile_count() == cc_before,
              f"{cc_before} -> {compile_count()}")
        check("cache_hit_not_rewritten",
              obj_path is not None and obj_path.stat().st_mtime_ns == obj_mtime,
              "object mtime changed on hit")
        objs2, metas2 = cache_entries(cache)
        check("cache_hit_single_entry", len(objs2) == 1 and len(metas2) == 1)
        if out1.is_file() and out2.is_file():
            check("cache_hit_identical_binary",
                  sha256_file(out1) == sha256_file(out2))
            rr = subprocess.run([str(out2)], stdout=subprocess.PIPE, text=True)
            check("cache_hit_runs", rr.stdout == "native-cache-v1\n", repr(rr.stdout))
        if meta_path is not None:
            text = meta_path.read_text(encoding="utf-8")
            check("cache_meta_shape",
                  text.startswith("schema=1\nkey=")
                  and f"key={obj_path.stem}\n" in text
                  and "sha256=" in text and "size=" in text, text[:160])

        # 3. -o and default output paths are not part of the key; installation
        #    overwrites atomically, creates parents, and keeps executable mode.
        out_existing = td / "out_existing"
        write(out_existing, "old")
        out_existing.chmod(0o644)
        cc_before = compile_count()
        r = run([LANG, "build", str(hello), "-o", str(out_existing)])
        check("output_overwrite_ok", r.returncode == 0, r.stderr)
        check("output_overwrite_hit", compile_count() == cc_before)
        if out_existing.is_file():
            check("output_overwrite_content",
                  sha256_file(out_existing) == sha256_file(out1)
                  and out_existing.read_text(encoding="utf-8", errors="ignore") != "old")
            check("output_overwrite_exec",
                  bool(stat.S_IMODE(out_existing.stat().st_mode) & 0o111))
        nested = td / "nested" / "dir" / "prog"
        r = run([LANG, "build", str(hello), "-o", str(nested)])
        check("output_parent_dirs", r.returncode == 0 and nested.is_file(),
              r.stderr)
        default_cwd = td / "default_cwd"
        default_cwd.mkdir()
        r = run([LANG, "build", str(hello)], cwd=default_cwd)
        default_out = default_cwd / "build" / "release" / "hello"
        check("default_output_path", r.returncode == 0 and default_out.is_file(),
              r.stderr)
        if default_out.is_file():
            check("default_output_matches", sha256_file(default_out) == sha256_file(out1))

        # 4. Source change invalidates and creates a new cache entry; repeat hits.
        write(hello, 'i32 main() {\n    print_str("native-cache-v2");\n'
                     '    print_nl();\n    return 0;\n}\n')
        cc_before = compile_count()
        out_v2 = td / "out_v2"
        r = run([LANG, "build", str(hello), "-o", str(out_v2)])
        check("source_change_ok", r.returncode == 0, r.stderr)
        check("source_change_recompiled", compile_count() == cc_before + 1,
              f"{cc_before} -> {compile_count()}")
        objs3, metas3 = cache_entries(cache)
        check("source_change_new_key", len(objs3) == 2 and len(metas3) == 2,
              f"objs={objs3}")
        if out_v2.is_file():
            rr = subprocess.run([str(out_v2)], stdout=subprocess.PIPE, text=True)
            check("source_change_output", rr.stdout == "native-cache-v2\n",
                  repr(rr.stdout))
            check("source_change_binary_differs",
                  out1.is_file() and sha256_file(out1) != sha256_file(out_v2))
        cc_before = compile_count()
        out_v2b = td / "out_v2b"
        r = run([LANG, "build", str(hello), "-o", str(out_v2b)])
        check("source_change_hit", r.returncode == 0 and compile_count() == cc_before)
        if out_v2.is_file() and out_v2b.is_file():
            check("source_change_hit_identical",
                  sha256_file(out_v2) == sha256_file(out_v2b))

        # 5. Flag changes (optimization level, trap frames) invalidate.
        cc_before = compile_count()
        out_o0 = td / "out_o0"
        r = run([LANG, "build", "-O0", str(hello), "-o", str(out_o0)])
        check("flags_o0_ok", r.returncode == 0, r.stderr)
        check("flags_o0_recompiled", compile_count() == cc_before + 1)
        objs4, _ = cache_entries(cache)
        check("flags_o0_new_key", len(objs4) == 3, f"objs={objs4}")
        cc_before = compile_count()
        out_tf = td / "out_tf"
        r = run([LANG, "build", "-O2", "--trap-frames", str(hello), "-o", str(out_tf)])
        check("flags_trap_frames_ok", r.returncode == 0, r.stderr)
        check("flags_trap_frames_recompiled", compile_count() == cc_before + 1)
        objs5, _ = cache_entries(cache)
        check("flags_trap_frames_new_key", len(objs5) == 4, f"objs={objs5}")
        cc_before = compile_count()
        r = run([LANG, "build", "-O2", "--trap-frames", str(hello), "-o", str(td / "out_tf2")])
        check("flags_trap_frames_hit", r.returncode == 0 and compile_count() == cc_before)

        # 6. --no-cache neither reads nor writes the cache.
        nc_cache = td / "no_cache_store"
        nc_env = env_with(LANG_CACHE=nc_cache)
        cc_before = compile_count()
        out_nc = td / "out_nc"
        r = run([LANG, "build", "--no-cache", str(hello), "-o", str(out_nc)], env=nc_env)
        check("no_cache_build_ok", r.returncode == 0, r.stderr)
        check("no_cache_compiled", compile_count() == cc_before + 1)
        check("no_cache_not_created", not nc_cache.exists())
        # Populate the cache, then verify --no-cache still compiles and does not
        # rewrite the entry.
        r = run([LANG, "build", str(hello), "-o", str(td / "out_pop")], env=nc_env)
        check("no_cache_populate_ok", r.returncode == 0, r.stderr)
        pop_objs, _ = cache_entries(nc_cache)
        check("no_cache_populated", len(pop_objs) == 1, str(pop_objs))
        pop_mtime = pop_objs[0].stat().st_mtime_ns if pop_objs else 0
        cc_before = compile_count()
        out_nc2 = td / "out_nc2"
        r = run([LANG, "build", "--no-cache", str(hello), "-o", str(out_nc2)], env=nc_env)
        check("no_cache_bypasses_existing", r.returncode == 0
              and compile_count() == cc_before + 1)
        if pop_objs:
            check("no_cache_no_rewrite", pop_objs[0].stat().st_mtime_ns == pop_mtime)
        if out_nc.is_file() and out_nc2.is_file():
            check("no_cache_identical", sha256_file(out_nc) == sha256_file(out_nc2))

        # 7. Corrupt/unreadable/symlinked entries fall back to a fresh compile
        #    and repair the cache.
        corr = td / "corrupt.agr"
        write(corr, 'i32 main() {\n    print_str("corrupt-ok");\n'
                    '    print_nl();\n    return 0;\n}\n')
        corr_cache = td / "corrupt_cache"
        corr_env = env_with(LANG_CACHE=corr_cache)
        r = run([LANG, "build", str(corr), "-o", str(td / "corr1")], env=corr_env)
        check("corrupt_initial_ok", r.returncode == 0, r.stderr)
        c_objs, c_metas = cache_entries(corr_cache)
        check("corrupt_initial_files", len(c_objs) == 1 and len(c_metas) == 1)
        good_hash = sha256_file(c_objs[0]) if c_objs else ""
        if c_objs and c_metas:
            # Flip bytes in the object.
            data = bytearray(c_objs[0].read_bytes())
            data[10] ^= 0xFF
            c_objs[0].write_bytes(bytes(data))
            cc_before = compile_count()
            out_c2 = td / "corr2"
            r = run([LANG, "build", str(corr), "-o", str(out_c2)], env=corr_env)
            check("corrupt_object_recovered", r.returncode == 0
                  and compile_count() == cc_before + 1, r.stderr)
            check("corrupt_object_repaired",
                  c_objs[0].is_file() and sha256_file(c_objs[0]) == good_hash)
            if out_c2.is_file():
                rr = subprocess.run([str(out_c2)], stdout=subprocess.PIPE, text=True)
                check("corrupt_object_output", rr.stdout == "corrupt-ok\n", repr(rr.stdout))
            # Corrupt the metadata.
            c_metas[0].write_text("garbage\n", encoding="utf-8")
            cc_before = compile_count()
            out_c3 = td / "corr3"
            r = run([LANG, "build", str(corr), "-o", str(out_c3)], env=corr_env)
            check("corrupt_meta_recovered", r.returncode == 0
                  and compile_count() == cc_before + 1, r.stderr)
            check("corrupt_meta_repaired",
                  "schema=1\n" in c_metas[0].read_text(encoding="utf-8"))
            # Remove the object while the meta remains.
            c_objs[0].unlink()
            cc_before = compile_count()
            r = run([LANG, "build", str(corr), "-o", str(td / "corr4")], env=corr_env)
            check("missing_object_recovered", r.returncode == 0
                  and compile_count() == cc_before + 1 and c_objs[0].is_file(), r.stderr)
            # Symlinked object must not be followed or accepted.
            victim = td / "victim.bin"
            victim.write_bytes(b"VICTIM")
            c_objs[0].unlink()
            os.symlink(victim, c_objs[0])
            cc_before = compile_count()
            out_c5 = td / "corr5"
            r = run([LANG, "build", str(corr), "-o", str(out_c5)], env=corr_env)
            check("symlink_object_recovered", r.returncode == 0
                  and compile_count() == cc_before + 1
                  and not c_objs[0].is_symlink() and c_objs[0].is_file(), r.stderr)
            check("symlink_object_victim_untouched",
                  victim.read_bytes() == b"VICTIM")
            if out_c5.is_file():
                rr = subprocess.run([str(out_c5)], stdout=subprocess.PIPE, text=True)
                check("symlink_object_output", rr.stdout == "corrupt-ok\n", repr(rr.stdout))
            # Unreadable object (meaningful when not running as root).
            if hasattr(os, "geteuid") and os.geteuid() != 0:
                c_objs[0].chmod(0o000)
                cc_before = compile_count()
                out_c6 = td / "corr6"
                try:
                    r = run([LANG, "build", str(corr), "-o", str(out_c6)], env=corr_env)
                finally:
                    c_objs[0].chmod(0o644)
                check("unreadable_object_recovered", r.returncode == 0
                      and compile_count() == cc_before + 1, r.stderr)

        # 8. Emit modes never consult or populate the cache, even without cc.
        emit_cache = td / "emit_cache"
        emit_env = env_with(LANG_CACHE=emit_cache, CC="/bin/false")
        for mode in ("c", "ir", "header", "proof"):
            o1 = td / f"emit1.{mode}"
            o2 = td / f"emit2.{mode}"
            r1 = run([LANG, "build", f"--emit={mode}", str(hello)], env=emit_env)
            r2 = run([LANG, "build", f"--emit={mode}", str(hello)], env=emit_env)
            check(f"emit_{mode}_ok", r1.returncode == 0 and r2.returncode == 0,
                  r1.stderr + r2.stderr)
            check(f"emit_{mode}_deterministic",
                  r1.stdout == r2.stdout and bool(r1.stdout), r1.stderr)
            check(f"emit_{mode}_no_cache", not emit_cache.exists())

        # 9. Runtime header content is part of the key.
        if librt is not None:
            rt_dir = td / "runtime_headers"
            rt_dir.mkdir()
            shutil.copy2(ROOT / "src/runtime/rt.h", rt_dir / "rt.h")
            rt_cache = td / "rt_cache"
            rt_env = env_with(LANG_CACHE=rt_cache, AEGIR_RUNTIME_DIR=rt_dir,
                              AEGIR_RT_LIB=librt)
            rt_src = td / "rtprog.agr"
            write(rt_src, 'i32 main() {\n    print_str("rt");\n'
                          '    print_nl();\n    return 0;\n}\n')
            cc_before = compile_count()
            r = run([LANG, "build", str(rt_src), "-o", str(td / "rt1")], env=rt_env)
            check("runtime_build_ok", r.returncode == 0, r.stderr)
            check("runtime_first_compiled", compile_count() == cc_before + 1)
            cc_before = compile_count()
            r = run([LANG, "build", str(rt_src), "-o", str(td / "rt2")], env=rt_env)
            check("runtime_hit", r.returncode == 0 and compile_count() == cc_before)
            with (rt_dir / "rt.h").open("a", encoding="utf-8") as f:
                f.write("\n/* cache invalidation test */\n")
            cc_before = compile_count()
            out_rt3 = td / "rt3"
            r = run([LANG, "build", str(rt_src), "-o", str(out_rt3)], env=rt_env)
            check("runtime_header_change_recompiled", r.returncode == 0
                  and compile_count() == cc_before + 1, r.stderr)
            rt_objs, rt_metas = cache_entries(rt_cache)
            check("runtime_header_new_key", len(rt_objs) == 2 and len(rt_metas) == 2,
                  f"objs={rt_objs}")
            if out_rt3.is_file():
                rr = subprocess.run([str(out_rt3)], stdout=subprocess.PIPE, text=True)
                check("runtime_header_output", rr.stdout == "rt\n", repr(rr.stdout))

        # 10. Host compiler identity/version is part of the key.
        ccprobe = td / "ccprobe.sh"
        cclog = td / "ccprobe.log"
        write_cc_wrapper(ccprobe, real_cc, cclog, version_tag="probe-v1")
        probe_cache = td / "probe_cache"
        probe_env = env_with(LANG_CACHE=probe_cache, CC=ccprobe)
        probe_src = td / "probe.agr"
        write(probe_src, 'i32 main() {\n    print_str("probe");\n'
                         '    print_nl();\n    return 0;\n}\n')
        cc_before = compile_count()
        # wrapper logs to cclog, but global compile_count counts base log; derive
        # compile counts from cclog directly for this test.
        r = run([LANG, "build", str(probe_src), "-o", str(td / "probe1")],
                env=probe_env)
        check("cc_identity_build_ok", r.returncode == 0, r.stderr)
        p1 = sum(1 for line in cclog.read_text(encoding="utf-8").splitlines()
                 if " -c " in f" {line} ") if cclog.exists() else 0
        check("cc_identity_first_compiled", p1 == 1, str(p1))
        r = run([LANG, "build", str(probe_src), "-o", str(td / "probe2")],
                env=probe_env)
        p2 = sum(1 for line in cclog.read_text(encoding="utf-8").splitlines()
                 if " -c " in f" {line} ") if cclog.exists() else 0
        check("cc_identity_hit", r.returncode == 0 and p2 == 1, f"{p2} {r.stderr}")
        write_cc_wrapper(ccprobe, real_cc, cclog, version_tag="probe-v2")
        r = run([LANG, "build", str(probe_src), "-o", str(td / "probe3")],
                env=probe_env)
        p3 = sum(1 for line in cclog.read_text(encoding="utf-8").splitlines()
                 if " -c " in f" {line} ") if cclog.exists() else 0
        check("cc_identity_version_recompiled", r.returncode == 0 and p3 == 2,
              f"{p3} {r.stderr}")
        p_objs, _ = cache_entries(probe_cache)
        check("cc_identity_new_key", len(p_objs) == 2, str(p_objs))

        # 11. Debug info remains valid on cache hits: no temp paths, source
        #     locations preserved in trap frames, identical binaries.
        dbg_cache = td / "dbg_cache"
        dbg_tmp = td / "marker-tmp-dir"
        dbg_tmp.mkdir()
        dbg_env = env_with(LANG_CACHE=dbg_cache, TMPDIR=dbg_tmp)
        trap_src = td / "trap.agr"
        write(trap_src, 'i32 inner(i32 z) {\n    return 10 / z;\n}\n\n'
                        'i32 main() {\n    return inner(0);\n}\n')
        dbg1 = td / "dbg1"
        dbg2 = td / "dbg2"
        cc_before = compile_count()
        r1 = run([LANG, "build", "-O0", str(trap_src), "-o", str(dbg1)], env=dbg_env)
        check("debug_first_ok", r1.returncode == 0, r1.stderr)
        check("debug_first_compiled", compile_count() == cc_before + 1)
        cc_before = compile_count()
        r2 = run([LANG, "build", "-O0", str(trap_src), "-o", str(dbg2)], env=dbg_env)
        check("debug_hit_ok", r2.returncode == 0
              and compile_count() == cc_before, r2.stderr)
        if dbg1.is_file() and dbg2.is_file():
            check("debug_hit_identical", sha256_file(dbg1) == sha256_file(dbg2))
            data = dbg1.read_bytes()
            check("debug_no_temp_path", str(dbg_tmp).encode() not in data)
            rr1 = subprocess.run([str(dbg1)], stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, text=True)
            rr2 = subprocess.run([str(dbg2)], stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, text=True)
            check("debug_trap_rc", rr1.returncode == 101 and rr2.returncode == 101)
            check("debug_trap_source_frames",
                  f"  at {trap_src}:2:" in rr1.stderr
                  and "in inner" in rr1.stderr
                  and rr1.stderr == rr2.stderr, rr1.stderr[:200])

        # 12. Concurrent builds sharing one cache are race-safe and deterministic.
        conc_cache = td / "conc_cache"
        conc_env = env_with(LANG_CACHE=conc_cache)
        conc_src = td / "conc.agr"
        write(conc_src, 'i32 main() {\n    print_str("concurrent");\n'
                        '    print_nl();\n    return 0;\n}\n')
        procs = []
        outs = []
        for i in range(6):
            out = td / f"conc{i}"
            outs.append(out)
            procs.append(subprocess.Popen(
                [LANG, "build", str(conc_src), "-o", str(out)],
                env=conc_env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True))
        results = [p.communicate(timeout=60) for p in procs]
        check("concurrent_all_ok", all(p.returncode == 0 for p in procs),
              str([(p.returncode, e) for p, (_, e) in zip(procs, results)])[:300])
        if all(p.returncode == 0 for p in procs):
            hashes = {sha256_file(o) for o in outs if o.is_file()}
            check("concurrent_identical_binaries", len(hashes) == 1, str(hashes))
            run_outs = [subprocess.run([str(o)], stdout=subprocess.PIPE, text=True).stdout
                        for o in outs]
            check("concurrent_runs", all(x == "concurrent\n" for x in run_outs),
                  str(run_outs))
        c_objs2, c_metas2 = cache_entries(conc_cache)
        check("concurrent_single_entry", len(c_objs2) == 1 and len(c_metas2) == 1,
              f"{c_objs2} {c_metas2}")
        check("concurrent_no_temp_leftovers",
              not list(conc_cache.glob("*.tmp.*")) if conc_cache.is_dir() else True)

        # 13. Default cache location is build/<config>/cache under the working
        #     directory and source paths are part of the key (no collisions).
        defcwd = td / "default_cache_cwd"
        defcwd.mkdir()
        def_env = env_with(LANG_CACHE=None)
        r = run([LANG, "build", str(hello), "-o", str(defcwd / "out")],
                env=def_env, cwd=defcwd)
        def_cache = defcwd / "build" / "release" / "cache"
        d_objs, d_metas = cache_entries(def_cache)
        check("default_cache_location", r.returncode == 0
              and len(d_objs) == 1 and len(d_metas) == 1, f"{r.stderr} {d_objs}")
        hello_copy = work / "copy" / "hello.agr"
        write(hello_copy, hello.read_text(encoding="utf-8"))
        cc_before = compile_count()
        r = run([LANG, "build", str(hello_copy), "-o", str(td / "copy_out")])
        check("different_source_path_ok", r.returncode == 0, r.stderr)
        check("different_source_path_new_key", compile_count() == cc_before + 1)
        copy_objs, _ = cache_entries(cache)
        check("different_source_path_entry", len(copy_objs) == 5,
              f"objs={copy_objs}")

        # 14. --lto is opt-in, cached separately, and deterministic on cache
        #     hits (host flags reach the compiler; default path is unaffected).
        lto_cache = td / "lto_cache"
        lto_env = env_with(LANG_CACHE=lto_cache)
        lto1 = td / "lto1"
        lto2 = td / "lto2"
        cc_before = compile_count()
        r = run([LANG, "build", "--lto", str(hello), "-o", str(lto1)], env=lto_env)
        check("lto_build_ok", r.returncode == 0, r.stderr)
        check("lto_compiled", compile_count() == cc_before + 1)
        if lto1.is_file():
            rr = subprocess.run([str(lto1)], stdout=subprocess.PIPE, text=True)
            check("lto_runs", rr.stdout == "native-cache-v2\n", repr(rr.stdout))
        cc_before = compile_count()
        r = run([LANG, "build", "--lto", str(hello), "-o", str(lto2)], env=lto_env)
        check("lto_cache_hit", r.returncode == 0 and compile_count() == cc_before,
              f"{compile_count()} vs {cc_before} {r.stderr}")
        if lto1.is_file() and lto2.is_file():
            check("lto_cache_hit_identical", sha256_file(lto1) == sha256_file(lto2))
        lto_objs, _ = cache_entries(lto_cache)
        check("lto_single_cache_entry", len(lto_objs) == 1, str(lto_objs))
        # The LTO cache key is distinct from the default key.
        multi_cache = td / "multi_cache"
        multi_env = env_with(LANG_CACHE=multi_cache)
        r = run([LANG, "build", str(hello), "-o", str(td / "multi_def")],
                env=multi_env)
        check("multi_default_ok", r.returncode == 0, r.stderr)
        r = run([LANG, "build", "--lto", str(hello), "-o", str(td / "multi_lto")],
                env=multi_env)
        check("multi_lto_ok", r.returncode == 0, r.stderr)
        m_objs, _ = cache_entries(multi_cache)
        check("lto_cache_key_distinct", len(m_objs) == 2, str(m_objs))

        # 15. Optional --backend=llvm tier lowers directly to LLVM IR, builds
        #     through clang, is cached separately, and produces the same
        #     observable behavior.
        if shutil.which("clang") is not None:
            ll_cache = td / "llvm_cache"
            ll_env = env_with(LANG_CACHE=ll_cache)
            ll1 = td / "llvm1"
            ll2 = td / "llvm2"
            r = run([LANG, "build", "--backend=llvm", str(hello), "-o", str(ll1)],
                    env=ll_env)
            check("llvm_backend_build_ok", r.returncode == 0, r.stderr)
            if ll1.is_file():
                rr = subprocess.run([str(ll1)], stdout=subprocess.PIPE, text=True)
                check("llvm_backend_runs", rr.stdout == "native-cache-v2\n",
                      repr(rr.stdout))
            r = run([LANG, "build", "--backend=llvm", str(hello), "-o", str(ll2)],
                    env=ll_env)
            check("llvm_backend_cache_hit_ok", r.returncode == 0, r.stderr)
            if ll1.is_file() and ll2.is_file():
                check("llvm_backend_deterministic",
                      sha256_file(ll1) == sha256_file(ll2))
            ll_objs, _ = cache_entries(ll_cache)
            check("llvm_backend_single_entry", len(ll_objs) == 1, str(ll_objs))
            r = run([LANG, "build", "--backend=llvm", "--lto", str(hello),
                     "-o", str(td / "llvm_lto")], env=ll_env)
            llo_objs, _ = cache_entries(ll_cache)
            check("llvm_lto_build_ok", r.returncode == 0, r.stderr)
            check("llvm_lto_key_distinct", len(llo_objs) == 2, str(llo_objs))

        # 16. PGO --pgo-generate/--pgo-use profile flow, cache isolation, and
        #     deterministic PGO-use artifacts.
        pgo_prof = td / "pgo_profile"
        pgo_prof.mkdir()
        pgo_cache = td / "pgo_cache"
        pgo_env = env_with(LANG_CACHE=pgo_cache)
        pgo_gen_out = td / "pgo_gen"
        cc_before = compile_count()
        r = run([LANG, "build", "--pgo-generate", str(pgo_prof), str(hello),
                 "-o", str(pgo_gen_out)], env=pgo_env)
        check("pgo_generate_build_ok", r.returncode == 0, r.stderr)
        check("pgo_generate_compiled", compile_count() == cc_before + 1)
        if pgo_gen_out.is_file():
            rr = subprocess.run([str(pgo_gen_out)], stdout=subprocess.PIPE, text=True)
            check("pgo_generate_runs", rr.stdout == "native-cache-v2\n",
                  repr(rr.stdout))
        profile = pgo_prof / "gen.gcda"
        check("pgo_profile_created", profile.is_file())
        pgo1 = td / "pgo1"
        pgo2 = td / "pgo2"
        cc_before = compile_count()
        r = run([LANG, "build", "--pgo-use", str(pgo_prof), str(hello),
                 "-o", str(pgo1)], env=pgo_env)
        check("pgo_use_build_ok", r.returncode == 0, r.stderr)
        check("pgo_use_compiled", compile_count() == cc_before + 1)
        if pgo1.is_file():
            rr = subprocess.run([str(pgo1)], stdout=subprocess.PIPE, text=True)
            check("pgo_use_runs", rr.stdout == "native-cache-v2\n", repr(rr.stdout))
        cc_before = compile_count()
        r = run([LANG, "build", "--pgo-use", str(pgo_prof), str(hello),
                 "-o", str(pgo2)], env=pgo_env)
        check("pgo_use_cache_hit", r.returncode == 0 and compile_count() == cc_before,
              f"{compile_count()} vs {cc_before} {r.stderr}")
        if pgo1.is_file() and pgo2.is_file():
            check("pgo_use_cache_hit_identical",
                  sha256_file(pgo1) == sha256_file(pgo2))
        pgo_objs, _ = cache_entries(pgo_cache)
        check("pgo_cache_entries_distinct", len(pgo_objs) == 2, str(pgo_objs))

    print(f"{PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
