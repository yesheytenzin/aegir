# Aegir examples

Every file outside `examples/projects/` is a complete, deterministic program with
`// expect:` output directives; `tests/examples/run-examples.sh` runs each one
through the differential conformance harness (VM, reference interpreter, and
native backend) and `aegir fmt --check` / `aegir lint` are clean on the corpus.

| Path | Topic | Highlights |
|---|---|---|
| `tour/hello.agr` | Tour | minimal `main`, `print_str`/`print_nl` |
| `tour/arithmetic.agr` | Tour | checked integer arithmetic and unsigned wrapping |
| `tour/control_flow.agr` | Tour | `if`/`else`, `while`, `break`, `continue` |
| `tour/m1_tour.agr` | Tour | structs, enums, `match`, casts, `&mut` references |
| `tour/m3_tour.agr` | Tour | contracts (`requires`/`ensures`/`invariant`/`decreases`) |
| `tour/m4_tour.agr` | Tour | imports, prelude `Option`/`Result`, arrays, `for`, generics, stdlib |
| `apps/fib.agr` | App | recursive Fibonacci |
| `apps/inventory.agr` | App | `collections::map` + `io` label formatting |
| `apps/queue_worker.agr` | App | threads, channels, atomics, `join` |
| `apps/word_stats.agr` | App | `text::string` parsing/formatting helpers |
| `patterns/arrays_loops.agr` | Pattern | fixed arrays, indexing, `for` variants |
| `patterns/generics.agr` | Pattern | generic struct/enum/function monomorphization |
| `patterns/error_handling.agr` | Pattern | `Option`/`Result` matching and unwrap helpers |
| `patterns/strings.agr` | Pattern | string builtins and `text::string` |
| `patterns/concurrency.agr` | Pattern | mutex/atomic wrapper pattern with spawned workers |
| `patterns/ffi.agr` | Pattern | native-only `extern "C"` value-only FFI (libc `abs`) |
| `solutions/primes.agr` | Solution | primes below 30 |
| `solutions/sort.agr` | Solution | in-place bubble sort of a fixed array |
| `solutions/stack.agr` | Solution | `Vec`-backed stack (push/pop/is_empty) |

## Projects

`examples/projects/` holds packages with several modules, unit tests and golden
tests:

| Path | What it is | Shows |
|---|---|---|
| `projects/tinylang` | interpreter for a small scripting language | lexer, parser, syntax tree, closures, run-time errors as exceptions |
| `projects/minikv` | key-value store with a command language | hash table, nested transactions, write-ahead log and recovery, `Result` errors |
| `projects/marksite` | Markdown to HTML site converter | recursive block parser, inline markup, link checker |

Start one with `aegir run main.agr -- <arguments>` in its directory; the comment at
the top of `main.agr` lists the arguments. `tests/examples/run_projects.py`
checks formatting and lint, runs `*_test.agr`, and runs every case in `tests/`
(`NAME.args`, `NAME.out`, `NAME.exit`) on the VM, the reference interpreter and
the C, native and LLVM backends.

The `patterns/ffi.agr` file is marked `// native-only`: the example runner
builds and runs it with the native backend (the VM reports `R0005` for extern
calls, covered by `tests/ffi/`). All other examples run on VM, reference
interpreter, and native backend with identical output.
