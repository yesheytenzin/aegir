# C Tooling: Sanitizers, Analyzers, and Hardening

Use these when building, testing, or auditing C. Adjust to the project's existing build system; do not introduce a second build system.

## Compiler warnings

```sh
cc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wcast-qual \
   -Wstrict-prototypes -Wmissing-prototypes -Wvla -Wformat=2 \
   -Werror=implicit-function-declaration -fno-common ...
```

`-Wconversion` and `-Wcast-qual` are noisy on legacy code; fix or scope them per file rather than disabling globally.

## Sanitizers (debug/test builds)

Address + Undefined (leaks and UB):

```sh
cc -g -O1 -fno-omit-frame-pointer \
   -fsanitize=address,undefined -fno-sanitize-recover=all ...
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 ./prog
```

- `-fno-sanitize-recover=all` makes UB fatal instead of continuing.
- LeakSanitizer is on by default with ASan on Linux.
- `detect_stack_use_after_return=1` catches returns of stack pointers more reliably.
- Integer-specific UBSan: `-fsanitize=integer` (includes unsigned overflow, not just signed; noisy but useful in audits).
- Bounds: `-fsanitize=bounds-strict` with GCC, or `-fsanitize=array-bounds`.

MemorySanitizer (uninitialized reads; Clang only, needs MSan-instrumented libc or careful setup):

```sh
clang -g -O1 -fsanitize=memory -fno-omit-frame-pointer ...
MSAN_OPTIONS=poison_in_malloc=1:exit_code=86 ./prog
```

ThreadSanitizer (races; not combinable with ASan/MSan):

```sh
cc -g -O1 -fsanitize=thread ... && ./prog
```

Valgrind (when sanitizers unavailable or for fd/leak detail):

```sh
valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes ./prog
valgrind --track-fds=yes ./prog
```

## Static analyzers

```sh
clang-tidy src/*.c -- -std=c11 -Iinclude
# enable at least: bugprone-*, clang-analyzer-*, cert-*, misc-*, readability-bounds
cppcheck --enable=warning,style,performance,portability --inconclusive src/
gcc -fanalyzer -Wall -Wextra ...   # GCC interprocedural analyzer; slow but catches double-free, leaks, NULL derefs
```

`-fanalyzer` diagnostics that are true positives should become regression tests, not just fixes.

## Hardening flags (release)

```sh
-O2 -g -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fno-common -Wl,-z,relro,-z,now
# optional, stronger:
-fstack-clash-protection -fcf-protection=full -Wl,-z,noexecstack -Wl,--as-needed
```

- `_FORTIFY_SOURCE` needs optimization enabled (`-O1` or higher).
- `-fno-common` turns tentative-definition duplicate symbols into link errors.
- For PIE, the toolchain usually defaults to it; verify with `file` / `readelf -h`.

## Fuzzing

libFuzzer with Clang (parsers, network/file input paths):

```c
// fuzz_parse.c
#include "parser.h"
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    parse(data, size);   // must be safe on any byte input
    return 0;
}
```

```sh
clang -g -O1 -fsanitize=fuzzer,address,undefined fuzz_parse.c parser.c -o fuzz_parse
./fuzz_parse corpus/ -max_len=65536
```

AFL++ alternative: build with `afl-clang-fast`, run `afl-fuzz -i corpus -o out -- ./prog @@`.

- Every fuzzer crash (ASan/UBSan report, timeout, OOM) becomes a regression test in the normal test suite.
- Keep the fuzz corpus in the repo or a tracked archive; add `-runs=100000`/short smoke runs to CI.

## Useful compile-time checks

- `_Static_assert` for struct sizes, constant expressions, and invariants.
- `__builtin_add_overflow` / `__builtin_mul_overflow` (GCC/Clang) for checked arithmetic:

```c
size_t bytes;
if (__builtin_mul_overflow(count, sizeof(*items), &bytes)) return -1;
```

- `__attribute__((cleanup(fn)))` for scoped cleanup, or `goto cleanup` for portability.
- Never use `__attribute__((packed))` on structs that are accessed by pointer unless unaligned access is proven safe.
