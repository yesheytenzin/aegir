# Aegir M2 — Native Backend, Runtime ABI, and IR

This section is normative for M2. It defines the release native pipeline, the
versioned IR/bytecode, the runtime library (`librt`) ABI, memory layout, and
the small verified optimizer.

## §12.1 Native build pipeline and CLI

`lang build <file.agr>` runs the same lexical, parse, and semantic phases as
`lang run`/`lang check` (on the first diagnostic it exits 1 with no backend
artifacts), then:

1. **Lower** the typed AST to the typed module/bytecode version 3
   (`ir_lower_program`).
2. **Verify** the IR/bytecode (`bc_verify`); failure is internal `E0000`.
3. **Optimize** when the optimization level is >= 1 (`-O1`/`-O2`/`-O3`,
   default `-O2`; `--release` implies `-O2`). `-O0` disables front-end passes.
   The verifier runs before and after every pass.
4. **Emit plain C11** (`emit_c_module`) with deterministic type/string/function
   ordering, `#include "rt.h"`, `_Static_assert` layout checks, and no
   timestamps, absolute source paths, or random names.
5. **Invoke the host C compiler** via `fork`/`execvp` with an explicit argv
   (`cc -std=c11 -O<N> -Wall -Wextra -Werror ...`; `-Wno-infinite-recursion` is
   set because user recursion is defined and traps `R0003`), passing
   `-I<runtime-dir>` and linking the prebuilt `librt.a` (or compiling the
   runtime source fallback), plus `-pthread` and any `--link` inputs.
6. **Atomically install** the executable (compile to a temporary output name,
   then rename).

The default output path is `build/<config>/<stem>` (`config` is `debug` for
`-O0`, otherwise `release`); `-o <path>` overrides it. `--emit=c` prints the
generated C to stdout and `--emit=ir` prints the stable textual IR
disassembly; both do not invoke the C compiler. `--backend=c` is the only
backend in M2 (other backend names are usage errors, exit 2). `--link` may be
repeated up to 16 times.

`lang run <file.agr>` executes the verified bytecode on the dev VM;
`lang run --release <file.agr>` builds through the native pipeline into a
temporary directory, runs the resulting executable, forwards its exit status,
and removes temporary files. Native and VM/ref observables (stdout bytes,
stderr bytes, exit code) MUST agree for every conformance program; observance
of `R0005` is the documented VM limitation for `extern` calls.

## §12.2 IR / bytecode version 3

Bytecode v3 uses magic `AGRM`, version `3`, and the same header layout as v2
(`nstrings`, `nfuncs`, `main_index`, `ntypes`). Function records add the
function name (`name_len` u32 <= 255 followed by bytes) and flags (`u32`; bit 0
`BC_FUNC_EXTERN`); an extern function has `code_len = 0` and no code. The
builtin type table contains 11 entries:

| ID | Kind | Size/align (bytes) |
|---|---|---|
| 0 | `void` | 0/1 |
| 1 | `bool` | 1/1 |
| 2 | `i32` | 4/4 |
| 3 | `i64` | 8/8 |
| 4 | `u32` | 4/4 |
| 5 | `u64` | 8/8 |
| 6 | `str` | 16/8 (`ptr` 8 + `len` u32 + 4 pad) |
| 7 | `chan` | 8/8 |
| 8 | `mutex` | 8/8 |
| 9 | `atomic` | 8/8 |
| 10 | `Thread` | 8/8 |

User struct/enum/reference types follow at IDs >= 11. New M2 instructions are
`field_set_local` (local struct field store without copying), `field_set_ref`
(field store through `&mut` reference), and `spawn` (operand function index,
imm argument count; pushes `Thread`). All concurrency operations are lowered
as `call_builtin` with the §03.2 builtin IDs. The verifier validates:

* 11 builtin type definitions and well-formed struct/enum/reference types;
* function names/flags, extern signature shape/FFI-safe types, defined code
  presence, parameter/local type validity, and `main` being defined `i32()`;
* every instruction's operand/imm ranges and opcode-specific type rules;
* CFG stack-depth/type consistency, definite non-empty stack at joins,
  terminators, no fallthrough, return type/stack emptiness, `spawn` target
  (defined void function, matching argument count/types, no reference or
  `Thread` parameters), and reference/`&mut` requirements for dereference and
  field stores;
* decoder bounds/limits on arbitrary byte input (counts validated against
  remaining input, string/name limits, trailing-byte rejection).

The disassembler format is `ir version 3 ...`, `type ...`, `string ...`,
`func ...`, `local ...`, and `%04u: <op> <operand> <imm>` lines; it is
deterministic and used for goldens (`tests/golden/ir/`).

## §12.3 Optimizer (`-O1`/`-O2`, default `-O2`)

The default release pipeline runs only cheap, deterministic passes over the
verified module:

1. **Constant folding:** adjacent constant pushes followed by unary, binary,
   or cast instructions whose operation does not trap are folded to a single
   constant push. Operations that would trap (`R0001`/`R0002`) are preserved.
   Both operands must be non-jump-target instructions; branch targets are
   remapped after rewrites.
2. **Dead-code/NOP removal:** unreachable instructions after terminators and
   `BC_NOP` instructions are removed and jump targets remapped.
3. **Push/pop elimination** for adjacent constant pushes followed by `pop`.
4. **Proof-backed identity check elision** (disabled by
   `--no-check-elision`): each of the following is semantics-preserving
   because the constant identity/annihilator cannot overflow, divide by zero,
   or trap on `min / -1`/`min % -1`:
   * `x + 0`, `x - 0`, `x * 1`, `x / 1` -> `x`;
   * `x * 0` and `x % 1` -> `pop x; push 0` of the same integer type.

   `x / 0`, `x % 0`, signed `x / -1`, and `x % -1` are never elided (they may
   trap) and remain in the IR. Elisions are counted in optimizer stats and
   exercised by unit/conformance tests; flipping the constant (non-identity)
   restores the operation.

The verifier runs before the pipeline, after each peephole pass, and after
each DCE pass; any failure is internal `E0000`. `-O3` maps to the same
verified front-end passes with `cc -O3`; no unverified/unsafe front-end
optimization is performed, and there is no fast-math. Expensive front-end
passes (whole-program inlining, LICM, auto-vectorization) are deferred; the
system C compiler provides most optimization. `-O0` disables all front-end
passes; generated C is still verified and layout-asserted.

## §12.4 Runtime (`librt`) ABI and memory layout

The runtime is a compiler-independent C11 library (`src/runtime/rt.c`,
installed/linked as `librt.a`; public ABI version `AEGIR_RT_ABI_VERSION = 1`):

* **Startup/exit:** generated C defines `int main(int argc, char **argv)` and
  calls the generated `i32 main` function; no interpreter/VM initialization,
  no global init loop, no hidden startup allocation. The return value is
  masked with `0xFF` like `lang run`. Standard output writes are unbuffered
  and serialized per call by a single mutex; single-threaded startup
  initializes no locks/threads.
* **Traps:** `rt_trap(RtTrap)` flushes stdout, writes the exact §08.2 line to
  stderr under the I/O lock, and `_Exit(101)`. Trap codes/messages:
  `R0000 internal VM error` (optional `: <detail>` for internal details),
  `R0001 division by zero`/`modulo by zero`, `R0002 integer overflow`,
  `R0003 call depth limit exceeded`, `R0004 thread creation failed`,
  `R0005 external call unavailable in VM`.
* **Checked arithmetic:** generated C calls inline `rt_add_i32`, `rt_sub_i32`,
  `rt_mul_i32`, `rt_div_i32`, `rt_mod_i32`, `rt_neg_i32` and 64-bit variants,
  unsigned `rt_div_*`/`rt_mod_*`, and bit-preserving cast helpers
  `rt_bits_i32`/`rt_bits_i64`. Unsigned `+ - *` are emitted as C unsigned
  wrapping arithmetic. Division/modulo by zero and signed `min / -1` /
  `min % -1` trap `R0001`/`R0002`; unsigned arithmetic never traps `R0002`.
  `rt_frame_enter`/`rt_frame_leave` maintain a `_Thread_local` activation
  depth (max 1024, trap `R0003`); every generated Aegir function (including
  `main` and spawned workers) enters/leaves, while `extern` C calls do not
  count as user activations.
* **Allocator hooks:** `rt_set_allocator(alloc_fn, free_fn, ctx)` installs
  thread-safe hooks; default wrappers check NULL and size overflow; `rt_alloc(0)`
  returns a non-NULL allocation; `rt_calloc` detects multiplication overflow;
  `rt_alloc_checked` traps `R0000`; counters `rt_alloc_count`,
  `rt_free_count`, `rt_alloc_bytes` support tests/benchmarks. Normal release
  execution performs no hidden allocation on arithmetic/field/borrow paths;
  only explicit `spawn` allocates a small argument record (freed by the
  trampoline) and concurrency handle creation allocates a runtime object.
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
  registry until process exit (no destructors in M2).
* **No `system`/`popen`/shell:** runtime and build driver never execute a
  shell; subprocesses use `fork`/`execvp` with explicit argv and timeouts are
  enforced by test harnesses.

**Memory layout (LP64 target; asserted by generated C `_Static_assert`):**
`bool` size 1/align 1; `i32`/`u32` 4/4; `i64`/`u64` 8/8; `str` 16/8
(`const uint8_t *ptr` at offset 0, `uint32_t len` at offset 8, 4 bytes
padding); `chan`/`mutex`/`atomic`/`Thread`/reference views 8/8 (opaque
pointers); structs lay fields in declaration order with natural alignment and
pad the total size to the maximum field alignment; enums have `uint32_t tag`
at offset 0 followed by the union of variant payload structs (each variant
pads fields naturally; a zero-payload variant has a 1-byte dummy for C layout),
with union alignment equal to the maximum payload field alignment, payload
offset `align_up(4, union_align)`, and total size padded to
`max(4, union_align)`. Generated struct/enum typedefs carry `sizeof` and field
`offsetof` assertions matching this module. Struct field and enum payload
types remain restricted to `bool`/`i32`/`i64`/`u32`/`u64`/`str` (E0328); FFI
structs additionally exclude `str` (§11.2).

## §12.5 Security, determinism, and resource bounds

Generated C is a pure function of the verified module and optimization flags;
the same input/flags produce byte-identical C and IR (golden gate). String
data is emitted as byte arrays, never as unescaped C literals, so arbitrary
string bytes cannot inject C code. Identifiers are mangled as `ag_fn_<index>`,
`ag_ty_<index>`, `ag_l<slot>`, and field `f<index>`, preventing collisions
with C keywords/runtime symbols; only `extern` names are emitted verbatim per
the trusted FFI contract. Temporary build directories use `mkdtemp`; outputs
are installed with atomic rename and removed on failure. Source/temp inputs
remain bounded by §01.9 limits.

## §12.6 Verification gates

* `make unit` covers layout constants, encoder/decoder verifier rules, VM ops,
  optimizer fold/elision/trap preservation, emitter determinism/IR dump, and
  runtime helpers/concurrency primitives under ASan/UBSan.
* `make test` runs `spec-check`, all conformance programs across VM, reference
  interpreter, and release native backend, FFI interop (`tests/ffi`), golden
  IR/C snapshots (`tests/golden`), and deterministic random-program property
  tests (`tests/properties`).
* `make fuzz` builds libFuzzer targets (`tests/fuzz`) for lexer, parser,
  typechecker, bytecode loader, and IR verifier with
  `-fsanitize=fuzzer,address,undefined` and runs bounded smoke passes.
* `make tsan-test` builds the TSan configuration and runs the concurrency
  conformance suite on VM and native backends with zero TSan reports.
* `make bench` (and `bench-report`) runs the C/Rust baseline corpus and
  compile-time budgets in `benchmarks/`; `make fuzz`/`make test`/`make unit`
  require no network access.
