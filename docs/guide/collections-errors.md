# Collections and error handling

## `Vec`, `Map`, and `Set`

Collections are generic structs over explicit slot buffers; elements/keys are
Copy scalars or `str`.

```agr
import collections::vec;
import collections::map;
import collections::set;

i32 main() {
    Vec[i32] v = vec_new[i32]();
    for (i32 i = 0; i < 4; i = i + 1) {
        vec_push[i32](&mut v, i * i);
    }
    i64 sum = 0;
    for (i64 j = 0; j < vec_len[i32](&v); j = j + 1) {
        sum = sum + (option_unwrap_or[i32](vec_get[i32](&v, j), 0) as i64);
    }
    print_i64(sum); print_nl(); // expect: 14
    vec_free[i32](&mut v);

    Map[str, i32] m = map_new[str, i32]();
    map_insert[str, i32](&mut m, "one", 1);
    map_insert[str, i32](&mut m, "two", 2);
    print_i32(option_unwrap_or[i32](map_get[str, i32](&m, "two"), 0)); print_nl(); // expect: 2
    print_bool(map_contains[str, i32](&m, "three")); print_nl(); // expect: false
    map_free[str, i32](&mut m);

    Set[i32] s = set_new[i32]();
    print_bool(set_insert[i32](&mut s, 5)); print_nl(); // expect: true
    print_bool(set_insert[i32](&mut s, 5)); print_nl(); // expect: false
    set_free[i32](&mut s);
    return 0;
}
```

`Vec::vec_get`/`vec_pop` and `Map::map_get`/`map_key_at`/`map_value_at` return
`Option`; `vec_set`/`map_insert`/`set_insert` return `bool` (`false` when
out of range / existing key). `map_insert` updates an existing key in place
while preserving insertion order. Always call `vec_free`/`map_free`/`set_free`
when done.

## `Option` and `Result`

The prelude defines `Option[T]` (`None`, `Some(T)`) and `Result[T, E]` (`Ok`,
`Err`) as generic move-only enums. Pattern-match with `match` (exhaustive) or
use the helpers; ignored `Option`/`Result` expression statements trigger lint
warning `W0103`. Zero-allocation combinators cover mapping, chaining, recovery,
and conversion: `option_map`, `option_and_then`, `option_or_else`,
`option_unwrap_or_else`, `option_ok_or`, `option_ok_or_else`, `result_map`,
`result_map_err`, `result_and_then`, `result_or_else`,
`result_unwrap_or_else`, `result_ok`, and `result_err`. Their callbacks are
first-class `fn` values: pass a named top-level function or a lambda/closure
(`fn(i32 x) -> i32 { ... }`); closures capture Copy outer values by snapshot.
Callbacks run only on the branch that needs them and combinator bodies allocate
nothing.

`?` unwraps `Result`/`Option` (and custom two-variant result-like enums) in a
matching result-like function; differing error types convert through
`impl From[Source] for Target` using the prelude `From[E]` trait:

```agr
enum Low { Code(i32) }
enum High { Level(i32) }
impl From[Low] for High {
    High from(Low e) {
        match (e) {
            Low::Code(c) => { return High::Level(c + 100); }
        }
        return High::Level(0);
    }
}
Option[i32] inc_opt(Option[i32] o) {
    i32 v = o?;
    return Option[i32]::Some(v + 1);
}
Result[i32, High] up(Result[i32, Low] r) {
    i32 v = r?;
    return Result[i32, High]::Ok(v + 5);
}
i32 main() {
    print_i32(option_unwrap_or[i32](inc_opt(Option[i32]::Some(4)), 0)); print_nl(); // expect: 5
    Result[i32, High] r = up(Result[i32, Low]::Ok(10));
    print_bool(result_is_ok[i32, High](r)); print_nl(); // expect: true
    return 0;
}
```

```agr
import text::string;

i32 parse_or(str text, i32 fallback) {
    Option[i64] parsed = str_parse_i64(text);
    match (parsed) {
        Option::Some(v) => { return v as i32; }
        Option::None => { return fallback; }
    }
}

i32 main() {
    print_i32(parse_or("42", 0)); print_nl(); // expect: 42
    print_i32(parse_or("nope", 7)); print_nl(); // expect: 7
    Result[i32, str] r = Result[i32, str]::Ok(1);
    print_bool(result_is_ok[i32, str](r)); print_nl(); // expect: true
    return 0;
}
```

## Typed exceptions

For explicit unwinding to a lexical handler, the prelude also defines
`enum Error { Message(str), Code(i64) }` with `throw expr;` and
`try { ... } catch (e) { ... }`. Unwinding runs scoped `defer`s and destructors
in reverse order; cleanup bodies cannot throw or call throwing functions.
Spawned and async tasks store an uncaught `Error` plus throw-site backtrace on
their handle: `join`/`await` re-raise it in the parent, and `scope` exit joins
tracked threads in spawn order and raises the first child exception. Detached
threads trap `R0015` from the child when their exception is uncaught. An
uncaught exception at `main` traps `R0015` after cleanup and prints the
preserved structured throw-site frame lines. Traps (`R0000`–`R0015`) remain
uncatchable.

```agr
i32 main() {
    try {
        throw Error::Code(7);
    } catch (e) {
        match (e) {
            Error::Message(_m) => { print_str("message"); print_nl(); }
            Error::Code(c) => { print_str("code "); print_i64(c); print_nl(); } // expect: code 7
        }
    }
    return 0;
}
```

## Assertions, traps, and fixes

`assert(cond)` traps `R0012` with `runtime error[R0012]: assertion failed` when
false; `testing_expect_*` helpers build on it for tests. The common runtime
failures are `R0010` (array/slot bounds), `R0011` (string bounds), `R0012`
(assertion), `R0013` (allocation/size failure), `R0014` (null raw-pointer
dereference/arithmetic), and `R0015` (uncaught typed exception). Compile diagnostics are
listed in [`spec/diagnostics.md`](../../spec/diagnostics.md) with fix examples
in [`docs/reference/errors.md`](../reference/errors.md).

Lint warnings `W0101`–`W0106` catch unused locals, unreachable code, ignored
`Option`/`Result` values, redundant casts, shadowing, and empty blocks; `aegir
lint --fix` applies structured fixes for `W0102`/`W0104`. Suppress with a
reason on the same or preceding line:

```agr
i32 main() {
    // lint: allow(W0101): intentional unused sentinel for illustration
    i32 unused = 0;
    return 0;
}
```
