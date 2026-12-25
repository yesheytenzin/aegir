# 0009: Memory-Safe Slot Buffers and Owned Collections

- **Status:** Accepted
- **Author(s):** Aegir maintainers
- **Date:** 2026-12-24
- **Feature matrix row:** `safety.raw_slot_gate`, `types.sealed_structs`, `types.copy_marker`, `memory.owned_slots`, `memory.field_borrows`, `semantics.temporary_scrutinee_borrow`, `types.shared_self_receiver`, `stdlib.owned_collections`
- **Affects:** syntax / types / semantics / memory model / stdlib / internals

## Summary

Safe code can no longer reach a raw slot buffer, and `Vec[T]`, `Map[K, V]` and
`Set[T]` own their elements: they hold any type that contains no reference,
destroy what is left in them exactly once, and need no manual free.

## Motivation

Before this RFC three things were true at once:

1. `slot_store[i64](v.data, 0, 5)` on a `Vec[str]` compiled in safe code and
   crashed at run time: slots are untyped storage, and nothing tied the element
   type of an access to the element type of the buffer. Building
   `Vec[str] { data: other, len: 1, cap: 4 }`, or assigning `v.data`, gave the
   same type confusion without calling a slot builtin at all.
2. Slots accepted only Copy scalars and `str`, so `Vec[Point]` and any
   collection of values with a destructor were rejected.
3. A vector that was not passed to `vec_free` leaked its storage.

## Guide-level explanation

```agr
import collections::vec;

struct Point { i64 x; i64 y; }

i64 shift(&mut Point p) { p.x = p.x + 1; return p.x; }

i32 main() {
    Vec[Point] v = vec_new[Point]();
    vec_push[Point](&mut v, Point { x: 1, y: 2 });
    print_i64(vec_at[Point](&v, 0).y); print_nl();          // expect: 2
    print_i64(shift(vec_at_mut[Point](&mut v, 0))); print_nl(); // expect: 2
    match (vec_ref[Point](&v, 7)) {
        Option::Some(p) => { print_i64(p.x); }
        Option::None => { print_str("none"); }              // expect: none
    }
    print_nl();
    return 0;
}   // v frees its elements and its buffer here
```

While a reference into `v` is live, `v` is borrowed: pushing, popping,
clearing, freeing, assigning or moving it is a compile error.

A library type hides its representation by marking the fields that other
modules may read:

```agr
pub struct Vec[T] {
    buf data;       // private: this struct marks fields, so unmarked is hidden
    pub i64 len;    // readable everywhere, writable only in this module
    pub i64 cap;
}
```

## Reference-level specification

### Raw slot operations need `unchecked` (§03.14, §07.7, §07.11)

`buf_reserve`, `buf_free`, `slot_load`, `slot_store`, `slot_get_opt` and
`slot_try_push` are `E0368` outside a lexically enclosing `unchecked` block,
like raw pointer operations. `buf_new` stays safe: it returns an empty handle
that no safe operation can use. The author of the block promises that every
access to a buffer uses the element type it was reserved with, that a loaded
non-Copy value is not loaded again, and that no handle is used after
`buf_free`.

### Sealed structs (§03.1, §14.1)

`field_decl` gains an optional leading `pub`. A struct in which at least one
field is marked is *sealed*. Outside its defining module:

- an unmarked field cannot be named (`E0371`);
- a marked field can be read and borrowed with `&`, but not assigned and not
  borrowed with `&mut` (`E0371`), and neither can anything inside it;
- the struct cannot be built with a struct literal (`E0371`).

A struct with no marked field is unchanged: every field is readable and
writable wherever the type is visible. No existing program marks a field (it
was a syntax error), so no existing program changes meaning.

Why a marked field is read-only outside: the fields of such a type depend on
each other (`len <= cap <= slots reserved`), so a type that needs one private
field cannot tolerate foreign writes to the others. Making `pub` mean "may be
read" lets `v.len` keep working, needs no second modifier, and leaves no
half-protected state to audit.

### Slots of any type (§03.17, §07.7)

The slot builtins are generalised instead of adding new ones; the builtin count
stays 82.

| Form | Meaning |
|---|---|
| `buf_reserve[T](b, n)` | reserve `n` slots of `sizeof(T)` bytes |
| `slot_store[T](b, i, v)` | move `v` into slot `i`; the old bytes are not destroyed |
| `slot_load[T](b, i)` | move the value out of slot `i` (a copy when `T` is Copy) |
| `slot_load[&T](b, i)`, `slot_load[&mut T](b, i)` | reference to the value in slot `i` |
| `slot_get_opt[T](b, i, len)` | `Some(copy)` when `i < len`; `T` must be Copy |
| `slot_try_push[T](b, i, cap, v)` | store when `i < cap`; `T` must be Copy |
| `buf_free[T](b, lo, hi)` | destroy the values in slots `lo..hi`, last first; storage stays |
| `buf_free(b)` | release storage and handle |

`T` is any value type that contains no reference, slice, or `Thread`
(`E0343`). `buf_free[T]` is nothing at run time when `T` has no destructor.
The reference forms have caller origin: the `unchecked` block promises that the
buffer outlives the borrow the enclosing function hands out.

### `Copy` marker (§03.13)

`Copy` joins `Send` and `Share` as a predeclared marker trait. It holds exactly
for Copy types and cannot be implemented. `vec_get[T: Copy]` therefore rejects
`vec_get[Point]` at the call with `E0363`.

### Marker opt-in for buffers (§10.1)

`buf` stays neither Send nor Share. A sealed struct may opt in with a positive
marker impl in its own module although it has a private `buf` field, as raw
pointer fields already allow: no other code can reach the handle, and generic
impls still require the bound on every parameter. `Vec[T]` is Send when `T` is.

### Borrows (§05.12, §07.2)

- `&place` and `&mut place` accept a field path `x.f.g` rooted at a local
  variable or reference variable. The whole root is borrowed.
- A `match` on a temporary that contains references keeps the borrows the
  scrutinee was built from until the end of the match. They used to end with
  the first statement of an arm, which let an arm change the borrowed value
  while a payload reference was live. The temporary is owned by the match, so a
  `&mut` payload may be bound from it.
- Finishing one arm of a `match` expression, or a guard, no longer ends borrows
  that belong to the enclosing expression.
- A `match` may inspect `*r` for a reference `r` to an enum as long as no arm
  binds a non-Copy payload.

### `&Self` receivers (§03.18)

A trait method may take `&Self` as its first parameter; it is called on an
expression of type `&T`. This is what a key trait needs: hashing must not
consume the key.

### Collections (§14.4)

`Vec`, `Map`, `Set` and `Arena` are sealed, declare `drop`, and keep their
published functions. `Map` and `Set` are insertion-ordered hash tables over any
key type with `impl MapKey` (all scalars and `str` have one). Elements are
destroyed last first, matching locals, fields and payloads.

### Compatibility

- Programs that use raw slots directly must wrap them in `unchecked`.
- `Vec`, `Map` and `Set` are now drop-managed. Moving one out of a struct field
  is `E0349`; borrow the field instead (`vec_push[i64](&mut s.items, 1)`).
- `Copy` is a reserved trait name.

## Proof obligations and tests

- Every closed route has a negative conformance test: slot builtins outside
  `unchecked`, struct literal, field read, field write, `&mut` field borrow.
- Growing, clearing, popping, freeing, replacing, moving or dropping a
  collection while an element reference is live is rejected in every form the
  reference can take (`Option[&T]` local, match payload, call argument,
  through a reference parameter, through a field).
- Element destruction is counted for normal exit, early return, exceptions,
  replacement, removal, clear, and moves into threads; the same programs run
  under ASan with leak checking.
- `make bench-strict` holds for `vec`, `map`, `drop`, `generics`.

## Alternatives considered

- **Only gate the builtins.** A struct literal or a copied `buf` field still
  confuses two element types.
- **Runtime element tags per buffer.** Costs a check on every access and turns
  a compile-time guarantee into a trap.
- **Make unmarked fields private everywhere.** Breaks nearly every existing
  multi-module program.
- **Seal every struct with a `buf` field implicitly.** No new syntax, but the
  meaning of a struct would change with an unrelated field, and types whose
  invariant does not involve a buffer could not be protected.
- **`*mut T` storage instead of `buf`.** Would need typed raw allocation in the
  VM and new builtins.
