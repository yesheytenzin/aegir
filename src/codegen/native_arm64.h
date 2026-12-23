#ifndef AEGIR_CODEGEN_NATIVE_ARM64_H
#define AEGIR_CODEGEN_NATIVE_ARM64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codegen/native_x64.h"

/* AArch64 instruction encoder for the direct machine-code backend.
 *
 * emit_native.c is written once against the mc_* operation vocabulary (see
 * native_mc.h). This file implements that vocabulary for AArch64; symbols,
 * labels, sections, line rows, and the ELF writer are shared with the x86-64
 * assembler through X64Asm.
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

/* Frames: [X29] = saved X29, [X29+8] = saved X30, locals below X29. While a
 * frame is open, X29-relative accesses out of the short negative offset range
 * are addressed from SP, which stays fixed for the whole function. */
void a64_enter_frame(X64Asm *a, uint32_t frame_size);
void a64_leave(X64Asm *a);
void a64_ret(X64Asm *a);

/* Control flow. Conditions use the XCond vocabulary; after a floating-point
 * compare they keep their ucomis meaning, including for unordered operands.
 * With long branches enabled, conditional branches reach the whole object. */
void a64_set_long_branches(X64Asm *a, bool enabled);
void a64_jmp_label(X64Asm *a, uint32_t label);
void a64_jcc_label(X64Asm *a, XCond cond, uint32_t label);
void a64_call_label(X64Asm *a, uint32_t label);
void a64_call_sym(X64Asm *a, uint32_t sym);
void a64_call_reg(X64Asm *a, XReg reg);
void a64_lea_label(X64Asm *a, XReg dst, uint32_t label);
void a64_lea_sym(X64Asm *a, XReg dst, uint32_t sym);
void a64_tls_addr(X64Asm *a, XReg dst, uint32_t sym); /* initial exec */
void a64_brk(X64Asm *a);

/* Moves and memory. */
void a64_mov_rr(X64Asm *a, bool is64, XReg dst, XReg src);
void a64_mov_ri64(X64Asm *a, XReg dst, uint64_t imm);
void a64_mov_ri32(X64Asm *a, XReg dst, uint32_t imm);
void a64_mov_rm(X64Asm *a, bool is64, XReg dst, XReg base, int32_t disp);
void a64_mov_mr(X64Asm *a, bool is64, XReg base, int32_t disp, XReg src);
void a64_mov_m8_ri8(X64Asm *a, XReg base, int32_t disp, uint8_t imm);
void a64_mov_m32_ri32(X64Asm *a, XReg base, int32_t disp, uint32_t imm);
void a64_mov_m64_ri32(X64Asm *a, XReg base, int32_t disp, int32_t imm);
void a64_movzx_r32_m8(X64Asm *a, XReg dst, XReg base, int32_t disp);
void a64_movsxd_r64_m32(X64Asm *a, XReg dst, XReg base, int32_t disp);
void a64_mov_m8_r8(X64Asm *a, XReg base, int32_t disp, XReg src);
void a64_lea(X64Asm *a, XReg dst, XReg base, int32_t disp);
/* Copy size bytes. Overlap is allowed when dst is below src, or when
 * backward is set and dst is above src. */
void a64_copy(X64Asm *a, XReg dst_base, int32_t dst_disp, XReg src_base,
              int32_t src_disp, uint32_t size, bool backward);
void a64_zero(X64Asm *a, XReg base, int32_t disp, uint32_t size);
/* Sequentially consistent accesses; size is 1, 4, or 8 bytes. */
void a64_load_sc(X64Asm *a, XReg dst, XReg base, uint32_t size);
void a64_store_sc(X64Asm *a, XReg base, XReg src, uint32_t size);

/* Integer arithmetic. alu_rr takes the x86 opcodes 01/09/21/29/31 and
 * alu_ri32 the x86 /ext numbers 0/4/5/6, as emitted by emit_native.c. */
void a64_alu_rr(X64Asm *a, uint8_t opcode, bool is64, XReg dst, XReg src);
void a64_alu_ri32(X64Asm *a, uint8_t ext, bool is64, XReg dst, int32_t imm);
void a64_test_rr(X64Asm *a, bool is64, XReg a_reg, XReg b_reg);
void a64_cmp_rr(X64Asm *a, bool is64, XReg lhs, XReg rhs);
void a64_cmp_ri32(X64Asm *a, bool is64, XReg lhs, int32_t imm);
void a64_imul_rr(X64Asm *a, bool is64, XReg dst, XReg src);
/* dst *= src, then set the XCC_JE condition iff the signed product fits. */
void a64_imul_checked(X64Asm *a, bool is64, XReg dst, XReg src);
void a64_div(X64Asm *a, bool is64, bool is_signed, XReg dst, XReg lhs,
             XReg rhs);
void a64_rem(X64Asm *a, bool is64, bool is_signed, XReg dst, XReg lhs,
             XReg rhs);
void a64_neg(X64Asm *a, bool is64, XReg reg);
void a64_not(X64Asm *a, bool is64, XReg reg);
void a64_shift_rr(X64Asm *a, uint8_t ext, bool is64, XReg dst, XReg count);
void a64_shift_imm8(X64Asm *a, uint8_t ext, bool is64, XReg dst, uint8_t imm);
void a64_setcc(X64Asm *a, XCond cond, XReg dst);

/* Scalar floating point (V0-V31). */
void a64_movss_load(X64Asm *a, uint8_t v, XReg base, int32_t disp);
void a64_movss_store(X64Asm *a, XReg base, int32_t disp, uint8_t v);
void a64_movsd_load(X64Asm *a, uint8_t v, XReg base, int32_t disp);
void a64_movsd_store(X64Asm *a, XReg base, int32_t disp, uint8_t v);
void a64_movd_xmm_gpr(X64Asm *a, uint8_t v, XReg src);
void a64_movq_xmm_gpr(X64Asm *a, uint8_t v, XReg src);
void a64_sse_arith(X64Asm *a, uint8_t prefix, uint8_t opcode, uint8_t dst,
                   uint8_t src);
void a64_ucomiss(X64Asm *a, uint8_t lhs, uint8_t rhs);
void a64_ucomisd(X64Asm *a, uint8_t lhs, uint8_t rhs);
void a64_cvtsi2ss(X64Asm *a, bool is64, uint8_t v, XReg src);
void a64_cvtsi2sd(X64Asm *a, bool is64, uint8_t v, XReg src);
void a64_cvttsd2si(X64Asm *a, bool is64, XReg dst, uint8_t v);
void a64_cvtss2sd(X64Asm *a, uint8_t dst, uint8_t src);
void a64_cvtsd2ss(X64Asm *a, uint8_t dst, uint8_t src);

#endif
