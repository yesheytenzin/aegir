# Changelog

All notable changes to Aegir are documented here. Versions use
`MAJOR.MINOR.PATCH-mN` pre-1.0; see `docs/internals/release-process.md`.

### Changed

- The command is now `aegir` (`aegir run`, `aegir build`, ...), built as
  `build/<config>/aegir`; it was `lang`. Usage and error output use the new
  name (`aegir: error: ...`). `build/<config>/lang` remains as a link to it.
  `lang.toml`, `lang.lock`, `lang.fmt.toml`, and the `LANG_*` environment
  variables keep their names. Entries below use the old command name.

- Faster builds. Checking and lowering scale linearly with program size. The C
  backend emits typed expressions and temporaries instead of a simulated
  operand stack, divides large programs into C units compiled in parallel
  (`-j N`, by default the number of processors, at most 8) with identical
  output for every `-j`, and recompiles only the units an edit changes.
  Optimized builds without trap frames use `cc -g1` (line tables, no variable
  locations) and `-falign-loops=32`.
- Buffers of 8 MiB and more ask Linux for huge pages.
- Native backend (`--backend=native`) now lowers through an SSA-based NIR with
  optimization passes and register allocation for both x86-64 and ARM64.
  Real-world benchmark geometric mean dropped from `27.28x` to `2.66x` C CPU
  time (`10.3x` faster), compiling at `0.21x` C.
- `Vec[T]`, `Map[K, V]`, `Set[T]`, and `Arena` now accept arbitrary element
  types (structs, enums, nested collections, and drop-managed types) instead of
  only scalars and `str`. `Vec[T]` implements `Send` when `T: Send` and `Share`
  when `T: Share`. All 12 parallel-vector workarounds in `benchmarks/realworld`
  and `examples/projects` now use `Vec[Struct]` directly.

### Fixed

- Closed the raw slot/buffer type-confusion safety hole in safe code: raw buffer
  and slot intrinsics are gated by `unchecked` and sealed behind the stdlib
  collections; safe indexed lookup uses `slot_get_opt` / `vec_ref` / `vec_at`.
- Recursive boxed enums and structs are now freed automatically when dropped,
  including values held in `Vec` and matched by destructuring.
- Heap-allocated `str` values are now freed automatically via a hidden atomic
  reference count (`RT_STR_OWNED_BIT` / `RT_STR_LEN_MASK`), eliminating native
  string leaks across all backends (VM, C, x86-64/ARM64 NIR, LLVM) and making
  multi-threaded string refcount operations race-free. Real-world peak memory
  geometric mean dropped from `5.48x` to `1.49x` C (`http` `458.7 MB` to
  `1.7 MB`, `logs` `405.5 MB` to `53.1 MB`).
- Fixed CI failures across amd64 and linux-arm64: package build crash (rc -11),
  ASan native linking (`-lasan`), ARM64 `strncat` `-Werror` and
  `-mno-outline-atomics`, and strict benchmark budgets (`json`, `vec`,
  `strings`).
- Fixed `bootstrap/codegen.agr` stderr output to mask `RT_STR_LEN_MASK` on
  owned strings (`selfhost-test` 607/607 passing, byte-identical fixpoint).
- A generic struct with a value of its own type parameter, used in a recursive
  type (`Option[List]` beside `Box[i32]`), was wrongly rejected with `E0328`.
- `--lto` package builds that link more than about 100 modules dropped some of
  them; units with exports, closures or unused strings no longer fail.

### Added

- `benchmarks/realworld`: twelve programs in Aegir, C, Rust and Go with
  `make bench-realworld` (CPU and wall time, peak memory, compile time, binary
  size) and a small-input mode in `make test`. `FINDINGS.md` there lists the
  limits and slow spots they found.
- `examples/projects`: a scripting language, a key-value store and a Markdown
  site converter as multi-file packages, tested on every engine.
- Fixed the package build cache: `aegir run --release a.agr` and `b.agr` in one
  package shared a cache entry, so the second ran the first program. The key now
  contains the entry file, and entries outside the package are not cached.
- `aegir fmt` writes `&mut T` after a comment line, not `& mut T`.
- `aegir test` compiles a test file where it is, so a test can import the
  modules beside it, and in a directory only takes files with test directives
  or a `_test.agr` name. Leading spaces in `// expect:` lines are compared.
- `\r` (carriage return) is an escape in ordinary and interpolated string
  literals. It was `E0104`, and no other expression could produce that byte.
- A `&mut T` value is accepted where a `&T` parameter is expected; the callee
  gets a shared view for the call. A `&mut` field may be viewed this way through
  a shared holder, and several fields of one holder in one call. Passing a `&T`
  as `&mut T` stays `E0306`, writing through a shared holder stays `E0404`, and
  mixing `&mut` and `&` views in one call stays `E0402`.
- Compositional and generic destructors (`memory.drop_raii`): structs and enums
  may store drop-managed values (`Option[Res]`, nested structs, generic
  containers) and become drop-managed themselves; fields and active payloads
  are destroyed after the type's own `drop` body, last first. `drop[T] Box[T]
  { ... }` declares a destructor for a generic struct. Assigning a drop-managed
  field destroys the old value. A `match` that binds a drop-managed payload
  takes ownership of a named local scrutinee.
  * **Stricter checks:** a match guard can no longer move a pattern binding,
    and an outer variable moved in a guard is now moved for the following arms
    (`E0401`); both previously allowed one value to be used twice. Recursive
    drop-managed types, references inside them, and replacing `self` while its
    fields own destructors are `E0349`.
- ARM64 target for the direct machine-code backend (`backend.native_machine`):
  `--backend=native` works on ARM64 Linux hosts, and
  `lang build --target=x86_64-linux|aarch64-linux --emit=obj|asm` emits either
  target on any host. Linking for another target is an exit-1 error. x86-64
  output is unchanged. `make native-arm64-test` runs the ARM64 output under QEMU
  and compares it with x86-64. Linking and running on ARM64 hardware has not
  been tested outside CI.
- Fixed runtime state of async tasks: pending exceptions, `select` and scope
  nesting, and trap frames belonged to the OS thread, so tasks that shared a
  worker could see each other's exceptions or trap with a false nesting
  overflow, and on ARM64 a task resumed on another worker could use the wrong
  thread's state. The state now belongs to the task.
- Fixed `detach` of a thread that had already failed with an exception: the
  uncaught-exception trap (`R0015`) was lost, and it now traps exactly once.
- Documentation comments are plain `//` lines directly above a declaration, for
  `lang doc`, LSP hover, and `@deprecated`. `///` has no special meaning; the
  standard library now uses `//`.
- The language server no longer reports a missing `main` (`E0315`) in library
  files.
- Error-values completion slice (first-class function values/closures,
  cross-thread exception propagation/backtraces, Option/custom `?`, and `From`
  error conversion): completes every remaining `deferred.error_values` item
  and removes that deferred row.
  * **First-class function values and closures (`types.function_values`):**
    `fn(T...) -> R` is a Copy Send/Share value type in parameters, returns,
    locals, globals, struct fields, enum payloads, and generic arguments
    (fixed arrays remain `E0343`; invalid parameter/return types and signature
    mismatches are `E0370`; non-value function namespace entries are `E0410`).
    Concrete defined top-level function names and lambda expressions
    `fn(T1 p1, ...) -> R { block }` produce values; lambdas capture Copy outer
    locals by value snapshot (scalars, `str`, Copy handles, nested function
    values; block-scoped constants and non-Copy captures are `E0411`) and may
    nest. Indirect calls `f(args...)` use ordinary call checking and lower to
    new additive bytecode v9 `TY_FN` type definitions and
    `make_closure`/`call_fn` opcodes; the verifier validates targets,
    signatures, capture types, and stack types, and scalar optimizer passes
    conservatively skip closure/indirect-call functions. Runtime
    representations are 16-byte `ag_fn { invoke, env }` C thunks, `VmClosure`,
    and Python `FnVal`; named function values and capture-free lambdas
    allocate nothing, while closures with captures allocate one tracked
    process-lifetime environment record via `rt_box_alloc`. Prelude
    Option/Result combinators now accept named functions and closures
    interchangeably with no combinator-body allocation. Formatter, lint
    (indirect-call/capture usage), LSP type printing, package artifacts, and
    tree-sitter/EBNF grammar (`lambda_expr`) cover the syntax.
  * **`?` on Option/custom result-like enums and static `From` conversion
    (`errors.try_option_custom`, `errors.error_conversion`):** `?` accepts
    prelude `Result[T, E]`, prelude `Option[T]` (in `Option`-returning
    functions; `None` propagates), and custom two-variant single-payload
    enums (variant 0 success, variant 1 error; prelude `Error` excluded).
    Success types must match (`E0348`); differing error types convert through
    the prelude generic trait `pub trait From[E] { Self from(E value); }` and
    a unique visible `impl[G...] From[Source] for Target` (binding generic impl
    parameters from target/trait arguments, checking bounds, and calling the
    instantiated `from` method as an ordinary potentially-throwing call).
    Missing/ambiguous/ill-formed conversions report `E0409`. Generic trait
    declarations/arguments and generic impls are accepted for this mechanism
    (previously deferred), and trait/impl generic parameter name collisions are
    allowed; `deferred.generic_constraints` narrows to trait objects/dynamic
    dispatch, blanket impls over bare type parameters, operator overloading/
    where clauses, and unsupported higher-order HKT forms (associated types,
    generic traits/arguments, practical higher-kinded constructor parameters,
    and inherent methods are accepted).
  * **Cross-thread exception propagation and structured backtraces
    (`errors.cross_thread_exceptions`, `errors.exception_backtraces`):**
    spawned/async thread targets store a pending `Error`, payload, and
    throw-site frame snapshot on their thread handle at exit instead of
    trapping in the child. `join`/`await` re-raise the stored exception
    deterministically in the parent (without overwriting an already-pending
    parent exception); `scope` joins tracked threads in spawn order and raises
    the first child exception after all joins (an exception already unwinding
    from the scope body takes precedence). `detach`ed uncaught exceptions trap
    `R0015` from the child thread. Throwing captures up to 32 active Aegir
    frames plus the true total in TLS `rt_exc_frames`/`rt_exc_nframes`/
    `rt_exc_total_frames`; the snapshot is preserved across join/await/scope
    and emitted as `  at <file>:<line>:<col> in <func>` lines (with
    `  ... N more frames`) after the exact `R0015` first line. Native C enables
    exception frame capture for throw-bearing modules independently of
    `--trap-frames`. VM, native C, and Python reference match exactly,
    including detached-thread traps and optimized native builds.
  * **Diagnostics/tooling/docs/tests:** appended compile codes `E0409`
    (`invalid error conversion`), `E0410` (`invalid function value`), and
    `E0411` (`invalid lambda expression`); `E0348`/`E0370`/`E0366` semantics
    updated for Option/custom/result-like `?`, function-value signatures, and
    generic traits; no new runtime trap codes (`R0015` extended). Runtime ABI remains 7 with additive exception-frame/
    thread-exception helpers. Added
    conformance tests (`m5/function_values.agr`, `m5/combinators_closures.agr`,
    `semantics/generic_traits.agr`, `errors/try_option_custom.agr`,
    `try_from_conversion.agr`, `thread_exception_join.agr`,
    `thread_exception_scope.agr`, `trap_uncaught_exception_backtrace.agr`,
    `trap_uncaught_exception_detached.agr`, and E0348/E0370/E0409/E0410/E0411
    fixtures), updated existing behavior-changed fixtures
    (`trap_uncaught_exception_thread.agr`, `e0348_try_return_mismatch.agr`,
    removed now-valid `e0370_fn_non_generic.agr`), and updated
    spec/grammar/RFC-0003/errors-reference/language/guide/migration/README/
    feature matrix/budgets (`102` grammar productions, `100` compile
    diagnostics)/complexity docs. Full matrix: 51 keywords, 102 grammar
    productions, 82 builtins, 100 compile diagnostics, 16 traps, 8 warnings,
    22 prelude items, 331 feature rows (328 accepted / 3 deferred). Behavior
    changes from the earlier error-values slice: `fn` parameters are now
    first-class runtime values (named functions and lambdas); child-thread
    uncaught exceptions propagate at join/await/scope rather than trapping
    only the child; uncaught `R0015` now prints preserved throw-site frame
    lines; `?` accepts Option/custom result-like operands and converts
    differing error types via `From`. The bootstrap subset remains unchanged
    and excludes these host features; `scripts/stage0-hash.sh update` refreshes
    the stage0 source pin.

- Completed `deferred.generic_constraints` across the C compiler, lowering/
  bytecode/native/VM, Python reference interpreter, tools, spec/grammar/docs,
  and conformance/unit/LSP tests:
  * **Associated types:** trait declarations `type Item;`, impl bindings
    `type Item = Type;`, `Self::Item`/`T::Item`/concrete `Base::Item`
    projection types resolved statically through the unique applicable
    implementation binding in trait/impl method signatures, impl bodies,
    generic bounds/returns/fields, calls, and monomorphization keys
    (`E0419` invalid declaration/binding, `E0420` invalid projection).
  * **Generic traits and trait arguments:** `trait Name[P...]`, bounds
    `T: Trait[Args]`, generic supertraits, `impl[G] Trait[Args] for Type`,
    trait-argument-aware coherence/dispatch/monomorphization keys, trait
    parameter bounds, and `E0421` arity diagnostics.
  * **Higher-kinded generics (practical subset):** constructor parameters
    `F[_]`/`F[_, _]`, applications `F[T...]`, kind/arity checking,
    instantiation with `Option`/`Result`/user generic structs/enums, template
    parameter bound checks, opaque `TY_CTOR` type-table descriptors for stable
    cache keys (no new opcode/ABI), and `E0422` malformed-kind diagnostics.
  * **Inherent methods:** `impl Type { ... }` and `impl[T] Box[T] { ... }`,
    by-value `Self`/target receivers, inherent-over-trait dispatch precedence
    with fallback, visibility, method-level generics/bounds, duplicate/
    overlap/conflict diagnostics (`E0423`, `E0424`).
  * Trait objects/dynamic dispatch and blanket implementations over bare type
    parameters remain `E0366`; higher-order/curried HKT forms remain `E0422`;
    `deferred.generic_constraints` narrowed accordingly. Added 6 grammar
    productions (`assoc_type_decl`, `assoc_type_binding`, `trait_item`,
    `impl_item`, `bound`, `generic_param` => 101), 6 diagnostics
    (`E0419`–`E0424` => 94), positive/negative conformance tests, unit/LSP/
    tool/corpus coverage, spec/RFC/reference/errors/complexity/budget updates,
    and refreshed the stage0 source pin. No new keywords, builtins, traps,
    warnings, prelude items, bytecode version, or runtime ABI changes.
- Direct verified-bytecode→LLVM IR lowering and cross-package/module LTO
  (`backend.direct_llvm`, `backend.cross_package_lto`):
  * **Direct LLVM IR emitter (`src/codegen/llvm.c`):** `--emit=llvm` and
    `--backend=llvm` now lower the verified optimized `BcModule` directly to
    deterministic textual LLVM IR in C, with no C intermediate. The emitter
    covers every accepted bytecode operation (stack/CFG lowering, locals,
    globals/atomics, checked/unchecked integer/float/bitwise/shift/cast
    operations, strings, arrays/structs/enums/match, slices/raw pointers,
    slots/buffers, drop/cleanup, contracts/traps, typed exceptions, spawn/
    thread/task/mutex/atomic/channel/select concurrency, builtins, and
    extern/export symbols), emits runtime ABI declarations/calls to `librt`,
    canonical NaN/IEEE/saturation helper semantics, and deterministic DWARF
    compile-unit/subprogram/`DILocation` metadata plus `--trap-frames` source
    locations (`ag_frame_enter`/`ag_set_loc`/`ag_frame_leave`) with exact C
    trap-frame parity. `--emit=llvm` never invokes `$CC`, `clang`, or
    `$LLVM_CC` (no toolchain needed); `--backend=llvm` compiles/links the
    emitted `.ll` with `clang`/`$LLVM_CC` (never `$CC`, supports `--lto/llc`
    toolchain flags) and remains opt-in/non-default. Deterministic golden
    snapshots live at `tests/golden/llvm/`; unit tests cover determinism,
    opcode/helper coverage, trap frames, metadata, and split-unit declarations.
  * **Cross-package/module LTO:** package builds with `--lto` now partition the
    verified module by source module into deterministic compilation units
    (entry unit owns `main` and globals; dependency/root units declare
    cross-module functions/globals/spawn trampolines external), emit each unit
    as C or direct LLVM IR, compile each with `-flto`, and link all units with
    full LTO bitcode/objects. Multi-module symbol resolution, drop/spawn/global
    references, deterministic fresh/cached binaries, isolated LTO cache keys,
    and dependency body-change invalidation are covered by
    `tests/tools/run_pkg_lto_tests.py`; default package builds remain
    single-unit deterministic C. Spec/budget/feature/doc updates add
    `backend.direct_llvm`/`backend.cross_package_lto`, narrow
    `deferred.self_hosting` to full-language self-hosting, full host C
    compiler retirement, and ARM64 direct codegen, and add LLVM IR/package LTO
    tests/goldens. The stage0 source pin is refreshed.

- Direct machine-code native backend and host-C-compiler removal slice
  (`backend.native_machine`, `tooling.native_emit`): added a real direct
  backend (`--backend=native`) that lowers verified bytecode v9 to baseline
  x86-64 SSE2/SysV machine code and deterministic ELF64 relocatable objects
  in-process (`src/codegen/emit_native.c`, `src/codegen/native_x64.c`) without
  invoking a C compiler, assembler, or LLVM. It covers every accepted opcode
  and runtime ABI path: checked/unchecked arithmetic and overflow/division
  traps, floats (canonical NaN/division), casts, strings/interpolation/format
  specifiers, structs/enums/arrays/recursive boxes, slices/pointers, globals
  and drop cleanup, contracts, typed exceptions, concurrency (spawn
  trampolines/tasks, channels/mutex/atomics payloads, select/scope/async),
  builtins, trap frames/locations, and extern/export symbols with SysV ABI
  classification. Linking uses system `ld` plus CRT/dynamic-linker/libc/
  libpthread discovery (explicit argv, `--build-id=none`, stable `gen.o`
  staging) and never a C compiler: `CC=/bin/false` and a compiler-free `PATH`
  work, fake `cc`/`gcc`/`clang` wrappers are never invoked, and missing
  `ld`/CRT/libc/`librt.a` or non-x86-64 Linux hosts report clear exit-1
  diagnostics. Added deterministic `--emit=obj` (ELF64 object) and
  `--emit=asm` (section/symbol/relocation listing), backend-aware cache keys
  without `$CC --version`, additive runtime helpers
  (`rt_native_frame_enter`/`leave`/`set_loc`, `rt_exc_pending_any`; ABI 6
  unchanged), and stage0→stage1 bootstrap builds via `--backend=native`
  (`BOOT_BACKEND=c` retains the legacy path). Updated CLI/spec/docs/features/
  budgets/complexity/RFC/CHANGELOG/README and added
  `tests/tools/run_native_backend_tests.sh` (full native conformance parity,
  determinism, ELF/no-CC/PATH/FFI/export/package/error checks),
  `tests/conformance/runtime/native_backend_features.agr`, `tests/run-tests.sh
  --backend`, and `make native-backend-test`. Remaining limits: ARM64 direct
  codegen, full-language self-hosting, and full host-C-compiler retirement
  (default C backend, stage0 source build from `src/`, and stage2/fixpoint
  compile of bootstrap-emitted C still require a host C compiler) remain
  deferred (direct bytecode→LLVM IR lowering and cross-package LTO are
  accepted in the preceding entry); the default backend remains deterministic
  C11. Refreshed `bootstrap/stage0/SOURCES.sha256`.
- Concurrency advanced surface (`concurrency.send_share_markers`,
  `concurrency.thread_local`, `concurrency.stackful_timers`,
  `concurrency.raw_lockfree`): built-in `Send`/`Share` marker traits usable in
  generic bounds with explicit `impl Send/Share for T` opt-in and
  `impl !Send/Share for T` negative opt-out (sound opt-in rules, `E0439`/
  `E0440` coherence diagnostics); `@thread_local` scalar module globals with
  per-thread storage/templates and per-thread allocator hooks/builtins
  (`thread_alloc_setup/reset/active/count/bytes`, `rt_thread_allocator_*`,
  `rt_tls_*`, `E0441`); stackful ucontext task fibers with a work-stealing
  worker pool, cooperative yield/suspension at blocking runtime operations,
  timer wheel and `clock_now_ms`/`timer_after`/`timer_expired`/
  `timer_remaining_ms`/`timer_wait`/`task_await_timeout` timer/timeout APIs,
  cancellation-aware sleeps/await; unchecked-gated `raw_alloc`/`raw_free`/
  `ptr_addr`/`ptr_from_addr`/`ptr_atomic_load/store/cas/add` and
  `stdlib/collections/lockfree` Treiber stack/Michael-Scott queue nodes.
  Bytecode stays v9 (`BC_GLOBAL_TLS` global flag), runtime ABI bumps to 7,
  new conformance/diagnostic/TSan/unit tests cover VM/native/reference parity.
  The `deferred.concurrency_advanced` row is narrowed to forced preemption of
  pure-compute task loops and distributed/remote task surfaces.
- Extended C FFI (`ffi.pointer_slice_ref_abi`, `ffi.string_cstr`,
  `ffi.callbacks`, `ffi.ownership_alloc`; completes `deferred.ffi_pointers`):
  `extern "C"` declarations and exported definitions now accept raw pointers
  (`*T`/`*mut T`, including `*void`/`*mut void` and FFI structs), references
  (`&T`/`&mut T`), slices (`&[T]`/`&mut [T]` mapped to `ag_slice { void *ptr;
  uint64_t len; }`), length-delimited `str` (`ag_str { const uint8_t *ptr;
  uint32_t len; }`) with C-string helpers (`ag_str_from_cstr`/
  `ag_str_from_cstr_copy`/`ag_str_to_cstr`), and C function-pointer callbacks
  (`fn(...) -> ...`, generated `ag_cbtype_<TypeId>` typedefs, C-ABI wrappers,
  `ag_cb_trampoline_N` trampolines and invoke helpers) in both directions with
  explicit user-data parameters, reentrancy, and C-created thread entry.
  `@repr(c)` fields accept pointers, references, slices, `str`, callbacks, and
  recursive pointer fields with complete C11/C++-compatible generated headers
  and layout assertions. Added explicit allocator/ownership helpers
  (`ag_alloc`/`ag_free`, additive runtime ABI helpers `rt_ffi_alloc`/
  `rt_ffi_free`/`rt_ffi_strlen`/`rt_ffi_str_copy`/`rt_ffi_str_to_cstr`) with documented
  borrowed-vs-owned/NUL/lifetime/free contracts. FFI calls carrying
  pointer/reference/slice/string/callback types, callback invocation, and
  function-pointer references require a lexical `unchecked` block (`E0368`);
  throwing exported/callback functions are `E0369`; value-only FFI calls remain
  safe. Bytecode stays v9 with additive `TY_FN_PTR` type metadata and
  `push_fn`/`call_indirect` opcodes; runtime ABI remains 7 with additive
  `rt_ffi_*` helpers; no new keywords, grammar productions, builtins,
  diagnostics, or runtime traps were added. Implemented across
  parser/sema/AST/lowering/verifier/VM/native C emitter/runtime/reference
  interpreter/LSP/package type keys, updated spec/ffi/runtime/memory/types/
  diagnostics/RFC-0004/ABI/feature/budget/complexity/README docs, and added
  conformance positive/negative fixtures, FFI ABI/callback C interop tours
  with header/layout/ownership/thread tests, and unit verifier coverage.
  Refreshed the staged0 source hash.
- Reference storage in aggregates (`memory.reference_storage`): references
  (`&T`/`&mut T`) may now be stored in struct fields, enum payloads, fixed
  reference arrays (`&T[N]`/`&mut T[N]`, lexed as an array of N references and
  treated as a move-only value), and generic type arguments (monomorphized
  `Box[&i32]`, `Option[&i32]`, generic functions). Conservative lexical
  lifetime/origin tracking prevents dangling references: aggregate values
  carry local/external origin and a shortest-borrow scope; storing a
  reference-containing value promotes reachable borrow expressions to lexical
  borrows, requires target-binding scope containment (outer-assignment and
  escaping returns/stores are `E0408`), and consumes mutable-reference holder
  capabilities (`p.m`, `m.r`, `a[i]`) with a lexical mutable borrow blocking
  holder reuse (`E0402`). Stored `&mut` fields cannot be read through shared
  references (`E0404`), match payload bindings containing `&mut` are rejected
  (`E0402`), drop-managed structs cannot contain references (`E0349`), and
  reference-containing aggregates are not Send (`E0332`) or FFI-safe
  (`E0330`/`E0351`). `&T`/`&mut T` copies initialize only from shared
  reference places with provable origin, `defer` rejects non-Copy reference
  aggregates (`E0357`), reference returns/fields may derive from external
  reference parameters/places, and field assignment/compound assignment and
  dereference lvalues accept reference-typed paths (`p.m.x = ...`,
  `*s.r = ...`). `E0327` is narrowed to cast targets, constant/global types,
  and explicit slot builtin type arguments. Implemented across parser lvalue
  syntax, AST/sema origin/scope/borrow/capability checks, generic
  monomorphization, IR verifier/analyzer/optimizer/lowering extension (no new
  opcode or bytecode version; existing ref/aggregate opcodes and pointer-sized
  layout), VM/native C emitter/runtime layout, Python reference interpreter
  parity, formatter/LSP/lint/package normalization, tree-sitter grammar/
  queries/corpus, spec/features/budgets/diagnostics/reference/runtime/
  optimizer/coverage/bootstrap/README/CHANGELOG docs, and conformance/
  diagnostic/tool/LSP/optimizer/unit tests. The deferred
  `deferred.reference_storage` row is removed; the bootstrap subset compiler
  continues to reject reference storage (`E0327`) and is documented as a
  subset gap. The stage0 source pin is refreshed.
- Phase 2 items 1–2 progress — verifier-checked CFG/SSA IR layer and initial
  SSA optimizations (`tooling.ir_cfg_ssa`, `tooling.optimizer`): added
  deterministic `src/ir/cfg.h`/`src/ir/cfg.c` derived from verified bytecode
  (bytecode remains v9 and runtime ABI 5; no encoded format/opcode change).
  The CFG partitions code into basic blocks with fallthrough/jump/branch
  edges, sorted inverse predecessor lists, reachability, reverse postorder,
  immediate dominators, and natural loops (headers/latches/body/depth). SSA
  versions non-escaped scalar Copy locals (`bool`/`i32`/`i64`/`u32`/`u64`/
  `f32`/`f64`/`str`) with entry versions, dominance-frontier phis aligned to
  reachable predecessors, store defs/load uses, block entry/exit versions,
  use counts, and direct constant/copy metadata. `ir_cfg_build` validates
  structural invariants and `ir_cfg_verify` rebuilds/compares against bytecode
  (rejecting malformed/corrupted CFG/SSA views); SSA is bounded to 128
  locals/512 blocks/65,536 cells/65,536 instructions/entry without incoming
  edges with conservative `available=false` fallback. Added deterministic
  `lang build --emit=cfg` dump with `tests/golden/cfg/` snapshots, plus an
  optimizer `ssa_cfg` pass performing dominance-based constant propagation
  (direct and copy chains; phi versions conservative) and dead scalar-store
  elimination with jump remapping, rebuilding/re-verifying CFG/SSA around
  rewrites and preserving traps/behavior across VM/reference/native and
  `-O0`/`-O2`/`--no-check-elision`/`--trap-frames`; exposed
  `const_propagated`/`dead_stores` in `-v` and `-v --json` stats. Added unit
  tests for CFG/SSA invariants, malformed CFG/SSA/bytecode rejection,
  determinism, bounded fallback, SSA stats, and trap preservation; optimizer
  conformance fixtures `ssa_cfg_opt.agr`/`ssa_cfg_trap.agr`; tool tests for
  `--emit=cfg`; and updated spec/runtime/tooling/CLI/optimizer/pipeline/
  production-plan/feature/complexity docs. Remaining Phase 2 gaps: escape/
  alias analysis, SSA/global range and check-elision improvements, SSA scalar
  replacement of aggregates, loop optimizations/GVN, copy/ownership lowering,
  inlining heuristics beyond small functions, C emitter/runtime/backend-tiering
  items 3–6. Refreshed `bootstrap/stage0/SOURCES.sha256`.

- Production Phase 3 package/ecosystem completion slice:
  * **Hosted registry protocol v1/client:** strict `index/<name>.toml`
    metadata (`schema = 1`, optional matching `name`, max 1024 versions,
    known/duplicate field rejection, lower-64-hex `sha256`, 128-hex Ed25519
    `signature`, no traversal/credential URLs), online index refresh on
    `lang update`/`fetch`/`vendor`, `.sha256` cache sidecars verified on reuse
    (corrupt cache refetched online, hard `E0346` offline), locked tree-hash
    verification for cached extracted registry sources offline, HTTPS-only
    argv `curl` with `--proto-redir =https`, bounded redirects/size/TLS 1.2,
    optional `$AEGIR_REGISTRY_CA_FILE` CA pinning, optional bearer auth from
    `$AEGIR_REGISTRY_TOKEN`/`$AEGIR_REGISTRY_TOKEN_FILE` (bounded non-symlink
    file, printable-ASCII validation) via transient mode-0600 `curl --config`
    never in argv/logs/locks, `mkstemp` temp files + regular-file checks +
    atomic rename, failed update/checksum/signature rollback leaving prior
    locks/caches intact, URL credential/control rejection, and deterministic
    lock/vendor/offline/audit integration. Covered by new
    `tests/tools/run_pkg_registry_tests.py` using an ephemeral localhost HTTPS
    fixture (self-signed CA, bearer/env/file, untrusted TLS, auth failure/no
    temp leftovers/token non-leak, redirect-to-http rejection, cache tamper
    refresh, source-cache tamper offline failure, rollback) plus file://
    protocol/schema/field/hash/signature/traversal fixtures; no external
    network.
  * **Explicit module privacy/exports (`pub`, `E0371`):** new reserved keyword
    `pub` accepted on top-level `struct`/`enum`/function/prototype/`extern`/
    `drop`/`const`/`global`/`trait`/`impl`; unmarked declarations are
    module-private and cross-module references report `E0371` at the reference
    token (functions/types/consts/globals/traits/impls, with same-module
    private helpers and template-inherited generic visibility preserved;
    prototypes must match definition visibility `E0359`). Implemented across
    lexer/AST/parser, sema module-context tracking/visibility checks,
    package interface descriptors exporting only `pub` items (private edits
    keep interface hashes/dependent artifacts stable; visibility toggles
    invalidate), formatter/round-trip, LSP hover/keywords/symbols,
    tree-sitter grammar/queries/corpus, editor keyword lists, Python
    reference interpreter, bootstrap subset lexer/parser (`pub` parsed/skipped
    without host enforcement), grammar EBNF, specs/features/budgets/
    diagnostics/errors/docs, and conformance fixtures
    (`module_privacy_positive.agr` + `e0371_private_{fn,type,const,global}.agr`
    with excluded `support/` helper modules). `bootstrap/stage0/SOURCES.sha256`
    refreshed for host source changes.
  * **Build-script policy (normative rejection):** manifest v1 has no build
    hooks; `build`/`build_script`/`build-script`/`buildscript`/`scripts`/
    `hooks`/`preinstall`/`postinstall` keys and `[build]`/`[scripts]`/`[hooks]`
    tables in root or dependency manifests are rejected `E0345` before
    fetch/execution, with package tests/security non-execution coverage and
    documented resolution/fetch/archive policy. Updated
    `spec/packages.md`, `spec/modules.md`, `spec/01-lexical.md`,
    `spec/diagnostics.md`, `spec/features.toml`, `spec/budgets.toml`,
    `docs/internals/{modules,packages,security}.md`, `docs/reference/errors.md`,
    `docs/guide/migration/0.6.0-m6.md`, `SECURITY.md`, and tests/tool/LSP/
    security suites.

- Concurrency extension (`deferred.concurrency_advanced` narrowed to
  traits/thread-local/stackful preemption/pointer nodes): generic payload
  handles `chan[T]`/`mutex[T]`/`atomic[T]` with Send/Copy/drop bounds
  (`E0332`/`E0343`/`E0349`), type-table interning/interface keys, channel
  try/closed probes, payload mutex get/swap, atomic payload widths/wrapping;
  explicit relaxed/acquire/release/acq_rel/seq_cst orderings and fences via
  `*_ord` string-literal builtins (`E0373`); channel `select` with
  recv/send/closed/default arms, deterministic cyclic fairness cursor and
  global select wakeup (`E0372`); scoped threads `scope { ... }` with
  auto-join cleanup, Share-checked enclosing-local borrows and `E0331`/`E0332`
  restrictions; `async`/`await` FIFO M:N task executor with `task_set_workers`,
  cancellation (`task_cancel`, `task_cancelled`), cancellable `task_sleep_ms`,
  and pending-skip/cooperative cancellation; unchecked-gated futex-style
  `atomic_wait`/`atomic_wake_one`/`atomic_wake_all` (`E0350`); implemented
  across lexer/parser/AST/sema, bytecode v9 (scope/select opcodes and async
  spawn flag), VM, C emitter/native, Python reference interpreter,
  verifier/analyzer/optimizer/proof, formatter/LSP/lint/doc/pkg
  interfaces/artifacts/tree-sitter/editors, spec/grammar/features/budgets/
  diagnostics/docs, and conformance/Tsan tests. Runtime ABI bumps to 6.
- Bootstrap Phase 4 generics/prelude/collections closure: `bootstrap/` now
  implements explicit generic type parameters (up to 8 per declaration with
  `P: Trait + ...` bounds) on structs, enums, functions, implementations, and
  methods; deterministic cached monomorphization with depth-32 rejection
  (`E0343`), type substitution into signatures/fields/payloads/contracts and
  deep-cloned generic function/method bodies; static traits with supertraits,
  `Self` method declarations, signature matching after `Self`/parameter
  substitution, coherence/unification overlap rejection, concrete and symbolic
  target-bound checking, and direct static method dispatch (`E0362`–`E0367`
  host code/span/base-message parity); auto-loaded `stdlib/prelude.agr`
  providing `Option[T]`/`Result[T,E]` and all host prelude helpers; valid
  postfix `?` Result propagation with operand consumption and early
  return/ensures/drop cleanup; new `slot_get_opt[T]`/`slot_try_push[T]`
  builtins; and compilation/parity for the generic stdlib subset
  `core`/`math`/`text::string`/`collections/{vec,map,set}`. Updated lexer
  (`pub`/`trait`/`impl`/`fn` reserved keywords; token kinds `pub`=86, `trait`=87,
  `impl`=88, `fn`=89 merged with HEAD), parser (generic args/type-parameter
  scopes, trait/impl/method syntax, method-call postfix), sema, C backend
  (dependency-ordered aggregate typedefs, generic instances, method calls,
  Result early returns, slot option intrinsics), tests (`generics_prelude`,
  `stdlib_generics`, generic/trait/stdlib conformance parity, 18 new negative
  fixtures covering E0328/E0348/E0349/E0362–E0367; removed obsolete
  `bad_feature`), and `spec/bootstrap.md`/`docs/internals/bootstrap.md`/
  selfhosting guide/features/production-plan docs. Inhabited recursive
  aggregates/boxed layout remain outside the bootstrap subset and are rejected
  cleanly with `E0328`; host tooling/other deferred surfaces remain host-side.

- Production-track Phase 2 backend/runtime performance and tiering work:
  * **Verified optimizer/check elision:** range analysis now propagates
    div/mod result intervals for unsigned/nonnegative signed dividends and
    positive divisors, uses delayed sign-aware loop back-edge widening
    (`ANALYZE_WIDEN_AFTER = 12`) with sign-preserving signed arithmetic
    fallback intervals, preserves comparison/value origins across loop joins
    only when fresh on each incoming path, invalidates stale stack origins on
    stores, and clears per-PC proof bits on each re-evaluation so only the
    converged final state contributes proofs. Wide-loop signed overflow
    retains its `R0002` trap (new `trap_loop_overflow` fixture); bounded
    modulo recurrence checks elide soundly (`hash` ratio improved from ~1.00x
    to ~0.87x C on pinned local runs). Added unit tests and optimizer fixtures
    `divmod_ranges.agr`, `array_field_access.agr`, `trap_loop_overflow.agr`.
  * **C emitter:** fuses immediately consumed aggregate
    `DEREF_LOAD`/`LOAD` + `FIELD_GET`/`ENUM_TAG`/`ENUM_PAYLOAD` into direct
    typed field/tag/payload reads and fuses local-array/struct-reference array
    element accesses (simple `LOAD`/`PUSH_I64` or integer-`CAST` indices)
    into direct `.d[ag_i]` expressions without whole-array union copies;
    preserves bounds/trap checks, `#line`, determinism, and disables fusion
    under `--trap-frames`. New golden
    `tests/golden/inputs/aggregate_array_access.agr` plus refreshed
    `optimizer_checks` C snapshots; generated C for the JSON parser dropped
    from whole-array copies to direct access.
  * **Runtime:** no-hook allocator fast path uses lock-free C11 atomic
    counters while hook installation selects the mutex-serialized hook path
    (4-thread 4M alloc/free microbenchmark ~121 ms → ~70 ms locally); ABI
    remains version 6 and hook/counter/NULL/trap semantics are unchanged.
    `slot_get_opt` sentinel remains branchless; a candidate slot-load/store
    sentinel rewrite was measured and reverted as a regression.
  * **Optional tiers and flags:** added opt-in `--backend=llvm`/`--emit=llvm`
    (deterministic clang compilation/IR preview of the same verified C),
    `--lto` (host `-flto` compile+link), and C-backend-only
    `--pgo-generate=<dir>`/`--pgo-use=<dir>` (`-fprofile-generate`/
    `-fprofile-use` + `gen.gcda` validation). Default `--backend=c`/`cc -O2`
    path and budgets are unchanged; optional tiers omit DWARF (`-g0`) and use
    fixed random-seed/relative prefix maps plus cache keys including backend,
    LTO, PGO paths, and profile digest so fresh and cache-hit artifacts are
    byte-reproducible. Updated CLI/help/golden snapshot, RFC 0008,
    backend-tiering/spec/runtime/packages/ABI/optimizer/trusted-core/unsafe
    audit docs and feature rows (`backend.llvm_tier`, `backend.lto_pgo`).
  * **Benchmark corpus and gates:** added `benchmarks/json` (JSON-like fixed
    array token parser), `benchmarks/drop` (deterministic RAII destructor
    traffic), and `benchmarks/map` (generic Map lookup/update + checksum
    mixing) with Aegir/C/Rust baselines and verified expected output, plus a
    10-dependency package DAG cold build budget timed at `-j1`/`-j4`, compile
    budget rows in `spec/budgets.toml`, and
    `tests/tools/check_bench_corpus.py`; Map insert scan returns early on
    valid unique keys. Reference `benchmarks/results/` summaries were left
    untouched by local runs (local runs use `--out`). Tools/native-cache
    suites cover backend selection, flag/diagnostic, determinism, LTO/PGO/cache
    isolation, and `make bench-strict` passes all 11 runtime benchmarks
    (local pinned ratios: json ~1.02, drop ~1.02, map ~1.02).
  * Refreshed `bootstrap/stage0/SOURCES.sha256` for host source changes.

- Recursive aggregate definitions (`deferred.recursive_aggregates`,
  narrowed to trait/interface bounds only): user `struct`/`enum` types may
  participate in direct, mutual, and generic by-value recursion when the
  strongly connected aggregate component is **inhabited** by a terminating
  enum variant (nullary or with a non-recursive payload path, such as prelude
  `Option[T]::None` or `List::Nil`). Accepted recursive aggregate values use
  boxed pointer-sized owned indirection: `layout_type` reports 8-byte/8-align
  values for recursive aggregate types and finite body layouts with recursive
  fields as 8-byte pointers; generated C emits forward `typedef struct
  ag_ty_N *ag_ty_N` declarations, `struct ag_ty_N` bodies with body/field
  layout assertions, and allocates one zeroed boxed body per construction via
  additive `rt_box_alloc` (tracked by runtime atexit cleanup; no new opcode,
  bytecode remains version 8, runtime ABI remains 5). Moving/reassigning recursive aggregates is an O(1) box-pointer
  transfer under existing move/borrow rules; `Send` derivation is coinductive
  for cycles; `drop`-managed recursive aggregates remain rejected `E0349`
  (no recursive drop glue); `@repr(c)`/FFI remains `E0351`/`E0330`. Uninhabited
  cycles (pure struct cycles, all-recursive enums, generic instantiations
  thereof) still report `E0328` at the closing field/payload type token, and
  generic instantiation depth > 32 remains `E0343`. Implemented across parser/
  AST/indexing, sema constructibility fixed point and cycle diagnostics, IR
  layout/verifier/analysis/optimizer (recursive type validation), VM (arena
  `Agg*` values already support cycles), native C emitter (boxed types,
  field/tag/payload access, topological type emission fixing forward struct
  declarations), Python reference interpreter (inhabited-cycle check and
  coinductive Send), package interface/artifact canonical recursive type keys
  and package layout strings, formatter/LSP/docs/tooling inputs, and
  `spec/`/`docs/` reference/memory/runtime/ABI/error/migration/coverage docs.
  Added conformance tests (`types/recursive_aggregates.agr`,
  `types/recursive_generic.agr`, `memory/recursive_moves.agr`,
  `concurrency/send_recursive.agr`, and `E0328`/`E0332`/`E0349`/`E0351`
  negative fixtures), recursive layout/layout-validation unit tests, and
  formatter/LSP/tree-sitter fixtures. `bootstrap/stage0/SOURCES.sha256` is
  refreshed for the host compiler changes; the bootstrap subset continues to
  exclude recursive aggregates.

- Deferred string format-specifier slice (completes `deferred.string_index_ops`):
  interpolation placeholders now accept `{expression:format_spec}` with
  alignment (`<` left, `>` right, `^` center), sign (`+` explicit positive,
  `-` default), zero/space padding, width `1..65535`, float precision
  `0..64`, integer radix/uppercase (`d`/`x`/`X`/`o`/`b`), and float notation
  (`f`/`e`/`E`/`g`/`G`). Type compatibility is enforced at exact specifier
  bytes (`E0360` invalid format specifier) for `str`/`bool` (optional `s`),
  signed/unsigned integers, and floats; lexical specifier-byte violations
  are `E0101`, empty specifiers/unknown/out-of-range/repeated components and
  incompatible flags report `E0360` at the first offending byte, and
  unsupported placeholder value types still report `E0306` at the expression
  start. Formatting is deterministic and C-locale (fixed/general/scientific
  precision, trailing-zero rules, `nan`/`inf`/`-inf` specials, sign and
  negative-zero preservation, zero padding after sign and space padding for
  specials, center padding with floor/ceil split). Each placeholder
  expression is evaluated exactly once left-to-right; any explicit format
  specifier (including on `str`) and any non-`str` placeholder uses one fresh
  exact-length buffer (core formatted in a 512-byte stack buffer; pad width
  up to 65,535), default `str` placeholders remain zero-copy views, and
  results over 65,535 bytes trap `R0013` at `$`. No new builtins, keywords,
  macros, or ambiguous print-prefix syntax are added: `$"..."` specifiers are
  the canonical formatting syntax. Implemented across lexer token scanning
  (`TK_FMT`), parser/AST/sema validation, IR lowering (`BC_STR_FROM` imm packs
  the `FormatSpec`; bytecode remains v8), verifier rejection of invalid/
  incompatible encodings, optimizer constant folding of formatted scalar and
  literal-string conversions (preserving combined >65,535 `R0013`),
  VM/native C emitter with additive `rt_format_spec_*`/`rt_str_fmt_*` helpers
  (ABI remains 5), Python reference interpreter, formatter/LSP/tooling
  walkers, tree-sitter grammar/queries/corpus, grammar EBNF (`format_spec`,
  production total 83), spec/features/budgets/diagnostics/errors/reference/
  runtime/ABI/optimizer/complexity/production-plan/bootstrap/coverage docs,
  new `semantics.string_format_specifiers`/`diag.E0360` rows (removing
  `deferred.string_index_ops`), 13 E0360 diagnostic fixtures + E0101/E0202/E0306
  updates, semantic/eval-order/optimizer/trap tests, unit/tool/LSP coverage,
  and refreshed stage0 source pin.
- Deferred loop-forms completion: `goto label;` statements and general statement
  labels `label: statement` (contextual `IDENT ":"` prefixes before non-loop
  statements; a label immediately before `while`/`for`/`loop`/`do` remains a
  loop label for `break`/`continue` and is also a `goto` target). Labels are
  function-scoped: general labels are unique across the function and may not
  conflict with loop labels, sibling loop labels may reuse a name but a `goto`
  to an ambiguous name is `E0354`, and unknown targets (including labels in
  another function) are `E0354`; `goto` inside a `defer` body is `E0357`.
  `goto` may target the same or an enclosing lexical scope (exiting inner
  blocks/loops runs their active `defer`/drop cleanup in reverse registration
  order) but jumping into a nested scope, bypassing a direct local/constant/
  `defer` declaration on a forward jump, or re-entering one on a backward jump
  is `E0361` at `goto`; backward `goto` cycles apply the loop outer-move ban
  (`E0401`). Labels do not introduce scopes; `label: S` preserves `S`'s
  guaranteed-return analysis while `goto` is false. Implemented across
  lexer/keywords (`goto` reserved, `E0347` rename hint), AST/parser, sema
  (function-wide label preparation/resolution, scope-entry and declaration-
  crossing validation, backward-goto move barriers, defer rejection), IR
  lowering (labels register code/drop boundaries; backward jumps emit cleanup
  inline; forward jumps with exited-scope cleanup use per-jump cleanup
  trampolines relocated ahead of an entry jump; no new opcode/bytecode/ABI
  change), VM/native C backend via existing `jmp`/cleanup instructions, Python
  reference interpreter (prepass checker, move barriers, exception-based block
  label dispatch and loop/label restarts), verifier/analyzer/optimizer walkers
  and equivalence fixtures, formatter/lint/LSP walkers, hover/definition/
  keyword completion for goto labels, tree-sitter grammar/queries/corpus,
  grammar EBNF (`goto_stmt`, `labeled_stmt`; 85 productions), and editor
  packages. Updated normative spec (`§01.5` keywords, `§02.1`/`§02.3`/`§02.13`
  grammar, `§05.1`/`§05.8`/`§05.10`/`§05.11`/`§05.17`, new `§05.18`),
  diagnostic registry (`E0354` message/scope update, `E0361`,
  `E0357`/`E0401` notes), feature matrix (removed `deferred.loop_forms`; added
  `syntax.goto_stmt`, `semantics.goto_labels`, `diag.E0361`), budgets with
  justification (41 keywords, 85 grammar productions, 76 compile diagnostics),
  error reference, language/compatibility/version/bootstrap/complexity/
  production-plan/migration docs, and tests: forward/backward/nested-loop/
  loop-label/cleanup parity (drop and defer interleaving), optimizer
  equivalence, negative `E0354`/`E0357`/`E0361`/`E0401`/`E0347` diagnostics,
  unit, formatter/lint, LSP, tree-sitter corpus, and bootstrap subset-exclusion
  fixtures (`goto`/labels reserved/rejected subset-only). The stage0 source pin
  was refreshed.
- Deferred `generic_constraints` slice (narrowed): explicit static-dispatch
  traits/interfaces, implementations with coherence/overlap rejection,
  generic bounds on structs/enums/functions/implementations/methods, generic
  implementations, method-level type parameters, supertraits, and trait method
  calls.
  * **Surface:** new reserved keywords `trait`/`impl`; `trait Name [: Super+...]
    { Ret method(Self first, ...); }` with signature-only `Self` methods (body/
    clause `E0362`), optional method type parameters/bounds, and supertraits;
    `impl[P: Bound+...] Trait for Type { methods... }` with exact method-set/
    signature/bounds matching (`E0365`) and unused-parameter/unknown-trait
    checks; `generic_params` accept `: Trait + ...` bounds (max 16 per param,
    `E0205`); postfix static calls `receiver.method[type_args](args)` with
    receiver-first evaluation. Generic bounds are checked at every concrete
    instantiation (`E0363` at the offending type argument; supertraits
    included); target-bound implication for generic impls uses rigid pattern
    matching; missing/ambiguous impls (`E0363`/`E0364`), overlapping/duplicate
    impls (`E0364` by first-order target unification with occurs checks),
    invalid impl/method dispatch (`E0365`), unsupported forms (`E0366`:
    generic traits/arguments/impls, associated type declarations/projections,
    higher-kinded type applications, trait objects, blanket impls), and
    supertrait/bound cycles or depth overflow (`E0367`) report exact spans.
  * **Semantics/stack:** method receivers are passed by value as `Self` with
    ordinary Copy/move/borrow rules (`E0401`/`E0402`) and no implicit borrow/
    dereference; methods lower to ordinary direct calls/monomorphized instances
    cached by `(template, Self + impl args + method args)` with no bytecode
    opcode/ABI/VM change or runtime metadata. Implemented in C parser/AST/
    sema/lowering (including generic body cloning), C verifier/LSP/lint
    walkers, the Python reference interpreter (lexer/parser/AST/sema/evaluator
    parity), formatter token handling, package interface descriptors (traits,
    impls, supertraits, bounds, method signatures participate in invalidation)
    and mono cache keys, tree-sitter grammar/queries/corpus, grammar EBNF
    (`trait_decl`, `impl_decl`, `bound_list`, `method_call`; `generic_params`/
    `postfix_expr` extended), and editor syntax files. Removed/narrowed
    `deferred.generic_constraints` to associated types/HK/generic traits/trait
    objects/inherent methods and `deferred.recursive_aggregates` to by-value
    recursion.
  * **Diagnostics/docs/tests:** registered `E0362`–`E0367` in diagnostics/
    errors/reference/migration/bootstrap docs (42 keywords, 86 grammar
    productions, 80 compile diagnostics); budgets justified; added positive
    conformance tests (`traits_basic`, `trait_generic_bounds`,
    `trait_move_dispatch`, optimizer `traits`), 33 diagnostic fixtures with
    verified spans, plus formatter/LSP/tool/package tests and unit coverage;
    refreshed `bootstrap/stage0/SOURCES.sha256`.

- Completed the deferred `globals_ext` scope: runtime-initialized/non-scalar
  and reference mutable module globals, restricted global borrows/pointers,
  and generic or contract-bearing non-extern prototypes.
  * **Globals:** `global NAME: Type = expr;` now accepts atomic scalar
    `bool`/int/`f32`/`f64` cells and synchronized `str`/`chan`/`mutex`/
    `atomic`/Copy-array/Send-struct-or-enum/`&T`/`&mut T` storage (`buf`,
    `Thread`, non-Send types, and references/drop-managed globals in spawning
    programs are `E0358`). Pure bool/integer constant initializers still fold
    statically; every other initializer runs before `main` in a hidden
    `__ag_init` function ordered by direct and transitive mutable-global
    dependencies (ties by combined declaration/load order across modules),
    with self/cyclic dependencies and reachable `spawn` rejected (`E0358`).
    Runtime loads/stores use seq-cst atomics for atomic scalars (including
    float-bit atoms) and a process-wide runtime lock with whole-cell copies
    for non-scalar values (compound/field steps are not atomic RMW; no silent
    data races). Non-Copy aggregate globals cannot be moved out by value
    (`E0401`); field/index/whole assignments copy back correctly. Drop-managed
    struct globals replace by destroying the old live value and on normal
    `main` return run their destructor once in reverse initialization order
    via hidden `__ag_fini` (single-threaded programs only). `lang run`,
    native C, and the Python reference interpreter share initialization/
    cleanup/synchronization parity.
  * **Borrows/reference globals:** temporary `&g`/`&mut g` borrows of mutable
    globals follow local borrow conflicts but are rejected in programs with
    `spawn` (`E0405`) and cannot initialize reference locals/returns (`E0408`).
    `global r: &T = &g;`/`&mut T = &mut g;` declares a static alias to an
    earlier-declared global of exact non-reference type; shared aliases may
    multiply, `&mut` is exclusive, direct uses of the aliased target are
    `E0402`, reference bindings are not assignable (`E0406`), and deref/field/
    call passing are supported.
  * **Prototypes:** prototypes may be generic and/or carry `requires`/
    `ensures` clauses. Generic prototypes match a generic definition template
    with identical type-parameter count and positionally alpha-equivalent
    return/parameter types; non-generic match resolved types. Each prototype
    clause must match a distinct same-kind definition clause structurally under
    positional parameter/type-parameter alpha-renaming (definition may add
    clauses); mismatches report `E0359`. Prototype entries (signatures and
    clause source text) are emitted in package interfaces and normalized IR
    preserves/handles hidden init/fini and `make_global_ref`.
  * **IR/bytecode/tooling:** bytecode/IR bumps to **version 9** (36-byte header
    with `init_index`/`fini_index`, 16-byte global records with
    `atomic`/`static`/`drop` flags, appended `make_global_ref` opcode; runtime
    ABI remains 5 with additive global-lock and float-bit atomic helpers).
    Updated AST/parser/lexer, sema passes/borrow/drop/contract checks, lowering,
    verifier/analyzer/optimizer, VM cells/mutex/clone ownership, native C
    emitter/runtime, Python reference interpreter, formatter/prototype `;;`
    style, lint walkers, LSP hover for runtime initializers/generic
    prototypes, package artifact/interface normalization, tree-sitter corpus,
    specs/docs/budgets/features (removing `deferred.globals_ext`), migration
    notes, goldens, and conformance/diagnostic/optimizer/tool/LSP/package/unit
    tests. Bootstrap subset continues to reject globals and prototypes
    cleanly; stage0 pin refreshed.
- M6 slices, raw pointers, dynamic-array literals, and unsafe pointer
  arithmetic (`deferred.slices_pointers` removed): `&[T]`/`&mut [T]` fat-pointer
  slice views over Copy scalar/`str` elements (16-byte `{ptr,len}` layout,
  `E0343`/`E0319`/`E0327` element/placement checks), fixed-array borrows
  `&arr`/`&mut arr` and checked range borrows `&arr[lo..hi]`, slice range
  slices `s[lo..hi]`, bounds-checked `s[i]`/`s[i] = v` (mutable slice locals,
  `E0404` shared write, `R0010` bounds), `slice_len` builtin (44 builtins),
  slice literal allocation/typing/borrowing/return rules (fresh process-lifetime
  tracked storage, empty `[]`, `R0013`), and dynamic-array literals in slice
  contexts (max 65,536 elements, `E0344`). Raw pointer types `*T`/`*mut T`
  (nullable Copy machine pointers, 8-byte layout, allowed in fields/payloads,
  rejected in FFI signatures `E0330`): explicit casts from references/slices
  and literal `0` (matched pointee/mutability, `E0324` mismatches), unary
  dereference/read and `*mut` stores, `p + n`/`p - n` and compound `+=`/`-=`
  with `i64` offsets and checked overflow (`R0002`); every pointer creation,
  dereference, store, and arithmetic operation requires a lexical `unchecked`
  block (`E0368` outside), null dereference/arithmetic traps `R0014` in
  VM/reference/native, alignment is guaranteed by typed construction, and
  non-null OOB/dangling dereference is the documented unchecked UB boundary.
  Implemented across AST/lexer (`..` token)/parser/sema (type resolution,
  layout, borrow/local/return/assignment rules, unchecked depth), bytecode v9
  appended type kinds (`TY_SLICE_SHARED/MUT`, `TY_PTR/PTR_MUT`) and opcodes
  (`make_slice`, `slice_new`, `slice_get`, `slice_set`, `slice_range`,
  `slice_len`, `ptr_null`, `ptr_add`, `ptr_sub`) with verifier/analyzer/
  optimizer support (no bounds/null/overflow check elision; inliner slot
  remap; local-copy invalidation), VM values/allocations/traps, native C
  emitter/runtime (`ag_slice`, `rt_slice_alloc`, `rt_ptr_add`, `rt_ptr_check`,
  `rt_trap` R0014), Python reference interpreter, formatter (`..` and
  pointer/slice type spacing), lint/LSP/package-interface/doc/verify walkers
  and type printing, tree-sitter grammar/queries/corpus, grammar EBNF
  (in-place type/postfix/lvalue updates; productions stay 89), specs
  (§03.22, §04.23, §07.12, updated §01/§02/§03.1/§03.2/§04/§05.14/§07/§08.2/
  §12.4, §19 subset), diagnostics registry (`E0368`, `R0014`; budgets
  44 builtins / 89 grammar productions / 83 compile diagnostics / 15 traps),
  error reference anchors and examples, budgets/complexity/unsafe-audit/ABI/
  pipeline/production-plan/migration docs, and conformance/trap/optimizer/
  diagnostic/tool/LSP/docs/unit/stage0-pin updates; deferred
  `deferred.slices_pointers` row removed.

- Error-values slice (typed exceptions and extended Option/Result
  combinators): the auto-imported prelude adds the non-generic `enum Error {
  Message(str), Code(i64) }` and 13 zero-allocation generic combinators
  (`option_map`, `option_and_then`, `option_or_else`, `option_unwrap_or_else`,
  `option_ok_or`, `option_ok_or_else`, `result_map`, `result_map_err`,
  `result_and_then`, `result_or_else`, `result_unwrap_or_else`, `result_ok`,
  `result_err`). Generic functions may declare static `fn(T...) -> R`
  parameters resolved at each call to a bare defined non-generic function name
  (target identity is part of the instantiation cache key; parameters erase to
  dummy `bool` ABI slots and calls lower to direct calls, with no runtime
  function pointers, closures, or allocation; violations are `E0370`).
  Statements `throw expr;` and `try { ... } catch (e) { ... }` carry typed
  `Error` values across function calls via per-thread pending-exception state
  with lexical inline cleanup (drops/defers in reverse scope order; `ensures`
  skipped on throw; cleanup bodies may not throw or call `may_throw` functions,
  `E0357`/`E0369`; non-`Error` operands and destructor throws are `E0369`).
  Traps `R0001`–`R0014` remain uncatchable, and an uncaught exception at
  `main` or a spawned-thread entry traps `R0015` (exit 101, no frame lines,
  after cleanup; exceptions never cross `spawn`; superseded by the
  error-values completion slice above, which propagates child exceptions
  through join/await/scope and prints preserved throw-site frames). Appended
  additive bytecode
  v9 opcodes (`throw`, `exc_check`, `exc_take`, `zero`), runtime TLS
  `RtException`/`rt_exc_*` helpers (ABI 5), VM/verifier/optimizer/analyzer
  support (exception functions conservatively skipped by optimizer rewrites,
  generic templates skipped by `lang verify` extraction),
  native C emitter cleanup/unwind and spawn/main `R0015` wrappers, Python
  reference interpreter, formatter/LSP/lint/package-IR walkers, tree-sitter
  grammar/queries/corpus and editor syntaxes, grammar EBNF/spec sections
  (§02.18, §03.22, §04.23, §05.18, runtime/diagnostics), feature matrix,
  budgets (47 keywords, 92 productions, 85 compile diagnostics, 16 traps, 22
  prelude items), error/reference/migration/bootstrap/RFC/complexity/pipeline
  docs, and conformance/diagnostic/thread/trap tests are implemented.
  `deferred.error_values` narrowed to runtime function values/closures,
  cross-thread exception propagation/backtraces, `?` on `Option`/custom
  errors, and constraint-based conversion (subsequently completed by the
  error-values completion slice above, which removes the deferred row); the
  known limitation that
  already-evaluated expression temporaries on the operand stack are not
  destructed on exceptional unwind is documented in §03.22/§04.23. The
  bootstrap subset continues to exclude error values; the stage0 source pin is
  refreshed by the release pin update.
- Deferred `compat_tooling` slice: versioned formatter configuration plus
  refreshed and additional editor packages.
  * **`lang.fmt.toml`:** a deterministic, strict line-oriented config subset
    (64 KiB max, 1023-byte lines, NUL/table rejection, regular files only)
    with required `schema = 1` and optional `line_width` in
    `1..2147483647` (default 100); canonical style (4-space indent, LF,
    spacing/comments) remains fixed. Each formatted file uses the nearest
    ancestor `lang.fmt.toml` (current directory for `--stdin`); `--config
    <path>`/`--config=<path>` and `$LANG_FMT_CONFIG` select an explicit file;
    `--no-config` disables config loading. Precedence is defaults < config
    `line_width` < `$LANG_FMT_LINE_WIDTH` < `--line-width=N`. Unknown keys
    (with nearest-match suggestion), duplicate keys, wrong types, unsupported
    schemas, malformed/oversized files, missing explicit paths, and
    symlinked/non-regular configs print `lang: error: ...` and exit 2 after
    preflighting all inputs before any source is read or written.
    `lang fmt --json` adds per-file `line_width`; LSP
    `textDocument/formatting` resolves the same config from the document path
    (invalid config logs and returns no edits). Implemented in
    `src/tools/fmt.c`/`fmt.h` shared by CLI and `src/tools/lsp.c`; CLI help,
    golden help snapshot, `spec/style.md`, `spec/tooling.md` §17.1,
    `spec/00-overview.md`, `spec/version.md`, feature matrix/budgets,
    CLI/tooling/coverage/internals/migration docs, and
    `tests/tools/run_tool_tests.sh` + `tests/lsp/run_lsp_tests.py`
    config/precedence/idempotence/error/preflight cases are updated.
  * **Editors:** tree-sitter queries cover current keywords/types/operators,
    attributes, labels, and references with a new safety corpus fixture;
    Vim adds `editors/vim/syntax/aegir.vim` and syntax wiring; VS Code updates
    the TextMate fallback grammar (full keyword/type/operator/float/label
    surface), fixes `language-configuration.json` JSON escaping, and declares
    `aegir.serverPath`; Zed/Helix docs note current surface and formatter
    config; a new Emacs package (`editors/emacs/aegir-mode.el` with font-lock,
    indentation, and Eglot LSP setup) is added. `tests/tools/check_corpus.py`
    validates all editor files, JSON syntax, and required surface tokens.
    The deferred `deferred.compat_tooling` row is removed in favor of the
    accepted `tooling.fmt_config` row with no language-budget increase.
- Bootstrap host-diagnostic parity for `E0312` missing return, `E0316`
  function/builtin name used as a value or assignment/borrow/dereference/match
  target, `E0340` direct/transitive cyclic imports (plus import depth),
  `E0342` generic-argument syntax on non-generic types/functions/struct
  literals/variant constructors and `Thread`/`buf` type arguments,
  `E0347` reserved-keyword identifiers (`const`/`loop`/`do`/`for`/`import`),
  `E0348` non-`Result` `?` rejection after operand type-checking, and `E0351`
  attribute validation (with valid `@repr(c)` structs rejected subset-only
  and documented). The subset compiler now lexes `?`/`@`/`const`/`loop`/`do`,
  records block closing-brace spans, checks guaranteed return structurally,
  tracks module loading state for cycle diagnostics, and reports host
  code/span/base-message parity for all newly covered checks. Valid generic
  declarations, valid `Result` propagation, module/block constants, match
  extensions, floats, valid `@repr(c)` acceptance, and package commands
  (`E0345`/`E0346`, not applicable to `langc`) remain outside the subset and
  are documented in `spec/bootstrap.md`, `docs/internals/bootstrap.md`, and
  `spec/diagnostics.md`. Added 19 negative bootstrap fixtures (87 total with
  host/stage diagnostic parity); spec/features docs updated, stage1/stage2/
  stage3 C and stage2/stage3 binaries remain byte-identical.
- Deferred string interpolation slice: `$"..."` interpolated string literals
  with literal chunks using ordinary escapes (`\n`, `\t`, `\\`, `\"`, `\0`)
  plus `{{`/`}}` brace escapes, and `{expression}` placeholders containing any
  full Aegir expression (nested braces/strings/match expressions and nested
  `$"..."` up to expression depth 256; empty `{}` is `E0203`, extra tokens such
  as a `:2` format specifier are `E0202`, stray `}` is `E0101`, unterminated
  literal/placeholder is `E0102`, bad escape is `E0104`, and total decoded
  literal chunks over 65,535 bytes are `E0107`). Placeholder expressions are
  checked with no contextual type: untyped integer/float forms default to
  `i32`/`f64` (`E0317`/`E0353`), supported Copy scalar values are `str`,
  `bool`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64`, and other types are
  `E0306` at the expression start. Values format deterministically using the
  exact `print_*` canonical rules (raw `str` bytes, `true`/`false`, base-10
  integers, canonical `nan`/`inf`/`-inf`/`-0` and `%.9g`/`%.17g` floats), with
  no quoting/escaping/specifiers. Expressions evaluate exactly once
  left-to-right; result length is bounded at 65,535 bytes and allocation or
  formatting failure traps `R0013` at `$`. Literal-only interpolation lowers
  to one static string (zero runtime allocation), a single `str` placeholder
  is a zero-allocation view, and dynamic parts allocate one fresh buffer per
  non-`str` conversion plus one per append; the optimizer folds constant
  scalar conversions (`push_*` + `str_from` -> `push_str`) and literal
  concatenations up to 65,535 bytes while preserving larger `R0013` bounds.
  Interpolation in `const` initializers is `E0352` at `$` and in contracts
  `E0333` at `$`; format specifiers were subsequently added by the string
  format-specifier slice above (`deferred.string_index_ops` removed).
  Implemented across lexer/token stream,
  AST/parser/sema, IR lowering with appended bytecode opcode `str_from` and
  verifier/analyzer/optimizer folding, VM, native C emitter with runtime
  `rt_format_*`/`rt_str_from_*` helpers (additive ABI, no version bump),
  Python reference interpreter, formatter token scanning/reindent
  round-trip, lint/LSP/verifier AST walkers, tree-sitter grammar/queries/
  corpus, grammar EBNF (two productions, 80 total), spec/features/budgets/
  diagnostic/error/reference/runtime/ABI/optimizer/bootstrap/coverage docs,
  and conformance, diagnostic, trap, optimizer, tool/formatter, LSP, and unit
  tests. The bootstrap subset continues to exclude `$"..."`, and the stage0
  source pin is refreshed.
- Loop-control-flow completion: `defer` statements and `for` loop contracts.
  `defer` is a new reserved keyword and `defer_stmt` (`defer statement`) is a
  direct block item whose body runs at exit of the innermost enclosing block
  scope in reverse registration order, interleaved with destructors by
  registration order, on normal fall-through, `return`, `break`/`continue`,
  and `?` (after `ensures` on function exit), once per loop iteration for
  loop-body blocks, with late value reads; traps abort immediately and do not
  run remaining defers/destructors, including traps inside a deferred body.
  Deferred bodies may not transfer control out (`return`/`?` or
  `break`/`continue` targeting outside the body), may not reference non-Copy
  outer locals/params, and misplaced `defer` (unbraced body/arm/initializer)
  is rejected; all invalid cases report new registered `E0357` at exact spans
  (`defer` keyword, jump keyword/`?`, or offending identifier). `for` loops
  now accept existing `invariant`/`decreases` `loop_clause` syntax after the
  header with `while`-matching runtime and static-verification behavior:
  `init` runs first, entry checks run before the first condition test,
  post-iteration checks run after `step` (after body/`continue`) before the
  next condition, `break` skips post checks, `R0008`/`R0009` trap locations
  agree, and proof extraction/generalized preservation handles `for` init/step
  and obligations. Implemented across lexer/keywords, AST, parser, sema
  (defer restrictions plus `for` clause slots/checks/move state), IR lowering
  (unified LIFO cleanup entries emitting defer bodies/drop calls at exits and
  `for` clause checks; no new opcodes/bytecode version/ABI change), VM/native
  C backend behavior via existing instructions, Python reference interpreter
  (parser, sema, scoped cleanup entries, `for` clause runtime/checking),
  verifier/proof extraction, optimizer/equivalence fixtures, formatter
  round-trip, lint/LSP walkers and completion keywords, tree-sitter
  grammar/queries/corpus, and grammar EBNF (`defer_stmt`, `for_stmt` clauses).
  Updated normative spec (new §02.14, §05.17; `for` contracts in §05.13,
  §13.3; drop/defer ordering in §07.9; deferred §00.6 now only `goto`),
  feature matrix/budgets, diagnostic registry/error/reference/migration/
  complexity/bootstrap/pipeline docs, and tests: defer order/control-flow/
  drop/trap/optimizer parity, `for` contract pass/fail/entry/continue/break/
  verify/optimizer, negative E0357/E0333/E0347/E0355 diagnostics, unit, tool
  formatter/lint, LSP hover/definition/completion, tree-sitter corpus, and
  docs examples. `goto` remains deferred with documented rationale
  (function-wide label namespace, CFG move/drop/borrow/cleanup dataflow and
  guaranteed-return/lowering support beyond structured control flow); the
  bootstrap subset continues to exclude `defer` and `for` loop contracts, and
  the stage0 source pin was refreshed.
- Deferred declarations slice (non-extern prototypes and restricted mutable
  module globals): `Type name(params);` at top level declares a signature-only
  non-generic, contract-free prototype that must match exactly one body-defined
  function with identical return and parameter types (`E0359` at the prototype
  name for missing/mismatched/generic/contract prototypes; one prototype plus
  one matching definition share the name, other duplicates remain `E0302`;
  prototypes emit no runtime record/bytecode). Explicit mutable module globals
  use `global NAME: Type = expr;` (top level only; new reserved keyword
  `global`, `global_decl` production), restricted to atomic Copy scalars
  `bool`/`i32`/`i64`/`u32`/`u64` with compile-time constant initializers folded
  before `main` (`E0358` for unsupported types, non-constant initializers,
  any reference to a mutable global, and compile-time traps; `E0304`/`E0317`/
  `E0319`/`E0327`/`E0352`/`E0405`/`E0333` reuse existing diagnostics for
  mismatches/range/void/references/constant use/borrows/contracts). Every
  global read/assignment/compound step is a sequentially consistent atomic
  load/store, so `spawn` threads cannot create silent data races; globals share
  the flat cross-module value namespace, may be shadowed by locals/block
  constants, and have no address/borrow. Implemented across lexer/AST/parser/
  module loader, sema passes (signature/prototype matching/constant/global/
  body) and name/type/thread-safety checks, IR lowering and bytecode **v8**
  (28-byte header with `nglobals`, 12-byte global records, `global_load`/
  `global_store` opcodes), verifier/analyzer/optimizer preservation, VM shared
  atomic storage, native C emitter (`_Atomic` file-scope globals and
  `atomic_load_explicit`/`atomic_store_explicit`, `memory_order_seq_cst`),
  Python reference interpreter locked global cells, formatter/LSP/lint
  walkers, package interface/IR normalization, tree-sitter grammar/queries/
  corpus, editor keyword lists, EBNF and normative spec/features/budgets/
  diagnostics/errors/reference/migration/bootstrap docs, goldens, and
  conformance/diagnostic/optimizer/tool/LSP/unit tests. Budgets with
  justification: +1 keyword (`global` => 40), +1 grammar production
  (`global_decl` => 82), +2 compile diagnostics (`E0358`/`E0359` => 74); no
  new builtins, traps, lint warnings, or prelude items. Runtime-initialized or
  non-scalar/aggregate/`str`/float/reference globals, global borrows/pointers,
  and generic/contract-bearing prototypes remain deferred
  (`deferred.globals_ext`); the bootstrap subset still excludes them and the
  stage0 source pin is refreshed.
- Deferred string operator slice: string byte indexing `s[i]` and bytewise
  lexicographic ordering comparisons `< <= > >=` on `str`. `s[i]` requires a
  `str` base and `i64` index (`E0344` at `[` for a non-array/non-`str` base or
  index assignment, at the index expression for a non-`i64` index), yields the
  `i32` byte `0..255`, follows the existing byte-oriented UTF-8 model of
  `str_byte`/`str_slice`, is immutable, and traps `R0011` for negative or
  `>= str_len` indices. String ordering compares unsigned bytes
  lexicographically (shorter proper prefix first), returns `bool`, never
  traps, distinguishes `==`/`!=` equality (`str_eq`) from ordering, and
  rejects mixed `str`/non-`str` or non-numeric operands with `E0314` at the
  operator. Implemented across sema/AST, IR lowering and appended bytecode
  opcodes (`str_get`, `lt_str`/`le_str`/`gt_str`/`ge_str`) with
  verifier/analyzer/optimizer support (peephole folding of literal string
  comparisons and in-range literal string indexing while preserving `R0011`
  traps), VM, native C emitter (`rt_str_byte_fast`), runtime helper
  `rt_str_cmp`, Python reference interpreter, and constant-expression folding.
  Updated formatter/LSP round-trip and hover tests, tree-sitter corpus,
  EBNF/grammar prose, spec/features/budgets/diagnostic/error/reference/runtime/
  ABI/optimizer/bootstrap docs, and added conformance, diagnostic, trap,
  optimizer, unit, tool, and LSP tests. At this slice string interpolation and
  format macros remained deferred; both were accepted by the interpolation and
  format-specifier slices above (`deferred.string_index_ops` removed). The
  bootstrap subset continues to exclude the new string operators, and the
  stage0 source pin is refreshed.
- Block-scope compile-time constants: `const NAME: Type = expr;` is now a
  `block_item` as well as a top-level declaration. Block constants are
  lexically scoped and shadowable (including module constants, outer block
  constants, and locals), evaluated in declaration order at compile time,
  folded to literals at every use (no runtime storage/bytecode), and use the
  same types, constant expressions, and diagnostics as module constants
  (including self-reference cycle `E0352`; a conflicting duplicate in the same
  block is `E0302`; a forward reference to a later block constant is not in
  scope and reports `E0301`/`E0316`; local/parameter references are `E0352`).
  Block constants are visible in loop clauses in their enclosing block (bool/
  integer only, `str` is `E0333`) but not in function contracts (checked
  before the body), and are not exported across modules/package interfaces.
  Host sema/AST/lowering/verifier walkers, Python reference interpreter,
  formatter, lint/LSP hover-definition-completion walkers, tree-sitter
  grammar/queries/corpus, grammar EBNF, specs/features/budgets/errors/docs,
  conformance/diagnostic/unit/tool/LSP tests are updated. Mutable global
  variables and non-extern prototypes were deferred at this point in the slice
  sequence and are implemented later in the restricted declarations slice above
  (`global` atomic bool/integer scalars and prototype matching; advanced forms
  remain deferred in `deferred.globals_ext`). Bootstrap subset still rejects
  module and block constants.
- Deferred loop forms: `loop { ... }` infinite loops, post-test
  `do { ... } while (cond);` loops (required block body; condition evaluated
  in the enclosing scope after the body), and loop labels `name:` on
  `while`/`for`/`loop`/`do` with labeled `break name;`/`continue name;`.
  Labels are contextual `IDENT ":"` before a loop keyword and are visible in
  the labeled loop's body; sibling loops may reuse a label, while a duplicate
  active label, unknown labeled jump, or label before a non-loop statement is
  `E0354` at the label identifier. Contracts on `loop`/`do` are rejected with
  `E0355` at the clause keyword (only `while` keeps `invariant`/`decreases`);
  `goto`, `defer`, and `for` loop contracts remain deferred. Implemented
  across lexer/AST/parser/sema (move ban and post-loop restore, guaranteed
  return false), IR lowering/VM/native C emitter (drop cleanup on labeled
  exits), Python reference interpreter, verifier/lint/LSP walkers, formatter
  (`} while (...)` joining and round-trip), tree-sitter grammar/queries/corpus,
  grammar EBNF/spec/features/budgets/diagnostic/error/reference/guide/migration
  docs, and conformance, diagnostic, optimizer, LSP, formatter, unit, and
  parity tests. Budgets with justification: +2 keywords (`loop`/`do` => 38),
  +3 grammar productions (`loop_label`/`loop_stmt`/`do_stmt` => 76),
  +2 compile diagnostics (`E0354`/`E0355` => 70); no new builtins, traps,
  warnings, or prelude items. The bootstrap subset still excludes the new
  loop forms, and the stage0 source pin was refreshed for the host `src/`
  changes (stage1/stage2/fixpoint and selfhost parity re-verified).
- Match extensions (deferred match feature): match as an expression,
  wildcard `_` patterns, bool literal patterns, integer literal patterns
  (including negative literals, range-checked with `E0317`), and match guards
  `pattern if expr => ...`. Match statements and expressions accept any
  enum/bool/integer scrutinee expression (directly-named local variables keep
  shared-borrow/no-move semantics; other expressions are evaluated once), and
  match-expression arms are comma-separated expressions with consistent
  non-void result typing (contextual expected type, else first concrete arm
  type with untyped literal typing/defaults; `E0356` for arm mismatches/void
  arms). Guards are bool (`E0307`), evaluate after payload bindings, and do not
  contribute to exhaustiveness; unguarded coverage follows enum/bool/integer
  rules (`E0325`), and duplicate/unreachable/incompatible patterns keep
  `E0326`/`E0323`/`E0302`. Implemented across host parser/AST/sema/IR
  lowering (existing bytecode ops only; verifier/optimizer/analyzer unchanged
  except AST walkers), VM, native C emitter, Python reference interpreter
  (including match-expression values and guard fallthrough), formatter
  round-trip, LSP/lint/verify walkers, tree-sitter grammar/queries/corpus,
  grammar EBNF, specs/features/budgets/errors/language/guide/bootstrap/
  complexity docs, and conformance/diagnostic/optimizer/unit/tool/LSP tests.
  Added `match_expr`/`match_expr_arm` productions and `E0356` (budgets: 78/80
  productions, 71/71 compile diagnostics; no new keywords/builtins/traps/
  warnings/prelude items); existing enum match statements and diagnostics are
  preserved. The bootstrap subset compiler keeps its local-enum statement
  match and does not accept the new match extensions.
- Deferred declarations (module constants): top-level immutable compile-time
  constants `const NAME: Type = expr;` with mandatory explicit types (`bool`,
  `i32`, `i64`, `u32`, `u64`, `str`). Supported initializers are literals,
  references to other module/imported constants (forward order allowed, cycles
  rejected), parentheses, unary `-`/`!`/`~`, binary arithmetic/bitwise/shift/
  comparison/equality/logical operators with short-circuiting, and integer/
  bool casts; evaluation folds each constant into a literal at every use (no
  runtime storage or bytecode constant record). Signed overflow, division/
  modulo by zero, and out-of-range shift counts are compile-time `E0352` at the
  operator (unsigned wraps; short-circuit skips unevaluated operands). Constants
  are visible across loaded modules in the flat namespace (duplicates `E0302`),
  share the function/builtin namespace, can be shadowed by locals, and are
  immutable (assignment `E0352`, borrow `E0405`, dereference `E0329`); they work
  in contracts, loop clauses, and all value positions. Added the `const`
  keyword, the `const_decl` production, and `E0352`, with budget
  justifications. Host lexer/parser/AST/sema/
  evaluator/lowering, verifier, lint/LSP/doc/package-interface walkers (LSP
  hover/definition/completion/symbols and interface descriptor invalidation),
  Python reference interpreter, formatter round-trip, tree-sitter grammar/
  queries/corpus, grammar EBNF, specs/features/budgets/errors/language docs,
  conformance/diagnostic/unit/tool/LSP tests updated. Mutable global variables
  and non-extern prototypes were deferred at this point and are implemented
  later in the restricted declarations slice above (advanced forms remain
  deferred in `deferred.globals_ext`); the bootstrap subset still rejects
  module and block-scope constants.
- IEEE-754 floating-point vertical slice (`f32`/`f64`): two new built-in type
  keywords, decimal floating-point literals with fractional/exponent forms and
  underscores (contextually typed; no suffix/inf/nan spellings; `.` remains
  field access), round-to-nearest-even literal conversion with `E0353` on
  overflow or nonzero underflow-to-zero, `+ - * /`, unary `-`, comparisons and
  equality (NaN unequal/ordered-false, `-0.0 == 0.0`), non-trapping IEEE
  division-by-zero infinities/NaN, compound `+= -= *= /=`, explicit total
  casts (bool/int/float to int/float with saturating float-to-int and NaN->0),
  Copy/Send scalar support in structs/enums/arrays/references/generics/slots,
  `@repr(c)`/`extern "C"` `float`/`double` layout and headers, and
  `print_f32`/`print_f64` canonical output (`nan`/`inf`/`-inf`/`-0` or
  `%.9g`/`%.17g`). Implemented across lexer/AST/parser/sema, bytecode v7
  opcodes + verifier/analyzer/optimizer (constant folding preserves IEEE
  NaN/-0/inf/div-by-zero semantics and never elides float identities), VM,
  native C emitter/runtime helpers (ABI 5), Python reference interpreter
  (exact binary32 rounding), formatter, LSP/tool type names, tree-sitter
  grammar/corpus, EBNF/spec/diagnostic/feature/budget/docs, and conformance,
  diagnostic, optimizer, FFI, unit, formatter, and tree-sitter tests.
  Contracts remain bool/integer only (`E0333`), and the bootstrap subset
  continues to exclude floats (`spec/bootstrap.md` §19.1). Budgets with
  justification: +2 keywords (`f32`/`f64`), +2 builtins (`print_f32`/
  `print_f64`), +1 diagnostic (`E0353`), +1 grammar production (`float_literal`);
  combined totals are 36 keywords, 73 grammar productions, 43 builtins, and 68
  compile diagnostics.
- Deferred reference-storage subset: lexically scoped reference locals
  (`&T r = &x;`, `&mut T r = &mut x;`, shared reference copies) with borrows
  active until the enclosing scope ends, and non-escaping reference returns
  (`&T`/`&mut T`) whose result must derive from a reference parameter.
  Borrow rules reuse `E0401`–`E0407`; copying a `&mut` reference into a local
  is `E0402`, and escaping returns, local-origin returns, or unprovable
  reference-local initializers are the new `E0408`. Dereference now accepts
  reference-returning call expressions, and reference-returning calls retain
  argument borrows through the enclosing statement. Host sema/verifier,
  VM/native codegen, Python reference interpreter, conformance/negative/parity
  tests, spec/feature matrix/docs are updated; reference fields/payloads and
  aggregate reference storage were deferred at that slice and are now accepted
  (see the reference-storage entry above).
- Phase 2 optimizer invariants and equivalence: the typed/bytecode optimizer
  now verifies the module before and after every pass (module-wide inline,
  peephole, DCE, local-copy, and check-elision rounds) and fails closed with an
  `E0000` diagnostic naming the phase, pass, and function if a pass ever
  produces invalid IR. Boolean constant equality now folds in the peephole
  pass. Per-function final-module check statistics classify overflow/division/
  bounds sites as elided or retained, exposed deterministically by
  `lang build -v` and as a `{"schema_version":1,"optimizer":...}` stderr line
  with `-v --json` (before timings JSON). Added
  `tests/optimizer/run-optimizer-tests.sh` (`make optimizer-test`) comparing
  optimized/unoptimized behavior and trap/frame parity across VM, reference
  interpreter, and native `-O0`/`-O2`/`--no-check-elision`/`--trap-frames`
  builds, targeted aggregate/array mutation and check-elision conformance
  fixtures, invalid-module/stat-accounting unit tests, and `-O0`/
  `--no-check-elision` optimizer IR/C goldens.
- Bitwise and shift operators: integer `&`, `|`, `^`, `<<`, `>>`, unary `~`,
  and compound assignments `&=`, `|=`, `^=`, `<<=`, `>>=` with precedence
  between relational and additive (prefix `&` remains borrow, `&&`/`||` remain
  logical, and `[...]` generic arguments never conflict with `>>`). Bitwise
  ops use two's-complement bits and never trap; `<<` discards high bits,
  signed `>>` is arithmetic, unsigned `>>` is logical, and an out-of-range or
  negative shift count traps `R0002` (reusing the registered trap and `E0314`
  operand diagnostics; no new keywords/diagnostics/traps). Host
  lexer/parser/AST/sema/IR lowering and verifier/analyzer/optimizer
  (constant folding preserves invalid-shift traps), VM, native C emitter
  (`rt_shl_*`/`rt_shr_*`), Python reference interpreter, formatter,
  tree-sitter grammar/corpus, spec/grammar/features/budgets/docs, unit and
  conformance/parity/optimizer/trap/diagnostic/formatter tests are updated;
  bootstrap subset still excludes bitwise/shift per `spec/bootstrap.md`.
- Compound assignment language support: `+=`, `-=`, `*=`, `/=`, and `%=` are
  single-token statement forms for integer locals, fields, array elements, and
  dereference targets. Host lexer/parser/sema/IR lowering, checker, VM/native
  emitters, verifier symbolic tracking, Python reference interpreter, canonical
  formatter, tree-sitter grammar, bootstrap compiler stages, and parity tests
  are updated; spec/grammar/diagnostic docs and complexity budgets track the
  new `compound_op` production. Trap semantics reuse `R0001`/`R0002`, and
  invalid target/RHS types report `E0314` at the compound operator.
- Phase 1 safety hardening: `Send` derivation is recursive over struct fields,
  enum payloads, and arrays (rejecting `buf`, `Thread`, and references in
  aggregates with `E0332`); indirect by-value recursive aggregates are rejected
  with `E0328` before layout/codegen; void-function fallthrough checks `ensures`
  before scope destructors across VM, native, and reference execution; stdlib
  map/set buffer releases are documented as explicit `unchecked` invariant
  sites. Follow-up hardening: nested `Thread` aggregate rejection and
  nested/generic drop-aggregate rejection are recursive and parity-checked
  across host/reference; reference aggregate-cycle and bounds handling no
  longer depends on traversal depth; dereferencing assignment (`*r = v`) drops
  the old pointee before storing; `rt_buf_free` keeps the tracked handle valid
  so repeated/aliased frees are idempotent; export signatures and `@repr(c)`
  headers are verifier-checked with field-offset assertions; `lang audit`
  validates schema/unique ids/required fields, requires exact/realpath waiver
  matching (rejecting suffix spoofing), and rejects non-printable annotations,
  tested over the whole stdlib plus an inline `buf_free` boundary checker.
  Verifier soundness tests cover `?`, compound field/index/deref/local
  fragments, and LSP hover/definition/completion walkers cover `unchecked`,
  `?`, `drop`, `@repr(c)`, and exported functions. Optimizer local-copy
  forwarding now invalidates across aggregate field/array mutations. Bootstrap
  stage1/stage2 gained recursive `Send` checks, compound assignment parity,
  scalar `*p` parameter-reference dereference reads/writes/compound
  assignment, recursive drop-in-aggregate validation, runtime per-local drop
  flags (discarded temporaries, move/assignment source clearing,
  reassignment-after-move, self-assignment, and dereference pointee replacement),
  index/dereference target evaluation before RHS in assignment statements,
  and negative/determinism parity for invalid dereference/drop/unchecked cases,
  with updated stage0 pin and selfhost coverage. Normative docs corrected stale
  claims about string equality, program arguments, keywords, grammar
  productions, and bootstrap dereference coverage.
- Phase 3 production package/compile architecture: stable per-package
  interface descriptors (`aegir-interface 1`: exports, types, generic
  signatures, ABI/layout hashes), content-addressed per-package normalized IR
  artifacts keyed by compiler/IR/ABI/target/flags/features/source/dependency
  interface hashes, monomorphization cache keyed by template source +
  instantiation with body SHA-256 validation, DAG-scheduled `-j` parallel
  package artifact builds, incremental invalidation (body-only dependency
  changes keep dependent artifacts stable), deterministic artifact/cache
  tests, and corruption/concurrency recovery. Follow-up hardening: package
  executable cache keys include compiler executable/`CC`/`rt.h` identities,
  cached `run --release` forwards `--` program arguments, `--link` builds
  bypass the executable cache, and package cache reads/hashes/writes use
  bounded `O_NOFOLLOW` I/O; interface cache keys include compiler/IR/ABI
  identity. Spec/docs updated in `spec/packages.md` §15.4–§15.8
  and `spec/modules.md` §14.3.
- Production package manager: deterministic semver version solving across
  registry constraints; git dependencies pinned to commits; static registry
  HTTPS/`file://` fetches with SHA-256 checksums and optional Ed25519
  signatures (`registry_key`/`$AEGIR_REGISTRY_KEY`); `lang audit`; hardened
  tar/tar.gz archive extraction rejecting absolute/`..` paths, symlinks,
  links/devices, and oversized entries; explicit no-build-script policy;
  local-fixture tests with no external network (`tests/tools/run_pkg_phase3_tests.py`).
- Restored the documented `stdlib/core` module (`core_min_i64`, `core_max_i64`,
  `core_clamp_i64`, `core_abs_i64`, `core_i64_to_i32`,
  `core_i64_to_i32_trunc`, `core_i64_checked_add`) with generated docs and
  doc tests, required by `math` and the compile benchmark suite.
- Frontend hot-path reduction: stdlib and entry directories resolved once per
  compilation instead of per import, interface descriptor parse caching by
  source hash, and cached dependency package artifacts.
- Frontend compile-path indexing and line-table scanning (Phase 3 item 3):
  sema builds deterministic open-addressing name tables for source structs,
  enums, functions, and generic templates plus template/type-argument tables
  for monomorphized structs/enums/functions, preserving first-match
  declaration order and reuse of identical instances. Scopes larger than 12
  entries get a per-scope identifier hash index that preserves lexical
  shadowing; source line tables are built with `memchr` and exact-size
  allocation while keeping BOM/CRLF/trailing-newline spans identical.
  Unit tests cover line tables (multi-line, CRLF, BOM, empty, 512 lines) and
  large-scope/shadowing/generic-instance behavior; local `lang check`
  generic-heavy compile benchmark improved (~1.59 ms -> ~1.50 ms) and sema
  time in-process fell from ~0.30 ms to ~0.21 ms for the generic probe, with
  unchanged emitted C for the benchmark corpus; the stage0 source pin is
  refreshed. Parser/lexer throughput, arena/interning churn, and generic
  body-clone caching remain Phase 3 item 3 work.
- `spec/budgets.toml` tightened to production compile targets (hello check
  <10 ms, native hello build <100 ms, cold stdlib/medium/generic <1 s, cache
  hit <100 ms, incremental edit <200 ms) with justification.

- Bootstrap compiler Phase 4 progress: runtime contracts `requires`/`ensures`
  (with `result`/`old(param)`) and `while` `invariant`/`decreases` with
  normative `R0006`–`R0009` traps and pure-contract checking; enums with Copy
  scalar payloads, constructors, and exhaustive `match` with payload bindings;
  value-only `extern "C"` declarations/calls (scalar and flat scalar structs)
  with direct native C calls; and `spawn`/`Thread`/`join`/`detach` with Send
  argument checks and per-callee trampolines. `make selfhost-test` adds parity
  cases for all four areas, extern C helper interop, runtime trap-code parity,
  negative rejection, and deterministic C emission, while `make fixpoint`
  continues to enforce byte-identical stage1/stage2/stage3 C and stage2/stage3
  binaries. `spec/bootstrap.md` §19.5 now records evidence against each host
  retirement criterion; criteria 1, 2, and 4 remain unmet (generics/prelude/
  collections, reference locals/fields/returns, full tooling/diagnostic parity,
  no self-built releases), criterion 3 is partial because stage0 is still
  built by the host compiler, and criterion 5 (rollback plan) is met.
- Release hardening: `scripts/release.sh` now generates deterministic
  CycloneDX 1.5 SBOM and in-toto/SLSA-style provenance metadata via
  `scripts/release-metadata.py`, writes `SHA256SUMS`, and signs it with
  OpenSSL (`SHA256SUMS.sig`, `--sign-key`/`AEGIR_SIGNING_KEY`; non-dry-run
  signing required unless `--allow-unsigned`). New `scripts/verify-release.sh`
  verifies checksums, signatures (fail-closed), SBOM/provenance consistency,
  tarball path/symlink/hash safety, extraction-time version/stage0 pin, and
  optional offline bootstrap (`--bootstrap`). New `tests/release/` +
  `make release-test` cover reproducibility, signing policy, tamper rejection,
  and extraction.
- Platform hardening: `docs/internals/platforms.md` defines Tier 1 Linux
  x86-64/ARM64 support, toolchain prerequisites, and unsupported/untested
  platforms; `.github/workflows/ci.yml` adds an `ubuntu-24.04-arm` job and
  platform/release tests; `tests/platform/run_platform_tests.sh` +
  `make platform-test` check host OS/architecture/toolchain, docs/CI matrix,
  and VM/native parity.
- Security process: `docs/internals/security-process.md` and `SECURITY.md`
  document private intake, P0–P3 severity/response targets, CVE assignment,
  coordinated disclosure/embargo, advisory contents, signing-key rotation, and
  rollback/yank policy; `docs/internals/security.md`,
  `docs/internals/trusted-core.md`, `docs/internals/release-process.md`,
  `docs/reference/stability.md`, `benchmarks/README.md`, README, and
  `scripts/ci-local.sh`/CI are updated accordingly.

### Production-track Phase 1 safety model

- `Result` error propagation postfix `?` (`E0348`) with type checking, VM/native/reference lowering/parity, early-return `ensures`+drop behavior, and conformance/negative tests.
- Deterministic `drop Type { ... }` destructors/RAII (`E0349`): hidden drop flags, drop on scope exit/return/break/continue/`?`/reassignment/temporary discard/parameter exit, reverse declaration order, no double drops, no bytecode format change; move-out of non-Copy aggregate fields with conservative E0401 use-after-move.
- Explicit `unchecked "annotation" { ... }` boundary blocks (`E0350`) with required non-empty invariant/proof or `waiver: <id>` annotations, `spec/unchecked-waivers.toml` registry, `lang audit [paths...] [--json] [--waivers <path>]` site report (text/JSON, exit codes), and a documented stdlib single-owner buffer-release waiver (`stdlib-vec-free-001` in `stdlib/collections/vec.agr`) plus inline `unchecked` invariant boundaries in `map.agr`/`set.agr`.
- `@repr(c)` struct attributes (`E0351`), C-layout validation and `_Static_assert` assertions, `extern "C"` Aegir function definitions exported to C, and `lang build --emit=header` generated C headers; compiled C->Aegir interop tests in `tests/ffi/run-ffi-tests.sh`.
- `stdlib/sync` RAII `MutexGuard` (`mutex_guard`) built on `drop`, with concurrency/TSan conformance coverage (`tests/conformance/concurrency/guard_sync.agr`).
- New spec sections §03.18, §04.19, §05.14, §07.9–§07.11, §10.5, §11.4, §12.10, §17.9, §18.6; grammar productions `attribute`, `drop_decl`, `unchecked_stmt`; keywords `drop`/`unchecked`; diagnostics `E0348`–`E0351`; budgets updated to 33 keywords, 66 grammar productions, 65 compile diagnostics; migration guide `docs/guide/migration/0.6.0-m6.md` and compatibility §20.7; updated internals/complexity/security/unsafe-audit/trusted-core docs, reference docs, and CLI/help snapshot.
- Production-scope RFC set documented as accepted in `docs/rfcs/` (0001 ownership/lifetimes/`Drop`, 0002 slices/pointers/`unchecked`, 0003 error values/`?`, 0004 FFI contract, 0005 generic constraints/traits/monomorphization, 0006 concurrency, 0007 packages/separate compilation/caching/security, 0008 backend strategy), with the RFC index and production-plan Phase 0 item 4 status updated; each RFC records current accepted semantics separately from deferred/post-1.0 items and open policy decisions requiring maintainer sign-off.

### Remaining deferred

- Trait/interface generic constraints and methods, non-Copy generic collections, raw pointer/string/slice/callback FFI and ownership transfer, reference locals/fields/returns and lifetimes beyond parameter views, generic concurrency payloads/scoped threads, and version lane bump remain deferred as listed in `spec/features.toml`/`spec/00-overview.md`.

### Changed

- Package cache keys now include IR/ABI/target/check-elision hashes in
  addition to compiler/flags/features/source/dependency-interface/lock hashes.
- `lang.lock` gains `git`/`rev` and `registry`/`checksum`/`signature` fields
  for remote sources; path-dependency lock entries remain compatible.
- Package tree hashes exclude the generated `lang.lock` so lock refresh after
  a dependency body change does not spuriously invalidate dependent package
  artifacts while executable cache keys still include the lock hash.
- Deferred `git`/`registry`/`version` manifest rejection replaced by the
  production source/resolution implementation; old tests updated.

### Fixed

- `.gitignore` now anchors the `core`/`core.*` crash-dump patterns to the
  repository root (`/core`, `/core.*`) so the `stdlib/core/` module is tracked;
  added the missing `stdlib/core/mod.agr` and generated
  `docs/reference/stdlib/core.md` so `lang doc --check` and `import core` work
  from clean checkouts.

## [0.6.0-m5] - 2026-12-18

### Added

- Compatibility and migration: `docs/reference/stability.md`, `spec/compatibility.md` §20, `docs/guide/migration/0.6.0-m5.md`; `lang fix [files...] [--rule <name>] [--check] [--json] [--write]` with deterministic rules `deprecated-item`, `redundant-cast`, `unreachable-statement`; `@deprecated` doc markers, lint warning `W0200` and structured fixes shared with `lang lint --fix`; migration diagnostic `E0347` for M3 identifiers `for`/`import` reserved in `0.5.0-m4`; `tests/compat/<version>/` corpus for M0–M4 with migration/`lang fix`/manifest `compiler` constraint checks; deprecation of `os_channel_*` wrappers in favor of `chan_*` builtins.
- Real self-hosting subset compiler in `bootstrap/` (`main`, `common`, `lexer`, `parser`, `sema`, `codegen`) written in Aegir and compiled by both the host and itself; pinned host `stage0` (`bootstrap/stage0/`, `scripts/stage0-hash.sh`); `make stage0/stage1/stage2/fixpoint/bootstrap/selfhost-test`; byte-identical stage1/stage2/stage3 C emission and stage2/stage3 binaries with reproducible flags; dual stdlib subset compilation (`stdlib/io`, `stdlib/testing`, `stdlib/os`) and subset parity tests; `spec/bootstrap.md` §19 and internals bootstrap/selfhosting guides.
- File/program-argument runtime primitives `fs_read_file`, `fs_write_file`, `fs_exists`, `arg_count`, `arg_at` (bounded 4 MiB I/O, args after `--` forwarded to VM/native) for the bootstrap lane.
- Agent ergonomics: uniform versioned JSON diagnostics with `spans` (`endLine`/`endCol`), `notes`, `help`, structured `fix`; `lang version --json`; `lang run --json` result envelope with captured stdout/stderr; deterministic output/emission/cache-equivalence tests; unknown command/flag suggestions; `tests/agent/run_agent_tests.py` offline evaluation harness tracking lessons; complexity inventory `tools/complexity-report.py` + `docs/internals/complexity.md`; prelude budget in spec-check.
- Community/process: rewritten `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `.github/ISSUE_TEMPLATE/{bug_report,feature_request}.md`, `.github/PULL_REQUEST_TEMPLATE.md`, `docs/internals/{contributing-guide,design-review,agent-evaluation}.md`, and a tested "first change" onboarding walkthrough (`tests/onboarding/run_onboarding_test.sh`, `make onboarding-test`).

### Changed

- Version bumped to `0.6.0-m5`; bytecode/IR version bumped to 6; runtime ABI version bumped to 4 (also corrected the `AEGIR_RT_ABI_VERSION` header/assert mismatch).
- `lang run --json` now emits one deterministic JSON result envelope (`schema_version`, `diagnostics`, `exit_code`, `ok`, `trapped`, `stdout`, `stderr`); compile errors still use the diagnostics JSON schema. Plain `lang run` output is unchanged.
- Lint JSON diagnostic objects include `endLine`/`endCol`, `notes`, and `help` in addition to `fix`; `lang fix` shares the atomic fix application path with `lang lint --fix`.
- Fixed native C emission order for fixed-array types in struct fields/parameters/returns (array typedefs emitted before aggregate typedefs), restoring VM/reference/native parity for arrays in aggregates and parameters.
- Tuned the `fib` benchmark workload to `fib(28)` so it sits below the documented 10 ms measurement floor and the bench gate is not flaky under scheduler noise; tolerances/budgets are unchanged.
- Budgets: 39 builtins, 61 compile diagnostics, 8 lint warnings, 8 prelude items (justified in `spec/budgets.toml`); 31 keywords and 63 grammar productions at M5 cut (production safety extends to 33/67).
- Gate/CI: `make test` includes compat/fix/agent tests; `scripts/ci-local.sh`, `.github/workflows/ci.yml`, and `nightly.yml` add bootstrap stage/fixpoint/selfhost jobs, onboarding, complexity, and new tool tests; release dry-run includes the bootstrap/stage0 pin.

## [0.5.0-m4] - 2026-12-18

### Added

- Modules/imports (`import a::b;`), prelude auto-import, package manifests/lockfiles, content-addressed build cache, and path dependencies with features, `--locked`, `--offline`, `lang add/remove/update/fetch/vendor/tree`.
- Arrays `T[N]` with literals/indexing/bounds traps, `for (init; cond; step)` loops, string/assert/eprint/buffer primitives (`str_*`, `assert`, `eprint_*`, `buf_*`/`slot_*`), and monomorphized generics for structs/enums/functions; nested aggregates and prelude `Option`/`Result`.
- In-language standard library (`stdlib/`: prelude, core, io, math, os, testing, text::string, collections::{vec,map,set}) with contracts, explicit allocation, DAG check, and generated reference docs.
- Tools: `lang fmt` (comment-preserving idempotent canonical style), `lang lint` (typed AST rules W0101–W0106/W0199 with suppressions and fixes), `lang doc` (+ doc tests via `lang test --docs`), `lang test` (conformance/docs/native runner), `lang lsp` (JSON-RPC 2.0 stdio with UTF-16 diagnostics/formatting/symbols/completion/fixes), `lang bench` (Aegir/C/Rust baseline harness + compile/startup budgets).
- `spec/modules.md` §14, `spec/packages.md` §15, `spec/style.md` §16, `spec/tooling.md` §17, `spec/stdlib.md` §18; new diagnostics `E0340`–`E0346`, runtime traps `R0010`–`R0013`, lint warnings `W0101`–`W0106`/`W0199`; updated budgets (31 keywords, 63 grammar productions, 34 builtins, 60 compile diagnostics, 14 traps, 7 warnings).
- New conformance areas `m4`, `stdlib`, `lint`, runtime traps, tool/LSP/package/cache/stdlib/security/debug suites; tree-sitter grammar/queries + editors configs; reorganized `examples/` (`tour/apps/patterns/solutions`) and expanded `benchmarks/` with stdlib hot paths; docs, migration guide, and CI/local gates.

### Changed

- Version bumped to `0.5.0-m4`; bytecode/IR version bumped to 5; runtime ABI version 3.
- CLI help/version and per-command `--help`; versioned JSON outputs for tools/packages; `--color`/`NO_COLOR`, `--max-errors` accepted.
- Example paths (`examples/hello.agr` → `examples/tour/hello.agr`, etc.).
- Runtime allocation/string/buffer primitives and trap frames for new traps.

### Fixed

- Formatter CRLF/comment preservation, var slot assignment in nested blocks, LSP UTF-16 diagnostics parity, JSON fragment length bugs in tool outputs, array indexing codegen/VM parity.

## [0.4.0-m3] - 2026-12-18


### Added

- Contract surface (`requires`, `ensures`, `invariant`, `decreases`; `result`
  and `old(x)` in ensures), pure-syntax validation (`E0333`), always-on runtime
  checks (`R0006`–`R0009`), and `spec/contracts.md` (§13).
- `lang verify` with deterministic obligation IDs/hashes
  (`V<module>.<func>.<kind>.<n>`), built-in linear-arithmetic/bool solver,
  optional external SMT-LIB2 solver (`--solver`), per-obligation timeout,
  `--list`, `--json`, `--no-cache`, `--allow-runtime`, proof cache, waiver
  registry for `extern "C"`, and `build/verify/obligations.json` /
  `waivers.json` reports.
- Debug info and tooling: bytecode v4 line/column tables, native `#line`
  directives with `cc -g`, source-located trap frames (innermost→outermost,
  capped), `rt_set_loc`/`rt_frame_enter` runtime support, stable-order stage
