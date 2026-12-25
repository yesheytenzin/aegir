#ifndef AEGIR_CODEGEN_NATIVE_ARM64_H
#define AEGIR_CODEGEN_NATIVE_ARM64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codegen/native_x64.h"

/* AArch64 building blocks of nir_arm64.c: constants, addresses, block copies,
 * and branches. Symbols, labels, sections, line rows, and the ELF writer are
 * shared with x86-64 through X64Asm.
 *
 * Every operation may clobber X16/X17 (the AAPCS64 intra-procedure scratch
 * registers); a64_copy and a64_zero also clobber X13-X15. Nothing else is
 * clobbered. X18 (platform register) is never used. */

enum {
    A64_X8 = 8,   /* indirect result register */
    A64_FP = 29,
    A64_LR = 30,
    A64_SP = 31
};

void a64_init(X64Asm *a);

void a64_ret(X64Asm *a);

/* Control flow. With long branches enabled, conditional branches reach the
 * whole object. */
void a64_set_long_branches(X64Asm *a, bool enabled);
void a64_jmp_label(X64Asm *a, uint32_t label);
/* A branch with a 19-bit displacement given as its instruction word; flipping
 * the bits of negate inverts the condition. */
void a64_branch(X64Asm *a, uint32_t word, uint32_t negate, uint32_t label);
void a64_call_label(X64Asm *a, uint32_t label);
void a64_call_sym(X64Asm *a, uint32_t sym);
void a64_call_reg(X64Asm *a, XReg reg);
void a64_lea_label(X64Asm *a, XReg dst, uint32_t label);
void a64_lea_sym(X64Asm *a, XReg dst, uint32_t sym);

/* Constants, addresses, and memory. */
void a64_mov_ri64(X64Asm *a, XReg dst, uint64_t imm);
void a64_mov_ri32(X64Asm *a, XReg dst, uint32_t imm);
void a64_lea(X64Asm *a, XReg dst, XReg base, int32_t disp);
/* Copy size bytes between areas that do not overlap. */
void a64_copy(X64Asm *a, XReg dst_base, int32_t dst_disp, XReg src_base,
              int32_t src_disp, uint32_t size);
void a64_zero(X64Asm *a, XReg base, int32_t disp, uint32_t size);

#endif
