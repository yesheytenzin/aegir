#ifndef AEGIR_IR_BYTECODE_H
#define AEGIR_IR_BYTECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ast/ast.h"

/* Encoded module layout (all multi-byte values little-endian):
 *
 *   "AGRM"            4 bytes magic
 *   version           u32 (currently 1)
 *   nstrings          u32
 *   nfuncs            u32
 *   main_index        u32
 *   strings[nstrings]:
 *     len             u32 (<= 65535)
 *     bytes[len]
 *   funcs[nfuncs]:
 *     nparams         u32
 *     local_count     u32
 *     ret_type        u32 (Type enum value)
 *     code_len        u32 (instruction count)
 *     local_types[local_count]: u8 each (Type enum value)
 *     code[code_len]:
 *       opcode        u8
 *       padding       3 bytes (zero)
 *       operand       u32
 *       imm           u64
 */

#define BC_VERSION 1u
#define BC_INSTR_SIZE 16u
#define BC_HEADER_SIZE 20u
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
    BC_OP_COUNT
} BcOp;

typedef struct BcInstr {
    uint8_t op;
    uint32_t operand;
    uint64_t imm;
} BcInstr;

typedef struct BcString {
    uint8_t *data; /* owned (malloc); NULL when len == 0 */
    uint32_t len;
} BcString;

typedef struct BcFunction {
    uint32_t nparams;
    uint32_t local_count;
    Type ret_type;
    Type *local_types; /* owned; length == local_count */
    BcInstr *code;     /* owned; length == code_len */
    uint32_t code_len;
} BcFunction;

typedef struct BcModule {
    uint32_t main_index;
    BcString *strings; /* owned; length == nstrings */
    uint32_t nstrings;
    BcFunction *funcs; /* owned; length == nfuncs */
    uint32_t nfuncs;
} BcModule;

typedef struct BcBuffer {
    uint8_t *data; /* owned */
    size_t len;
} BcBuffer;

void bc_module_init(BcModule *mod);
void bc_module_destroy(BcModule *mod);

const char *bc_op_name(BcOp op);

/* Encode a module to its deterministic byte representation. Returns false with
 * *err set to a static description when the module is invalid or allocation
 * fails. */
bool bc_encode(const BcModule *mod, BcBuffer *out, const char **err);

/* Decode untrusted bytes. The decoder is bounds-checked and total on any byte
 * input; it rejects malformed headers, truncated records, invalid sizes, and
 * trailing bytes. Returns false with *err set on failure. */
bool bc_decode(const uint8_t *data, size_t len, BcModule *out, const char **err);

/* Structural and abstract-stack verifier. Rejects malformed modules,
 * out-of-range operands, invalid jump targets, stack underflow/overflow,
 * operand type mismatches, and fallthrough past the end of a function. */
bool bc_verify(const BcModule *mod, const char **err);

void bc_buffer_free(BcBuffer *buf);

#endif
