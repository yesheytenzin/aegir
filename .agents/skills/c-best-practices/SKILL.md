---
name: c-best-practices
description: Write, review, and harden C code for memory safety and correctness. Use when writing or editing C sources/headers, choosing compiler and sanitizer flags, handling strings, buffers, allocations, ownership, integer arithmetic, or auditing C code for undefined behavior and vulnerabilities.
license: MIT
---

# C Best Practices and Memory Safety

Default to safe, boring, explicit C. Every line should be auditable by a reader who assumes the input is hostile. Prefer C11 (with C17/C23 where the toolchain agrees), `-Wall -Wextra -Wpedantic`, and treat every warning as a bug.

When reviewing or writing C, apply the rules below in order. `references/checklist.md` is the review pass to run before calling any C change done.

## Hard rules (never violate)

1. **No undefined behavior, ever.** Signed integer overflow, shifting by an invalid amount, out-of-bounds access, NULL dereference, uninitialized reads, strict-aliasing violations, and data races are bugs even when they "seem to work".
2. **Every allocation has one clear owner.** Return ownership from functions by name (`*_new`, `*_create`, `*_clone`) and pass a non-owning pointer otherwise. Free with one function, in one place.
3. **Check every allocation, I/O, and parse result.** `malloc` returning NULL, `snprintf` returning `< 0`, short reads/writes, and `errno` after failed libc calls are all real paths. Handle or propagate them; never ignore.
4. **No unbounded or unchecked copies.** Never use `gets`, `strcpy`, `strcat`, `sprintf`, `vsprintf`, `strncat` without exact size accounting, or `alloca` on untrusted sizes. Use `snprintf` with `sizeof`, or explicit `memcpy` after a bounds check.
5. **Strings carry an explicit length.** Pass `(const char *s, size_t len)` rather than assuming NUL termination, or document that the buffer is NUL-terminated and verify it. Do not call `strlen` on input you have not bounded.
6. **Size arithmetic is checked before allocation and before indexing.** Use checked add/mul (`__builtin_add_overflow`, or helpers) for `n * sizeof(T)` and `off + len <= cap`.
7. **Zero is a valid length and empty input is valid input.** Validate `n == 0` paths; do not dereference a pointer that may be NULL when `len == 0` (make helper functions accept `(NULL, 0)`).
8. **Initialize state.** `calloc` or `= {0}` for structs; never read a field that may not have been written. Set pointers to NULL after `free` where they can outlive the free.
9. **No pointer arithmetic on freed or `NULL` pointers.** Do not form `p + n` on NULL (even when `n == 0` is fine in one past the end rules — avoid forming it), and never use a pointer after its storage ends.
10. **Deterministic cleanup.** Use one cleanup path (`goto cleanup;` with reverse-order frees, or a cleanup attribute if the project uses it). No early returns between a resource acquisition and its release without releasing it.

## Project layout and build

- Enable hardening in builds: `-O2 -g -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fno-common -Werror=implicit-function-declaration`, and link `-Wl,-z,relro,-z,now`. ASan/UBSan in debug; `-fsanitize=address,undefined` is the default test config.
- Keep headers self-contained (include what they use), include guards, `static` for internal linkage, and `const` on all read-only pointers.
- Compile with `-std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wcast-qual -Wstrict-prototypes -Wmissing-prototypes -Wvla -Wformat=2`. Warnings are errors in CI.
- Never disable a warning globally to silence one line; fix the code or scope the suppression with a comment explaining why.
- Prefer `uint8_t`/`size_t` for byte buffers and lengths; use `ptrdiff_t` for pointer differences.

## Memory safety patterns

- **Bounded copy helper**: if the project lacks one, write a small helper that takes destination capacity and returns whether truncation happened; never lose track of "needed vs. fit".
- **Checked allocation**: wrap `malloc`/`realloc` in a helper that handles `n == 0` (`malloc(0)` is implementation-defined) and `overflow` on `n * size`.
- **Realloc trap**: `realloc` failure leaves the original pointer valid. Always assign to a temporary: `T *tmp = realloc(p, n); if (!tmp) return -1; p = tmp;`.
- **Ownership APIs**: document ownership in the header comment (`/* takes ownership of buf */`, `/* returns owned buffer, caller frees */`). Keep borrowed pointers clearly named (`const`) and never store a borrowed pointer whose lifetime the caller controls without an explicit contract.
- **Flexible array members**: allocate with checked `sizeof(*p) + n * sizeof(p->data[0])`; do not use `sizeof(*p)` for the copy size unless the intent is to include elements.
- **Untrusted lengths**: parse with `strtoul`/`sscanf` checking `errno`, end pointer, and range; never trust a length, count, or offset from input until validated against the actual buffer.
- **Integer conversions**: bounds-check before narrowing (`uint64_t` → `size_t`/`int`). Do not rely on implicit conversion; `(unsigned)` negation bugs are classic (`-1` as `size_t` = huge).
- **Memory APIs**: `memcpy` with non-overlapping ranges; `memmove` when they may overlap. Never pass `NULL` with length 0 to `memcpy`/`memcmp` — that is UB even when 0.
- **Alignment**: do not cast arbitrary byte buffers to struct pointers. Use `memcpy` to/from a properly typed local, or `aligned_alloc` with a checked size.

## Resource handling

- Pair every `open`/`fopen`/`socket`/`pipe`/`malloc` with its release on **every** path, including error paths. Error paths are where leaks happen.
- Handle `EINTR` on blocking syscalls (`read`, `write`, `close` retry semantics on Linux vary — retry reads/writes on `EINTR`; do not retry `close` blindly).
- Check partial writes in a loop; a single `write()` may write fewer bytes than requested.
- Close both ends of a failed `pipe`/`socketpair`; never leak an fd when `dup`/`fdopen` fails.
- No `system()` or `popen()` with user-influenced strings. Use `exec*` with an explicit argv, and never pass user input to a shell.

## Concurrency and lifetime

- Shared mutable state requires a documented lock or atomic discipline. Prefer atomics for counters/flags, mutexes for structs, and immutable-after-init data otherwise.
- Do not hold locks across blocking I/O, callbacks into user code, or `free`.
- Free memory only after the last reader can no longer observe it (join threads, clear callbacks, cancel timers).

## Testing and verification

- Run tests under ASan+UBSan and, where feasible, MSan and TSan separately (they do not combine). Add valgrind for leak/fd checks if available.
- Include adversarial tests: empty input, max sizes, `SIZE_MAX`/`-1`, truncated records, embedded NULs, invalid UTF-8, overlapping buffers, malloc-failure injection where the harness supports it.
- Fuzz any parser or network/file input path with libFuzzer or AFL++ when available; every crash/UB found becomes a regression test.
- Run `clang-tidy` (bugprone-*, clang-analyzer-*, cert-*) and `cppcheck` when available; see `references/tooling.md` for the recommended checks.

## Review pass

Before finishing any C change, read `references/checklist.md` and walk it line by line. If a rule cannot be met, state the invariant and why the exception is safe in a comment next to the code. Refer to `references/tooling.md` for sanitizer/analyzer commands when the task involves building, testing, or auditing.
