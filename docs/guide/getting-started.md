# Getting started with Aegir M5

By the end of this guide you can build the M5 compiler, run and check `.agr`
programs, and write small programs using variables, types, control flow,
functions, and the built-in print functions.

This guide applies to Aegir `0.6.0-m5` (M5). The [normative
specification](../../spec/00-overview.md) is the source of truth; the
[language reference](../reference/language.md) has the complete rules.

## Prerequisites

- A C toolchain and `make` to build the compiler. The repository `Makefile` is
  the single build entry point.
- No package manifest, configuration file, or external dependency is needed to
  compile an M1 program.

## Build the compiler

From the repository root:

```sh
make
```

This builds the compiler at `build/release/aegir`. Confirm the version and
inspect the available commands:

```sh
build/release/aegir version
build/release/aegir --help
```

`aegir version` prints:

```text
aegir 0.6.0-m5
```

M5 offers `aegir run <file.agr>` (VM or `--release` native), `aegir build <file.agr>`
`aegir check <file.agr>`, `aegir version`, and `aegir --help`. See the [CLI
reference](../reference/cli.md).

## Hello, world

Create a file named `hello.agr` containing one function, `main`:

```agr
i32 main() {
    print_str("hello, world");
    print_nl();
    // expect: hello, world
    return 0;
}
```

Run it:

```sh
build/release/aegir run hello.agr
```

Expected output:

```text
hello, world
```

The program exits with code `0` because `main` returned `0`. Every statement
ends with a semicolon (`;`), braces delimit blocks, and newlines are ordinary
whitespace: there is no automatic semicolon insertion and no `:=` binding
syntax. The entry point must be exactly `i32 main()` with no parameters.

To check a program without executing it, use:

```sh
build/release/aegir check hello.agr
```

On success `aegir check` prints nothing and exits `0`.

## Variables and types

M2 has built-in types (`void`, `bool`, `i32`, `i64`, `u32`, `u64`,
`str`) plus user-defined structs and enums and shared/mutable references
(parameters, lexically scoped locals, and non-escaping returns).
Every local declaration has the form `Type name = expression;`; the type is
required and the initializer is mandatory.

```agr
i32 main() {
    i32 count = 3;
    i64 big = 9000000000;
    u32 mask = 4294967295;
    bool ready = true;
    str label = "items";

    print_str(label);
    print_str(": ");
    print_i32(count);
    print_str(" ");
    print_i64(big);
    print_str(" ");
    print_u32(mask);
    print_str(" ");
    print_bool(ready);
    print_nl();
    return 0;
}
```

Expected output:

```text
items: 3 9000000000 4294967295 true
```

Important type rules:

- There are no implicit conversions. `i32` and `i64` are distinct types, and
  `bool` is not an integer.
- Integer literals have no intrinsic type; they take their type from context
  (`big` above makes `9000000000` an `i64`). A literal outside the contextual
  type's range is a compile error (`E0317`).
- `-` directly applied to an integer literal folds into a negative literal, so
  `-2147483648` is a valid `i32` value.
- There is no truthiness: conditions must have type `bool`.
- `str` values are immutable byte sequences. M2 still has no string
  concatenation, comparison, indexing, or length operation.
- Explicit casts use `value as Type` between integer types or from `bool` to an
  integer; see the M1/M2 tour below.
- `void` is valid only as a function return type; a local, parameter, field,
  or payload cannot have type `void`.

## Control flow

`if`, `while`, and `do ... while` require a parenthesized `bool` condition.
Braces introduce a new scope, and a local declaration is allowed only directly
inside a block (not as the unbraced body of an `if`, `while`, `for`, or
`loop`).

```agr
i32 main() {
    i32 sum = 0;
    i32 n = 1;

    while (n <= 5) {
        if (n == 3) {
            n = n + 1;
            continue;
        }
        sum = sum + n;
        n = n + 1;
    }

    if (sum == 12) {
        print_str("sum is 12\n");
    } else {
        print_str("unexpected\n");
    }
    return 0;
}
```

Expected output:

```text
sum is 12
```

- `while` is a pre-test loop: the condition is evaluated before each
  iteration, including after `continue`.
- `loop { ... }` repeats forever until `break`/`return`; `do { ... } while
  (cond);` runs its block at least once and then checks the condition
  (body-local names are not visible in the condition).
- `break;` exits the innermost enclosing loop; `continue;` jumps to its
  next-iteration point (the condition of `while`/`do`, the `step` of `for`, or
  the top of `loop`). Using either outside a loop is a compile error (`E0309`).
- Prefix any loop with `name:` and write `break name;`/`continue name;` to
  target an enclosing labeled loop; duplicate/conflicting/unknown/ambiguous
  labels report `E0354`.
- `goto label;` jumps within the same function to `label: statement` (general
  statement labels; loop labels are also `goto` targets). Jumps may target the
  same or an enclosing scope (exiting scopes run `defer`/drop cleanup), but
  entering a nested scope or bypassing/re-entering a direct local, constant,
  or `defer` declaration is `E0361`; `goto` inside a deferred body is `E0357`
  and backward `goto` cycles reject moving outer non-Copy values (`E0401`).
- `while` and `for` loops may carry `invariant expr;`/`decreases expr;`
  clauses after the header; failures trap `R0008`/`R0009`. `defer stmt;` (or
  `defer { ... }`) is a direct block item whose body runs when the enclosing
  block exits, in reverse registration order interleaved with destructors;
  invalid placement, control transfer out of the deferred body, and non-Copy
  outer references report `E0357`.
- `else` binds to the nearest unmatched `if`. Use braces when associating an
  `else` with an outer `if`.
- Assignment is a statement (`x = expression;`), not an expression; compound
  assignment (`x += value;`, `-=`, `*=`, `/=`, `%=`) is available for integer
  targets. There is no `++` or `--`.

## Functions

Top-level function declarations have the form
`ReturnType name(ParamType param, ...) { ... }`. Functions may call functions
defined later in the same file, and recursion is allowed.

```agr
i32 is_even(i32 n) {
    if (n == 0) {
        return 1;
    }
    return is_odd(n - 1);
}

i32 is_odd(i32 n) {
    if (n == 0) {
        return 0;
    }
    return is_even(n - 1);
}

i32 main() {
    print_bool(is_even(10) == 1);
    print_nl();
    return 0;
}
```

Expected output:

```text
true
```

- Parameters are passed by value and are mutable local variables inside the
  function.
- A non-`void` function must guarantee a `return` on every structural path
  (`E0312` otherwise). An `if` guarantees return only if both branches do; a
  `while`, `for`, `loop`, or `do ... while` never guarantees return, even
  `while (true)` or `loop { return 1; }`.
- A `void` function may use `return;` for an early exit and may fall off the
  end of its body.
- Function names are not values: pass arguments and call the function instead
  of referring to its name as a variable.

The built-in functions (print and concurrency primitives) are predeclared in every file; the print builtins are:

| Builtin | Signature | Output |
|---|---|---|
| `print_i32` | `(i32) -> void` | decimal signed value |
| `print_i64` | `(i64) -> void` | decimal signed value |
| `print_u32` | `(u32) -> void` | decimal unsigned value |
| `print_u64` | `(u64) -> void` | decimal unsigned value |
| `print_str` | `(str) -> void` | exact string bytes |
| `print_bool` | `(bool) -> void` | `true` or `false` |
| `print_nl` | `() -> void` | one LF byte |

Only `print_nl` writes a newline; the other builtins add no trailing newline.

## Errors and traps

Compile errors are reported as one three-line diagnostic on standard error and
exit with code `1`. For example, this program (`bad.agr`) initializes an
`i32` with a `bool`:

```agr,expect_error=E0304
i32 main() {
    i32 x = true;
    return 0;
}
```

`build/release/aegir check bad.agr` writes to stderr:

```text
bad.agr:2:13: error[E0304]: type mismatch in initializer
      i32 x = true;
              ^
```

The location is 1-based line and 1-based **byte** column. The first line is
`<path>:<line>:<col>: error[E####]: <message>`; the next line repeats the
source line; the caret marks the first byte of the reported span. The first
compile error only is reported, in phase order: lexing, then parsing, then
semantic checking. Every code has an entry with a fix in the [error
reference](../reference/errors.md).

Well-typed programs never have undefined behavior. Defined runtime failures
are **traps**: they flush standard output, write exactly one line such as

```text
runtime error[R0001]: division by zero
```

to standard error, and exit with code `101`. For example:

```agr,expect_exit=101
i32 main() {
    i32 a = 7;
    i32 b = 0;
    return a / b;
}
```

Expected stderr:

```text
runtime error[R0001]: division by zero
```

- `R0001`: integer division or modulo by zero (`division by zero` for `/`,
  `modulo by zero` for `%`).
- `R0002`: signed `i32`/`i64` overflow in `+`, `-`, `*`, unary `-`, or
  `min / -1` / `min % -1` (`integer overflow`). Unsigned arithmetic wraps and
  never traps.
- `R0003`: call depth limit exceeded (at most 1024 active user-function calls,
  including `main` as activation 1).
- `R0000`: internal VM error (malformed bytecode or an internal invariant
  failure; a conforming compiler never produces bytecode that triggers it).

A normal run exits with `main`'s returned `i32` masked to its low 8 bits:
`return 0;` exits 0, `return 42;` exits 42, `return 256;` exits 0, and
`return -1;` exits 255. CLI usage errors exit `2` and print `aegir: error:
<message>` plus a usage line to stderr.

## M1 types, matching, casts, and borrows

M1 adds structs (flat Copy scalar fields), enums (Copy scalar payloads),
exhaustive `match`, explicit `as` casts, and checked moves/borrows with
references (parameters, lexical locals, and non-escaping returns). Structs and enums are move-only values; locals and
parameters stay mutable as in M0, and `mut` appears only in `&mut`.

```agr
struct Point {
    i32 x;
    i32 y;
}

enum Shape {
    Dot,
    Line(i32),
    Rect(i32, i32)
}

i32 area(Shape s) {
    match (s) {
        Shape::Dot => { return 0; }
        Shape::Line(n) => { return n; }
        Shape::Rect(w, h) => { return w * h; }
    }
}

void bump(&mut Point p) {
    p.x = p.x + 1;
}

i32 main() {
    Point p = Point { y: 2, x: 40 };
    bump(&mut p);
    print_i32(p.x + p.y);
    print_nl();
    Shape s = Shape::Rect(6, 7);
    print_i32(area(s));
    print_nl();
    u32 mask = -1 as u32;
    print_u32(mask);
    print_nl();
    return 0;
}
```

Expected output:

```text
43
42
4294967295
```

- Struct literal fields may be written in any order and are evaluated in
  source order; all fields are required (missing field `E0321`, unknown field
  `E0320`). Field access/assignment uses `.` and auto-derefs a reference to a
  struct (`r.x`).
- Enums are constructed with `Enum::Variant` / `Enum::Variant(args)`. `match`
  matches enum, bool, or integer values with enum variant payload bindings,
  wildcard `_`, bool/integer literal patterns, and optional `if` guards; a
  directly-named local scrutinee is shared-borrowed and not moved. Statement
  arms have no commas between them; match expressions use comma-separated
  expression arms. Guarded arms do not count for exhaustiveness, duplicate or
  incompatible arms are `E0326`, incomplete coverage is `E0325`, and
  match-expression arm type mismatches are `E0356`. See
  `spec/03-types.md` §03.9 and `spec/05-statements.md` §05.12.
- `as` casts are total bit extend/truncate conversions (`-1 as u32` is
  `4294967295`); invalid source/target types are `E0324`.
- A parameter, lexically scoped local, struct field, enum payload, fixed
  array element (`&T[N]`/`&mut T[N]`), or generic argument can be `&T`
  (read-only) or `&mut T` (unique mutation), and functions may return
  `&T`/`&mut T` or reference-containing aggregates when results derive from
  reference parameters/external places. Pass `&x`/`&mut x` at calls or as
  reference-local initializers; write through `&mut` with `*r = v`,
  `r.field = v`, or reference field paths. Shared borrows forbid
  mutation/move (`E0402`/`E0403`/`E0404`); a reference binding cannot be
  assigned (`E0406`); reference locals keep their borrow until the enclosing
  block ends; mutable references cannot be copied (`E0402`) but can be
  consumed into stored fields and reborrowed; escaping returns/stores and
  unprovable reference initializers are `E0408`; drop-managed structs cannot
  contain references (`E0349`); reference-containing aggregates are not Send
  (`E0332`); references remain `E0327` only in casts, constants/globals, and
  explicit slot builtin type arguments.
- Using a struct/enum variable by value moves it; reusing it before assignment
  is `E0401`. Assigning a new value reinitializes it. Moving an outer non-Copy
  variable inside a loop (`while`/`for`/`loop`/`do`) is rejected (`E0401`);
  inner body locals are
  fresh per iteration. Inside an `if`/`match`, a variable moved in any branch
  is considered moved after it.
- Run `make spec-check` (with the built compiler) to verify the feature matrix,
  grammar coverage, diagnostic registry/docs anchors, and simplicity budgets.

## Next

- [Language reference](../reference/language.md) — complete lexical, grammar,
  type, expression, statement, limit, and builtin rules.
- [CLI reference](../reference/cli.md) — exact commands, streams, and exit
  codes.
- [Error reference](../reference/errors.md) — every diagnostic and trap with a
  fix.
- [Compiler pipeline](../internals/pipeline.md) — how M2 compiles and runs a
  program.
- [Migration notes](migration/0.2.0-m1.md) — M0 to M1 changes.
- [Guide chapters](README.md) — modules, stdlib, collections/errors, and tools.
- [Migration notes 0.5.0-m4](migration/0.5.0-m4.md) — M3 to M4 changes.
- [Migration notes 0.6.0-m5](migration/0.6.0-m5.md) — M4 to M5 deprecations, fixes, and self-hosting.
- [Migration notes 0.4.0-m3](migration/0.4.0-m3.md) — M2 to M3 changes.
- [Normative specification](../../spec/00-overview.md) — the authority for all
  M2 behavior.

## M2: native builds, FFI, and concurrency

Build a native executable (plain C11 emitted from verified bytecode, compiled
by `cc -O2` and linked with `librt`):

```sh
build/release/aegir build hello.agr -o hello_native
./hello_native
build/release/aegir run --release hello.agr
```

Inspect deterministic IR or generated C without invoking `cc`:

```sh
build/release/aegir build --emit=ir hello.agr
build/release/aegir build --emit=c hello.agr
```

FFI uses `extern "C"` declarations covering scalars, flat structs, pointers,
references, slices, `str`/C strings, callbacks, and ownership helpers under
the `unchecked` boundary (native links the symbol; the VM
and reference interpreter trap `R0005` if an extern call executes):

```agr
extern "C" i32 abs(i32 x);
i32 main() {
    print_i32(abs(-5));
    print_nl();
    // expect-exit: 101
    // expect-stderr: runtime error[R0005]: external call unavailable in VM
    return 0;
}
```

Concurrency uses 1:1 OS threads, channels, mutexes, and sequential-consistency
atomics. A typical producer/consumer pattern:

```agr
void producer(chan c, i32 n) {
    i32 i = 1;
    while (i <= n) {
        chan_send(c, i as i64);
        i = i + 1;
    }
    chan_close(c);
}

i32 main() {
    chan c = chan_create(2);
    Thread t = spawn producer(c, 100);
    i64 sum = 0;
    i64 v = 0;
    while (chan_recv(c, &mut v)) {
        sum = sum + v;
    }
    join(t);
    print_i64(sum);
    print_nl();
    // expect: 5050
    return 0;
}
```

Expected output: `5050`.

Testing gates:

```sh
make spec-check
make unit
make test              # VM + reference + native parity, FFI, goldens, properties
make fuzz              # libFuzzer smoke (clang)
make tsan-test         # concurrency under ThreadSanitizer
make bench             # release runtime vs C/Rust baselines + compile budgets
```

## Contracts and verification (M3)

Attach pure contract clauses to functions and loops and run the verification
gate:

```sh
build/release/aegir verify examples/tour/m3_tour.agr --list
build/release/aegir run examples/tour/m3_tour.agr
```

Runtime contract violations trap `R0006`–`R0009` with source-located stack
frames; see [`spec/contracts.md`](../../spec/contracts.md) and
[`docs/reference/cli.md`](../reference/cli.md).
