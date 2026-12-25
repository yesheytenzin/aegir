#ifndef AEGIR_IR_CFG_H
#define AEGIR_IR_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ir/bytecode.h"

/* Deterministic CFG/SSA view derived from verified typed bytecode. The view
 * is analysis-only: bytecode remains the execution artifact and no encoded
 * format or runtime ABI changes. */
#define IR_CFG_VERSION 1u
#define IR_CFG_NO_BLOCK UINT32_MAX

#define IR_SSA_MAX_BLOCKS 512u
#define IR_SSA_MAX_LOCALS 128u
#define IR_SSA_MAX_CELLS 65536u
#define IR_SSA_MAX_CODE 65536u

typedef enum IrCfgEdgeKind {
    IR_CFG_EDGE_FALLTHROUGH = 0,
    IR_CFG_EDGE_JUMP = 1,
    IR_CFG_EDGE_BRANCH_TRUE = 2,
    IR_CFG_EDGE_BRANCH_FALSE = 3
} IrCfgEdgeKind;

typedef struct IrCfgEdge {
    uint32_t target; /* block id (successor for succ[], predecessor for preds[]) */
    uint8_t kind;
    uint32_t at_pc;  /* controlling instruction pc */
} IrCfgEdge;

typedef struct IrCfgBlock {
    uint32_t id;
    uint32_t start_pc; /* inclusive */
    uint32_t end_pc;   /* inclusive */
    uint8_t reachable;
    uint8_t is_loop_header;
    uint32_t loop_depth;
    uint32_t idom; /* UINT32_MAX when unreachable; entry block idoms itself */
    uint32_t rpo;  /* reverse postorder index; UINT32_MAX when unreachable */
    IrCfgEdge succ[2];
    uint32_t nsucc;
    IrCfgEdge *preds; /* owned; sorted by source block id */
    uint32_t npreds;
} IrCfgBlock;

typedef struct IrCfgLoop {
    uint32_t header;
    uint32_t *latches; /* owned; sorted */
    uint32_t nlatches;
    uint32_t *body; /* owned; sorted block ids, includes header */
    uint32_t nbody;
} IrCfgLoop;

typedef struct IrCfg {
    uint32_t code_len;
    uint32_t nblocks;
    IrCfgBlock *blocks;   /* owned */
    uint32_t *pc_block;   /* owned; length code_len */
    uint32_t *rpo_blocks; /* owned; length nrpo */
    uint32_t nrpo;
    IrCfgLoop *loops; /* owned; sorted by header */
    uint32_t nloops;
    /* Interval of each block in a preorder walk of the dominator tree, owned,
     * length nblocks: a dominates b when a's interval contains b's. */
    uint32_t *dom_first; /* IR_CFG_NO_BLOCK when unreachable */
    uint32_t *dom_last;
} IrCfg;

typedef struct IrSsaPhi {
    uint32_t slot;
    uint32_t version;
    uint32_t *incoming; /* aligned to reachable predecessors in preds order */
    uint32_t nincoming;
} IrSsaPhi;

typedef struct IrSsaBlock {
    uint32_t block;
    IrSsaPhi *phis; /* owned; sorted by slot */
    uint32_t nphis;
    uint32_t *entry_vers; /* owned; length neligible; after phis */
    uint32_t *exit_vers;  /* owned; length neligible */
} IrSsaBlock;

typedef struct IrSsaVersion {
    uint32_t id; /* 1..nversions */
    uint32_t slot;
    uint32_t block;
    uint32_t pc; /* UINT32_MAX for entry; block.start_pc for phi; store pc */
    uint8_t is_entry;
    uint8_t is_phi;
    uint8_t is_param;
    uint8_t const_valid;
    uint8_t const_op;
    uint32_t const_operand;
    uint64_t const_imm;
    uint8_t copy_valid;
    uint32_t copy_src_slot;
    uint32_t copy_src_version;
    uint32_t use_count; /* instruction uses plus phi incoming uses */
} IrSsaVersion;

typedef struct IrSsaInstr {
    uint32_t def_version; /* nonzero for eligible scalar local stores */
    uint32_t use_version; /* nonzero for eligible scalar local loads */
} IrSsaInstr;

typedef struct IrSsa {
    uint8_t available; /* false when the function exceeds bounded SSA limits */
    uint32_t nloc;
    uint32_t neligible;
    uint32_t *slots;      /* owned; sorted eligible local slot ids */
    uint32_t *slot_index; /* owned; length nloc; UINT32_MAX when ineligible */
    uint32_t nblocks;
    IrSsaBlock *blocks; /* owned; length nblocks */
    uint32_t nversions;
    IrSsaVersion *versions; /* owned; index id-1 */
    IrSsaInstr *instrs;     /* owned; length code_len */
} IrSsa;

/* Construct and structurally validate the CFG/SSA view. Fails with *err on
 * invalid bytecode shape, allocation failure, or a structural invariant
 * violation. ir_cfg_build validates the view it constructs; ir_cfg_verify
 * additionally rebuilds the expected view from bytecode and rejects any
 * mismatch (including corrupted fields supplied by a caller). */
bool ir_cfg_build(const BcModule *mod, const BcFunction *fn, IrCfg *out_cfg,
                  IrSsa *out_ssa, const char **err);
bool ir_cfg_verify(const BcModule *mod, const BcFunction *fn,
                   const IrCfg *cfg, const IrSsa *ssa, const char **err);
void ir_cfg_destroy(IrCfg *cfg);
void ir_ssa_destroy(IrSsa *ssa);

/* Deterministic textual CFG/SSA dump for `aegir build --emit=cfg` and golden
 * tests. Verifies every defined function before formatting. The caller owns
 * *out_data (free()). */
bool ir_cfg_format_module(const BcModule *mod, char **out_data,
                          size_t *out_len, const char **err);

#endif
