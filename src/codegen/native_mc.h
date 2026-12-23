#ifndef AEGIR_CODEGEN_NATIVE_MC_H
#define AEGIR_CODEGEN_NATIVE_MC_H

/* Machine vocabulary used by emit_native.c.
 *
 * emit_native.c is compiled once per target: directly for x86-64, and through
 * emit_native_arm64.c (which defines AEGIR_NATIVE_ARM64) for AArch64. This
 * header binds the neutral R_* registers and mc_* operations to one encoder.
 * Labels, symbols, data, line rows, and the ELF writer are shared and keep
 * their x64_* names.
 *
 *   R_AX    accumulator; first integer return register
 *   R_CX    second operand; shift count
 *   R_DX    scratch; third integer argument register
 *   R_ARG0  first integer argument register. On AArch64 this IS R_AX, so
 *   R_ARG1  the two must never hold different live values.
 *   R_T8..  scratch. Copies and zero fills preserve R_T8-R_T11 but may
 *           clobber every register above on x86-64.
 *   R_T11   indirect call target; survives argument loading
 *   R_RET1  second integer return register
 *   R_SRET  holds the hidden result pointer at a call
 */

#ifdef AEGIR_NATIVE_ARM64

#include "codegen/native_arm64.h"

#define R_AX ((XReg)0)
#define R_CX ((XReg)3)
#define R_DX ((XReg)2)
#define R_ARG0 ((XReg)0)
#define R_ARG1 ((XReg)1)
#define R_T8 ((XReg)4)
#define R_T9 ((XReg)5)
#define R_T10 ((XReg)9)
#define R_T11 ((XReg)10)
#define R_RET1 ((XReg)1)
#define R_SRET ((XReg)A64_X8)
#define R_FP ((XReg)A64_FP)
#define R_SP ((XReg)A64_SP)

/* AAPCS64: X0-X7 and V0-V7. X19-X28 are preserved across calls. */
#define ARG_GPRS 8
#define ARG_FPRS 8
#define ARG_GPR_LIST \
    { (XReg)0, (XReg)1, (XReg)2, (XReg)3, (XReg)4, (XReg)5, (XReg)6, (XReg)7 }
#define SRET_ARG_GPRS 0
#define SIG_MAX_CHUNKS 4
#define MAX_CALLEE_SAVED 10u
#define CALLEE_SAVED_LIST \
    { (XReg)19, (XReg)20, (XReg)21, (XReg)22, (XReg)23, \
      (XReg)24, (XReg)25, (XReg)26, (XReg)27, (XReg)28 }

#define mc_init a64_init
#define mc_enter_frame a64_enter_frame
#define mc_leave a64_leave
#define mc_ret a64_ret
#define mc_jmp_label a64_jmp_label
#define mc_jcc_label a64_jcc_label
#define mc_call_label a64_call_label
#define mc_call_sym a64_call_sym
#define mc_call_reg a64_call_reg
#define mc_lea a64_lea
#define mc_lea_label a64_lea_label
#define mc_lea_sym a64_lea_sym
#define mc_tls_addr a64_tls_addr
#define mc_mov_rr a64_mov_rr
#define mc_mov_ri32 a64_mov_ri32
#define mc_mov_ri64 a64_mov_ri64
#define mc_mov_rm a64_mov_rm
#define mc_mov_mr a64_mov_mr
#define mc_mov_m8_r8 a64_mov_m8_r8
#define mc_mov_m8_ri8 a64_mov_m8_ri8
#define mc_mov_m32_ri32 a64_mov_m32_ri32
#define mc_mov_m64_ri32 a64_mov_m64_ri32
#define mc_movzx_r32_m8 a64_movzx_r32_m8
#define mc_movsxd_r64_m32 a64_movsxd_r64_m32
#define mc_alu_rr a64_alu_rr
#define mc_alu_ri32 a64_alu_ri32
#define mc_test_rr a64_test_rr
#define mc_cmp_rr a64_cmp_rr
#define mc_cmp_ri32 a64_cmp_ri32
#define mc_imul_rr a64_imul_rr
#define mc_neg a64_neg
#define mc_not a64_not
#define mc_shift_cx(a, ext, is64, reg) a64_shift_rr(a, ext, is64, reg, R_CX)
#define mc_shift_imm8 a64_shift_imm8
#define mc_setcc a64_setcc
#define mc_movss_load a64_movss_load
#define mc_movss_store a64_movss_store
#define mc_movsd_load a64_movsd_load
#define mc_movsd_store a64_movsd_store
#define mc_movq_load a64_movsd_load
#define mc_movq_store a64_movsd_store
#define mc_movd_xmm_gpr a64_movd_xmm_gpr
#define mc_movq_xmm_gpr a64_movq_xmm_gpr
#define mc_sse_arith a64_sse_arith
#define mc_ucomiss a64_ucomiss
#define mc_ucomisd a64_ucomisd
#define mc_cvtsi2ss a64_cvtsi2ss
#define mc_cvtsi2sd a64_cvtsi2sd
#define mc_cvttsd2si a64_cvttsd2si
#define mc_cvtss2sd a64_cvtss2sd
#define mc_cvtsd2ss a64_cvtsd2ss

#else

#include "codegen/native_x64.h"

#define R_AX XRAX
#define R_CX XRCX
#define R_DX XRDX
#define R_ARG0 XRDI
#define R_ARG1 XRSI
#define R_T8 XR8
#define R_T9 XR9
#define R_T10 XR10
#define R_T11 XR11
#define R_RET1 XRDX
#define R_SRET XRDI
#define R_FP XRBP
#define R_SP XRSP

/* SysV AMD64. The hidden result pointer takes the first argument register. */
#define ARG_GPRS 6
#define ARG_FPRS 8
#define ARG_GPR_LIST { XRDI, XRSI, XRDX, XRCX, XR8, XR9 }
#define SRET_ARG_GPRS 1
#define SIG_MAX_CHUNKS 2
#define MAX_CALLEE_SAVED 5u
#define CALLEE_SAVED_LIST { XRBX, XR12, XR13, XR14, XR15 }

#define mc_init x64_init
#define mc_enter_frame x64_enter_frame
#define mc_leave x64_leave
#define mc_ret x64_ret
#define mc_jmp_label x64_jmp_label
#define mc_jcc_label x64_jcc_label
#define mc_call_label x64_call_label
#define mc_call_sym x64_call_sym
#define mc_call_reg x64_call_reg
#define mc_lea x64_lea
#define mc_lea_label x64_lea_label
#define mc_lea_sym x64_lea_sym
#define mc_tls_addr x64_tls_addr
#define mc_mov_rr x64_mov_rr
#define mc_mov_ri32 x64_mov_ri32
#define mc_mov_ri64 x64_mov_ri64
#define mc_mov_rm x64_mov_rm
#define mc_mov_mr x64_mov_mr
#define mc_mov_m8_r8 x64_mov_m8_r8
#define mc_mov_m8_ri8 x64_mov_m8_ri8
#define mc_mov_m32_ri32 x64_mov_m32_ri32
#define mc_mov_m64_ri32 x64_mov_m64_ri32
#define mc_movzx_r32_m8 x64_movzx_r32_m8
#define mc_movsxd_r64_m32 x64_movsxd_r64_m32
#define mc_alu_rr x64_alu_rr
#define mc_alu_ri32 x64_alu_ri32
#define mc_test_rr x64_test_rr
#define mc_cmp_rr x64_cmp_rr
#define mc_cmp_ri32 x64_cmp_ri32
#define mc_imul_rr x64_imul_rr
#define mc_neg x64_neg
#define mc_not x64_not
#define mc_shift_cx x64_shift_cl
#define mc_shift_imm8 x64_shift_imm8
#define mc_setcc x64_setcc
#define mc_movss_load x64_movss_load
#define mc_movss_store x64_movss_store
#define mc_movsd_load x64_movsd_load
#define mc_movsd_store x64_movsd_store
#define mc_movq_load x64_movq_load
#define mc_movq_store x64_movq_store
#define mc_movd_xmm_gpr x64_movd_xmm_gpr
#define mc_movq_xmm_gpr x64_movq_xmm_gpr
#define mc_sse_arith x64_sse_arith
#define mc_ucomiss x64_ucomiss
#define mc_ucomisd x64_ucomisd
#define mc_cvtsi2ss x64_cvtsi2ss
#define mc_cvtsi2sd x64_cvtsi2sd
#define mc_cvttsd2si x64_cvttsd2si
#define mc_cvtss2sd x64_cvtss2sd
#define mc_cvtsd2ss x64_cvtsd2ss

#endif

#endif
