#ifndef AEGIR_CODEGEN_NATIVE_X64_H
#define AEGIR_CODEGEN_NATIVE_X64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Minimal deterministic x86-64 assembler and ELF64 relocatable object writer
 * used by the direct machine-code backend. Only the fixed instruction subset
 * needed by emit_native.c is exposed; encodings are baseline x86-64 (SSE2),
 * PIC-safe (RIP-relative data references, relative calls/branches). */

typedef enum XReg {
    XRAX = 0,
    XRCX = 1,
    XRDX = 2,
    XRBX = 3,
    XRSP = 4,
    XRBP = 5,
    XRSI = 6,
    XRDI = 7,
    XR8 = 8,
    XR9 = 9,
    XR10 = 10,
    XR11 = 11,
    XR12 = 12,
    XR13 = 13,
    XR14 = 14,
    XR15 = 15
} XReg;

typedef enum XCond {
    XCC_JO = 0,
    XCC_JNO = 1,
    XCC_JB = 2,
    XCC_JAE = 3,
    XCC_JE = 4,
    XCC_JNE = 5,
    XCC_JBE = 6,
    XCC_JA = 7,
    XCC_JP = 10,
    XCC_JNP = 11,
    XCC_JL = 12,
    XCC_JGE = 13,
    XCC_JLE = 14,
    XCC_JG = 15
} XCond;

typedef enum XSymBind {
    XSYM_LOCAL = 0,
    XSYM_GLOBAL = 1,
    XSYM_WEAK = 2
} XSymBind;

typedef enum XSymType {
    XSYM_TYPE_NOTYPE = 0,
    XSYM_TYPE_OBJECT = 1,
    XSYM_TYPE_FUNC = 2,
    XSYM_TYPE_SECTION = 3,
    XSYM_TYPE_TLS = 6
} XSymType;

typedef enum XSymVis {
    XSYM_VIS_DEFAULT = 0,
    XSYM_VIS_HIDDEN = 2
} XSymVis;

typedef enum X64Machine {
    X64_MACHINE_X86_64 = 0,
    X64_MACHINE_AARCH64 = 1
} X64Machine;

typedef enum X64FixupKind {
    X64_FIXUP_REL32 = 0,     /* x86-64 rel32 field */
    X64_FIXUP_A64_B26 = 1,   /* AArch64 B/BL */
    X64_FIXUP_A64_B19 = 2,   /* AArch64 B.cond/CBNZ */
    X64_FIXUP_A64_LEA32 = 3  /* AArch64 MOVZ+MOVK, relative to offset - 4 */
} X64FixupKind;

typedef struct X64Fixup {
    size_t offset;   /* offset of the 4-byte displacement field in .text */
    uint32_t label;  /* internal label id */
    X64FixupKind kind;
} X64Fixup;

typedef struct X64Reloc {
    size_t offset;   /* offset of the 4-byte field in .text (section offset) */
    uint32_t sym;    /* symbol id (before final ordering) */
    uint32_t type;   /* R_X86_64_* or R_AARCH64_* */
    int64_t addend;
} X64Reloc;

typedef struct X64Sym {
    char *name;
    uint8_t bind;
    uint8_t type;
    uint8_t vis;
    uint32_t section; /* 0 undef, 1 .text, 2 .rodata, 3 .data, 4 .bss */
    uint64_t offset;
    uint64_t size;
} X64Sym;

typedef struct X64Label {
    size_t offset;
    bool bound;
} X64Label;

typedef struct X64LineRow {
    size_t text_offset;
    uint32_t line;
    uint32_t col;
} X64LineRow;

typedef struct X64Asm {
    uint8_t *text;
    size_t text_len;
    size_t text_cap;
    uint8_t *rodata;
    size_t rodata_len;
    size_t rodata_cap;
    uint8_t *data;
    size_t data_len;
    size_t data_cap;
    uint8_t *tdata;
    size_t tdata_len;
    size_t tdata_cap;
    uint64_t bss_len;
    X64Sym *syms;
    size_t nsyms;
    size_t syms_cap;
    X64Label *labels;
    size_t nlabels;
    size_t labels_cap;
    X64Fixup *fixups;
    size_t nfixups;
    size_t fixups_cap;
    X64Reloc *relocs;
    size_t nrelocs;
    size_t relocs_cap;
    X64LineRow *lines;
    size_t nlines;
    size_t lines_cap;
    char *debug_file;
    X64Machine machine;
    uint32_t frame_size;  /* AArch64: open frame size below X29 */
    bool long_branches;   /* AArch64: see a64_set_long_branches */
    bool flags_fp;        /* AArch64: last flag setter was FCMP */
    bool failed;
} X64Asm;

void x64_init(X64Asm *a);
void x64_free(X64Asm *a);

/* Debug line info (deterministic DWARF v4 .debug_line). */
void x64_set_debug_file(X64Asm *a, const char *path);
void x64_debug_line(X64Asm *a, uint32_t line, uint32_t col);

/* Labels and symbols. */
uint32_t x64_new_label(X64Asm *a);
void x64_bind_label(X64Asm *a, uint32_t label);
uint32_t x64_undef_sym(X64Asm *a, const char *name);
uint32_t x64_new_func_sym(X64Asm *a, const char *name, XSymBind bind);
void x64_define_func_sym(X64Asm *a, uint32_t sym, size_t offset, size_t size);
uint32_t x64_rodata_sym(X64Asm *a, const char *name, const void *data,
                        size_t len, size_t align);
uint32_t x64_data_sym(X64Asm *a, const char *name, const void *data,
                      size_t len, size_t align);
uint32_t x64_bss_sym(X64Asm *a, const char *name, size_t size, size_t align);
uint32_t x64_tls_sym(X64Asm *a, const char *name, const void *data,
                     size_t len, size_t align);

/* Finalize the relocatable ELF64 object. Caller owns *out. */
bool x64_finish_object(X64Asm *a, uint8_t **out, size_t *out_len,
                       const char **err);

/* Record an internal label fixup or an external relocation at a .text
 * offset (used by the instruction encoders). */
void x64_add_fixup(X64Asm *a, size_t off, uint32_t label, X64FixupKind kind);
void x64_add_reloc(X64Asm *a, size_t off, uint32_t sym, uint32_t type,
                   int64_t addend);

/* Raw emission helpers (little-endian). */
void x64_emit_u8(X64Asm *a, uint8_t v);
void x64_emit_u32(X64Asm *a, uint32_t v);
void x64_emit_u64(X64Asm *a, uint64_t v);
size_t x64_text_len(const X64Asm *a);

/* Control flow. */
void x64_jmp_label(X64Asm *a, uint32_t label);
void x64_jcc_label(X64Asm *a, XCond cond, uint32_t label);
void x64_call_label(X64Asm *a, uint32_t label);
void x64_call_sym(X64Asm *a, uint32_t sym);
void x64_call_reg(X64Asm *a, XReg reg);
void x64_lea_label(X64Asm *a, XReg dst, uint32_t label);
void x64_lea_sym(X64Asm *a, XReg dst, uint32_t sym);
/* Compute the thread-local address of a TLS symbol into dst (local exec). */
void x64_tls_addr(X64Asm *a, XReg dst, uint32_t sym);

/* GPR / memory moves and arithmetic. Memory operands use [base + disp32]. */
void x64_push(X64Asm *a, XReg reg);
void x64_pop(X64Asm *a, XReg reg);
/* push rbp; mov rbp, rsp; sub rsp, frame_size */
void x64_enter_frame(X64Asm *a, uint32_t frame_size);
void x64_leave(X64Asm *a);
void x64_ret(X64Asm *a);
void x64_mov_rr(X64Asm *a, bool is64, XReg dst, XReg src);
void x64_mov_ri64(X64Asm *a, XReg dst, uint64_t imm);
void x64_mov_ri32(X64Asm *a, XReg dst, uint32_t imm);
void x64_mov_rm(X64Asm *a, bool is64, XReg dst, XReg base, int32_t disp);
void x64_mov_mr(X64Asm *a, bool is64, XReg base, int32_t disp, XReg src);
void x64_mov_m8_ri8(X64Asm *a, XReg base, int32_t disp, uint8_t imm);
void x64_mov_m32_ri32(X64Asm *a, XReg base, int32_t disp, uint32_t imm);
void x64_mov_m64_ri32(X64Asm *a, XReg base, int32_t disp, int32_t imm);
void x64_movzx_r32_m8(X64Asm *a, XReg dst, XReg base, int32_t disp);
void x64_movsxd_r64_m32(X64Asm *a, XReg dst, XReg base, int32_t disp);
void x64_mov_m8_r8(X64Asm *a, XReg base, int32_t disp, XReg src);
void x64_lea(X64Asm *a, XReg dst, XReg base, int32_t disp);
void x64_alu_rr(X64Asm *a, uint8_t opcode, bool is64, XReg dst, XReg src);
void x64_alu_ri32(X64Asm *a, uint8_t ext, bool is64, XReg dst, int32_t imm);
void x64_test_rr(X64Asm *a, bool is64, XReg a_reg, XReg b_reg);
void x64_cmp_rr(X64Asm *a, bool is64, XReg lhs, XReg rhs);
void x64_cmp_ri32(X64Asm *a, bool is64, XReg lhs, int32_t imm);
void x64_cmp_m8_ri8(X64Asm *a, XReg base, int32_t disp, uint8_t imm);
void x64_imul_rr(X64Asm *a, bool is64, XReg dst, XReg src);
void x64_neg(X64Asm *a, bool is64, XReg reg);
void x64_not(X64Asm *a, bool is64, XReg reg);
void x64_shift_cl(X64Asm *a, uint8_t ext, bool is64, XReg dst);
void x64_shift_imm8(X64Asm *a, uint8_t ext, bool is64, XReg dst, uint8_t imm);
void x64_cdq(X64Asm *a);
void x64_cqo(X64Asm *a);
void x64_idiv(X64Asm *a, bool is64, XReg src);
void x64_div(X64Asm *a, bool is64, XReg src);
void x64_setcc(X64Asm *a, XCond cond, XReg dst8);
void x64_mfence(X64Asm *a);
void x64_ud2(X64Asm *a);
void x64_rep_movsb(X64Asm *a);
void x64_rep_stosb(X64Asm *a);
void x64_cld(X64Asm *a);
void x64_std(X64Asm *a);

/* SSE / scalar float helpers. */
void x64_movss_load(X64Asm *a, uint8_t xmm, XReg base, int32_t disp);
void x64_movss_store(X64Asm *a, XReg base, int32_t disp, uint8_t xmm);
void x64_movsd_load(X64Asm *a, uint8_t xmm, XReg base, int32_t disp);
void x64_movsd_store(X64Asm *a, XReg base, int32_t disp, uint8_t xmm);
void x64_movq_load(X64Asm *a, uint8_t xmm, XReg base, int32_t disp);
void x64_movq_store(X64Asm *a, XReg base, int32_t disp, uint8_t xmm);
void x64_movd_xmm_gpr(X64Asm *a, uint8_t xmm, XReg src);
void x64_movd_gpr_xmm(X64Asm *a, XReg dst, uint8_t xmm);
void x64_movq_xmm_gpr(X64Asm *a, uint8_t xmm, XReg src);
void x64_movq_gpr_xmm(X64Asm *a, XReg dst, uint8_t xmm);
void x64_sse_arith(X64Asm *a, uint8_t prefix, uint8_t opcode, uint8_t dst,
                   uint8_t src);
void x64_ucomiss(X64Asm *a, uint8_t lhs, uint8_t rhs);
void x64_ucomisd(X64Asm *a, uint8_t lhs, uint8_t rhs);
void x64_cvtsi2ss(X64Asm *a, bool is64, uint8_t xmm, XReg src);
void x64_cvtsi2sd(X64Asm *a, bool is64, uint8_t xmm, XReg src);
void x64_cvttss2si(X64Asm *a, bool is64, XReg dst, uint8_t xmm);
void x64_cvttsd2si(X64Asm *a, bool is64, XReg dst, uint8_t xmm);
void x64_cvtss2sd(X64Asm *a, uint8_t dst, uint8_t src);
void x64_cvtsd2ss(X64Asm *a, uint8_t dst, uint8_t src);

#endif
