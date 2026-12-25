#ifndef AEGIR_CODEGEN_NIR_H
#define AEGIR_CODEGEN_NIR_H

/* Low-level SSA IR of the direct machine-code backend.
 *
 *   bytecode --nir_build--> NIR --nir_optimize--> NIR
 *            --nir_allocate--> register/slot locations --emit_native--> code
 *
 * NIR is target independent except for call lowering, addressing modes, and
 * register constraints, which are described by NirTarget. One NirFn is reused
 * for every function of a module, so its arrays are allocated only while they
 * still grow.
 *
 * Values are instruction indices (0 is "none"). An I32 value is always kept
 * zero-extended in its 64-bit register, so N_ZEXT is free; bool is I32 0/1.
 * The imm of an I32 operation or constant is kept sign-extended.
 * Rematerializable values (constants and addresses) are interned and belong
 * to no block; an instruction operand may name them anywhere.
 * Every critical edge is split when the graph is built, so moves on an edge
 * have an unambiguous place. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codegen/emit_native.h"
#include "codegen/native_abi.h"
#include "codegen/native_x64.h"
#include "ir/bytecode.h"

typedef uint32_t NVal;

typedef enum NirTy {
    NT_NONE = 0,
    NT_I32,
    NT_I64,
    NT_F32,
    NT_F64
} NirTy;

typedef enum NirOp {
    N_NOP = 0, /* deleted */
    N_COPY,    /* alias of a; only while SSA is being constructed */
    N_PHI,     /* args[aux + i] flows in from the block's predecessor i */
    /* Rematerializable values. */
    N_CONST, /* imm holds the bits */
    N_OBJ,   /* address of frame object aux, plus imm */
    N_OUT,   /* address of the outgoing stack argument area, plus imm */
    N_SYM,   /* address of object symbol aux */
    N_LABEL, /* address of code label aux */
    N_MAT,   /* the rematerializable value a, held in a register */
    /* Values defined by the calling convention. */
    N_PARAM, /* aux: incoming piece location (NIR_LOC_*) */
    N_PROJ,  /* result of call a, aux: returned piece location */
    /* Integer arithmetic. When b is 0 the second operand is imm. */
    N_ADD,
    N_SUB,
    N_MUL,
    N_AND,
    N_OR,
    N_XOR,
    N_SHL,
    N_SHR, /* logical */
    N_SAR,
    N_SMULH, /* high half of the 64-bit product */
    N_UMULH,
    N_ADDO, /* trap R0002 on signed overflow */
    N_SUBO,
    N_MULO,
    N_NEGO,
    N_NEG,
    N_NOT,
    N_SDIV, /* operands are already checked */
    N_SMOD,
    N_UDIV,
    N_UMOD,
    N_SEXT,  /* I32 -> I64 */
    N_ZEXT,  /* I32 -> I64 */
    N_ZEXT8, /* low byte of an integer with unknown upper bits -> I32 */
    N_TRUNC, /* I64 -> I32 */
    N_SETCC,  /* cc(a, b or imm) as 0/1; size is the operand width in bytes */
    N_FSETCC, /* float compare a cc b; size is the operand width */
    /* Floating point. Results may be a NaN with any sign or payload until
     * N_FCANON fixes it; nir_build inserts N_FCANON where bits are visible. */
    N_FADD,
    N_FSUB,
    N_FMUL,
    N_FDIV,
    N_FNEG,
    N_FCANON,
    N_FEXT,   /* F32 -> F64 */
    N_FTRUNC, /* F64 -> F32 */
    N_ITOF,   /* I64 (signed) -> ty */
    N_UTOF,   /* U64 -> ty */
    N_FTOI,   /* F64 -> saturated integer; aux is the TypeKind */
    N_BITCAST, /* same-size move between register files */
    /* Memory: address is a + (b << cc) + imm; size is the access width. */
    N_LOAD,
    N_STORE,   /* value c, or the sign-extended constant aux when c is 0 */
    N_MEMCPY,  /* to a+imm.lo from b+imm.hi, aux bytes, no overlap */
    N_MEMZERO, /* a+imm, aux bytes */
    N_TLSLOAD, /* thread-local symbol aux */
    N_TLSSTORE,
    N_TLSADDR,
    N_ALOAD,  /* sequentially consistent load/store of [a+imm] */
    N_ASTORE, /* value c */
    N_AADD,   /* fetch-add of c to [a+imm] */
    N_ACAS,   /* compare [a+imm] with b, store c; result is the old value */
    /* Checks. */
    N_CHK,     /* trap aux (NIR_TRAP_*) when cc(a, b or imm); size as N_SETCC */
    N_CHKDIVO, /* trap R0002 when a is the minimum and b is -1 */
    /* Calls: aux indexes NirFn.calls. */
    N_CALL,
    /* Trap frames. The result of N_FENTER is the byte offset of this
     * activation in rt_frames. It holds until N_FLEAVE even when the task
     * moves to another thread, because its frames move along; the address of
     * rt_frames does not, so every access forms it anew. */
    N_FENTER, /* open an activation: aux name sym, imm length */
    N_SETLOC, /* record aux:imm as line:col of activation a */
    N_FLEAVE, /* close activation a */
    /* Terminators. */
    N_JMP,
    N_BR,  /* to succ[0] when cc(a, b or imm), else succ[1] */
    N_FBR, /* float compare */
    N_RET, /* args[aux ..] pairs of value, location; imm is the count */
    N_TRAP, /* aux: RtTrap */
    N_OP_COUNT
} NirOp;

/* Memory spaces for load elimination. A write to one space leaves loads from
 * the others valid; calls end the validity of every load. */
typedef enum NirSpace {
    NS_ANY = 0,  /* everything a reference may lead to, buffer slots included */
    NS_FRAME,    /* frame objects whose address never escapes */
    NS_BUF,      /* header of a growable buffer: only the runtime writes it */
    NS_CONST,    /* string bytes: never written while reachable */
    NS_COUNT
} NirSpace;

#define NF_NONNEG 1u /* the value is known not to be negative */

typedef struct NirIns {
    uint8_t op;
    uint8_t ty;
    uint8_t cc;    /* XCond, or the index shift of a memory operand */
    uint8_t size;  /* access or operand width in bytes */
    uint8_t space; /* NirSpace */
    uint8_t flags; /* NF_* */
    uint16_t pad;
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t aux;
    int64_t imm;
    uint32_t loc;   /* bytecode pc for line information */
    uint32_t block;
    uint32_t next;
    uint32_t prev;
} NirIns;

/* A register or stack position fixed by a calling convention. */
#define NIR_LOC_GPR(r) (0x10000000u | (uint32_t)(r))
#define NIR_LOC_FPR(r) (0x20000000u | (uint32_t)(r))
#define NIR_LOC_STK(off) (0x30000000u | (uint32_t)(off))
#define NIR_LOC_KIND(l) ((l) >> 28)
#define NIR_LOC_INDEX(l) ((l) & 0x0FFFFFFFu)
#define NIR_LOC_IS_GPR 1u
#define NIR_LOC_IS_FPR 2u
#define NIR_LOC_IS_STK 3u

typedef enum NirCallKind {
    NCK_FUNC = 0, /* target: function index */
    NCK_SYM,      /* target: undefined symbol id */
    NCK_REG       /* target: value, see NirIns.a */
} NirCallKind;

/* Trap operand: an RtTrap, or one of the runtime functions that report a null
 * atomic handle with their own detail text. */
#define NIR_TRAP_ATOMIC_LOAD 0x100u
#define NIR_TRAP_ATOMIC_STORE 0x101u
#define NIR_TRAP_ATOMIC_ADD 0x102u
#define NIR_TRAP_ATOMIC_CAS 0x103u

typedef struct NirCall {
    uint8_t kind;
    bool noreturn;
    bool variadic_count; /* System V: AL must hold the vector register count */
    uint8_t nfpr;
    uint32_t target;
    uint32_t args; /* pairs in NirFn.args: value, location */
    uint32_t nargs;
} NirCall;

typedef struct NirBlock {
    uint32_t first;
    uint32_t last;
    uint32_t succ[2];
    uint32_t nsucc;
    uint32_t preds; /* start in NirFn.preds */
    uint32_t npreds;
    uint32_t idom;
    uint32_t dom_in; /* dominator tree interval */
    uint32_t dom_out;
    uint32_t loop;  /* innermost loop header, or UINT32_MAX */
    uint32_t loop_parent; /* loop headers: the enclosing loop's header */
    uint32_t depth; /* loop nesting */
    bool cold;      /* every path from here traps */
    uint32_t rpo;  /* index in reverse postorder; UINT32_MAX: unreachable */
    /* Filled by the allocator: positions in NirFn.linear. */
    uint32_t pos_first;
    uint32_t pos_last;
} NirBlock;

typedef struct NirObj {
    uint32_t size;
    uint32_t align;
    bool escapes; /* a reference to it may outlive the instruction */
    bool live;    /* still referenced after optimization */
    uint32_t disp; /* offset above the stack pointer */
} NirObj;

typedef struct NirVec32 {
    uint32_t *v;
    uint32_t n;
    uint32_t cap;
} NirVec32;

/* Location of an operand or result after allocation. */
typedef enum NirLocKind {
    NL_NONE = 0,
    NL_GPR,
    NL_FPR,
    NL_SLOT,  /* idx: spill slot; always 8 valid bytes */
    NL_REMAT, /* idx: value to rematerialize */
    /* Only as parallel-move operands: */
    NL_OUT,  /* idx: byte offset in the outgoing argument area */
    NL_IN    /* idx: byte offset in the incoming argument area */
} NirLocKind;

typedef struct NirLoc {
    uint8_t kind;
    uint8_t ty; /* NirTy of the value; moves copy that much */
    uint16_t pad;
    uint32_t idx;
} NirLoc;

/* A move the allocator needs at a program point. Moves with one key are
 * parallel. */
typedef struct NirMove {
    uint64_t key;
    NirLoc src;
    NirLoc dst;
} NirMove;

typedef struct NirTarget {
    bool arm64;
    uint32_t gpr_caller; /* allocatable registers clobbered by calls */
    uint32_t gpr_callee; /* allocatable registers preserved by calls */
    uint32_t fpr_caller;
    uint32_t fpr_callee;
    uint8_t arg_gpr[8];
    uint8_t ret_gpr[4];
    uint32_t nargs_gpr;
    uint32_t nargs_fpr;
    uint32_t nret_gpr; /* results of Aegir-to-Aegir calls */
    uint32_t nret_fpr;
} NirTarget;

const NirTarget *nir_target(bool arm64);

struct NirTypeInfo;
struct NirTypeInfo *nir_types_new(uint32_t ntypes);

/* Symbols shared by the whole module, provided by the emitter. */
typedef struct NirModule {
    const BcModule *mod;
    const NirTarget *target;
    X64Asm *as;
    bool track_frames;
    const uint32_t *func_labels;
    uint32_t *func_syms; /* UINT32_MAX until an extern function is named */
    const uint32_t *str_syms;
    const uint32_t *global_syms;
    const uint32_t *funcname_syms;
    uint32_t srcpath_sym;
    uint32_t nl_sym;
    const bool *c_abi;     /* functions entered with the C convention */
    uint32_t *tramp_labels; /* lazily created spawn trampolines */
    const uint32_t *closure_labels;
    uint32_t *rt_syms; /* lazily created, by NirRt; UINT32_MAX when absent */
    struct NirTypeInfo *types; /* lazily filled; [mod->ntypes] */
} NirModule;

/* Runtime entry points the backend refers to. */
#define NIR_RT_LIST(X) \
    X(rt_trap) X(memcpy) X(memset) \
    X(rt_frames) X(rt_call_depth) X(rt_exception_pending) \
    X(rt_trap_report_frames) \
    X(rt_print_i32) X(rt_print_i64) X(rt_print_u32) X(rt_print_u64) \
    X(rt_print_f32) X(rt_print_f64) X(rt_print_str) X(rt_print_bool) \
    X(rt_print_nl) X(rt_write_stderr) \
    X(rt_chan_create_typed) X(rt_chan_send_bytes) X(rt_chan_try_send_bytes) \
    X(rt_chan_recv_bytes) X(rt_chan_try_recv_bytes) X(rt_chan_close) \
    X(rt_chan_is_closed) \
    X(rt_mutex_create) X(rt_mutex_create_payload) X(rt_mutex_lock) \
    X(rt_mutex_unlock) X(rt_mutex_get) X(rt_mutex_swap) \
    X(rt_atomic_create_typed) X(rt_atomic_load_ord) X(rt_atomic_store_ord) \
    X(rt_atomic_add_ord) X(rt_atomic_cas_ord) X(rt_atomic_fence_ord) \
    X(rt_atomic_wait) X(rt_atomic_wake_one) X(rt_atomic_wake_all) \
    X(rt_thread_join) X(rt_thread_detach) X(rt_task_cancel) \
    X(rt_task_cancelled) X(rt_task_sleep_ms) X(rt_task_set_workers) \
    X(rt_thread_yield) X(rt_clock_now_ms) X(rt_timer_after) \
    X(rt_timer_expired) X(rt_timer_remaining_ms) X(rt_timer_wait) \
    X(rt_task_await_timeout) X(rt_raw_alloc) X(rt_raw_free) \
    X(rt_ptr_from_addr) X(rt_ptr_add) \
    X(rt_thread_allocator_enable) X(rt_thread_allocator_reset) \
    X(rt_thread_allocator_active) X(rt_thread_alloc_count) \
    X(rt_thread_alloc_bytes) \
    X(rt_str_slice) X(rt_str_concat) X(rt_str_eq) X(rt_str_cmp) \
    X(rt_str_retain) X(rt_str_release) \
    X(rt_str_fmt_str) X(rt_str_fmt_bool) X(rt_str_fmt_i32) \
    X(rt_str_fmt_i64) X(rt_str_fmt_u32) X(rt_str_fmt_u64) \
    X(rt_str_fmt_f32) X(rt_str_fmt_f64) \
    X(rt_str_from_bool) X(rt_str_from_i32) X(rt_str_from_i64) \
    X(rt_str_from_u32) X(rt_str_from_u64) X(rt_str_from_f32) \
    X(rt_str_from_f64) \
    X(rt_buf_new) X(rt_buf_reserve) X(rt_buf_reserve_sized) X(rt_buf_free) X(rt_buf_release) \
    X(rt_fs_read_file) X(rt_fs_write_file) X(rt_fs_exists) \
    X(rt_arg_count) X(rt_arg_at) \
    X(rt_global_lock) X(rt_global_unlock) \
    X(rt_box_alloc) X(rt_box_alloc_owned) X(rt_box_free) X(rt_slice_alloc) X(rt_alloc_checked) X(rt_free) \
    X(rt_task_spawn) X(rt_thread_spawn) \
    X(rt_scope_enter) X(rt_scope_exit) X(rt_scope_track) \
    X(rt_select_begin) X(rt_select_add_recv) X(rt_select_add_send) \
    X(rt_select_add_closed) X(rt_select_add_default) X(rt_select_run) \
    X(rt_exc_throw_str) X(rt_exc_throw_i64) X(rt_exc_take) \
    X(rt_exc_trap_uncaught) X(rt_set_program_args)

typedef enum NirRt {
#define NIR_RT_ENUM(name) NRT_##name,
    NIR_RT_LIST(NIR_RT_ENUM)
#undef NIR_RT_ENUM
    NRT_COUNT
} NirRt;

uint32_t nir_rt_sym(const NirModule *m, NirRt fn);

typedef struct NirFn {
    const NirModule *m;
    const BcFunction *bc; /* NULL for generated glue */
    const char *err;
    NirIns *ins; /* [0] is unused */
    uint32_t nins;
    uint32_t cap_ins;
    NirBlock *blocks;
    uint32_t nblocks;
    uint32_t cap_blocks;
    NirVec32 args;
    NirVec32 preds;
    NirVec32 rpo;   /* reachable block ids in reverse postorder */
    NirVec32 order; /* the same in layout order: trapping blocks last */
    NirCall *calls;
    uint32_t ncalls;
    uint32_t cap_calls;
    NirObj *objs;
    uint32_t nobjs;
    uint32_t cap_objs;
    uint32_t out_bytes;  /* outgoing stack argument area */
    bool has_call;
    struct NirIntern *intern;
    uint32_t cap_intern;
    uint32_t intern_gen;
    struct NirBuildState *bs; /* reusable scratch memory of the passes */
    struct NirOptState *os;
    struct NirRaState *rs;

    /* Allocation result. */
    NirVec32 linear;  /* instruction ids by position, in layout order */
    NirLoc *locs;     /* [4 * position + operand]; operand 3 is the result */
    NirLoc *arg_locs; /* parallel to args.v */
    uint32_t cap_locs;
    uint32_t cap_arg_locs;
    NirMove *moves; /* sorted by key */
    uint32_t nmoves;
    uint32_t cap_moves;
    uint32_t nslots;
    uint32_t used_gpr; /* registers written anywhere */
    uint32_t used_fpr;
} NirFn;

/* Move keys: position * 4 + phase, in front of the instruction there. */
#define NIR_MOVE_ENTER 0u /* results of the instruction before that arrive in
                             fixed registers, or values from the block's edge */
#define NIR_MOVE_SPLIT 1u
#define NIR_MOVE_LEAVE 2u /* before the terminator, onto the edge */
#define NIR_MOVE_KEY(pos, phase) ((uint64_t)(pos) * 4u + (phase))

/* Register constraints of one instruction. Operands without a fixed register
 * may arrive in a spill slot unless they are marked must; remat operands stay
 * symbolic. The emitter relies on exactly these guarantees. */
typedef struct NirCons {
    uint8_t fixed[2]; /* register of a and b, or 255 */
    uint8_t out;      /* register holding the result, or 255 */
    uint8_t late;     /* bit per operand: must not share the result register */
    uint8_t must;     /* bit per operand: needs a register */
    uint32_t clobber; /* general registers overwritten */
} NirCons;

void nir_constraints(const NirFn *f, const NirIns *in, NirCons *c);

void nir_fn_init(NirFn *f, const NirModule *m);
void nir_fn_free(NirFn *f);
bool nir_fn_begin(NirFn *f, const BcFunction *bc);

/* Build SSA for one function, or for the glue that enters it. */
bool nir_build_function(NirFn *f, uint32_t func_index);
bool nir_build_spawn_entry(NirFn *f, uint32_t func_index);
bool nir_build_closure_entry(NirFn *f, uint32_t func_index, TypeId fn_type,
                             uint32_t ncap);
bool nir_build_main(NirFn *f, uint32_t main_index, uint32_t init_index,
                    uint32_t fini_index, bool trap_frames);

bool nir_optimize(NirFn *f);
bool nir_allocate(NirFn *f);

/* Scratch memory of the passes, released by nir_fn_free. */
void nir_build_free(NirFn *f);
void nir_optimize_free(NirFn *f);
void nir_allocate_free(NirFn *f);

/* Shared helpers. */
bool nir_fail(NirFn *f, const char *msg);
NVal nir_new_ins(NirFn *f, NirOp op, NirTy ty);
void nir_append(NirFn *f, uint32_t block, NVal v);
void nir_insert_before(NirFn *f, NVal at, NVal v);
void nir_unlink(NirFn *f, NVal v);
uint32_t nir_new_block(NirFn *f);
bool nir_push32(NirFn *f, NirVec32 *vec, uint32_t v);
/* Dominators, loops, and block orders from succ[]. With rebuild_preds the
 * predecessor lists are derived too; phi arguments follow their order. */
bool nir_analyze_cfg(NirFn *f, bool rebuild_preds);
bool nir_dominates(const NirFn *f, uint32_t a, uint32_t b);
bool nir_in_loop(const NirFn *f, uint32_t block, uint32_t header);
/* Interned rematerializable values. */
NVal nir_remat(NirFn *f, NirOp op, NirTy ty, uint32_t aux, int64_t imm);
NVal nir_const(NirFn *f, NirTy ty, int64_t imm);
bool nir_is_const(const NirFn *f, NVal v, int64_t *out);
bool nir_is_terminator(NirOp op);
bool nir_is_remat(const NirIns *in);
/* True when removing an unused instance changes nothing observable. */
bool nir_is_pure(const NirIns *in);
bool nir_fits_i32(int64_t v);
/* Fold and strength-reduce one linked operation. Returns the value to use
 * instead (possibly v itself, updated in place). Helper instructions are
 * inserted before v. A check that can never fail becomes N_NOP. */
NVal nir_simplify(NirFn *f, NVal v);
XCond nir_negate(XCond cc);
XCond nir_swap(XCond cc);
void nir_dump(const NirFn *f);

#endif
