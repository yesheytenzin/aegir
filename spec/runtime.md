# Aegir M5 — Native Backend, Runtime ABI, and IR

This section is normative for M5 (superseding M3/M4 additions; bytecode v9
and ABI 7 extend the same contract; v7 added IEEE-754 float types/opcodes and
`print_f32`/`print_f64`; v8 added the module global table and
`global_load`/`global_store`; v9 adds global flags, hidden init/fini indices,
and `make_global_ref` for runtime-initialized/non-scalar globals and reference
globals, concurrency extension opcodes (`scope_enter`/`scope_exit`/
`scope_track`, `select_begin`/`select_arm`/`select_run`) and the async spawn
flag, plus ABI 6 typed/generic concurrency entry points and additive
typed-exception frame/thread-exception helpers (present in ABI 7); M5 adds
file/argument runtime helpers; the concurrency-advanced slice is additive over
bytecode v9 (global `BC_GLOBAL_TLS` flag) and bumps runtime ABI to 7 with
stackful task/timer, raw-pointer, thread-local storage, and per-thread
allocator entry points).

## §12.1 Native build pipeline and CLI

`aegir build <file.agr>` runs the same lexical, parse, and semantic phases as
`aegir run`/`aegir check` (on the first diagnostic it exits 1 with no backend
artifacts), then:

1. **Lower** the typed AST to the typed module/bytecode version 9 (adds
   `scope_enter`/`scope_exit`/`scope_track`, `select_begin`/`select_arm`/
   `select_run` opcodes, a spawn async flag, and generic builtin imm payload/
   ordering encoding)
   (`ir_lower_program`).
2. **Verify** the IR/bytecode (`bc_verify`); failure is internal `E0000`.
3. **Optimize** when the optimization level is >= 1 (`-O1`/`-O2`/`-O3`,
   default `-O2`; `--release` implies `-O2`). `-O0` disables front-end passes.
   The verifier runs before and after every pass.
4. **Emit plain C11** (`emit_c_module`) with deterministic type/string/function
   ordering, `#include "rt.h"`, `_Static_assert` layout checks, and no
   timestamps, absolute source paths, or random names. Aggregate field/tag/
   payload loads and array element accesses through local arrays or struct
   references are fused into direct element expressions when the stack value
   is consumed immediately (preserving whole-value copy semantics elsewhere
   and all bounds/trap checks); slot accesses use typed wrapper structs.
5. **Compile with the host C compiler** via `fork`/`execvp` with explicit argv
   (`cc -std=c11 -O<N> -g -Wall -Wextra -Werror ...`; `-Wno-infinite-recursion`
   is set because user recursion is defined and traps `R0003`), passing
   `-I<runtime-dir>`, `-fdebug-prefix-map=<tmpdir>=aegir-build`, and `-c` to
   produce an object file. **Link** in a second explicit-argv invocation with
   the prebuilt `librt.a` (or the runtime source fallback), plus `-pthread`
   and any `--link` inputs.
6. **Atomically install** the executable (compile to a temporary output name,
   then rename).

`--backend=native` replaces steps 4–5 with a direct backend that consumes the
same verified/optimized `BcModule` and emits a real ELF64 relocatable
object (`emit_native_object` in `src/codegen/emit_native.c`; deterministic
assembler/ELF writer in `src/codegen/native_x64.c`, A64 encoder in
`src/codegen/native_arm64.c`). Lowering emits baseline x86-64 (SSE2, SysV AMD64
ABI) or ARM64 (AAPCS64) machine code for every accepted bytecode v9
opcode and runtime ABI call: checked/unchecked integer arithmetic and
overflow/division traps, floats with canonical NaN/division semantics, casts,
struct/enum/array layout and field/payload access, recursive aggregate boxes,
strings/interpolation/formatting, slices/pointers, globals/drop, contracts,
typed exceptions (`rt_exc_*`), spawn trampolines/tasks, channel/mutex/atomic
payload helpers, select/scope opcodes, trap-frame tracking
(`rt_native_frame_enter`/`leave`/`set_loc` with source line/column), and
`extern "C"`/export symbols. The driver locates `librt.a` (prebuilt required;
a missing library is an exit-1 error) and links the object with the system
`ld` discovered from `PATH`/fallbacks plus CRT object, dynamic-linker, and
libc/libpthread discovery; `ld` is invoked with explicit argv and no shell.
Neither codegen nor linking invokes a C compiler (`cc`/`gcc`/`clang`) or
LLVM; `CC=$...` and `LLVM_CC` are ignored, `--lto`/`--pgo-*` are rejected for
`--backend=native` (exit 2), and `--link` object/library inputs are passed to
`ld`. Native objects are deterministic (fixed symbol/section ordering, no
timestamps/paths, `--build-id=none`, stable input object basename); the
direct backend also runs under `-O0`/`-O1`/`-O2`/`-O3` (selecting the same
verified IR optimizer) and `--trap-frames` parity. The target is the host
unless `--target=x86_64-linux|aarch64-linux` selects one. Either target can be
emitted on any host with `--emit=obj|asm`; linking for another target is an
exit-1 error (`cross-target native linking is not supported; use --emit=obj or
--emit=asm`), and an unknown target is a usage error (exit 2). Linking requires
an x86-64 or ARM64 Linux host; other hosts report an exit-1 diagnostic
(`native machine-code backend requires an x86-64 or AArch64 Linux host`). Missing
linker/toolchain/library diagnostics are exit 1 and never fall back to a C
compiler.

The default output path is `build/<config>/<stem>` (`config` is `debug` for
`-O0`, otherwise `release`); `-o <path>` overrides it. `--emit=c` prints the
generated C to stdout, `--emit=ir` prints the stable textual IR disassembly,
`--emit=cfg` prints the verified deterministic CFG/SSA view (§12.2),
`--emit=header` prints the generated C header (§11.4), `--emit=proof`
prints the deterministic JSON proof-carrying IR certificate (§17.10 of
`spec/tooling.md`), and `--emit=llvm` prints deterministic textual LLVM IR
lowered directly from the verified `BcModule` by the in-process C emitter
(`src/codegen/llvm.c`); it covers all bytecode operations, runtime ABI calls,
traps/contracts/exceptions, globals/drop, slices/pointers, concurrency,
builtins, extern/export symbols, DWARF line metadata, and `--trap-frames`
source locations, and never invokes `$CC`, `clang`, or `$LLVM_CC`. `--emit=obj`
writes the deterministic ELF64 native object to stdout, and `--emit=asm`
writes the deterministic native section/symbol/relocation listing to stdout;
both are produced in-process by the native emitter and never invoke `cc`,
`clang`, `as`, or `ld`. None of the `--emit` modes invokes the C
compiler/linker `cc` to produce a program. `--backend=c` selects the default
deterministic C emitter + host `cc` path; optional `--backend=llvm` lowers
the same verified `BcModule`/optimizer result directly to textual LLVM IR and
compiles/links that IR with `clang` (or `$LLVM_CC`; `llc`/LTO toolchain use
is supported), and is never the default; `$CC` is not invoked by
`--backend=llvm`. `--backend=native` selects the direct machine-code
backend above. Unknown backend names/modes and `--emit=*` with `-o`/`--json`
are usage errors (exit 2); a missing LLVM compiler or native linker is a
compile error (exit 1).
`--lto` is off by default and adds host `-flto` to compile and link for
`--backend=c` or `--backend=llvm`. In package builds, `--lto` partitions the
verified module into deterministic per-module compilation units (entry unit
owns `main`/globals; dependency/root modules form separate units with
cross-module symbols/globals/spawn trampolines resolved through the link),
compiles each unit with `-flto` (C or direct LLVM IR), and links all units
with full LTO bitcode/objects; package cache keys and fresh-build binaries
remain deterministic. `--pgo-generate <dir>` (compile/link with
`-fprofile-generate=<dir>`) and `--pgo-use <dir>` (compile with
`-fprofile-use=<dir> -fprofile-prefix-path=<tmpdir> -fprofile-correction`)
are opt-in C-backend-only flags requiring an existing directory (`--pgo-use`
requires the generated `<dir>/gen.gcda` profile and rejects `--backend=llvm`,
`--backend=native`, conflicting PGO modes, and all `--emit` modes with exit
2). Optional LTO/PGO builds omit DWARF (`-g0`), pass
`-frandom-seed=aegir-build` and a relative `-fdebug-prefix-map` for the
temporary directory so repeated and cache-hit builds are byte-identical;
default builds keep `-g`. The single-file and
package executable cache keys include backend, LTO, PGO directory paths, and
the SHA-256 of the `--pgo-use` profile, so optional-tier artifacts never
collide with default builds; the native backend key uses a fixed backend
identity instead of invoking `$CC --version`, and cached native objects are
staged under the stable basename `gen.o` before linking so fresh and cached
native executables are byte-identical. `--link` may be repeated up to 16
times.

`aegir run <file.agr>` executes the verified bytecode on the dev VM;
`aegir run --release <file.agr>` builds through the native pipeline into a
temporary directory (default C backend; optional `--backend=c|llvm|native`
requires `--release`, with `native` using the direct machine-code path),
runs the resulting executable, forwards its exit status, and removes
temporary files. Native and VM/ref observables (stdout bytes,
stderr bytes, exit code) MUST agree for every conformance program; observance
of `R0005` is the documented VM limitation for `extern` calls.

## §12.2 IR / bytecode version 9

Bytecode v9 uses magic `AGRM`, version `9`, and extends the v8 header/layout
with hidden `init_index`/`fini_index` entries, the `nglobals` global table
(`global_load`/`global_store`), global `flags`/`init_bits`, and the
`make_global_ref` opcode; v8 and older modules are rejected by the decoder.
The concurrency extension appends `scope_enter`/`scope_exit`/`scope_track`
and `select_begin`/`select_arm`/`select_run` opcodes and the spawn async flag
to the same v9 encoding. The slices/pointers slice appends four type kinds
(`TY_SLICE_SHARED`, `TY_SLICE_MUT`, `TY_PTR`, `TY_PTR_MUT`) and nine opcodes
(`make_slice`, `slice_new`, `slice_get`, `slice_set`, `slice_range`,
`slice_len`, `ptr_null`, `ptr_add`, `ptr_sub`) to the same v9 encoding
(instruction record size and header unchanged); verified modules must pass
the new operand/type checks in `bc_verify`. The extended C FFI appends type
kind `TY_FN_PTR` (encoded with `base` = return TypeId and `nfields`/`field_types` = parameter TypeIds, no version bump) and two opcodes: `push_fn`
(operand = function index, imm = callback TypeId; pushes a C-compatible
function pointer value) and `call_indirect` (operand = callback TypeId, imm
= argument count; stack [fnptr, arg0..argN-1]; traps `R0014` on null and
`R0005` when the target is an extern declaration). Value layout includes
`ag_str` (16/8) and `ag_slice` (16/8); pointer/ref values are 8-byte machine
pointers and `TY_FN_PTR` values are 8-byte machine function pointers. The 36-byte header is magic `AGRM`
(4 bytes), then u32 `version`, `nstrings`, `nfuncs`, `main_index`, `ntypes`,
`nglobals`, `init_index`, `fini_index` (`UINT32_MAX` when absent); the v7
builtin type table (`f32`/`f64` ids, float opcodes, and `print_f32`/`print_f64`
builtin ids) is retained. Sections are encoded in order: strings, types,
globals, funcs. Each global record is 16 bytes: `type` u32 (storage TypeId:
scalar/str/handle/array/struct/enum/reference), `flags` u32
(`BC_GLOBAL_ATOMIC` bit 0, `BC_GLOBAL_STATIC` bit 1, `BC_GLOBAL_DROP` bit 2,
`BC_GLOBAL_TLS` bit 3 for `@thread_local` static integer/bool scalar storage),
and `init` u64 (canonical initializer bits only for static bool/integer
globals: bool 0/1; i32/u32 low 32 two's-complement bits; i64/u64 64 bits; zero
otherwise). Each instruction record is 24 bytes: `op` u8, 3 zero padding
bytes, `operand` u32, `imm` u64, `line` u32, `col` u32 (the source line and
byte column for trap/debug reports; 0 means unknown). Function records carry name (`name_len` u32 <= 255 followed by
bytes), flags (`u32`; bit 0 `BC_FUNC_EXTERN`, bit 1 `BC_FUNC_EXPORT` for
exported `extern "C"` definitions), and local types; an extern function has
`code_len = 0` and no code, while an export function has normal code. The
builtin type table contains 14 entries:

| ID | Kind | Size/align (bytes) |
|---|---|---|
| 0 | `void` | 0/1 |
| 1 | `bool` | 1/1 |
| 2 | `i32` | 4/4 |
| 3 | `i64` | 8/8 |
| 4 | `u32` | 4/4 |
| 5 | `u64` | 8/8 |
| 6 | `f32` | 4/4 |
| 7 | `f64` | 8/8 |
| 8 | `str` | 16/8 (`ptr` 8 + `len` u32 + 4 pad) |
| 9 | `chan` | 8/8 |
| 10 | `mutex` | 8/8 |
| 11 | `atomic` | 8/8 |
| 12 | `Thread` | 8/8 |
| 13 | `buf` | 8/8 |

User struct/enum/array/reference types follow at IDs >= 14. Each type record
encodes `kind` (u32), `base` (u32), `array_len` (u32), `nfields` (u32), and
`nvariants` (u32) followed by the kind-specific field/variant types. Generic
handle instances use the existing `TY_CHAN`/`TY_MUTEX`/`TY_ATOMIC` kinds with
`base` equal to the payload TypeId: builtin IDs 9/11 are the canonical
`chan[i64]`/`atomic[i64]` and builtin ID 10 with `base = 0` is payload-less
`mutex`; `mutex[T]` and non-`i64` `chan[T]`/`atomic[T]` instances are interned
as type records with nonzero `base`, and the decoder/verifier require a
nonzero in-range payload base for those handle kinds (scalars have `base = 0`,
references/arrays use `base` for their target/element type). The type table
may encode recursive aggregate definitions (a bytecode round trip preserves
them without a version bump); verified modules contain only inhabited cycles
with a terminating enum base case, and `struct`/`enum` values in such cycles
are pointer-sized boxes in the typed layout (§12.4). Reference fields, enum
payloads, and array elements use the same 8/8 pointer-sized view layout and
the existing `make_ref`/`deref_load`/`deref_store`/`field_get`/
`field_set_local`/`field_set_ref`/`enum_payload`/`array_get`/`array_set_local`
instructions; no new opcode or bytecode version bump is introduced for
reference storage (cell-stored references point to their target local slot;
the lexical checks are compile-time only, matching VM/reference/native
execution). Bitwise and shift
instructions append typed opcodes `and_*`/`or_*`/`xor_*`/`shl_*`/`shr_*` and
unary `bitnot_*` for `i32`/`i64`/`u32`/`u64`; `shl_*`/`shr_*` trap `R0002`
for an out-of-range count and are never check-elided. Float opcodes are
appended after the integer bitwise/bitnot group: `push_f32`/`push_f64` (imm
holds the raw IEEE bit pattern; `push_f32` imm is zero-extended 32-bit),
`neg_f32`/`neg_f64`, binary arithmetic `add`/`sub`/`mul`/`div` for `f32` and
`f64`, and comparisons `eq`/`ne`/`lt`/`le`/`gt`/`ge` returning `bool`. Float
opcodes never trap and are never check-elided; `cast` accepts float sources
and integer/float targets with IEEE/saturating semantics (§04.12). String
operator opcodes are appended after the float group: `str_get` (pops `i64`
then `str`, pushes `i32`; traps `R0011` out of range), and `lt_str`/`le_str`/
`gt_str`/`ge_str` (pop two `str`, push `bool`; bytewise unsigned lexicographic
ordering); `eq_str`/`ne_str` retain string equality. These string opcodes never
trap except `str_get` bounds and are never check-elided. String interpolation
adds the appended opcode `str_from` (operand = source builtin TypeId `str`,
`bool`, `i32`, `i64`, `u32`, `u64`, `f32`, or `f64`; imm = packed
`FormatSpec` bits or 0 for the canonical default; pops that value and pushes
`str` formatted according to §04.22 into one fresh exact-length buffer,
trapping `R0013` on allocation failure). The packed format-spec fields are
alignment (bits 0–1), sign (2–3), zero flag (4), precision-present (5), width
(6–21, 1..65535), precision (22–29, 0..64), and type (30–33, enum per
`common/format.h`); bits 34–63 are zero. The verifier rejects reserved bits,
invalid flag/range combinations, or a specifier incompatible with the source
TypeId. Literal-only interpolation lowers to a single `push_str`; dynamic
interpolation lowers to `str_from` for non-`str` parts (and for any explicit
format specifier, including a `str` placeholder with a specifier), plus
`call_builtin` `str_concat` for left-to-right appends.
M2 instructions are
`field_set_local` (local struct field store without
copying), `field_set_ref` (field store through `&mut` reference), and `spawn`
(operand function index, imm argument count; pushes `Thread`). M3/M4 add
`contract_check` (operand = contract kind 0=requires, 1=ensures, 2=invariant,
3=decreases; imm = 0; pops a `bool` and traps `R0006`–`R0009` when false).
Owned slots append `slot_ref` (operand = element TypeId, imm = 1 for `&mut`;
pops `i64` index and `buf`, pushes a reference to the slot, trapping like
`slot_load`), `field_ref` (operand = struct TypeId, imm = field index << 32 |
1 for `&mut`; pops a reference to the struct and pushes a reference to the
field) and `slot_reserve` (operand = element TypeId; pops `i64` count and
`buf`). `slot_load`/`slot_store` accept any slot type, and `buf_free` with
imm = 1 releases the handle too. A `buf_free[T](b, lo, hi)` is lowered to a
loop of `slot_load` and destructor calls, or to nothing.
M5/M6 declarations append `global_load` (operand = global index, imm = 0;
pushes the global's declared storage type), `global_store` (operand = global
index, imm = 0; pops the declared type), and v9 `make_global_ref` (operand =
global index, imm = 0 shared / 1 mutable; pushes the matching `&T`/`&mut T` to
that static global cell). Atomic scalar globals execute sequentially consistent
atomic load/store (floats via 32/64-bit bit atoms); non-scalar globals copy
cells under the runtime global mutex; `@thread_local` scalar globals
(`BC_GLOBAL_TLS`) use per-thread storage without locks (`_Thread_local` in
native C, per-thread VM/reference arrays) and are excluded from the shared
global cell and `__ag_fini` drop table. The verifier checks global indices,
flags, hidden function indices, reference targets, and operand stack types;
optimizer passes never reorder or leave unordered sibling copies of them.
Hidden `init_index`/`fini_index` functions are ordinary void/direct-call
functions (internal names `__ag_init`/`__ag_fini`) executed before/after
`main`; if absent they are `UINT32_MAX`.
pushes the global's declared scalar type) and `global_store` (operand = global
index, imm = 0; pops the global's declared scalar type). Both execute
sequentially consistent atomic load/store on shared synchronized storage; the
verifier checks the global index/type and operand stack type, and optimizer
passes never reorder or leave unordered sibling copies of them. Error-value
extensions append four opcodes to bytecode v9 without a further version bump: `throw` (operand = `Error` TypeId, imm = 0; pops an `Error`
enum value and records it in the current thread's pending-exception state),
`exc_check` (operand = byte offset of the function's exception epilogue, imm =
0; branches there when the current thread has a pending exception and falls
through with an empty stack otherwise), `exc_take` (operand = destination
local slot, imm = `Error` TypeId; moves and clears the pending exception into
the local for a catch binding), and `zero` (operand = TypeId, imm = 0; pushes a
canonical zero value of that type, used only to keep the exceptional return
stack well-typed before a function returns with a pending exception).
First-class function values use type-definition kind `TY_FN` (base = return
TypeId, field_types = parameter TypeIds) and append two opcodes in bytecode v9:
`make_closure` (operand = target function index, imm = `BC_CLOSURE_IMM(fn
TypeId, ncap)`) and `call_fn` (operand = fn TypeId, imm = 0). `make_closure`
pops `ncap` captured values (topmost last, matching the hidden lambda target's
trailing capture parameters) and pushes a Copy function value; a named-function
value uses `ncap = 0`. `call_fn` pops the function value last after its `nargs`
arguments and invokes the target with the explicit arguments followed by the
closure captures, pushing the return value unless `void`. The verifier checks
`TY_FN` definitions (valid return/parameter value types, parameter count),
closure target signature/capture-type validity (void/ref/slice/ptr/Thread
captures rejected; the front end also rejects `buf` captures), `call_fn` stack types/counts, and `exc_check` targets.
The VM stores function values as `VmClosure { func_idx, nenv, env }`; the
native C emitter represents them as a 16-byte `ag_fn { invoke, env }` struct
with per-target `ag_invoke_N` thunks, allocating a closure environment via
`rt_box_alloc` only when `ncap > 0`. The Python reference uses `FnVal(fn,
env)` with the same calling convention.
The concurrency extension appends `scope_enter`/`scope_exit` (operand = 0,
imm = 0; push/pop a per-thread scope frame and auto-join pending tracked
threads on exit), `scope_track` (operand = 0, imm = 0; pops/registers a
`Thread` in the innermost scope), `select_begin` (0, 0),
`select_arm` (operand = action kind: 0 `chan_recv`, 1 `chan_send`, 2
`chan_closed`, 3 `default`; imm = 0), and `select_run` (0, 0; pushes the
selected arm index as `i64`). `spawn` imm packs the argument count in bits
0–7 (`BC_SPAWN_NARGS_MASK`) and the async-task flag in bit 63
(`BC_SPAWN_ASYNC_FLAG`); operand is the target function index.
All concurrency operations are lowered as `call_builtin` with the §03.2
builtin IDs. For payload-parameterized builtins the `call_builtin` imm packs
the handle TypeId in low 32 bits and the ordering/aux code in high 32 bits
(low 32 bits = 0 for `atomic_fence_ord`); the compile-time ordering string
literal of `*_ord` builtins is validated by sema and skipped during lowering,
while the verifier rejects invalid packed order codes or handle/payload kinds
(`E0373` at compile/link time; malformed modules fail bytecode verification). Contract checks are lowered from clauses with hidden local slots
for `old(param)` entry snapshots, `result`, and loop `decreases` previous/temp
values; hidden slots never appear in source syntax. The verifier validates:

* 14 builtin type definitions and well-formed struct/enum/reference/array
* 14 builtin type definitions and well-formed struct/enum/reference/array
  types (references permitted as struct field/enum payload/array element
  types and valid reference bases; `Thread`/void still rejected in
  aggregates), including uninhabited recursive aggregate cycle rejection
  (`E0328` semantics) and recursive boxed-layout validity;
* function names/flags, extern signature shape/FFI-safe types (scalars, flat/
  `@repr(c)` structs including pointer/slice/str/callback fields, raw
  pointers/references, `ag_slice`, `ag_str`, `TY_FN_PTR` callback signatures),
  defined code presence, parameter/local type validity, and `main` being
  defined `i32()`;
* the globals table (in-range valid storage TypeIds, flags matching scalar/static/drop constraints, canonical initializer ranges, and valid hidden init/fini indices);
* every instruction's operand/imm ranges and opcode-specific type rules (including `global_load`/`global_store` stack types and indices);
* CFG stack-depth/type consistency, definite non-empty stack at joins,
  terminators, no fallthrough, return type/stack emptiness, `spawn` target
  (defined void function, matching argument count/types, no reference or
  `Thread` parameters), and reference/`&mut` requirements for dereference and
  field stores;
* `throw`/`exc_take` `Error` TypeId validity and `Error` operand types,
  `exc_check` target offset bounds/instruction boundary, `zero` TypeId
  validity (including allowed zero values), and exception-only CFG edges that
  keep the stack empty at the handler label;
* decoder bounds/limits on arbitrary byte input (counts validated against
  remaining input, string/name limits, trailing-byte rejection).

The disassembler format is `ir version 9 main=<m> nfuncs=<n> ntypes=<t> nstrings=<s> nglobals=<g>`, `type ...`,
`string ...`, `global <i> type=<t> init=<bits>` (init bits of zero for runtime globals), `func ...`, `local ...`, and
`%04u: <op> <operand> <imm> @<line>:<col>` lines; it is deterministic and used
for goldens (`tests/golden/ir/`).

### CFG/SSA IR layer (`src/ir/cfg.c`)

The typed bytecode remains the encoded/executable artifact and bytecode v9 is
unchanged. `ir_cfg_build`, `ir_cfg_verify`, and `ir_cfg_format_module`
construct, structurally verify, and deterministically dump a derived CFG/SSA
view consumed by the optimizer and `--emit=cfg`:

* **CFG:** the instruction range is partitioned into contiguous basic blocks
  (leaders: pc 0, jump targets, and instructions after jumps/terminators).
  Each block records inclusive pc bounds, reachability, up to two successor
  edges (`fallthrough`, `jump`, `branch_true`, `branch_false`) with the
  controlling pc, inverse sorted unique predecessor edges, immediate
  dominator, reverse-postorder index, loop depth, and loop-header flag.
  Branch target and fallthrough edges collapsing to the same target are
  canonicalized to one branch edge. Natural loops are computed from
  reachable dominator backedges, grouped by header, with sorted latches and
  predecessor-closed sorted body blocks.
* **SSA:** scalar Copy locals (`bool`, `i32`, `i64`, `u32`, `u64`, `f32`,
  `f64`, `str`) that never have `make_ref` taken are versioned; entry
  versions cover parameters/initial slots, dominance-frontier phi nodes carry
  one incoming version per reachable predecessor in predecessor order,
  `store` instructions define fresh versions, and `load` instructions record
  the reaching version. Versions record defining block/pc, use counts
  (instruction uses plus phi incoming uses), and direct constant
  (`push` immediately before `store`) or copy (`load` immediately before
  `store`) metadata. Reference, aggregate, array, and escaped locals remain
  versionless and conservative optimization barriers.
* **Verifier invariants:** `ir_cfg_build` validates the constructed view and
  `ir_cfg_verify` additionally rebuilds the expected view from verified
  bytecode and rejects any mismatch. Checks cover block coverage/partition,
  pc-to-block map, successor/predecessor bijection and edge kinds against
  control instructions, reachability, reverse-postorder permutation,
  dominator validity and predecessor dominance, natural-loop latches/headers/
  dominance/closure/depth, SSA eligibility and slot indexing, version
  uniqueness and definition locations, constant/copy metadata against
  preceding instructions, dominance of uses and phi operands, block entry/
  exit replay, phi edge consistency, and exact version use counts. Malformed
  CFG/SSA fields fail closed with an internal `E0000`.
* **Bounds:** SSA construction is enabled only for functions with at most 128
  locals, 512 basic blocks, 65,536 block/local cells, 65,536 instructions,
  and no incoming edge to the entry block; outside these limits
  `ssa.available` is false and no SSA optimization runs (the CFG is still
  built and verified, and all runtime checks remain). This keeps compile time
  bounded and deterministic.
* **Dump (`--emit=cfg`):** prints `cfg version 1 ir_version 9 main=<i>
  nfuncs=<n>`, then per defined function `func <i> name=<name> flags=<f>
  nparams=<n> locals=<n> ret=<r> blocks=<b> loops=<l> ssa=<0|1> versions=<n>`,
  `ssa_entry slot=<s> v=<v> param=<0|1>` lines, `block <id> pc=<start>..<end>
  reachable=<0|1> idom=<id|-> rpo=<n|-> depth=<d> header=<0|1>` lines,
  per-block `succ`/`pred` edge lines, `phi slot=<s> v=<v> in=(<pred>:<v>,...)`
  lines, `use`/`def` instruction annotations (including `const=<op> ...` or
  `copy=slot<s>:v<v>` metadata), and `loop header=<h> latches=(...)
  body=(...)` lines; extern functions print `func ... extern`. The dump is
  byte-identical across runs, never invokes `cc`, and never reads/writes the
  build cache.

## §12.3 Optimizer (`-O1`/`-O2`, default `-O2`)

The default release pipeline runs deterministic passes over the verified
typed bytecode/CFG module. `-O0` disables all front-end passes; `-O1`/`-O2`
run the pipeline below; `-O3` runs the same verified passes and maps only the
host C compiler flag to `-O3`. The verifier runs before the pipeline, before
and after every pass, and after the pipeline; any failure aborts compilation
with internal `E0000` naming the phase, pass, and (for function passes) the
function, and no artifact is emitted.

1. **Reachability cleanup:** unreachable instructions and `BC_NOP`s are
   removed and jump targets remapped (DCE), after which the module is verified.
2. **Small-function inlining:** direct calls to non-extern, non-recursive
   callees with at most 64 instructions and 32 locals are inlined when the
   caller remains within 4096 instructions and 512 locals. Callee locals are
   appended/remapped, jumps patched, and returns converted to jumps to the
   continuation. Inlining preserves traps and contracts and never crosses
   recursive cycles. `--trap-frames` builds disable inlining so native trap
   reports keep the exact VM/reference call frames and source locations. The
   module is verified before and after every inline round.
3. **Verified module rounds (at most 8):** each pass runs over every defined
   function and the module is verified before and after the pass; a verifier
   failure names the pass and function in the internal `E0000` diagnostic.
   * **Peephole constant folding and copy reduction:** constants are folded
     for unary, binary (including arithmetic, bitwise, shift, float, string
     comparison, string literal indexing, and boolean equality), cast, and
     compare operations only when the operation cannot trap; signed overflow,
     div/mod, and out-of-range shift-count traps (`R0001`/`R0002`) are
     preserved, and out-of-range literal string indexing is never folded so
     its `R0011` trap is retained. String comparisons fold only for two
     module string-literal pushes; literal `str_get` folds only when the
     constant byte index is within the literal byte length. A scalar constant
     push (or literal `str` push with an explicit format specifier) followed
     by `str_from` folds to `push_str` using the same `rt_format_*`/`rt_format_spec_*`
     canonical or formatted/padded text; two literal `push_str` pushes followed by `call_builtin`
     `str_concat` fold to one `push_str` only when the combined length is
     `<= 65,535` bytes (larger results are never folded so `R0013` remains).
     Float constant folding uses the same
     IEEE round-to-nearest-even operations, canonical NaN results, signed-zero
     rules, and non-trapping division-by-zero results as runtime execution;
     float identities are never elided (no `x + 0.0`/`x * 1.0` rewrite because
     of signed zero, infinities, and NaN). Identity/annihilator elision (when
     check elision is enabled) removes integer `x + 0`, `x - 0`, `x * 1`,
     `x / 1`, and replaces integer `x * 0`/`x % 1` with `pop x; push 0` of
     the same integer type; `x / 0`, `x % 0`, `x / -1`, `x % -1` may trap and
     are never elided.
     Local constant/copy forwarding and scalar replacement eliminate redundant
     `load; pop`, self-copies, self-stores, and scalar local copy/constant
     chains within straight-line regions (including bit-exact float constant
     propagation); state resets at branches, joins, calls, references, and
     local field/array stores. Adjacent constant `push; pop` and dead `NOP`s
     are removed.
   * **SSA/CFG constant propagation and dead-store elimination:** builds and
     verifies the CFG/SSA view of §12.2 for each reachable function, resolves
     constant versions directly and through copy chains (phi versions are
     conservatively unknown), and rewrites `BC_LOAD` of an eligible scalar
     local to an equivalent constant `push` with the same source span when
     its reaching SSA version is proven constant and type-compatible. After
     any rewrite the CFG/SSA view is rebuilt and re-verified. It then removes
     dead scalar-local stores (`push`/`load; store`) whose SSA version has zero
     uses including phi incoming uses, remaps jump targets, and rebuilds/
     re-verifies the CFG/SSA view; producer instructions are limited to pure
     constant pushes and loads so traps and effects are preserved. Escaped,
     reference, and aggregate locals remain excluded. Counters
     `const_propagated` and `dead_stores` report rewrites/removals.
   * **Dead-code removal:** unreachable instructions after terminators and
     branches are removed and jump targets remapped.
   * **Proof-backed check elision** (disabled by `--no-check-elision`): the
     range/flow analysis in `src/ir/analyze.c` tracks signed/unsigned integer
     intervals through locals, stack values, casts, arithmetic, bitwise/shift
     operations (conservatively full result intervals; float opcodes always
     produce conservative top values and never receive proof bits),
     comparisons, branch
     refinements, and fixed-array accesses. Loop fixpoints use delayed
     sign-aware widening at back edges (threshold 12 visits; widening to
     signed type minima/maxima, preserving nonnegative lower bounds and
     nonpositive upper bounds) and retain comparison/origin metadata across
     joins only when each incoming path's origin is fresh for its local
     version; stores invalidate stale stack origins and comparison origins,
     and per-PC proof bits are cleared on each re-evaluation so only the
     converged fixed-point state contributes proofs. It marks proven-safe
     sites:
     * signed `neg`/`add`/`sub`/`mul` whose operand intervals prove the result
       fits the type (`BC_PROOF_OVERFLOW`); unproved signed arithmetic keeps
       sign-preserving fallback intervals where possible;
     * `div`/`mod` whose divisor interval excludes zero and, for signed
       operations, cannot be `min / -1` or `min % -1` (`BC_PROOF_DIV`), and
       propagates quotient/remainder result intervals for nonnegative
       dividends with positive divisors (for example bounded modulo loops)
       while keeping negative signed division/remainder conservative;
     * `array_get`/`array_set_local` whose index interval proves
       `0 <= i < array_len` (`BC_PROOF_BOUNDS`).

     Only these proven sites are rewritten: checked arithmetic/division uses
     the `BC_OPF_NOCHECK` operand flag (`BC_OPF_NOCHECK = 1`), and proven array
     accesses become `BC_ARRAY_GET_NC`/`BC_ARRAY_SET_LOCAL_NC`. The verifier
     does not trust these encodings: if a function contains any flagged or
     `*_NC` instruction, `bc_verify` re-runs `bc_analyze_checks` and rejects
     the module unless the matching proof bit is present at that instruction
     (`unproven check elision`). Unproven operations keep checked runtime
     helpers and traps. Analysis capacity is bounded (128 locals, 64 stack
     slots, 2,000,000 state cells, bounded fixpoint iterations); functions
     over the limits keep all checks. Optimized C emits signed elided operations
     as defined unsigned wrapping bit operations and direct division/modulo
     only after the verifier accepted the proof; the VM continues to execute
     the checked operation as defense in depth.

   Rounds stop when no function code length or optimizer counter changed.
   Elisions, inlining, folding, copy reduction, SSA constant propagation,
   dead-store removal, and removed instructions are counted in `OptStats`
   totals (`const_propagated`, `dead_stores`, and the existing counters) and
   per-function `BcFunction.opt_*` counters;
   final-module check sites are additionally classified by
   `optimize_check_stats` as elided (`BC_OPF_NOCHECK`/`*_NC`) or retained
   (checked overflow/division/bounds). `aegir build -v` prints deterministic
   `optimizer: total ...` and `optimizer: fn=...` lines to stderr with both
   `_elided` and `_retained` counts and the SSA counters. With `-v --json`,
   native builds also emit
   one `{"schema_version":1,"optimizer":{"totals":{...},"functions":[...]}}`
   line to stderr before the stage-timings JSON object; functions appear in
   module order and counts describe the final verified module.

Contracts remain runtime-checked in all engines; proof-backed elision above
does not remove `BC_CONTRACT_CHECK`. Functions whose code contains any
exception or closure/indirect-call opcodes (`throw`/`exc_check`/`exc_take`/
`zero`, plus appended `make_closure`/`call_fn`) are conservatively excluded
from proof-backed analysis, SSA constant propagation/dead-store elimination,
peephole/local-copy/constant folding, dead-code removal, and small-function
inlining; they remain verified as lowered and execute unchanged so
pending-exception branches, cleanup ordering, and closure targets are never
reordered or eliminated. This is a deliberate soundness slice (functions with
no exception/closure opcodes keep full optimization). Expensive passes such as loop-invariant
code motion, cross-function inlining beyond the small-function threshold,
global value numbering, SSA scalar replacement of aggregates, escape/alias
analysis, auto-vectorization, and slot-capacity elision across aggregate alias
state remain deferred; the host C compiler performs the remaining local
optimization. Backend tiering is opt-in and documented in
`docs/internals/backend-tiering.md`: `--backend=llvm` lowers the verified
bytecode directly to LLVM IR and compiles/links that IR with clang, `--emit=llvm`
renders that deterministic IR in-process without a C intermediate/toolchain,
`--lto` (including cross-package/module multi-unit package LTO)/
`--pgo-generate`/`--pgo-use` map to host compiler/toolchain flags with
isolated cache keys, and `--backend=native` emits direct x86-64 or ARM64 Linux
machine code and deterministic ELF64 objects linked with system `ld` (no C
compiler; `--emit=obj`/`--emit=asm` previews) while rejecting
`--lto`/`--pgo-*`. None of these tiers changes the default C path or bypasses
the verifier.

## §12.4 Runtime (`librt`) ABI and memory layout

Runtime ABI version **7** adds stackful task/timer helpers
(`rt_clock_now_ms`, `rt_timer_after`/`expired`/`remaining_ms`/`wait`,
`rt_task_await_timeout`), raw allocation and pointer-level atomics
(`rt_raw_alloc`/`rt_raw_free`, `rt_ptr_addr`/`rt_ptr_from_addr`,
`rt_ptr_atomic_load`/`store`/`cas`/`add`), runtime TLS slots
(`rt_tls_create`/`get`/`free`), and per-thread allocator hooks
(`rt_thread_allocator_set`/`get`/`reset`/`enable`/`active`/`count`/`bytes`)
with allocation routing and tracked-object free-hook capture; ABI 6 added
generic-payload channel/select helpers
(`rt_chan_create_typed`, `rt_chan_send_bytes`/`rt_chan_recv_bytes`,
non-blocking try variants, `rt_chan_is_closed`, `rt_select_*`),
typed/ordered atomics (`rt_atomic_create_typed`, `rt_atomic_*_ord`,
`rt_atomic_fence_ord`, `rt_atomic_wait`/`wake_one`/`wake_all`), payload mutex
ops (`rt_mutex_create_payload`, `rt_mutex_get`, `rt_mutex_swap`), scoped thread
frames (`rt_scope_enter`/`rt_scope_track`/`rt_scope_exit`), the FIFO M:N task
scheduler (`rt_task_spawn`, `rt_task_set_workers`, `rt_task_cancel`,
`rt_task_cancelled`, `rt_task_sleep_ms`, `rt_thread_yield`), and the shared
`rt_atomic_*` width/order entry points; existing ABI-5 symbols remain
source/ABI-compatible wrappers. Channels store byte-sized payloads (VM stores
its tagged value representation), ordered atomics map to C11
`__atomic_*`/fence, the select runtime uses a global generation/condition
with a per-program atomic fairness cursor, and task workers are pthreads with
lazy creation. Runtime objects (including detached shared VM aggregate boxes)
stay live until process exit. Additive out-of-line wrappers
`rt_native_frame_enter(func, file)`, `rt_native_frame_leave()`,
`rt_native_set_loc(line, col)`, and `rt_exc_pending_any()` support the direct
machine-code backend's frame/exception lowering without bumping the ABI (ABI 6 at that slice; current ABI 7) (the C
emitter continues to inline the header helpers). Direct native objects use
SysV AMD64 value classification for all scalar/aggregate/`str`/slice/pointer
types, hidden `sret` pointers for aggregates >16 bytes, and a weak hidden
`__dso_handle` so `ld` can resolve `libc_nonshared.a` without `crtbegin.o`.

The runtime is a compiler-independent C11 library (`src/runtime/rt.c`,
installed/linked as `librt.a`; public ABI version `AEGIR_RT_ABI_VERSION = 7`):

* **FFI ownership/string helpers (ABI 6 additive):** `rt_ffi_alloc(uint64_t)`
  returns zeroed C-owned bytes (`NULL` on overflow/OOM), `rt_ffi_free(void *)`
  releases them idempotently, `rt_ffi_strlen(void *)` returns NUL-terminated
  length (`NULL`→0), `rt_ffi_str_copy(void *, const uint8_t **, uint32_t *)`
  copies a C string into process-lifetime tracked storage (max 65,535 bytes;
  `R0013` on oversize/OOM), and `rt_ffi_str_to_cstr(const uint8_t *, uint32_t)`
  allocates a NUL-terminated caller-owned copy (`NULL` on embedded NUL/OOM).
  Generated C headers expose `ag_alloc`/`ag_free` and C-string helpers over
  these symbols; FFI `str` maps to `ag_str { const uint8_t *ptr; uint32_t len; }`
  and slices to `ag_slice { void *ptr; uint64_t len; }`.
* **Startup/exit:** generated C defines `int main(int argc, char **argv)`,
  calls the hidden generated `__ag_init` function when `init_index` is
  present, calls the generated `i32 main` function, then calls hidden
  `__ag_fini` when `fini_index` is present; non-scalar global values are
  plain static variables copied under `rt_global_lock`/`rt_global_unlock`
  and scalar atoms use `__atomic_load_n`/`__atomic_store_n` with runtime
  float-bit helpers. The `main` return value is masked with `0xFF` like
  `aegir run`. Standard output writes are unbuffered and serialized per call
  by a single mutex; single-threaded startup initializes no locks/threads.
* **Traps:** `rt_trap(RtTrap)` flushes stdout, writes the §08.2 first line
  and deterministic source-located Aegir stack frames to stderr under the I/O
  lock, and `_Exit(101)`. Trap codes/messages: `R0000 internal VM error`
  (optional `: <detail>`), `R0001 division by zero`/`modulo by zero`,
  `R0002 integer overflow`, `R0003 call depth limit exceeded`,
  `R0004 thread creation failed`, `R0005 external call unavailable in VM`,
  `R0006 precondition failed`, `R0007 postcondition failed`,
  `R0008 loop invariant failed`, `R0009 decreases violation`,
  `R0010 array index out of bounds`, `R0011 string index out of bounds`,
  `R0012 assertion failed`, `R0013 allocation failed`,
  `R0014 null pointer dereference`, `R0015 uncaught exception`. Generated C
  emits trap-frame tracking when `-O0` is selected or `--trap-frames` is
  passed: `rt_frame_enter(func, file)` on activation entry, `rt_set_loc(line,
  col)` before potentially trapping instructions/calls, and
  `rt_frame_leave()` on return. Optimized native builds omit those calls by
  default (trap reports retain the exact first line); the VM and reference
  interpreter always keep full frames. With tracking enabled, each thread has
  its own TLS frame stack (`rt_call_depth`, max 1024) and reports its
  innermost 32 frames, with a `... N more frames` truncation marker when
  deeper.
* **Typed exception state and cross-thread delivery:** `RtException`
  (`uint32_t tag`, `const uint8_t *str`, `uint32_t str_len`, `int64_t i64`) is
  stored in `_Thread_local` `rt_exception`/`rt_exception_pending` with additive
  helpers `rt_exc_throw_str(tag, ptr, len)`, `rt_exc_throw_i64(tag, value)`,
  `rt_exc_take()`, `rt_exc_clear()`, and `rt_exc_pending()` in runtime ABI 6+
  (present in current ABI 7; no existing layout changes). Structured throw-site
  context is held in `_Thread_local` `rt_exc_frames[32]`, `rt_exc_nframes`, and
  `rt_exc_total_frames`; `rt_exc_throw_*` calls `rt_exc_capture_frames()` from
  the active frame stack, and `rt_exc_set_frames()` restores a preserved
  snapshot. Lowering emits `exc_check` after calls to statically `may_throw`
  functions (including indirect `call_fn` and join/await/scope propagation);
  a pending exception propagates by the callee returning with empty/zeroed
  result slots and the caller branching to its inline cleanup handler
  (dropping scoped locals/params in reverse order, running `defer`s, clearing
  drop flags, then continuing to the innermost enclosing catch label or
  function exit). A `try`/`catch` takes the pending value into the catch
  binding via `rt_exc_take`, clearing the pending flag and snapshot. Each
  spawned/async `RtThread` independently stores a pending exception, payload,
  and frame snapshot; `rt_thread_join`/`rt_thread_take_exception` moves them
  into the joining/awaiting thread (without overwriting an already-pending
  parent exception), and scope exit joins tracked threads in spawn order so
  the first child exception propagates deterministically. A detached thread
  with an uncaught exception calls `rt_exc_trap_uncaught()` from the child.
  At `main`'s C wrapper, a still-pending exception calls
  `rt_exc_trap_uncaught()` (`R0015`, exit 101), printing the preserved frame
  lines after the exact first line (capped at 32 with `... N more frames`).
  Native generated code enables exception backtrace frame tracking for modules
  containing `throw` independently of `rt_set_trap_report_frames` (ordinary
  trap frames remain gated by `-O0`/`--trap-frames`).
* **Checked arithmetic:** generated C calls inline `rt_add_i32`, `rt_sub_i32`,
  `rt_mul_i32`, `rt_div_i32`, `rt_mod_i32`, `rt_neg_i32` and 64-bit variants,
  unsigned `rt_div_*`/`rt_mod_*`, shift helpers `rt_shl_i32`/`rt_shr_i32`
  (and `i64`/`u32`/`u64` variants), and bit-preserving cast helpers
  `rt_bits_i32`/`rt_bits_i64`. Bitwise `& | ^ ~` are emitted directly on
  unsigned bit patterns; unsigned `+ - *` are emitted as C unsigned wrapping
  arithmetic. Division/modulo by zero, signed `min / -1` / `min % -1`, and
  invalid shift counts trap `R0001`/`R0002`; unsigned arithmetic and bitwise
  ops never trap `R0002` otherwise. Float-generated code uses inline
  IEEE-754 helpers `rt_add_f32`/`rt_sub_f32`/`rt_mul_f32`/`rt_div_f32`
  (and `f64` variants), `rt_neg_f32`/`rt_neg_f64`, bit constructors
  `rt_f32_from_bits`/`rt_f64_from_bits`, and total cast helpers
  (`rt_f32_to_i32`, `rt_f64_to_i64`, `rt_f32_from_i64`, `rt_f32_from_f64`,
  etc.); they never trap, canonicalize NaN results, and preserve signed zero
  and IEEE infinity/division-by-zero semantics. String-generated code uses
  inline `rt_str_byte_fast` (bounds trap `R0011`) for `s[i]` and
  `rt_str_cmp` (bytewise unsigned lexicographic comparison) for string
  ordering. `print_f32`/`print_f64` and interpolation conversion use the
  shared `rt_format_bool`/`rt_format_i32`/`rt_format_i64`/`rt_format_u32`/
  `rt_format_u64`/`rt_format_f32`/`rt_format_f64` helpers for the exact §04.4
  canonical output; `rt_str_from_bool`/`_i32`/`_i64`/`_u32`/`_u64`/`_f32`/
  `_f64` (canonical, spec 0) and `rt_str_fmt_*`/`rt_format_spec_*` (packed
  format specifier) format a scalar core into a 512-byte stack buffer
  (no heap), pad according to §04.22, and copy into one exact-length fresh
  allocation of `max(width, core_len)` bytes (trapping `R0013` on allocation
  failure). The non-allocating `rt_format_spec_*` helpers are also used by the
  optimizer; `rt_str_fmt_str` handles explicit `str` format specs. Slice-generated
  code uses `rt_slice_alloc(count, elem_size)` for slice-literal backing storage
  (tracked process-lifetime allocation; `R0013` on overflow/OOM, NULL for count
  0), inline bounds checks trapping `R0010` for index/range, and `rt_slice_len`
  is read directly from the `ag_slice` descriptor. Raw pointer operations use
  `rt_ptr_check(ptr)` (null trap `R0014`) before loads/stores and
  `rt_ptr_add(ptr, n, elem_size)` for `p + n`/`p - n` (null `R0014`, offset
  overflow `R0002`); the value layout is `ag_slice { void *ptr; uint64_t len; }`
  (16 bytes, 8-byte align) and raw pointers use the 8-byte `ptr` slot.
  When trap-frame tracking is enabled, `rt_frame_enter`/`rt_frame_leave`
  maintain a `_Thread_local` activation depth (max 1024, trap `R0003`); every
  generated Aegir function (including `main` and spawned workers) enters/leaves,
  while `extern` C calls do not count as user activations. Optimized native
  builds without tracking use the host stack directly: the deterministic
  1024-frame limit and `R0003` trap apply only when tracking is enabled
  (`--trap-frames` or `-O0`); deeper recursion without tracking is bounded by
  the operating-system stack.
* **Allocator hooks:** `rt_set_allocator(alloc_fn, free_fn, ctx)` installs
  thread-safe hooks; default wrappers check NULL and size overflow; `rt_alloc(0)`
  returns a non-NULL allocation; `rt_calloc` detects multiplication overflow;
  `rt_alloc_checked` traps `R0000`; counters `rt_alloc_count`,
  `rt_free_count`, `rt_alloc_bytes` support tests/benchmarks. When no hooks
  are installed the allocator uses a lock-free default fast path with atomic
  counters; installing hooks selects the mutex-serialized hook path without
  changing counts, NULL handling, or hook arguments. Normal release
  execution performs no hidden allocation on arithmetic/field/borrow paths;
  `spawn` allocates a small argument record (freed by the trampoline),
  concurrency handle creation allocates a runtime object, constructing a
  recursive aggregate (§03.1, §07.8) allocates one zeroed boxed body via
  `rt_box_alloc`, and a closure with captures allocates one small environment
  record via `rt_box_alloc` (all tracked by the runtime and freed by atexit
  cleanup at process exit; recursive aggregate types are never drop-managed
  and carry no recursive drop glue; named function values and capture-free
  lambdas allocate nothing). Slot-buffer loads/stores preserve distinct
  `R0000` (NULL handle) and `R0010` (index/capacity) traps; `slot_get_opt`
  returns `None` through a branchless empty-buffer sentinel.
* **String/byte helpers:** `rt_write_stdout`/`rt_write_stderr` retry EINTR and
  handle short writes; print builtins format with exact §04.4 output (embedded
  NUL bytes in `str` are printed verbatim); `rt_slice_checked(lo, hi, len,
  ...)` rejects reversed/overflowing/out-of-bounds bounds; `rt_cstr(dst, cap,
  src, len)` copies length-delimited bytes and NUL-terminates only if
  `cap >= len+1`; no runtime helper assumes NUL termination of untrusted input.
* **Concurrency:** channel/mutex/atomic/thread primitives are implemented in
  the runtime and shared by native code and the VM; see §10. Thread creation
  failure traps `R0004`; mutex/channel operations use `pthread` condition
  loops against predicates (no lost wakeups); atomics use C11 `_Atomic`
  `uint64_t` with sequential consistency (bit-preserving signed conversion) so
  signed overflow is defined; runtime objects are reachable from a static
  registry until process exit (RAII release is explicit via `drop`, §07.9).
* **No `system`/`popen`/shell:** runtime and build driver never execute a
  shell; subprocesses use `fork`/`execvp` with explicit argv and timeouts are
  enforced by test harnesses.

**Memory layout (LP64 target; asserted by generated C `_Static_assert`):**
`bool` size 1/align 1; `i32`/`u32` 4/4; `i64`/`u64` 8/8; `f32` 4/4; `f64`
8/8 (`float`/`double` in C, IEEE-754 binary32/binary64); `str` 16/8
(`const uint8_t *ptr` at offset 0, `uint32_t len` at offset 8, 4 bytes
padding); `chan`/`mutex`/`atomic`/`Thread`/reference views/raw pointers
(`*T`/`*mut T`) 8/8 (opaque pointers); function values
`ag_fn { void (*invoke)(void *, const void *const *, void *); void *env; }`
16/8; slices (`&[T]`/`&mut [T]`) 16/8
(`ag_slice { void *ptr; uint64_t len; }`); structs lay fields in declaration order with natural alignment and
pad the total size to the maximum field alignment; enums have `uint32_t tag`
at offset 0 followed by the union of variant payload structs (each variant
pads fields naturally; a zero-payload variant has a 1-byte dummy for C layout),
with union alignment equal to the maximum payload field alignment, payload
offset `align_up(4, union_align)`, and total size padded to
`max(4, union_align)`. Generated struct/enum typedefs carry `sizeof` and field
`offsetof` assertions matching this module. Struct field and enum payload
types are Copy scalars (`bool`/`i32`/`i64`/`u32`/`u64`/`f32`/`f64`/`str`),
nested structs/enums, fixed arrays of those, raw pointers, or accepted
recursive aggregate types (§03.1). **Recursive aggregates** (inhabited SCCs
with a terminating enum base case, `E0328` otherwise) are emitted as
pointer-sized boxed values: `typedef struct ag_ty_N *ag_ty_N;` plus a complete
`struct ag_ty_N` body whose recursive fields are pointer-sized; generated code
asserts the body size/field offsets and `sizeof(ag_ty_N) == 8`, and
`struct_new`/`enum_new` allocate the body via `rt_box_alloc`. Non-recursive
aggregates keep the inline layout above, and `Option[T]` remains an inline
tagged value unless `T` is recursive. Slices are view-only types excluded from
fields/payloads. FFI structs additionally exclude `str` and require only
`bool`/integers/`f32`/`f64`/flat structs (§11.2); recursive aggregates are not
C-compatible (`E0351`).

**Slot buffers (`buf`):** `buf_new` creates a zeroed empty handle;
`buf_reserve(buf, capacity)` reserves `capacity` slots of
`RT_BUF_SLOT_SIZE` (16) bytes each and `buf_reserve[T]` slots of `sizeof(T)`
bytes (`rt_buf_reserve_sized`), overlapping with growth copies and lazy
zeroing on the default allocator path; negative capacity traps `R0010` and
overflow/out-of-memory traps `R0013`. Slots are aligned for every value type.
`slot_load[T]`/`slot_store[T]` access each slot at stride `sizeof(T)` and
bounds-check against the buffer capacity (`R0010`), as does the address
computed for `slot_load[&T]`; capacity greater than zero implies storage is
allocated. All accesses to one buffer must use the same element type `T`:
the `unchecked` block that contains them promises it (§07.7). The VM traps
`R0000` when a load observes a stored element of another type; generated code
does not check it. `buf_free(b)` releases storage idempotently;
`buf_free[T](b)` calls `rt_buf_release`, which also recycles the handle. These
layouts are internal to generated C and `librt` (runtime ABI 7).

## §12.5 Security, determinism, and resource bounds

Generated C and direct LLVM IR are pure functions of the verified module,
options, and source path; the same input/flags produce byte-identical C and
IR (golden gate). String
data is emitted as byte arrays, never as unescaped C literals, so arbitrary
string bytes cannot inject C code. Identifiers are mangled as `ag_fn_<index>`,
`ag_ty_<index>`, `ag_l<slot>`, and field `f<index>`, preventing collisions
with C keywords/runtime symbols; only `extern` names are emitted verbatim per
the trusted FFI contract. The direct native backend is likewise a pure
function of the verified module/options: fixed instruction encodings, section
and symbol ordering, local `ag_fn_<index>`/`ag_strtab_<index>` names, no
timestamps/absolute temp paths, `--build-id=none`, and a stable staged object
basename produce byte-identical objects, assembly listings, fresh/cached
executables; it never uses a shell or external assembler/compiler. Temporary
build directories use `mkdtemp`; outputs are installed with atomic rename and
removed on failure. Source/temp inputs remain bounded by §01.9 limits.

## §12.6 Verification gates

* `make unit` covers layout constants, encoder/decoder/verifier rules, VM
  ops, optimizer fold/elision/trap preservation, CFG/SSA structural
  invariants and malformed-view rejection, invalid-module fail-closed
  diagnostics, check-site accounting, emitter determinism/IR dump,
  runtime helpers/concurrency primitives, contract/span traps, obligation
  hashing/waivers, solver and cache behavior under ASan/UBSan.
* `make test` runs `spec-check`, all conformance programs across VM, reference
  interpreter, and release native backend, FFI interop (`tests/ffi`), golden
  IR/C snapshots (`tests/golden`), optimizer equivalence and trap-preservation
  differential tests (`tests/optimizer`), deterministic random-program property
  tests (`tests/properties`), `aegir verify` conformance annotations
  (`tests/verify`), the security regression suite (`tests/security`),
  error-value conformance/diagnostic/parity tests
  (`tests/conformance/errors/`, `tests/conformance/m5/combinators.agr`,
  `tests/conformance/diagnostics/e0360_*.agr`, `e0361_*.agr`), and the
  debug/gdb line-mapping test (`tests/debug`).
* `make optimizer-test` runs
  `tests/optimizer/run-optimizer-tests.sh` over all
  `tests/conformance/optimizer/*.agr` fixtures, comparing stdout, exit status,
  trap first lines, and full trap frames across VM, reference interpreter, and
  native `-O0`, `-O2`, `-O2 --no-check-elision`, and `-O2 --trap-frames`
  builds, including loop-widening/divmod/array-field fusion fixtures. Optimizer
  IR/C goldens (`tests/golden/{ir,c}/optimizer_checks*.{ir,c}` and
  `aggregate_array_access`) cover optimized, `--no-check-elision`, `-O0`, and
  fused aggregate/array access output.
* `tests/tools/run_tool_tests.sh` covers direct `--emit=llvm` IR shape/opcode
  coverage/determinism/no-toolchain invocation, optional `--backend=llvm`
  (when clang is installed: direct `.ll` unit compilation, parity, trap
  frames, and `--lto`), `--lto`, `--pgo-generate`/`--pgo-use` flag forwarding,
  diagnostics and deterministic outputs, cached backend/LTO/PGO invalidation,
  and the benchmark corpus validator; `tests/tools/run_pkg_lto_tests.py` covers
  cross-package/module multi-unit LTO builds, symbols, globals/drop/spawn,
  deterministic binaries, and package cache isolation/invalidation. It also
  runs `tests/tools/run_native_backend_tests.sh`, which exercises
  `--backend=native` with `CC=/bin/false` and a compiler-free `PATH`, logging
  fake `cc`/`gcc`/`clang` wrappers to prove no C compiler is invoked,
  `--emit=obj` ELF64/readelf and `--emit=asm` determinism, fresh/cache-hit
  executable determinism, full conformance parity via
  `tests/run-tests.sh --native --backend native`, FFI/export symbol linking,
  package builds, and linker/librt/conflict diagnostics. The same script runs
  the conformance smoke test `tests/conformance/runtime/native_backend_features.agr`.
* `make verify` runs `aegir verify` over the contract conformance corpus; CI
  runs verify in debug and release configurations.
* `make fuzz` builds libFuzzer targets (`tests/fuzz`) for lexer, parser,
  typechecker, bytecode loader, and IR verifier with
  `-fsanitize=fuzzer,address,undefined` and runs bounded smoke passes; the
  nightly workflow runs longer scheduled fuzz/property/security/bench jobs.
* `make tsan-test` builds the TSan configuration and runs the concurrency
  conformance suite on VM and native backends with zero TSan reports.
* `make bench` (and `bench-report`) runs the C/Rust baseline corpus (arith,
  fib, struct, threads, vec, strings, generics, hash, JSON-like parsing,
  deterministic drop/RAII, and generic Map lookup/checksum) and compile-time
  budgets in `benchmarks/` (including a 10-dependency package DAG timed at
  `-j1` and `-j4`); `make fuzz`/`make test`/`make unit` require no network
  access.
* `make security` runs adversarial source/emitted-C/cache/limit tests under
  timeouts and memory limits plus the forbidden `system`/`popen` static scan.
* `make ci-local` / `scripts/ci-local.sh` mirrors the GitHub CI gate sequence;
  `scripts/release.sh --dry-run` validates version consistency and reproducible
  tarball/checksum generation.

## §12.7 Debug information and source mapping

Bytecode v9 instructions carry source line/column spans from lowering through
verification, optimization, the VM, and the native emitter.

* **Direct native backend:** emits no DWARF line tables; when trap-frame
  tracking is enabled (`-O0` or `--trap-frames`) it records the same source
  path, function names, and per-instruction line/column via
  `rt_native_frame_enter`/`rt_native_set_loc`/`rt_native_frame_leave` so trap
  reports match VM/C frames exactly. Debugger source breakpoints remain a C
  backend (`-g`) feature; use the default `--backend=c` for gdb/lldb sessions.
* **C emitter:** emits `#line <line> "<source-path>"` directives before
  generated statements whenever the source line changes; when trap-frame
  tracking is enabled (`-O0` default or `--trap-frames`), each potentially
  trapping instruction also emits `rt_set_loc(line, col)` and functions emit
  frame enter/leave calls. Generated C
  is compiled with `-g` (line tables/full debug info); the generated-C
  temporary directory is remapped with `-fdebug-prefix-map` so artifacts do not
  embed temporary paths. `#line` maps debugger breakpoints and host-compiler
  diagnostics back to `.agr` file/line. `gdb`/`lldb` breakpoints on
  `file.agr:line` work in `-O0` builds; optimized builds may move/inline code
  and local variables may be unavailable (documented in
  `docs/internals/debugging.md`).
* **LLVM IR emitter:** emits deterministic DWARF compile-unit/subprogram/
  `DILocation` metadata for each function/instruction using the source path
  and bytecode spans, so `--backend=llvm` `-g` builds map `.agr` lines in line
  tables; with `--trap-frames` it also emits the same `ag_frame_enter`/
  `ag_set_loc`/`ag_frame_leave` runtime-equivalent frame updates as the C
  emitter (source-located trap frames match the C backend byte-for-byte).
  `--emit=llvm` exposes the same stable debug metadata directly in its text.
* **VM/reference:** trap reports use the per-instruction line/col and logical
  activation stack; VM frames keep the call-site location for callers and the
  faulting instruction location for the innermost frame.
* **Symbol map:** M5 does not require a separate `.sym` sidecar; DWARF line
  tables from `-g`/`#line` and the runtime frame names provide symbolization.
  Stripped binaries retain the embedded function-name strings and source
  paths used in trap frames; line tables are unavailable if stripped.
* **Compiler internal errors:** `E0000` prints version/input/command context
  lines as specified in §08.5 (never environment/secrets).
* **Timing:** see §12.8.

## §12.8 Compiler stage timing, `-v`, and JSON

`aegir check`, `aegir build`, `aegir run`, and `aegir verify` accept `-v` (and
`--json` where documented). With `-v`, the compiler writes stage timings to
**stderr** in the stable order:
`lex`, `parse`, `sema`, `ir`, `lower`, `opt`, `verify`, `emit`, `cc`, `link`.
Each stage prints `timing: <stage> <ms>ms`; stages not executed for a command
report `0.000ms`. With `-v --json`, stderr receives one machine-readable
timings object `{"schema_version":1,"timings":{"lex_ms":0.000,...}}` with the
same key order; result/diagnostic JSON remains on stdout. Native `build` and
`run --release` with `-v --json` also write one deterministic optimizer
statistics object (`{"schema_version":1,"optimizer":{"totals":{...},
"functions":[...]}}`, §12.3) to stderr before that timings object; stdout
remains the diagnostics JSON. Timings and optimizer statistics are never
embedded in emitted C, IR, bytecode, or executables and never change artifact
bytes.

## §12.9 Resource bounds and security suite

M5 keeps the normative input limits of §01.9/§02.6 (source 16 MiB,
identifier 255 bytes, string 65,535 bytes, nesting/params/aggregate limits,
bytecode decoder count bounds, solver formula/disjunct/constraint budgets).
The compiler, runtime, and tools never invoke a shell (`system`/`popen` are
forbidden); subprocesses (`cc`, external solver) use `fork`/`execvp` with
explicit argv, closed/redirected descriptors, and timeouts where applicable.
Untrusted-input tests live in `tests/security/` and run under ASan/UBSan with
timeouts; emitted C uses mangled identifiers and byte-array string payloads so
adversarial strings/identifiers cannot inject C code. See
`docs/internals/security.md` and `docs/internals/trusted-core.md` for the threat
model, TCB, and audit scope.

## §12.10 Production safety extensions

* **Bytecode/IR:** `?` propagation (including Option/custom result-like
  operands and `From` conversion calls), `drop` destruction, and function
  values lower to verified opcodes (`BC_ENUM_TAG`/`BC_ENUM_PAYLOAD`/
  `BC_ENUM_NEW`/`BC_JMP_IF_*`/`BC_RETURN_VALUE`, guarded `BC_CALL` drops with
  hidden `bool` locals, and v9 appended `make_closure`/`call_fn` for
  closures/indirect calls). Typed exceptions append
  `throw`/`exc_check`/`exc_take`/`zero` (bytecode v9 remains, additive) with
  inline cleanup handlers emitted during lowering and verified by the stack
  checker; functions containing exception or closure/indirect-call opcodes are
  excluded from optimizer rewrites (§12.3). Exported functions are ordinary
  defined functions with `BC_FUNC_EXPORT` affecting only C emission (external
  linkage/exact symbol); VM/reference execution ignores the flag.
* **Unsafe boundary and audit:** `unchecked` is an explicit annotated
  statement with no hidden runtime disable; `aegir audit` reports every site
  and validates `waiver:` ids/paths against `spec/unchecked-waivers.toml`.
  Gate/CI keeps the stdlib waiver list authoritative; a missing/duplicate/
  mismatched waiver fails the audit tool test.
* **Header emission:** `aegir build --emit=header` and native exports are
  deterministic (no timestamps/random names) and generated C keeps
  `_Static_assert` layout checks for all structs and `@repr(c)` types; C
  interop tests compile against the generated header under `-Wall -Wextra
  -Werror`.
* **Reference parity:** the Python reference interpreter implements `?` on
  Result/Option/custom result-like enums with `From` conversion dispatch,
  moves/drop flags, field move-out, `drop` declarations, `@repr(c)` field
  validation, `unchecked` annotations, exported function bodies, the
  lexical-origin/borrow/capability checks for references stored in struct
  fields/enum payloads/reference arrays/generic aggregates, first-class
  function values/lambdas/closures/indirect calls and the prelude combinators,
  generic trait declarations/impls, and typed `throw`/`try`/`catch` with the
  same cleanup/unwinding ordering, cross-thread join/await/scope propagation,
  structured throw-site backtraces, detached R0015 behavior, and R0015 thread
  boundaries so VM, reference, and native outputs agree for all conformance
  tests.
  Exception temporaries already evaluated onto the operand stack (e.g. a
  drop-managed call argument before a later throwing call) are discarded
  without running their destructor on exceptional unwind; scoped locals,
  parameters, `defer` blocks, and drops run in the documented order.
