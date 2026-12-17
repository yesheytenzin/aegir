# C Memory-Safety Review Checklist

Run this pass on every C change. Mark each item: pass, fixed, or explicitly justified.

## Buffers and strings

- [ ] No `gets`, `strcpy`, `strcat`, `sprintf`, `vsprintf`, `scanf("%s")`, or unbounded `strncat`.
- [ ] Every `snprintf` result is checked for `< 0`, and truncation is handled deliberately.
- [ ] String lengths are explicit (`(s, len)`) or NUL termination is guaranteed and bounded.
- [ ] No `strlen`/`strdup` on untrusted or unterminated buffers.
- [ ] Writes to fixed buffers prove `index < capacity` before writing; off-by-one (capacity vs. capacity - 1) checked.
- [ ] Helpers accept `(NULL, 0)` or callers guarantee non-NULL; no `memcpy(NULL, ..., 0)` UB.

## Memory and ownership

- [ ] Every allocation is checked for NULL.
- [ ] `malloc(0)` behavior is handled (allocate 1 or return safely).
- [ ] `realloc` assigned through a temporary; failure path preserves the original pointer.
- [ ] Allocation size arithmetic (`n * sizeof(T)`, `a + b`) uses overflow checks.
- [ ] Ownership of every pointer is documented or obvious from the call site.
- [ ] Same allocator/free pair throughout; nothing is freed twice or used after free.
- [ ] Pointers freed in error paths equal those freed in success paths (one cleanup block or traced per path).
- [ ] No dangling pointers stored in structs or globals after free.
- [ ] Structs zero-initialized before use or before free.
- [ ] `free(NULL)` is safe; `free` on non-heap or interior pointers is not done.

## Integers and conversion

- [ ] No signed overflow (`a + b`, `a * b`, `-INT_MIN`).
- [ ] No shifting by `>= width` or negative shift; unsigned shifts used for bit manipulation.
- [ ] Implicit narrowing (`size_t` → `int`, `int` → `uint8_t`, etc.) is range-checked.
- [ ] Unsigned subtraction underflow checked (`if (a < b) ...; a - b`).
- [ ] Parsing validates `errno`, end pointer, and range; counts/offsets validated against real buffer size before use.

## Types, alignment, and UB

- [ ] No casting arbitrary byte buffers to typed pointers without alignment/aliasing justification; use `memcpy`.
- [ ] No strict-aliasing violations (access through incompatible pointer types).
- [ ] No uninitialized variables read; memory from `malloc` is fully written before read.
- [ ] No out-of-bounds array access, including one-past-end checks (`i <= n` on array of size `n` is wrong).
- [ ] No VLA sized by untrusted or large input.
- [ ] No pointer arithmetic that leaves the object's array bounds.
- [ ] `switch` on enums has a `default` or handles all values; no fallthrough without a comment.

## Resources and syscalls

- [ ] Every `open`/`fopen`/`socket`/`pipe`/`dup` has a matching close on all paths.
- [ ] Failed calls do not leak half-acquired resources (e.g., `fdopen` failure closes fd).
- [ ] Blocking reads/writes loop on `EINTR` and partial I/O.
- [ ] `errno` checked only immediately after the failed call; saved if needed later.
- [ ] No `system`/`popen` with user-controlled strings; `exec*` used with explicit argv.
- [ ] Paths/commands from input are validated; no shell metacharacter injection.
- [ ] File sizes from `stat`/headers are validated before allocation.

## Concurrency

- [ ] Shared mutable state has a clear lock/atomic discipline.
- [ ] No lock held across blocking I/O, `free`, or callbacks into user code.
- [ ] No data race on flags/counters (atomics or mutex, not plain `int`).
- [ ] Objects are not freed while another thread can still access them (join/latch/callback removal first).

## Build and tests

- [ ] Compiles clean under `-Wall -Wextra -Wpedantic` (and project's extra warnings) with no new suppressions.
- [ ] Tests pass under `-fsanitize=address,undefined`.
- [ ] Adversarial cases covered: empty input, max size, `SIZE_MAX`/`-1`, truncated data, NUL bytes in input.
- [ ] Any UB/crash found has a regression test.
- [ ] Fuzzing considered for parsers and any file/network input path.
