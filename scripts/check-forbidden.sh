#!/bin/sh
# Static security check: compiler/runtime must never use system(), popen(),
# gets(), unbounded string copies, or shell exec variants. Subprocesses use
# fork/execvp with explicit argv arrays.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ ! -d "$ROOT/src" ]; then
    echo "check-forbidden: missing src/" >&2
    exit 2
fi
bad=0
if grep -RInE --include='*.c' --include='*.h' '\b(system|popen|gets|strcpy|strcat|execl|execlp|execle|execv|execve|wordexp)\s*\(' "$ROOT/src"; then
    echo "check-forbidden: forbidden call found in src/" >&2
    bad=1
fi
if ! grep -RIn --include='*.c' --include='*.h' 'execvp' "$ROOT/src" >/dev/null 2>&1; then
    echo "check-forbidden: expected fork/execvp in native driver" >&2
    bad=1
fi
if grep -RInE --include='*.c' --include='*.h' '(/bin/)?sh -c|popen|system\(' "$ROOT/src"; then
    echo "check-forbidden: shell interpolation pattern found in src/" >&2
    bad=1
fi
if [ "$bad" -ne 0 ]; then
    exit 1
fi
echo "check-forbidden: OK"
