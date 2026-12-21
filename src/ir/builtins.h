#ifndef AEGIR_IR_BUILTINS_H
#define AEGIR_IR_BUILTINS_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"
#include "sema/sema.h"

typedef struct BcBuiltinParam {
    TypeId type;
    bool is_ref;
    bool is_mut;
} BcBuiltinParam;

/* Every builtin whose operand types depend on a concurrency handle's payload
 * carries a packed imm: low 32 bits = handle TypeId H (0 for atomic_fence),
 * high 32 bits = memory-ordering code for the *_ord operations. */
#define BC_BUILTIN_IMM_H(imm) ((TypeId)((uint64_t)(imm) & UINT64_C(0xFFFFFFFF)))
#define BC_BUILTIN_IMM_AUX(imm) ((uint32_t)((uint64_t)(imm) >> 32))
#define BC_BUILTIN_IMM_PACK(h, aux) \
    ((uint64_t)(uint32_t)(h) | ((uint64_t)(uint32_t)(aux) << 32))

bool bc_builtin_is_generic_shape(uint32_t bid);

/* True when the last source argument is the compile-time ordering string
 * literal and is not lowered onto the runtime operand stack. */
bool bc_builtin_skips_ordering_arg(uint32_t bid);

TypeId bc_handle_payload(const BcModule *mod, TypeId h);

bool bc_builtin_imm_valid(const BcModule *mod, uint32_t bid, uint64_t imm);
bool bc_builtin_shape(const BcModule *mod, uint32_t bid, uint64_t imm,
                      uint32_t *nparams, TypeId *ret_type);
bool bc_builtin_param(const BcModule *mod, uint32_t bid, uint64_t imm,
                      uint32_t index, BcBuiltinParam *out);

#endif
