#ifndef AEGIR_CODEGEN_NIR_EMIT_H
#define AEGIR_CODEGEN_NIR_EMIT_H

#include "codegen/nir.h"

/* Machine code for an allocated NirFn. nir_emit.c walks the blocks, orders
 * parallel moves, and collects trap stubs; nir_x64.c and nir_arm64.c encode
 * the operations. */

typedef struct NirStub {
    uint32_t label;
    uint32_t trap; /* RtTrap or NIR_TRAP_ATOMIC_* */
    uint32_t line; /* 0: leave the recorded location alone */
    uint32_t col;
} NirStub;

/* Floating-point constants in read-only data, by bit pattern. */
typedef struct NirPoolEntry {
    uint64_t bits;
    uint32_t sym;
    bool used;
} NirPoolEntry;

typedef struct NirEmit {
    NirFn *f;
    X64Asm *a;
    const struct NirBackend *be;
    const char *err;
    uint32_t frame;    /* bytes below the saved registers */
    uint32_t slots;    /* spill slots, from the stack pointer */
    uint32_t incoming; /* stack arguments, from the stack pointer */
    uint32_t save_gpr; /* registers the prologue saves */
    uint32_t save_fpr;
    uint32_t *labels; /* by block; created when referenced */
    uint32_t *target; /* by block, after following empty blocks */
    uint32_t cap_blocks;
    uint32_t next; /* block that follows in the layout, or UINT32_MAX */
    NirStub *stubs;
    uint32_t nstubs;
    uint32_t cap_stubs;
    NirMove *par; /* scratch of nir_emit_parallel */
    uint32_t cap_par;
    NirPoolEntry *pool;
    uint32_t npool;
    uint32_t cap_pool;
} NirEmit;

typedef struct NirBackend {
    void (*prologue)(NirEmit *e);
    /* One instruction at a position; terminators use e->next. */
    void (*ins)(NirEmit *e, const NirIns *in, uint32_t pos);
    void (*move)(NirEmit *e, NirLoc dst, NirLoc src);
    /* Scratch register that move leaves alone. */
    NirLoc (*temp)(NirLoc like);
    void (*jump)(NirEmit *e, uint32_t label);
    void (*trap)(NirEmit *e, uint32_t trap, uint32_t line, uint32_t col);
} NirBackend;

extern const NirBackend nir_x64_backend;
extern const NirBackend nir_arm64_backend;

void nir_emit_init(NirEmit *e, NirFn *f);
void nir_emit_free(NirEmit *e);
/* Append the allocated function to the text section and define its symbol
 * unless sym is UINT32_MAX. Fails with f->err set. */
bool nir_emit_function(NirEmit *e, uint32_t label, uint32_t sym);

/* For the encoders. */
void nir_emit_fail(NirEmit *e, const char *msg);
uint32_t nir_block_label(NirEmit *e, uint32_t block);
uint32_t nir_stub_label(NirEmit *e, uint32_t trap, uint32_t loc);
uint32_t nir_pool_sym(NirEmit *e, uint64_t bits);
/* Perform n moves at once; reorders m. */
void nir_emit_parallel(NirEmit *e, NirMove *m, uint32_t n);
/* Moves of call arguments or results into their fixed places; target, if its
 * kind is set, goes along into target_reg. */
void nir_emit_fixed_args(NirEmit *e, uint32_t args, uint32_t n, NirLoc target,
                         uint32_t target_reg);
NirLoc nir_operand(const NirEmit *e, uint32_t pos, uint32_t k);

#endif
