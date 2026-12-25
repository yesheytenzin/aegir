#ifndef AEGIR_CODEGEN_NATIVE_ABI_H
#define AEGIR_CODEGEN_NATIVE_ABI_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

/* C calling conventions of the direct machine-code backend: SysV AMD64 and
 * AAPCS64. Used for extern and exported functions, function pointers, and
 * runtime calls; calls between Aegir functions use the convention of
 * nir_build.c. */

#define ABI_MAX_CHUNKS 4

typedef enum AbiClass {
    ABI_NONE = 0,
    ABI_INT = 1,
    ABI_FP = 2
} AbiClass;

/* A value is passed as nclass register chunks of stride bytes each. When
 * memory is set it is returned through the hidden pointer, and passed on the
 * stack (SysV) or by pointer to a caller-owned copy (AAPCS64). */
typedef struct AbiSig {
    bool memory;
    uint32_t size;
    uint32_t align;
    uint32_t stride;
    int nclass;
    AbiClass cls[ABI_MAX_CHUNKS];
} AbiSig;

/* Where one argument travels. Offsets are relative to the outgoing (caller)
 * or incoming (callee) stack argument area. */
typedef struct AbiPlace {
    bool is_stack;
    bool by_ref; /* a pointer to a caller-owned copy is passed */
    uint32_t stack_off;
    uint8_t regs[ABI_MAX_CHUNKS]; /* GPR number or FP register index */
} AbiPlace;

typedef struct AbiCursor {
    bool arm64;
    uint32_t int_used;
    uint32_t fp_used;
    uint32_t stack_bytes;
} AbiCursor;

bool abi_type_sig(const BcModule *mod, bool arm64, TypeId id, AbiSig *out);
uint32_t abi_chunk_size(const AbiSig *sig, int idx);

/* Start assigning arguments. A hidden result pointer takes the first integer
 * argument register on SysV and X8 on AAPCS64. */
AbiCursor abi_begin(bool arm64, bool hidden_result);
/* Assign the next argument. The caller and the callee both go through here,
 * so they cannot disagree. */
AbiPlace abi_place_arg(AbiCursor *cur, const AbiSig *sig);

#endif
