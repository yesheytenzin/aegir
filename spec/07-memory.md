# Aegir M0 — Memory Model (Minimal)

This section is intentionally short. M0 has a simple value model with no
exposed memory management surface. The full ownership/borrow model is a future
milestone and is **not** part of M0.

## §07.1 Value semantics

* Every M0 type is a **value type**: `bool`, `i32`, `i64`, `u32`, `u64`, and
  `str`. Values of these types are copied/assigned/passed by value; there is
  no aliasing and no observable identity.
* A `str` value is an immutable, length-delimited byte sequence (0..65,535
  bytes in M0). Strings are created only from string literals and passed only
  to `print_str` in M0; no operation mutates or concatenates them. Passing or
  assigning a `str` copies the value semantically; an implementation MAY share
  immutable literal bytes because no operation can observe the sharing.
* Local variables and parameters are fixed bindings holding one value of their
  declared type. Assignment replaces the stored value. Reading a local always
  yields its current value; uninitialized reads cannot occur because every
  local requires an initializer and a local's scope starts after that
  initializer (§03.6, §05.2).

## §07.2 No GC, no pointers, no hidden allocation

* M0 has **no pointers, references, arrays, slices, structs, enums, closures,
  or user types**. There is no address-of, dereference, indexing, or heap
  allocation syntax or builtin.
* There is **no garbage collector** and M0 never offers one implicitly. The
  language model is no-GC by construction; any future opt-in GC would be a
  library type, never the default model.
* M0 has no explicit allocation/deallocation, no allocator hooks, no
  destructors, and no `defer`. Values live in local/parameter slots of the
  current function activation; leaving a scope/function discards them with no
  observable cleanup action.
* No hidden heap boxing or copying occurs semantically. The only observable
  effects are the print builtins' output and traps.

## §07.3 Cost model (M0)

Because M0 is interpreted by a bytecode VM, "cost" here describes the semantic
model and minimal VM obligations; native release performance is deferred.

| Operation | M0 model |
|---|---|
| scalar read/write/assign/argument pass (`bool`, integers) | O(1) value copy; no allocation |
| integer arithmetic/comparison | O(1), checked per §04.6 (trap checks are not elided in M0) |
| `str` assignment/pass | O(1) descriptor copy (bytes immutable; sharing permitted) |
| `print_str(s)` | O(length in bytes) output |
| `print_*` of integers/bool | O(number of decimal digits) / O(1) |
| function call | O(1) frame setup, max 1024 active activations (`R0003`) |
| compilation | bounded by source size (16 MiB) and parser limits (§02.6); no global inference or generics in M0 |

## §07.4 Future direction (not normative for M0)

Later milestones are expected to address, with their own normative specs:
ownership and move semantics, explicit `mut`, references/borrows or RC with
compile-time safety, structs/enums/arrays/slices with defined C-compatible
layouts, explicit allocations and deterministic cleanup, FFI/`@repr(c)`,
`unchecked` blocks with proof obligations, and concurrency with race-freedom by
construction. None of these constructs are accepted by an M0 implementation;
they are listed as deferred in §00.6 and `spec/features.toml`.
