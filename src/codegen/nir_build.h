#ifndef AEGIR_CODEGEN_NIR_BUILD_H
#define AEGIR_CODEGEN_NIR_BUILD_H

/* Shared between the parts of the NIR builder:
 *   nir_build.c  control-flow preparation, SSA construction, values in
 *                memory, calling conventions, generated glue
 *   nir_lower.c  the bytecode operations
 *   nir_ssa.c    on-the-fly SSA construction, also used to promote frame
 *                objects */

#include "codegen/nir.h"
#include "ir/builtins.h"

#define NIR_MAX_LEAVES 8u

/* How a value of a type is held. A leaf type is a list of at most
 * NIR_MAX_LEAVES scalars; anything larger, and every array, lives in memory. */
typedef struct NirLeaf {
    uint32_t off;
    uint8_t ty;   /* NirTy */
    uint8_t size; /* bytes in memory */
} NirLeaf;

typedef struct NirTypeInfo {
    uint8_t state; /* 0: not computed, 1: valid, 2: invalid */
    bool mem;
    bool boxed; /* recursive aggregate: a pointer to its body */
    uint8_t nleaf;
    uint32_t size;
    uint32_t align;
    NirLeaf leaf[NIR_MAX_LEAVES];
} NirTypeInfo;

/* A place in memory: a + (b << shift) + off. */
typedef struct NirMem {
    NVal a;
    NVal b;
    uint8_t shift;
    uint8_t space; /* NirSpace */
    bool stable;   /* cannot change while the function runs */
    uint32_t obj;  /* frame object, or UINT32_MAX */
    int64_t off;
} NirMem;

/* An entry of the abstract operand stack. */
typedef struct NirVal {
    TypeId ty; /* TID_INVALID: a reference made here, to pointee */
    TypeId pointee;
    bool mem;
    NVal v[NIR_MAX_LEAVES];
    NirMem at;
} NirVal;

/* SSA construction over variables numbered by the client. */
typedef struct NirDef {
    uint64_t key;
    uint32_t gen;
    NVal v;
} NirDef;

typedef struct NirPendingPhi {
    NVal phi;
    uint32_t block;
    uint32_t var;
} NirPendingPhi;

typedef struct NirSsa {
    NirDef *defs;
    uint32_t cap_defs;
    uint32_t ndefs;
    uint32_t gen;
    NirPendingPhi *phis;
    uint32_t nphis;
    uint32_t cap_phis;
    uint32_t *owner; /* machine block -> block its definitions belong to */
    uint8_t *done;   /* by owner: 1 processed, 2 found unreachable */
    uint32_t cap_blocks;
    uint32_t *loop_writes; /* bit sets: variables written in each loop */
    uint32_t cap_loop_writes;
    uint32_t *loop_index; /* by header block */
    uint32_t words;
    uint32_t nwvars; /* variables at or above this count as written */
} NirSsa;

bool nir_ssa_begin(NirFn *f, NirSsa *s, uint32_t nwvars);
void nir_ssa_free(NirSsa *s);
/* Record that var is written in block, for every loop around it. */
void nir_ssa_note_write(NirFn *f, NirSsa *s, uint32_t block, uint32_t var);
void nir_ssa_write(NirFn *f, NirSsa *s, uint32_t block, uint32_t var, NVal v);
NVal nir_ssa_read(NirFn *f, NirSsa *s, uint32_t block, uint32_t var,
                  NirTy ty);
/* Complete every phi, then drop the trivial ones and all copies. Predecessor
 * lists must be final. */
bool nir_ssa_finish(NirFn *f, NirSsa *s);
NVal nir_resolve(NirFn *f, NVal v);

typedef struct NirRange {
    uint32_t start;
    uint32_t end;
    uint32_t next; /* UINT32_MAX at the end of the list */
} NirRange;

typedef enum NirTerm {
    GT_JMP = 0, /* one successor */
    GT_COND,    /* the last instruction pops a condition */
    GT_EXC,     /* succ[0]: handler */
    GT_FORK,    /* a slot operation; succ[0]: success, succ[1]: failure */
    GT_END      /* return or trap */
} NirTerm;

/* A bytecode basic block; index-parallel to the first NirFn.blocks. */
typedef struct NirGBlock {
    uint32_t first; /* NirRange list */
    uint32_t last;
    uint32_t len;
    uint8_t term; /* NirTerm */
    bool has_stack;
    uint32_t npreds;
    uint32_t stack; /* offset in saved */
    uint32_t depth;
} NirGBlock;

typedef enum NirLocalKind {
    LK_VARS = 0, /* one SSA variable per leaf */
    LK_OBJ,      /* frame object */
    LK_PTR       /* read-only memory of the caller */
} NirLocalKind;

typedef struct NirLocal {
    uint8_t kind;
    bool written;
    bool address_taken;
    uint32_t var;
    NirMem at;
} NirLocal;

typedef struct NirJoinPhi {
    NVal phi;
    uint32_t pred[2];
    NVal v[2];
} NirJoinPhi;

typedef struct NirBuildState {
    NirSsa ssa;
    NirRange *ranges;
    uint32_t nranges;
    uint32_t cap_ranges;
    NirGBlock *g;
    uint32_t ng;
    uint32_t cap_g;
    uint32_t *pc_block;
    uint32_t cap_pc;
    NirVec32 work;
    NirLocal *locals;
    uint32_t cap_locals;
    uint32_t nvars; /* variables of locals; stack variables follow */
    NirVal *st;
    uint32_t sp;
    uint32_t cap_st;
    NirVal *saved;
    uint32_t nsaved;
    uint32_t cap_saved;
    NirJoinPhi *jphis;
    uint32_t njphis;
    uint32_t cap_jphis;
    NirVec32 callargs;
    uint32_t cur;  /* machine block being filled */
    uint32_t gcur; /* bytecode block being lowered */
    uint32_t loc;
    uint32_t loc_line; /* last location recorded in this machine block */
    uint32_t loc_col;
    uint32_t loc_block;
    const BcInstr *peek; /* next instruction of the block, or NULL */
    bool skip_next;      /* the peeked instruction has been consumed */
    NVal sret;           /* incoming result pointer */
    NVal activation;     /* result of N_FENTER */
} NirBuildState;

typedef struct NirB {
    NirFn *f;
    NirBuildState *s;
    const BcModule *mod;
    const BcFunction *fn;
} NirB;

/* Types. */
const NirTypeInfo *nb_type(NirB *b, TypeId id);
uint32_t nb_field_offset(NirB *b, TypeId id, uint32_t field, TypeId *fty);
uint32_t nb_payload_offset(NirB *b, TypeId id, uint32_t variant,
                           uint32_t field, TypeId *fty);

/* Instructions, appended to the current block and simplified. */
NVal nb_ins(NirB *b, NirOp op, NirTy ty, NVal a, NVal c, int64_t imm);
NVal nb_bin(NirB *b, NirOp op, NirTy ty, NVal x, NVal y);
NVal nb_cmp(NirB *b, XCond cc, uint32_t size, NVal x, NVal y);
void nb_chk(NirB *b, XCond cc, uint32_t size, NVal x, NVal y, int64_t imm,
            uint32_t trap);
NVal nb_i32(NirB *b, int64_t v);
NVal nb_i64(NirB *b, int64_t v);
NVal nb_canon(NirB *b, NVal v);

/* Control flow inside one bytecode block. */
uint32_t nb_block(NirB *b);
void nb_jump(NirB *b, uint32_t to);
void nb_branch(NirB *b, XCond cc, uint32_t size, NVal x, NVal y, int64_t imm,
               uint32_t yes, uint32_t no);
void nb_branch_bool(NirB *b, NVal cond, uint32_t yes, uint32_t no);
NVal nb_phi2(NirB *b, NirTy ty, uint32_t p0, NVal v0, uint32_t p1, NVal v1);

/* Memory. */
NirMem nb_object(NirB *b, uint32_t size, uint32_t align);
NirMem nb_pointer(NVal p, NirSpace space);
NVal nb_address(NirB *b, const NirMem *m);
NirMem nb_offset(NirMem m, int64_t off);
NirMem nb_index(NirB *b, NirMem m, NVal index, uint32_t size);
NVal nb_load(NirB *b, const NirMem *m, NirTy ty, uint32_t size, int64_t off);
void nb_store(NirB *b, const NirMem *m, NVal v, uint32_t size, int64_t off);
void nb_copy(NirB *b, const NirMem *dst, const NirMem *src, uint32_t size);
void nb_zero(NirB *b, const NirMem *dst, uint32_t size);
NirVal nb_load_val(NirB *b, const NirMem *m, TypeId ty);
void nb_store_val(NirB *b, const NirMem *m, const NirVal *v);

/* Values. */
NirVal nb_scalar(TypeId ty, NVal v);
NirVal nb_zero_val(NirB *b, TypeId ty);
NirVal nb_extract(NirB *b, const NirVal *agg, uint32_t off, TypeId ty);
void nb_insert(NirB *b, NirVal *agg, uint32_t off, const NirVal *v);
NirMem nb_in_memory(NirB *b, const NirVal *v, bool private_copy);
void nb_push(NirB *b, NirVal v);
NirVal nb_pop(NirB *b);
/* Copy values that still live in memory about to be written. */
void nb_clobber_refs(NirB *b);
void nb_clobber_object(NirB *b, uint32_t obj);
/* Destination for a value that the next instruction stores in a local. */
bool nb_result_place(NirB *b, TypeId ty, const NirVal *args, uint32_t nargs,
                     NirMem *out);

/* Calls. */
NVal nb_rt(NirB *b, NirRt fn, TypeId ret, uint32_t nargs, const NVal *args);
void nb_rt_void(NirB *b, NirRt fn, uint32_t nargs, const NVal *args);
void nb_setloc(NirB *b);
NirVal nb_call(NirB *b, uint32_t func, const NirVal *args, uint32_t nargs);
NirVal nb_call_c(NirB *b, NirCallKind kind, uint32_t target, NVal reg,
                 bool variadic_count, TypeId ret, const TypeId *types,
                 const NirVal *args, uint32_t nargs);
uint32_t nb_extern_sym(NirB *b, uint32_t func);
void nb_rt_struct(NirB *b, NirRt fn, NVal result);
void nb_return(NirB *b, const NirVal *v);
void nb_trap(NirB *b, uint32_t trap);

/* nir_lower.c: one instruction that is not a branch or return. */
void nir_lower_op(NirB *b, const BcInstr *ins);
/* A slot operation ending its block: continues in succ yes or no with the
 * result pushed on separate stacks. */
void nir_lower_fork(NirB *b, const BcInstr *ins, uint32_t yes, uint32_t no);
void nb_save_stack(NirB *b, uint32_t block);

#endif
