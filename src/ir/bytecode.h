#ifndef AEGIR_IR_BYTECODE_H
#define AEGIR_IR_BYTECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ast/ast.h"

/* Encoded module layout (all multi-byte values little-endian):
 *
 *   "AGRM"            4 bytes magic
 *   version           u32 (currently 9)
 *   nstrings          u32
 *   nfuncs            u32
 *   main_index        u32
 *   ntypes            u32
 *   nglobals          u32
 *   init_index        u32 (UINT32_MAX when absent)
 *   fini_index        u32 (UINT32_MAX when absent)
 *   strings[nstrings]:
 *     len             u32 (<= 65535)
 *     bytes[len]
 *   types[ntypes]:
 *     kind            u32 (TypeKind)
 *     base            u32 (TypeId for reference types, else 0)
 *     nfields         u32 (struct field count, else 0)
 *     nvariants       u32 (enum variant count, else 0)
 *     if kind == TY_STRUCT: nfields * u32 TypeId
 *     if kind == TY_ENUM: for each variant:
 *       npayload      u32
 *       npayload * u32 TypeId
 *   globals[nglobals]:
 *     type            u32 (TypeId; value or reference storage type)
 *     flags           u32 (BC_GLOBAL_*)
 *     init            u64 (canonical bits for static bool/integer globals)
 *   funcs[nfuncs]:
 *     name_len        u32 (<= 255)
 *     name[name_len]  bytes
 *     nparams         u32
 *     local_count     u32
 *     ret_type        u32 (TypeId)
 *     flags           u32 (BC_FUNC_EXTERN)
 *     code_len        u32 (instruction count; 0 for extern)
 *     local_types[local_count]: u32 TypeId each
 *     code[code_len]:
 *       opcode        u8
 *       padding       3 bytes (zero)
 *       operand       u32
 *       imm           u64
 */

#define BC_VERSION 9u
#define BC_SPAWN_ASYNC_FLAG (UINT64_C(1) << 63)
#define BC_SPAWN_NARGS_MASK UINT64_C(0xFF)
#define BC_INSTR_SIZE 24u
#define BC_HEADER_SIZE 36u
#define BC_MAX_STRING_LEN 65535u

typedef enum BcOp {
    BC_NOP = 0,
    BC_PUSH_I32,
    BC_PUSH_I64,
    BC_PUSH_U32,
    BC_PUSH_U64,
    BC_PUSH_BOOL,
    BC_PUSH_STR,
    BC_LOAD,
    BC_STORE,
    BC_POP,
    BC_NEG_I32,
    BC_NEG_I64,
    BC_NOT_BOOL,
    BC_ADD_I32,
    BC_ADD_I64,
    BC_ADD_U32,
    BC_ADD_U64,
    BC_SUB_I32,
    BC_SUB_I64,
    BC_SUB_U32,
    BC_SUB_U64,
    BC_MUL_I32,
    BC_MUL_I64,
    BC_MUL_U32,
    BC_MUL_U64,
    BC_DIV_I32,
    BC_DIV_I64,
    BC_DIV_U32,
    BC_DIV_U64,
    BC_MOD_I32,
    BC_MOD_I64,
    BC_MOD_U32,
    BC_MOD_U64,
    BC_EQ_I32,
    BC_EQ_I64,
    BC_EQ_U32,
    BC_EQ_U64,
    BC_EQ_BOOL,
    BC_NE_I32,
    BC_NE_I64,
    BC_NE_U32,
    BC_NE_U64,
    BC_NE_BOOL,
    BC_LT_I32,
    BC_LT_I64,
    BC_LT_U32,
    BC_LT_U64,
    BC_LE_I32,
    BC_LE_I64,
    BC_LE_U32,
    BC_LE_U64,
    BC_GT_I32,
    BC_GT_I64,
    BC_GT_U32,
    BC_GT_U64,
    BC_GE_I32,
    BC_GE_I64,
    BC_GE_U32,
    BC_GE_U64,
    BC_JMP,
    BC_JMP_IF_FALSE,
    BC_JMP_IF_TRUE,
    BC_CALL,
    BC_CALL_BUILTIN,
    BC_RETURN_VALUE,
    BC_RETURN_VOID,
    BC_TRAP_INTERNAL,
    BC_STRUCT_NEW,
    BC_ENUM_NEW,
    BC_FIELD_GET,
    BC_FIELD_SET,
    BC_ENUM_TAG,
    BC_ENUM_PAYLOAD,
    BC_MAKE_REF,
    BC_DEREF_LOAD,
    BC_DEREF_STORE,
    BC_CAST,
    BC_FIELD_SET_LOCAL,
    BC_FIELD_SET_REF,
    BC_SPAWN,
    BC_CONTRACT_CHECK,
    BC_EQ_STR,
    BC_NE_STR,
    BC_ARRAY_NEW,
    BC_ARRAY_GET,
    BC_ARRAY_SET_LOCAL,
    BC_SLOT_LOAD,
    BC_SLOT_STORE,
    BC_ARRAY_GET_NC,
    BC_ARRAY_SET_LOCAL_NC,
    BC_SLOT_GET_OPT,
    BC_SLOT_TRY_PUSH,
    BC_AND_I32,
    BC_AND_I64,
    BC_AND_U32,
    BC_AND_U64,
    BC_OR_I32,
    BC_OR_I64,
    BC_OR_U32,
    BC_OR_U64,
    BC_XOR_I32,
    BC_XOR_I64,
    BC_XOR_U32,
    BC_XOR_U64,
    BC_SHL_I32,
    BC_SHL_I64,
    BC_SHL_U32,
    BC_SHL_U64,
    BC_SHR_I32,
    BC_SHR_I64,
    BC_SHR_U32,
    BC_SHR_U64,
    BC_BITNOT_I32,
    BC_BITNOT_I64,
    BC_BITNOT_U32,
    BC_BITNOT_U64,
    BC_PUSH_F32,
    BC_PUSH_F64,
    BC_NEG_F32,
    BC_NEG_F64,
    BC_ADD_F32,
    BC_SUB_F32,
    BC_MUL_F32,
    BC_DIV_F32,
    BC_ADD_F64,
    BC_SUB_F64,
    BC_MUL_F64,
    BC_DIV_F64,
    BC_EQ_F32,
    BC_NE_F32,
    BC_LT_F32,
    BC_LE_F32,
    BC_GT_F32,
    BC_GE_F32,
    BC_EQ_F64,
    BC_NE_F64,
    BC_LT_F64,
    BC_LE_F64,
    BC_GT_F64,
    BC_GE_F64,
    BC_STR_GET,
    BC_LT_STR,
    BC_LE_STR,
    BC_GT_STR,
    BC_GE_STR,
    BC_STR_FROM,
    BC_GLOBAL_LOAD,
    BC_GLOBAL_STORE,
    BC_MAKE_GLOBAL_REF,
    BC_MAKE_SLICE,
    BC_SLICE_NEW,
    BC_SLICE_GET,
    BC_SLICE_SET,
    BC_SLICE_RANGE,
    BC_SLICE_LEN,
    BC_PTR_NULL,
    BC_PTR_ADD,
    BC_PTR_SUB,
    BC_THROW,
    BC_EXC_CHECK,
    BC_EXC_TAKE,
    BC_ZERO,
    BC_SCOPE_ENTER,
    BC_SCOPE_EXIT,
    BC_SCOPE_TRACK,
    BC_SELECT_BEGIN,
    BC_SELECT_ARM,
    BC_SELECT_RUN,
    BC_PUSH_FN,
    BC_CALL_INDIRECT,
    BC_MAKE_CLOSURE,
    BC_CALL_FN,
    BC_SLOT_REF,     /* operand: element type, imm: 1 for &mut */
    BC_FIELD_REF,    /* operand: struct type, imm: field << 32 | (1 for &mut) */
    BC_SLOT_RESERVE, /* operand: element type */
    BC_BOX_FREE,     /* operand: recursive struct/enum type */
    BC_BOX_NONNULL,  /* operand: recursive struct/enum type -> bool */
    BC_STR_RETAIN,   /* stack: (str) -> (str), retain heap str if owned */
    BC_STR_RELEASE,  /* stack: (str) -> (), release heap str if owned */
    BC_OP_COUNT
} BcOp;

#define BC_CLOSURE_IMM(type_id, ncap) \
    ((((uint64_t)(uint32_t)(type_id)) << 32) | (uint32_t)(ncap))
#define BC_CLOSURE_IMM_TYPE(imm) ((TypeId)((uint64_t)(imm) >> 32))
#define BC_CLOSURE_IMM_NCAP(imm) ((uint32_t)((uint64_t)(imm) & UINT32_MAX))

#define BC_GLOBAL_ATOMIC 1u /* sequentially consistent atomic scalar cell */
#define BC_GLOBAL_STATIC 2u /* init_bits prefilled before runtime init */
#define BC_GLOBAL_DROP 4u   /* drop destructor registered for exit cleanup */
#define BC_GLOBAL_TLS 8u    /* per-thread thread-local scalar storage */

/* Instruction operand bit used by proof-backed check elision for checked
 * arithmetic and division instructions; the verifier requires the analysis
 * proof bit before accepting it. */
#define BC_OPF_NOCHECK 1u

typedef struct BcInstr {
    uint8_t op;
    uint32_t operand;
    uint64_t imm;
    uint32_t line;
    uint32_t col;
} BcInstr;

typedef struct BcString {
    uint8_t *data; /* owned (malloc); NULL when len == 0 */
    uint32_t len;
} BcString;

typedef struct BcVariantDef {
    uint32_t nfields;
    TypeId *field_types;
} BcVariantDef;

typedef struct BcTypeDef {
    uint32_t kind; /* TypeKind */
    TypeId base;   /* reference target or array element type */
    uint32_t array_len; /* array length for TY_ARRAY */
    uint32_t nfields;
    TypeId *field_types;
    uint32_t nvariants;
    BcVariantDef *variants;
    /* Lowered-only struct name (not serialized); used for C ABI wrappers. */
    char *name;
    uint32_t name_len;
} BcTypeDef;

#define BC_FUNC_EXTERN 1u
#define BC_FUNC_EXPORT 2u

typedef struct BcFunction {
    uint32_t nparams;
    uint32_t local_count;
    TypeId ret_type;
    uint32_t flags;       /* BC_FUNC_EXTERN for extern "C" declarations */
    uint8_t *name;        /* owned; UTF-8/ASCII function name */
    uint32_t name_len;
    TypeId *local_types; /* owned; length == local_count */
    BcInstr *code;       /* owned; length == code_len (0 for extern) */
    uint32_t code_len;
    /* Optimizer accounting for this function (not serialized). */
    uint32_t opt_folded;
    uint32_t opt_elided;
    uint32_t opt_removed;
    uint32_t opt_inlined;
    uint32_t opt_overflow_elided;
    uint32_t opt_div_elided;
    uint32_t opt_bounds_elided;
    uint32_t opt_copies_removed;
    uint32_t opt_scalar_replaced;
    uint32_t opt_const_propagated;
    uint32_t opt_dead_stores;
} BcFunction;

typedef struct BcGlobal {
    TypeId type;
    uint32_t flags;
    uint64_t init_bits;
} BcGlobal;

typedef struct BcModule {
    uint32_t main_index;
    BcString *strings; /* owned; length == nstrings */
    uint32_t nstrings;
    BcTypeDef *types; /* owned; length == ntypes */
    uint32_t ntypes;
    BcGlobal *globals; /* owned; length == nglobals */
    uint32_t nglobals;
    BcFunction *funcs; /* owned; length == nfuncs */
    uint32_t nfuncs;
    uint32_t init_index; /* hidden global initializer or UINT32_MAX */
    uint32_t fini_index; /* hidden global cleanup or UINT32_MAX */
    /* Derived by bc_module_index_types, not serialized: the shared and mutable
     * reference types of each type, or NULL. */
    TypeId *ref_types; /* owned; 2 * nref_types entries */
    uint32_t nref_types;
} BcModule;

typedef struct BcBuffer {
    uint8_t *data; /* owned */
    size_t len;
} BcBuffer;

void bc_module_init(BcModule *mod);
void bc_module_destroy(BcModule *mod);

/* Prepare fast bc_ref_type lookups once the type table is complete. Lookups
 * give the same answers without it. */
void bc_module_index_types(BcModule *mod);

/* First type that is a shared or mutable reference to base, or TID_INVALID. */
TypeId bc_ref_type(const BcModule *mod, TypeId base, bool is_mut);

const char *bc_op_name(BcOp op);

/* Encode a module to its deterministic byte representation. Returns false with
 * *err set to a static description when the module is invalid or allocation
 * fails. */
bool bc_encode(const BcModule *mod, BcBuffer *out, const char **err);

/* Decode untrusted bytes. The decoder is bounds-checked and total on any byte
 * input; it rejects malformed headers, truncated records, invalid sizes, and
 * trailing bytes. Returns false with *err set on failure. */
bool bc_decode(const uint8_t *data, size_t len, BcModule *out, const char **err);

/* Structural and abstract-stack verifier. Rejects malformed modules, type
 * table errors, out-of-range operands, invalid jump targets, stack
 * underflow/overflow, operand type mismatches, and fallthrough past the end of
 * a function. */
bool bc_verify(const BcModule *mod, const char **err);
bool bc_verify_library(const BcModule *mod, const char **err);
/* Like the above, but skip the bodies of functions marked in unchanged, which
 * the caller knows to be verified already. unchanged may be NULL. */
bool bc_verify_except(const BcModule *mod, bool require_main,
                      const bool *unchanged, const char **err);

void bc_buffer_free(BcBuffer *buf);

#endif
