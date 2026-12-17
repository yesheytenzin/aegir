# Getting started with Aegir M0

By the end of this guide you can build the M0 compiler, run and check `.agr`
programs, and write small programs using variables, types, control flow,
functions, and the built-in print functions.

This guide applies to Aegir `0.1.0-m0` (M0). The [normative
specification](../../spec/00-overview.md) is the source of truth; the
[language reference](../reference/language.md) has the complete rules.

## Prerequisites

- A C toolchain and `make` to build the compiler. The repository `Makefile` is
  the single build entry point.
- No package manifest, configuration file, or external dependency is needed to
  compile an M0 program.

## Build the compiler

From the repository root:

```sh
make
```

This builds the compiler at `build/release/lang`. Confirm the version and
inspect the available commands:

```sh
build/release/lang version
build/release/lang --help
```

`lang version` prints:

```text
aegir 0.1.0-m0
```

M0 has exactly four CLI operations: `lang run <file.agr>`,
`lang check <file.agr>`, `lang version`, and `lang --help`. See the [CLI
reference](../reference/cli.md).

## Hello, world

Create a file named `hello.agr` containing one function, `main`:

```agr
i32 main() {
    print_str("hello, world");
    print_nl();
    return 0;
}
```

Run it:

```sh
build/release/lang run hello.agr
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
build/release/lang check hello.agr
```

On success `lang check` prints nothing and exits `0`.

## Variables and types

M0 has seven built-in types: `void`, `bool`, `i32`, `i64`, `u32`, `u64`, and
`str`. Every local declaration has the form `Type name = expression;`; the
type is required and the initializer is mandatory.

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
- `str` values are immutable byte sequences. M0 has no string concatenation,
  comparison, indexing, or length operation.
- `void` is valid only as a function return type; a local or parameter cannot
  have type `void`.

## Control flow

`if` and `while` require a parenthesized `bool` condition. Braces introduce a
new scope, and a local declaration is allowed only directly inside a block
(not as the unbraced body of an `if` or `while`).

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
- `break;` exits the innermost enclosing `while`; `continue;` jumps to its
  condition evaluation. Using either outside a `while` body is a compile error
  (`E0309`).
- `else` binds to the nearest unmatched `if`. Use braces when associating an
  `else` with an outer `if`.
- Assignment is a statement (`x = expression;`), not an expression. There is
  no `+=` or `++` in M0.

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
  `while` never guarantees return, even `while (true)`.
- A `void` function may use `return;` for an early exit and may fall off the
  end of its body.
- Function names are not values: pass arguments and call the function instead
  of referring to its name as a variable.

The seven built-in functions are predeclared in every file:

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

`build/release/lang check bad.agr` writes to stderr:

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
`return -1;` exits 255. CLI usage errors exit `2` and print `lang: error:
<message>` plus a usage line to stderr.

## Next

- [Language reference](../reference/language.md) — complete lexical, grammar,
  type, expression, statement, limit, and builtin rules.
- [CLI reference](../reference/cli.md) — exact commands, streams, and exit
  codes.
- [Error reference](../reference/errors.md) — every diagnostic and trap with a
  fix.
- [Compiler pipeline](../internals/pipeline.md) — how M0 compiles and runs a
  program.
- [Normative specification](../../spec/00-overview.md) — the authority for all
  M0 behavior.
