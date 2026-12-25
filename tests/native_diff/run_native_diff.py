#!/usr/bin/env python3
"""Compare random programs across the execution paths.

Every program (see gen_program.py) runs in the VM, through the C backend, and
through the direct machine-code backend for x86-64 and, under QEMU, ARM64.
Output, exit status, and the trap or exception report must be the same. At -O0
and with --trap-frames the reports name every active function and its position,
so the locations of all checks are compared too.

Usage: run_native_diff.py [aegir-binary] [--seeds N] [--start S] [--jobs J]
                          [--arm64] [--keep DIR]

ARM64 needs qemu-aarch64 and an ARM64 C compiler, found as in
tests/native_arm64/run_native_arm64_tests.sh; it is skipped without them.
"""
import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import gen_program  # noqa: E402

TIMEOUT = 120


def run(cmd, **kw):
    try:
        p = subprocess.run(cmd, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=TIMEOUT, check=False, **kw)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return "timeout", b"", b""


class Arm64:
    """Cross toolchain and the runtime built with it."""

    def __init__(self, tmp):
        self.run = (os.environ.get("AEGIR_ARM64_RUN") or
                    shutil.which("qemu-aarch64-static") or
                    shutil.which("qemu-aarch64"))
        cc = os.environ.get("AEGIR_ARM64_CC")
        if not cc and shutil.which("aarch64-linux-gnu-gcc"):
            cc = "aarch64-linux-gnu-gcc"
        if not cc and shutil.which("zig"):
            cc = "zig cc -target aarch64-linux-musl"
        self.cc = cc.split() if cc else None
        self.ok = bool(self.run and self.cc)
        self.objs = []
        if not self.ok:
            return
        src = os.path.join(ROOT, "src")
        for path in (os.path.join(src, "runtime", "rt.c"),
                     os.path.join(ROOT, "tests", "native_arm64",
                                  "ucontext_musl.c")):
            obj = os.path.join(tmp, os.path.basename(path) + ".arm64.o")
            rc, _, err = run(self.cc + [
                "-std=c11", "-O2", "-DNDEBUG", "-D_POSIX_C_SOURCE=200809L",
                "-D_DEFAULT_SOURCE=1", "-I" + src, "-c", path, "-o", obj])
            if rc != 0:
                raise SystemExit("native-diff: cannot build the ARM64 "
                                 "runtime: " + err.decode(errors="replace"))
            self.objs.append(obj)

    def link(self, obj, out):
        for objs in (self.objs, self.objs[:1]):
            rc, _, err = run(self.cc + ["-static", obj] + objs +
                             ["-pthread", "-o", out])
            if rc == 0:
                return None
        return err


def variants(arm64):
    res = [("c -O2", ["--backend=c", "-O2"], False),
           ("x86-64 -O0", ["--backend=native", "-O0"], False),
           ("x86-64 -O2", ["--backend=native", "-O2"], False),
           ("x86-64 frames", ["--backend=native", "-O2", "--trap-frames"],
            False)]
    if arm64:
        res += [("arm64 -O2", ["-O2"], True),
                ("arm64 frames", ["-O2", "--trap-frames"], True)]
    return res


def one(seed, binary, tmp, arm64, keep):
    base = os.path.join(tmp, "s%d" % seed)
    src = base + ".agr"
    with open(src, "w", encoding="utf-8") as f:
        f.write(gen_program.Gen(seed).program())
    problems = []
    rc, out, err = run([binary, "check", src])
    if rc != 0:
        problems.append("rejected: " + (err or out).decode(
            errors="replace").split("\n")[0])
    vm = run([binary, "run", src])
    for name, flags, cross in variants(arm64) if not problems else ():
        exe = "%s.%s" % (base, name.replace(" ", ""))
        if cross:
            rc, obj, err = run([binary, "build", "--target=aarch64-linux",
                                "--emit=obj"] + flags + [src])
            if rc == 0:
                with open(exe + ".o", "wb") as f:
                    f.write(obj)
                err = arm64.link(exe + ".o", exe)
                rc = 0 if err is None else 1
        else:
            rc, _, err = run([binary, "build", "--no-cache"] + flags +
                             [src, "-o", exe])
        if rc != 0:
            problems.append("%s: build failed: %s" % (
                name, (err or b"?").decode(errors="replace")[:400]))
            continue
        got = run([arm64.run, exe] if cross else [exe])
        want = vm
        if ("-O2" in name and vm[2].startswith(b"runtime error[") and
            not vm[2].startswith(b"runtime error[R0015]")):
            # Optimized builds report a trap without its position.
            want = vm[0], vm[1], vm[2].split(b"\n")[0] + b"\n"
        if got != want:
            problems.append("%s: differs: exit %s, expected %s\n%s" % (
                name, got[0], want[0], first_difference(want, got)))
    if problems and keep:
        os.makedirs(keep, exist_ok=True)
        shutil.copy(src, keep)
    for f in os.listdir(tmp):
        if f.startswith("s%d." % seed):
            os.unlink(os.path.join(tmp, f))
    return seed, problems, vm[0]


def first_difference(want, got):
    for a, b in ((want[1], got[1]), (want[2], got[2])):
        la = a.decode(errors="replace").split("\n")
        lb = b.decode(errors="replace").split("\n")
        for i in range(max(len(la), len(lb))):
            x = la[i] if i < len(la) else "<end>"
            y = lb[i] if i < len(lb) else "<end>"
            if x != y:
                return "    line %d: expected %r\n    line %d: got      %r" % (
                    i + 1, x[:160], i + 1, y[:160])
    return ""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("binary", nargs="?", default=os.path.join(
        ROOT, "build", "release", "aegir"))
    ap.add_argument("--seeds", type=int, default=int(
        os.environ.get("NATIVE_DIFF_SEEDS", "24")))
    ap.add_argument("--start", type=int, default=1)
    ap.add_argument("--jobs", type=int,
                    default=max(1, (os.cpu_count() or 2) // 2))
    ap.add_argument("--arm64", action="store_true")
    ap.add_argument("--keep", help="copy failing programs here")
    args = ap.parse_args()
    binary = os.path.abspath(args.binary)
    failed = 0
    trapped = 0
    with tempfile.TemporaryDirectory(prefix="aegir-native-diff.") as tmp:
        arm64 = Arm64(tmp) if args.arm64 else None
        if arm64 is not None and not arm64.ok:
            print("native-diff: ARM64 skipped (needs qemu-aarch64 and an "
                  "ARM64 C compiler)")
            arm64 = None
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for seed, problems, rc in pool.map(
                    lambda s: one(s, binary, tmp, arm64, args.keep),
                    range(args.start, args.start + args.seeds)):
                trapped += rc == 101
                failed += bool(problems)
                for p in problems:
                    print("FAIL native-diff seed=%d %s" % (seed, p),
                          flush=True)
    print("native-diff: %d programs (%d trap), %d failed%s" % (
        args.seeds, trapped, failed, ", with ARM64" if arm64 else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
