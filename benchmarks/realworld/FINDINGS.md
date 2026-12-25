# Findings from the real-world programs

What writing the twelve benchmarks and the three projects in `examples/projects`
showed about Aegir. Each limit was checked with the small program shown, on the
compiler of this commit. Times are user + system CPU time, the best of at least
three runs, on the machine named in `benchmarks/results/realworld.md`, which also has
the full tables.

Entries marked **known** were being worked on elsewhere when this was written.

## Summary

Geometric mean over the twelve programs, relative to C (`cc -O2`):

| | Aegir, C backend | Aegir, native backend | Rust | Go |
|---|---:|---:|---:|---:|
| CPU time | 2.4x | 2.7x | 1.0x | 1.18x |
| Peak memory | 1.5x | 1.5x | 1.1x | 1.93x |
| Compile time | 3.3x | 0.21x | 1.50x | 0.77x |

Since the baseline run (`3.1x` / `27x` CPU, `5.5x` peak memory, `4.3x` / `0.37x`
compile time), `Vec[Struct]`, automatic freeing of recursive boxed types and
heap `str`, `Vec` `Send`/`Share`, native backend optimizations, and split-C
compilation brought `aegir-native` within 1.1x of `aegir-c` (10.3x faster than
before), cut peak memory 3.7x (notably `http` 458.7 MB to 1.7 MB and `logs`
405.5 MB to 53.1 MB), and lowered `aegir-native` compile time to 0.21x C (under
0.07 s for every program). `aegir-c` is now faster than Go on `checksum`,
`json`, and `exchange`, while remaining slower than Rust across the twelve
programs (`1.2x` to `10.1x` C on `aegir-c`, `1.2x` to `8.0x` C on
`aegir-native`). `http` CPU time rose from `0.616 s` to `0.901 s` on `aegir-c`
because heap strings are now retained, released, and freed instead of leaked.
No engine ever printed a wrong result; the one wrong result came from the build
cache and is fixed.

What still blocks ordinary programs most, in order:

1. A struct cannot own a `Vec` that functions change via `&mut d.a` (1), and
   `s.h[0] = v` is `E0344`.
2. Strings cannot be built beyond 65,535 bytes (20).
3. Calls such as `f(s, s.n)` are borrow errors (3), and a value returned in one
   branch counts as moved after it (4).
4. One `throw` adds exception-handling overhead across the program (28).

## Fixed on this branch

Each has a regression test.

| Problem | Before | Now | Test |
|---|---|---|---|
| `aegir run --release b.agr` could run `a.agr` of the same package, because the build cache key had no entry file | wrong program, no message | the entry is in the key; entries outside the package are not cached | `tests/tools/run_pkg_cache_tests.py` |
| A `&mut T` could not be passed where `&T` is expected | `E0306` | accepted as a shared view for the call | `memory/shared_reborrow.agr` |
| `f(s.a, s.b)` and reads through `&S` of `&mut` fields were refused even when both parameters are shared | `E0402`, `E0404` | accepted; writing or mixing `&mut` and `&` is still refused | `memory/shared_view_fields.agr`, three diagnostics tests |
| No way to write a carriage return, so no HTTP | `E0104` | `\r` | `syntax/string_escape_cr.agr` |
| `aegir fmt` wrote `& mut T` for a reference after a comment | changed code | keeps `&mut T` | `tests/tools/run_tool_tests.sh` |
| `aegir test` copied a test elsewhere, so it could not import its package, and it treated every module in a directory as a test | `E0341`, `E0315` | compiled in place; only files with directives or a `_test.agr` name | `tests/tools/run_tool_tests.sh` |
| `aegir test` ignored leading spaces in `// expect:` lines, so `string_format_specifiers.agr` failed there | false failure | compared exactly, like `tests/run-tests.sh` | same |
| `Vec` held only scalars and `str` (item 2) | `E0343` inside `vec.agr` | holds structs, enums, drop types, and nested `Vec`; all 12 `TODO(vec-of-struct)` sites in `benchmarks/realworld` and `examples/projects` upgraded | `tests/conformance/collections/`, `realworld-test`, `run_projects.py` |
| Heap `str` and recursive boxed enums/structs were never freed in native programs (item 19) | 1M strings leaked 64 MB; `http` peaked at 458.7 MB | recursive boxes freed via `drop`; heap `str` freed via hidden atomic refcount; `http` peaks at 1.7 MB (`logs` 53.1 MB) | `memory/recursive_box_free.agr`, `memory/str_heap_free.agr`, `concurrency/str_rc_threads.agr` |
| `Vec` was neither `Send` nor `Share` (item 24) | `E0332` | `impl[T: Send] Send for Vec[T]` and `impl[T: Share] Share for Vec[T]` | `concurrency/vec_moves_to_threads.agr` |
| Native backend code was 27x slower than C (item 29) | 27.3x C geomean (`render` 50.5x C) | 2.66x C geomean (`render` 2.4x C, `script` 8.0x C, `query` 3.2x C) | `make bench-realworld` |
| Split-C compile time grew faster than program size (item 31) | 4.31x C geomean | 3.31x C geomean (`aegir-native` 0.21x C) | `make bench-realworld`, `make bench-strict` |

## Ownership and borrowing

**1. A field cannot be borrowed.** `E0405`. A struct that owns a growable `Vec`
cannot be changed by a function.

```c
struct D { Vec[i32] a; }
i32 main() {
    D d = D { a: vec_new[i32]() };
    vec_push[i32](&mut d.a, 3);      // E0405: invalid borrow target
    return 0;
}
```

Workaround used everywhere: a struct of `&mut Vec` fields, with the vectors declared
one by one in the caller and freed one by one at the end. `marksite` declares nine
for each page, and there is no way to write a `store_new()` that returns a ready
store. Related: `d.a.len = 5` is `E0322`, and `s.h[0] = 5` for an array field is
`E0344`.

**2. `Vec` holds only scalars and `str`** — **fixed** (see table above). All
twelve `TODO(vec-of-struct)` sites in `benchmarks/realworld` and
`examples/projects` now use `Vec[Struct]` directly (and `tinylang` uses
`Vec[Vec[Value]]`).

**3. No two-phase borrows.** All of these are `E0402`:

```c
vec_push[i64](&mut v, vec_len[i64](&v));
f(s, s.n);                 // s is &mut S, n an i64 field
add(s.a, s.b);             // void add(&mut i64 x, &i64 y), different fields
log_push(s, $"at {s.clock}");
```

Each needs a local variable first. The three projects have several dozen of these.

**4. A value moved in a branch that returns counts as moved afterwards.** `E0401`:

```c
V f(bool c) {
    V v = V { a: 1 };
    if (c) {
        return v;
    }
    return V { a: v.a + 1 };   // E0401: use of moved value
}
```

`spec/05-statements.md` says so ("moved if it was moved in either branch"), but the
code after the branch can only run when `v` was not moved. `tinylang` copies values
to get around it.

**5. `d = push(d, i)` in a loop is `E0401`**, although `d` gets a new value in the
same statement. This rules out the value-passing style that would avoid 1.

**6. Recursive enums can only be consumed.** `match (e)` on `&E` is `E0326`, `match
(*e)` is `E0407`. A syntax tree made of enums can be walked once, so `tinylang`,
`query` and `json` use node numbers in vectors.

**7. Nothing can look inside an `Option` or `Result` without consuming it.**
`option_is_some(&o)` is `E0306`; the helpers take the value.

**8. Structs are never `Copy`.** A two-word `Value` or a `Vec3` is moved by `P b = a;`.
Together with 9 it makes vector arithmetic in `render` long.

**9. A temporary cannot be borrowed.** `rd(&mk())` is `E0405`.

**10. `defer vec_free[i64](&mut v);` is `E0357`.** `defer` cannot name a non-Copy
variable, so functions with several exits need a wrapper that frees, or leak.

## Types and expressions

**11. Constructors need their type arguments.** `return Result::Ok(1);` in a function
that returns `Result[i32, str]` is `E0342`; it must be `Result[i32, str]::Ok(1)`.
Generic calls need them too: `vec_push(&mut v, 1)` is `E0342`. They are the
largest source of visual noise.

**12. `?` needs equal success types.** `i32 x = a()?;` in a function returning
`Result[bool, str]` is `E0348`. Only the error type should have to match. In `http`
all parsing steps return `Result[bool, HttpError]` and store results in a struct.

**13. Missing literals.** No hexadecimal integers (`0x10` is `E0202`), no `[0; N]`
(a SHA-256 schedule needs 64 zeros), no `\xNN`, no multi-line or raw strings, no
`f64` constants (`E0352`), no trailing comma in enums, calls or arrays.

**14. No 8-bit integers and no bytes-to-text conversion.** Bytes are `i32` or `u32`
in a `Vec`, 8 bytes each and up to 12 while it grows: 4 million `bool`s peak at
50 MB. `checksum` and `lz` use 11 and 18 times C's memory. Turning decoded bytes into a
`str` needs slices of an alphabet string.

**15. No view of part of a `Vec`.** Slices exist only for arrays, so functions take
the vector, a start and an end.

**16. `match` on integers takes single literals only.** No `1..9`, no named constants,
no `|`. The interpreter loop in `script` is an `if` chain or a `match` with
numbers, and `match` compiles to a chain of comparisons, not a jump table.

**17. `loop { ... }` without `break` is not accepted as the end of a function**
(`E0312`).

**18. All modules share one namespace**, private functions included. Two modules
with a private `list_push` give `E0302`, so helpers carry a module prefix.

## Strings and memory

**19. Strings and boxed enums are never freed in native programs** — **fixed**
(see table above). Recursive boxed enums/structs are freed automatically, and
heap-allocated `str` values carry a hidden atomic refcount. A 3M `$"item-{i}"`
loop now runs in ~12.5 MB RSS (flat) instead of leaking ~275 MB. Peak memory on
`http` fell from 458.7 MB to 1.7 MB and on `logs` from 405.5 MB to 53.1 MB.
There is still no string builder.

**20. Building a string longer than 65,535 bytes is a trap** (`R0013`: "allocation
failed"). `fs_read_file` can return longer ones, but every `$"..."` or
`str_concat` result is limited, so a program cannot assemble a normal output
file in a `str`. `minikv` keeps its log as lines, and `marksite` prints its pages in
pieces.

## Library

**21. `Map` and `Set` search linearly** (`stdlib/collections/map.agr`). They are fine for
tens of keys. `kvstore`, `exchange`, `query` and `minikv` have their own hash tables.
There is no sort, no heap, no byte buffer and no `Vec` indexing.

**22. No mathematics.** No `sqrt`, `sin` or `pow`. Declaring `extern "C" f64
sqrt(f64 x)` does not help: the VM and the reference interpreter stop with `R0005`,
and all three native backends fail to link (`undefined reference to 'sqrt'`), because
none passes `-lm`. `--link` takes only file paths, so it cannot add the library.

**23. No `exit()`**, and no way to list a directory. The exit code must be returned
through `main`.

## Concurrency

**24. `Vec` is neither `Send` nor `Share`** — **fixed** (see table above).
`Vec[T]` now implements `Send` when `T: Send` and `Share` when `T: Share`.
(`render` still has each worker build its own scene because its worker loop was
not rewritten to share one.)

**25. Channels cannot be stored in arrays or vectors** (`E0343`). `pipeline` picks one
of four shards with an `if` chain over struct fields.

**26. `scope { spawn w(); }` is `E0331`**; the handle must be named even when the scope
joins it. `chan_recv` needs a dummy value to write into.

**27. `pipeline` uses 1.5 times the CPU time of C** with a mutex and condition
variables, **and 8 times that of Go**, whose tasks change places without the
kernel.

## Speed

**28. One `throw` slows the whole program.** If any function can throw, every function
call and checked operation in the program does extra work (`rt_frame_enter`,
`rt_set_loc`, `rt_exc_pending`). Adding `if (arg_count() == 9) { throw ...; }` to `main`,
which never runs:

| Program | Without | With | |
|---|---:|---:|---:|
| `json 20000` | 0.390 | 0.482 | +24% |
| `lz 4096` | 0.263 | 0.328 | +25% |
| `roads 500` | 0.180 | 0.238 | +33% |

`script`, `query` and `logs` do use exceptions. `script` is the slowest
program compared with C, at 12 times. Only functions that can reach a `throw`
should pay.

**29. Native backend** — **improved 10.3x** (see table and
`benchmarks/results/realworld.md`). Geometric mean CPU time dropped from 27.3x C
to 2.66x C (`render` 50.5x to 2.4x, `json` 42.2x to 1.6x, `query` 54.9x to 3.2x,
`script` 162.7x to 8.0x).

**30. `Vec` access costs more than the bounds check.** `vec_get` returns an `Option` that
the caller matches, and an element takes 8 bytes. Programs made of small vector
reads (`json`, `lz`, `query`) are 3 to 5 times slower than C on the C backend, while Rust with
bounds checks needs 0.8 to 1.3 times the time of C.

**31. Compile time grows faster than program size** — **improved** (see
`benchmarks/results/realworld.md`). `aegir-c` geometric mean dropped from 4.31x C
to 3.31x C, and `aegir-native` dropped from 0.37x C to 0.21x C. `query` on
`aegir-c` is still 2.11 s (6.6x C) because of C compilation of generated code.

## Tools

**32.** `aegir check` and `aegir test` on a module without `main` report `E0315`; `aegir
lint` accepts it. There are no test functions, only whole programs.

**33.** A test in a `tests/` subdirectory cannot import its package's modules (`E0341`),
so the projects keep `*_test.agr` files beside the modules.

**34.** `aegir run --lto` prints `unknown option '--lto' (did you mean '--lto'?)`.
The reference interpreter does the same for `--help`.

**35.** Lint `W0106` refuses an empty `match` arm, also when nothing has to be done, and
`W0103` makes a discarded `vec_pop` need a named variable.

**36.** `aegir fmt` puts a parameter list with comments between the parameters at
column 0.
