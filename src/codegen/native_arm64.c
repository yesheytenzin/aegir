#include "codegen/native_arm64.h"

#define R_AARCH64_ADR_PREL_PG_HI21 275u
#define R_AARCH64_ADD_ABS_LO12_NC 277u
#define R_AARCH64_CALL26 283u
#define R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21 541u
#define R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC 542u

#define A64_ZR 31u
#define A64_X13 13
#define A64_X14 14
#define A64_X15 15
#define A64_X16 16
#define A64_X17 17

/* Copies and fills up to this many bytes are unrolled. */
#define A64_UNROLL_MAX 128u

typedef enum A64Cond {
    A64_EQ = 0, A64_NE = 1, A64_HS = 2, A64_LO = 3,
    A64_VS = 6, A64_VC = 7, A64_HI = 8, A64_LS = 9,
    A64_GE = 10, A64_LT = 11, A64_GT = 12, A64_LE = 13
} A64Cond;

static uint32_t r(XReg reg) { return (uint32_t)reg & 31u; }

static uint32_t sf(bool is64) { return is64 ? 0x80000000u : 0u; }

static void ins(X64Asm *a, uint32_t word) { x64_emit_u32(a, word); }

/* Data-processing (register): op | Rm | Rn | Rd. */
static void rrr(X64Asm *a, uint32_t op, uint32_t rd, uint32_t rn,
                uint32_t rm) {
    ins(a, op | (rm << 16) | (rn << 5) | rd);
}

void a64_init(X64Asm *a) {
    x64_init(a);
    a->machine = X64_MACHINE_AARCH64;
}

/* ------------------------------------------------------------------ */
/* Immediates and addresses                                            */
/* ------------------------------------------------------------------ */

void a64_mov_ri64(X64Asm *a, XReg dst, uint64_t imm) {
    unsigned zeros = 0;
    unsigned ones = 0;
    unsigned i;
    bool invert;
    bool first = true;
    uint64_t skip;
    for (i = 0; i < 4u; i++) {
        uint32_t part = (uint32_t)(imm >> (16u * i)) & 0xFFFFu;
        zeros += part == 0u ? 1u : 0u;
        ones += part == 0xFFFFu ? 1u : 0u;
    }
    invert = ones > zeros;
    skip = invert ? 0xFFFFu : 0u;
    for (i = 0; i < 4u; i++) {
        uint32_t part = (uint32_t)(imm >> (16u * i)) & 0xFFFFu;
        if (part == skip) {
            continue;
        }
        if (first) {
            /* MOVN / MOVZ */
            ins(a, (invert ? 0x92800000u : 0xD2800000u) | (i << 21) |
                       ((invert ? (~part & 0xFFFFu) : part) << 5) | r(dst));
            first = false;
        } else {
            ins(a, 0xF2800000u | (i << 21) | (part << 5) | r(dst)); /* MOVK */
        }
    }
    if (first) {
        ins(a, (invert ? 0x92800000u : 0xD2800000u) | r(dst));
    }
}

void a64_mov_ri32(X64Asm *a, XReg dst, uint32_t imm) {
    uint32_t lo = imm & 0xFFFFu;
    uint32_t hi = imm >> 16;
    if (hi == 0xFFFFu) {
        ins(a, 0x12800000u | ((~lo & 0xFFFFu) << 5) | r(dst)); /* MOVN W */
        return;
    }
    if (lo == 0u && hi != 0u) {
        ins(a, 0x52A00000u | (hi << 5) | r(dst)); /* MOVZ W, LSL #16 */
        return;
    }
    ins(a, 0x52800000u | (lo << 5) | r(dst)); /* MOVZ W */
    if (hi != 0u) {
        ins(a, 0x72A00000u | (hi << 5) | r(dst)); /* MOVK W, LSL #16 */
    }
}

/* dst = base + disp. base may be SP; dst may be SP. Flags unchanged. */
static void add_disp(X64Asm *a, uint32_t dst, uint32_t base, int64_t disp) {
    uint32_t op = disp < 0 ? 0xD1000000u : 0x91000000u; /* SUB / ADD imm */
    uint64_t mag = disp < 0 ? (uint64_t)-disp : (uint64_t)disp;
    if (mag <= 0xFFFFFFu) {
        uint32_t lo = (uint32_t)mag & 0xFFFu;
        uint32_t hi = (uint32_t)(mag >> 12);
        if (hi != 0u) {
            ins(a, op | (1u << 22) | (hi << 10) | (base << 5) | dst);
            base = dst;
        }
        if (lo != 0u || hi == 0u) {
            ins(a, op | (lo << 10) | (base << 5) | dst);
        }
        return;
    }
    a64_mov_ri64(a, (XReg)A64_X16, mag);
    /* ADD/SUB (extended register, UXTX) accepts SP operands. */
    ins(a, (disp < 0 ? 0xCB206000u : 0x8B206000u) |
               ((uint32_t)A64_X16 << 16) | (base << 5) | dst);
}

/* Frame slots sit at negative X29 offsets, whose addressing range is only 256
 * bytes; rebase the far ones onto SP, where offsets are positive. */
static void rebase(const X64Asm *a, uint32_t *base, int64_t *disp) {
    if (*base == (uint32_t)A64_FP && *disp < -256 && a->frame_size != 0u) {
        *base = (uint32_t)A64_SP;
        *disp += (int64_t)a->frame_size;
    }
}

/* Load/store: op is the unsigned-offset encoding, log2 the access size. */
static void ldst(X64Asm *a, uint32_t op, uint32_t log2, uint32_t rt,
                 uint32_t base, int64_t disp) {
    rebase(a, &base, &disp);
    if (disp >= 0 && (disp & ((1 << log2) - 1)) == 0 &&
        (disp >> log2) <= 4095) {
        ins(a, op | ((uint32_t)(disp >> log2) << 10) | (base << 5) | rt);
        return;
    }
    op &= ~0x01000000u;
    if (disp >= -256 && disp <= 255) {
        /* LDUR/STUR */
        ins(a, op | (((uint32_t)disp & 0x1FFu) << 12) | (base << 5) | rt);
        return;
    }
    a64_mov_ri64(a, (XReg)A64_X16, (uint64_t)disp);
    /* Register offset, LSL #0. */
    ins(a, op | 0x00206800u | ((uint32_t)A64_X16 << 16) | (base << 5) | rt);
}

#define LDRB_W 0x39400000u
#define STRB_W 0x39000000u
#define LDRH_W 0x79400000u
#define STRH_W 0x79000000u
#define LDR_W 0xB9400000u
#define STR_W 0xB9000000u
#define LDRSW_X 0xB9800000u
#define LDR_X 0xF9400000u
#define STR_X 0xF9000000u
#define LDR_S 0xBD400000u
#define STR_S 0xBD000000u
#define LDR_D 0xFD400000u
#define STR_D 0xFD000000u

/* ------------------------------------------------------------------ */
/* Frames and control flow                                             */
/* ------------------------------------------------------------------ */

void a64_enter_frame(X64Asm *a, uint32_t frame_size) {
    ins(a, 0xA9BF7BFDu); /* stp x29, x30, [sp, #-16]! */
    ins(a, 0x910003FDu); /* mov x29, sp */
    if (frame_size != 0u) {
        add_disp(a, (uint32_t)A64_SP, (uint32_t)A64_SP,
                 -(int64_t)frame_size);
    }
    a->frame_size = frame_size;
}

void a64_leave(X64Asm *a) {
    ins(a, 0x910003BFu); /* mov sp, x29 */
    ins(a, 0xA8C17BFDu); /* ldp x29, x30, [sp], #16 */
}

void a64_ret(X64Asm *a) { ins(a, 0xD65F03C0u); }

void a64_set_long_branches(X64Asm *a, bool enabled) {
    a->long_branches = enabled;
}

static A64Cond map_cond(const X64Asm *a, XCond cond) {
    switch (cond) {
    case XCC_JO: case XCC_JP: return A64_VS;
    case XCC_JNO: case XCC_JNP: return A64_VC;
    /* ucomis sets CF for "less or unordered" and clears it for "greater or
     * equal"; FCMP expresses the same outcomes through N and V. */
    case XCC_JB: return a->flags_fp ? A64_LT : A64_LO;
    case XCC_JAE: return a->flags_fp ? A64_GE : A64_HS;
    case XCC_JBE: return a->flags_fp ? A64_LE : A64_LS;
    case XCC_JA: return a->flags_fp ? A64_GT : A64_HI;
    case XCC_JE: return A64_EQ;
    case XCC_JNE: return A64_NE;
    case XCC_JL: return A64_LT;
    case XCC_JGE: return A64_GE;
    case XCC_JLE: return A64_LE;
    case XCC_JG: return A64_GT;
    }
    return A64_EQ;
}

void a64_jmp_label(X64Asm *a, uint32_t label) {
    x64_add_fixup(a, x64_text_len(a), label, X64_FIXUP_A64_B26);
    ins(a, 0x14000000u);
}

void a64_jcc_label(X64Asm *a, XCond cond, uint32_t label) {
    uint32_t cc = (uint32_t)map_cond(a, cond);
    if (a->long_branches) {
        ins(a, 0x54000000u | (2u << 5) | (cc ^ 1u)); /* skip the B */
        a64_jmp_label(a, label);
        return;
    }
    x64_add_fixup(a, x64_text_len(a), label, X64_FIXUP_A64_B19);
    ins(a, 0x54000000u | cc);
}

void a64_call_label(X64Asm *a, uint32_t label) {
    x64_add_fixup(a, x64_text_len(a), label, X64_FIXUP_A64_B26);
    ins(a, 0x94000000u);
}

void a64_call_sym(X64Asm *a, uint32_t sym) {
    x64_add_reloc(a, x64_text_len(a), sym, R_AARCH64_CALL26, 0);
    ins(a, 0x94000000u);
}

void a64_call_reg(X64Asm *a, XReg reg) {
    ins(a, 0xD63F0000u | (r(reg) << 5));
}

void a64_lea_label(X64Asm *a, XReg dst, uint32_t label) {
    /* PC-relative with a 32-bit displacement, so distance never matters. */
    ins(a, 0x10000000u | r(dst));                     /* adr dst, . */
    x64_add_fixup(a, x64_text_len(a), label, X64_FIXUP_A64_LEA32);
    ins(a, 0x52800000u | (uint32_t)A64_X16);          /* movz w16, #lo */
    ins(a, 0x72A00000u | (uint32_t)A64_X16);          /* movk w16, #hi */
    ins(a, 0x8B20C000u | ((uint32_t)A64_X16 << 16) |  /* add .., w16, sxtw */
               (r(dst) << 5) | r(dst));
}

void a64_lea_sym(X64Asm *a, XReg dst, uint32_t sym) {
    x64_add_reloc(a, x64_text_len(a), sym, R_AARCH64_ADR_PREL_PG_HI21, 0);
    ins(a, 0x90000000u | r(dst));
    x64_add_reloc(a, x64_text_len(a), sym, R_AARCH64_ADD_ABS_LO12_NC, 0);
    ins(a, 0x91000000u | (r(dst) << 5) | r(dst));
}

void a64_tls_addr(X64Asm *a, XReg dst, uint32_t sym) {
    if ((size_t)sym < a->nsyms && a->syms[sym].section == 0) {
        a->syms[sym].type = XSYM_TYPE_TLS;
    }
    x64_add_reloc(a, x64_text_len(a), sym,
                  R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21, 0);
    ins(a, 0x90000000u | r(dst));
    x64_add_reloc(a, x64_text_len(a), sym,
                  R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC, 0);
    ins(a, LDR_X | (r(dst) << 5) | r(dst));
    ins(a, 0xD53BD040u | (uint32_t)A64_X16); /* mrs x16, tpidr_el0 */
    rrr(a, 0x8B000000u, r(dst), r(dst), (uint32_t)A64_X16);
}

void a64_brk(X64Asm *a) { ins(a, 0xD4200000u); }

/* ------------------------------------------------------------------ */
/* Moves and memory                                                    */
/* ------------------------------------------------------------------ */

void a64_mov_rr(X64Asm *a, bool is64, XReg dst, XReg src) {
    rrr(a, 0x2A000000u | sf(is64), r(dst), A64_ZR, r(src)); /* ORR */
}

void a64_mov_rm(X64Asm *a, bool is64, XReg dst, XReg base, int32_t disp) {
    ldst(a, is64 ? LDR_X : LDR_W, is64 ? 3u : 2u, r(dst), r(base), disp);
}

void a64_mov_mr(X64Asm *a, bool is64, XReg base, int32_t disp, XReg src) {
    ldst(a, is64 ? STR_X : STR_W, is64 ? 3u : 2u, r(src), r(base), disp);
}

static uint32_t store_imm(X64Asm *a, uint64_t imm) {
    if (imm == 0u) {
        return A64_ZR;
    }
    a64_mov_ri64(a, (XReg)A64_X17, imm);
    return (uint32_t)A64_X17;
}

void a64_mov_m8_ri8(X64Asm *a, XReg base, int32_t disp, uint8_t imm) {
    ldst(a, STRB_W, 0u, store_imm(a, imm), r(base), disp);
}

void a64_mov_m32_ri32(X64Asm *a, XReg base, int32_t disp, uint32_t imm) {
    ldst(a, STR_W, 2u, store_imm(a, imm), r(base), disp);
}

void a64_mov_m64_ri32(X64Asm *a, XReg base, int32_t disp, int32_t imm) {
    ldst(a, STR_X, 3u, store_imm(a, (uint64_t)(int64_t)imm), r(base), disp);
}

void a64_movzx_r32_m8(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    ldst(a, LDRB_W, 0u, r(dst), r(base), disp);
}

void a64_movsxd_r64_m32(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    ldst(a, LDRSW_X, 2u, r(dst), r(base), disp);
}

void a64_mov_m8_r8(X64Asm *a, XReg base, int32_t disp, XReg src) {
    ldst(a, STRB_W, 0u, r(src), r(base), disp);
}

void a64_lea(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    uint32_t b = r(base);
    int64_t d = disp;
    if (d < -0xFFF) {
        rebase(a, &b, &d);
    }
    add_disp(a, r(dst), b, d);
}

/* Size of the next piece when size bytes remain. */
static uint32_t piece(uint32_t size, uint32_t *log2) {
    *log2 = size >= 8u ? 3u : size >= 4u ? 2u : size >= 2u ? 1u : 0u;
    return 1u << *log2;
}

static const uint32_t load_ops[4] = { LDRB_W, LDRH_W, LDR_W, LDR_X };
static const uint32_t store_ops[4] = { STRB_W, STRH_W, STR_W, STR_X };

static bool pair_ok(int64_t disp) {
    return disp >= -512 && disp <= 504 && (disp & 7) == 0;
}

/* LDP/STP Xt1, Xt2, [base, #disp]. */
static void pair(X64Asm *a, bool load, uint32_t t1, uint32_t t2,
                 uint32_t base, int64_t disp) {
    ins(a, (load ? 0xA9400000u : 0xA9000000u) |
               (((uint32_t)(disp >> 3) & 0x7Fu) << 15) | (t2 << 10) |
               (base << 5) | t1);
}

/* Unrolled copy; every piece is loaded completely before it is stored. */
static void copy_unrolled(X64Asm *a, uint32_t db, int64_t dd, uint32_t sb,
                          int64_t sd, uint32_t size, bool backward) {
    uint32_t left = size;
    while (left > 0u) {
        uint32_t log2;
        uint32_t n = piece(left, &log2);
        uint32_t at;
        if (left >= 16u) {
            at = backward ? left - 16u : size - left;
            if (pair_ok(sd + at) && pair_ok(dd + at)) {
                pair(a, true, A64_X17, A64_X15, sb, sd + at);
                pair(a, false, A64_X17, A64_X15, db, dd + at);
                left -= 16u;
                continue;
            }
        }
        at = backward ? left - n : size - left;
        ldst(a, load_ops[log2], log2, A64_X17, sb, sd + at);
        ldst(a, store_ops[log2], log2, A64_X17, db, dd + at);
        left -= n;
    }
}

/* Loop head for count iterations; returns the loop label. */
static uint32_t loop_begin(X64Asm *a, uint32_t count) {
    uint32_t top = x64_new_label(a);
    a64_mov_ri32(a, (XReg)A64_X15, count);
    x64_bind_label(a, top);
    return top;
}

static void loop_end(X64Asm *a, uint32_t top) {
    ins(a, 0x51000400u | ((uint32_t)A64_X15 << 5) | (uint32_t)A64_X15);
    x64_add_fixup(a, x64_text_len(a), top, X64_FIXUP_A64_B19);
    ins(a, 0x35000000u | (uint32_t)A64_X15); /* cbnz w15, top */
}

void a64_copy(X64Asm *a, XReg dst_base, int32_t dst_disp, XReg src_base,
              int32_t src_disp, uint32_t size, bool backward) {
    uint32_t db = r(dst_base);
    uint32_t sb = r(src_base);
    int64_t dd = dst_disp;
    int64_t sd = src_disp;
    uint32_t tail = size % 16u;
    uint32_t top;
    if (size == 0u) {
        return;
    }
    if (size <= A64_UNROLL_MAX) {
        if (dd < -256 || dd + (int64_t)size > 0) {
            rebase(a, &db, &dd);
        }
        if (sd < -256 || sd + (int64_t)size > 0) {
            rebase(a, &sb, &sd);
        }
        copy_unrolled(a, db, dd, sb, sd, size, backward);
        return;
    }
    if (backward) {
        /* Pointers start past the end and step down before each access. */
        dd += (int64_t)size;
        sd += (int64_t)size;
    }
    a64_lea(a, (XReg)A64_X13, dst_base, (int32_t)dd);
    a64_lea(a, (XReg)A64_X14, src_base, (int32_t)sd);
    top = loop_begin(a, size / 16u);
    if (backward) {
        ins(a, 0xA9FF45D0u); /* ldp x16, x17, [x14, #-16]! */
        ins(a, 0xA9BF45B0u); /* stp x16, x17, [x13, #-16]! */
    } else {
        ins(a, 0xA8C145D0u); /* ldp x16, x17, [x14], #16 */
        ins(a, 0xA88145B0u); /* stp x16, x17, [x13], #16 */
    }
    loop_end(a, top);
    copy_unrolled(a, A64_X13, backward ? -(int64_t)tail : 0, A64_X14,
                  backward ? -(int64_t)tail : 0, tail, backward);
}

static void zero_unrolled(X64Asm *a, uint32_t base, int64_t disp,
                          uint32_t size) {
    while (size > 0u) {
        uint32_t log2;
        uint32_t n = piece(size, &log2);
        if (size >= 16u && pair_ok(disp)) {
            pair(a, false, A64_ZR, A64_ZR, base, disp);
            n = 16u;
        } else {
            ldst(a, store_ops[log2], log2, A64_ZR, base, disp);
        }
        disp += (int64_t)n;
        size -= n;
    }
}

void a64_zero(X64Asm *a, XReg base, int32_t disp, uint32_t size) {
    uint32_t b = r(base);
    int64_t d = disp;
    uint32_t top;
    if (size <= A64_UNROLL_MAX) {
        rebase(a, &b, &d);
        zero_unrolled(a, b, d, size);
        return;
    }
    a64_lea(a, (XReg)A64_X13, base, disp);
    top = loop_begin(a, size / 16u);
    ins(a, 0xA8817DBFu); /* stp xzr, xzr, [x13], #16 */
    loop_end(a, top);
    zero_unrolled(a, A64_X13, 0, size % 16u);
}

void a64_load_sc(X64Asm *a, XReg dst, XReg base, uint32_t size) {
    uint32_t op = size == 1u ? 0x08DFFC00u
                             : size == 4u ? 0x88DFFC00u : 0xC8DFFC00u;
    ins(a, op | (r(base) << 5) | r(dst)); /* LDAR */
}

void a64_store_sc(X64Asm *a, XReg base, XReg src, uint32_t size) {
    uint32_t op = size == 1u ? 0x089FFC00u
                             : size == 4u ? 0x889FFC00u : 0xC89FFC00u;
    ins(a, op | (r(base) << 5) | r(src)); /* STLR */
}

/* ------------------------------------------------------------------ */
/* Integer arithmetic                                                  */
/* ------------------------------------------------------------------ */

void a64_alu_rr(X64Asm *a, uint8_t opcode, bool is64, XReg dst, XReg src) {
    uint32_t op;
    switch (opcode) {
    case 0x01u: op = 0x2B000000u; a->flags_fp = false; break; /* ADDS */
    case 0x29u: op = 0x6B000000u; a->flags_fp = false; break; /* SUBS */
    case 0x21u: op = 0x0A000000u; break;                      /* AND */
    case 0x09u: op = 0x2A000000u; break;                      /* ORR */
    case 0x31u:
        if (dst == src) {
            a64_mov_ri32(a, dst, 0u);
            return;
        }
        op = 0x4A000000u;                                     /* EOR */
        break;
    default:
        a->failed = true;
        return;
    }
    rrr(a, op | sf(is64), r(dst), r(dst), r(src));
}

void a64_alu_ri32(X64Asm *a, uint8_t ext, bool is64, XReg dst, int32_t imm) {
    uint32_t op;
    switch (ext) {
    case 0u:
        a64_mov_ri64(a, (XReg)A64_X16, (uint64_t)(int64_t)imm);
        op = 0x2B000000u; /* ADDS */
        a->flags_fp = false;
        break;
    case 4u:
        op = 0x6A000000u; /* ANDS: callers branch on the result */
        a->flags_fp = false;
        break;
    case 5u:
        op = 0x6B000000u; /* SUBS */
        a->flags_fp = false;
        break;
    case 6u:
        op = 0x4A000000u; /* EOR */
        break;
    default:
        a->failed = true;
        return;
    }
    if (ext != 0u) {
        a64_mov_ri64(a, (XReg)A64_X16,
                     is64 ? (uint64_t)(int64_t)imm : (uint64_t)(uint32_t)imm);
    }
    rrr(a, op | sf(is64), r(dst), r(dst), (uint32_t)A64_X16);
}

void a64_test_rr(X64Asm *a, bool is64, XReg a_reg, XReg b_reg) {
    rrr(a, 0x6A000000u | sf(is64), A64_ZR, r(a_reg), r(b_reg)); /* ANDS */
    a->flags_fp = false;
}

void a64_cmp_rr(X64Asm *a, bool is64, XReg lhs, XReg rhs) {
    rrr(a, 0x6B000000u | sf(is64), A64_ZR, r(lhs), r(rhs)); /* SUBS */
    a->flags_fp = false;
}

void a64_cmp_ri32(X64Asm *a, bool is64, XReg lhs, int32_t imm) {
    a->flags_fp = false;
    if (imm >= 0 && imm <= 4095) {
        ins(a, 0x7100001Fu | sf(is64) | ((uint32_t)imm << 10) |
                   (r(lhs) << 5)); /* CMP imm */
        return;
    }
    if (imm < 0 && imm >= -4095) {
        ins(a, 0x3100001Fu | sf(is64) | ((uint32_t)-imm << 10) |
                   (r(lhs) << 5)); /* CMN imm: same flags as CMP -imm */
        return;
    }
    a64_mov_ri64(a, (XReg)A64_X16, (uint64_t)(int64_t)imm);
    rrr(a, 0x6B000000u | sf(is64), A64_ZR, r(lhs), (uint32_t)A64_X16);
}

void a64_imul_rr(X64Asm *a, bool is64, XReg dst, XReg src) {
    rrr(a, 0x1B007C00u | sf(is64), r(dst), r(dst), r(src)); /* MUL */
}

void a64_imul_checked(X64Asm *a, bool is64, XReg dst, XReg src) {
    if (is64) {
        rrr(a, 0x9B407C00u, A64_X17, r(dst), r(src)); /* SMULH */
        a64_imul_rr(a, true, dst, src);
        /* cmp x17, dst, asr #63 */
        rrr(a, 0xEB800000u | (63u << 10), A64_ZR, A64_X17, r(dst));
    } else {
        rrr(a, 0x9B207C00u, A64_X17, r(dst), r(src)); /* SMULL */
        a64_mov_rr(a, false, dst, (XReg)A64_X17);
        /* cmp x17, dst, sxtw */
        rrr(a, 0xEB20C000u, A64_ZR, A64_X17, r(dst));
    }
    a->flags_fp = false;
}

void a64_div(X64Asm *a, bool is64, bool is_signed, XReg dst, XReg lhs,
             XReg rhs) {
    rrr(a, (is_signed ? 0x1AC00C00u : 0x1AC00800u) | sf(is64), r(dst),
        r(lhs), r(rhs));
}

void a64_rem(X64Asm *a, bool is64, bool is_signed, XReg dst, XReg lhs,
             XReg rhs) {
    a64_div(a, is64, is_signed, (XReg)A64_X17, lhs, rhs);
    /* msub dst, x17, rhs, lhs */
    rrr(a, 0x1B008000u | sf(is64) | (r(lhs) << 10), r(dst), A64_X17, r(rhs));
}

void a64_neg(X64Asm *a, bool is64, XReg reg) {
    rrr(a, 0x6B000000u | sf(is64), r(reg), A64_ZR, r(reg)); /* NEGS */
    a->flags_fp = false;
}

void a64_not(X64Asm *a, bool is64, XReg reg) {
    rrr(a, 0x2A200000u | sf(is64), r(reg), A64_ZR, r(reg)); /* MVN */
}

void a64_shift_rr(X64Asm *a, uint8_t ext, bool is64, XReg dst, XReg count) {
    uint32_t op = ext == 4u ? 0x1AC02000u      /* LSLV */
                  : ext == 5u ? 0x1AC02400u    /* LSRV */
                              : 0x1AC02800u;   /* ASRV */
    rrr(a, op | sf(is64), r(dst), r(dst), r(count));
}

void a64_shift_imm8(X64Asm *a, uint8_t ext, bool is64, XReg dst,
                    uint8_t imm) {
    uint32_t width = is64 ? 64u : 32u;
    uint32_t sh = (uint32_t)imm & (width - 1u);
    uint32_t op = ext == 7u ? 0x13000000u : 0x53000000u; /* SBFM / UBFM */
    uint32_t immr = ext == 4u ? (width - sh) % width : sh;
    uint32_t imms = ext == 4u ? width - 1u - sh : width - 1u;
    ins(a, op | sf(is64) | (is64 ? 1u << 22 : 0u) | (immr << 16) |
               (imms << 10) | (r(dst) << 5) | r(dst));
}

void a64_setcc(X64Asm *a, XCond cond, XReg dst) {
    uint32_t cc = (uint32_t)map_cond(a, cond);
    /* cset dst, cc == csinc dst, wzr, wzr, !cc */
    ins(a, 0x1A9F07E0u | ((cc ^ 1u) << 12) | r(dst));
}

/* ------------------------------------------------------------------ */
/* Scalar floating point                                               */
/* ------------------------------------------------------------------ */

void a64_movss_load(X64Asm *a, uint8_t v, XReg base, int32_t disp) {
    ldst(a, LDR_S, 2u, v, r(base), disp);
}

void a64_movss_store(X64Asm *a, XReg base, int32_t disp, uint8_t v) {
    ldst(a, STR_S, 2u, v, r(base), disp);
}

void a64_movsd_load(X64Asm *a, uint8_t v, XReg base, int32_t disp) {
    ldst(a, LDR_D, 3u, v, r(base), disp);
}

void a64_movsd_store(X64Asm *a, XReg base, int32_t disp, uint8_t v) {
    ldst(a, STR_D, 3u, v, r(base), disp);
}

void a64_movd_xmm_gpr(X64Asm *a, uint8_t v, XReg src) {
    ins(a, 0x1E270000u | (r(src) << 5) | v);
}

void a64_movq_xmm_gpr(X64Asm *a, uint8_t v, XReg src) {
    ins(a, 0x9E670000u | (r(src) << 5) | v);
}

void a64_sse_arith(X64Asm *a, uint8_t prefix, uint8_t opcode, uint8_t dst,
                   uint8_t src) {
    uint32_t type = prefix == 0xF2u ? 0x00400000u : 0u;
    uint32_t op;
    switch (opcode) {
    case 0x58u: op = 0x1E202800u; break; /* FADD */
    case 0x5Cu: op = 0x1E203800u; break; /* FSUB */
    case 0x59u: op = 0x1E200800u; break; /* FMUL */
    case 0x5Eu: op = 0x1E201800u; break; /* FDIV */
    default:
        a->failed = true;
        return;
    }
    rrr(a, op | type, dst, dst, src);
}

void a64_ucomiss(X64Asm *a, uint8_t lhs, uint8_t rhs) {
    rrr(a, 0x1E202000u, 0u, lhs, rhs); /* FCMP */
    a->flags_fp = true;
}

void a64_ucomisd(X64Asm *a, uint8_t lhs, uint8_t rhs) {
    rrr(a, 0x1E602000u, 0u, lhs, rhs);
    a->flags_fp = true;
}

void a64_cvtsi2ss(X64Asm *a, bool is64, uint8_t v, XReg src) {
    ins(a, 0x1E220000u | sf(is64) | (r(src) << 5) | v); /* SCVTF */
}

void a64_cvtsi2sd(X64Asm *a, bool is64, uint8_t v, XReg src) {
    ins(a, 0x1E620000u | sf(is64) | (r(src) << 5) | v);
}

void a64_cvttsd2si(X64Asm *a, bool is64, XReg dst, uint8_t v) {
    ins(a, 0x1E780000u | sf(is64) | ((uint32_t)v << 5) | r(dst)); /* FCVTZS */
}

void a64_cvtss2sd(X64Asm *a, uint8_t dst, uint8_t src) {
    ins(a, 0x1E22C000u | ((uint32_t)src << 5) | dst);
}

void a64_cvtsd2ss(X64Asm *a, uint8_t dst, uint8_t src) {
    ins(a, 0x1E624000u | ((uint32_t)src << 5) | dst);
}
