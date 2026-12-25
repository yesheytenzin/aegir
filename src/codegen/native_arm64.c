#include "codegen/native_arm64.h"

#define R_AARCH64_ADR_PREL_PG_HI21 275u
#define R_AARCH64_ADD_ABS_LO12_NC 277u
#define R_AARCH64_CALL26 283u

#define A64_ZR 31u
#define A64_X13 13
#define A64_X14 14
#define A64_X15 15
#define A64_X16 16
#define A64_X17 17

/* Copies and fills up to this many bytes are unrolled. */
#define A64_UNROLL_MAX 128u

static uint32_t r(XReg reg) { return (uint32_t)reg & 31u; }

static void ins(X64Asm *a, uint32_t word) { x64_emit_u32(a, word); }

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

/* Load/store: op is the unsigned-offset encoding, log2 the access size. */
static void ldst(X64Asm *a, uint32_t op, uint32_t log2, uint32_t rt,
                 uint32_t base, int64_t disp) {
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
#define LDR_X 0xF9400000u
#define STR_X 0xF9000000u

/* ------------------------------------------------------------------ */
/* Control flow                                                        */
/* ------------------------------------------------------------------ */

void a64_ret(X64Asm *a) { ins(a, 0xD65F03C0u); }

void a64_set_long_branches(X64Asm *a, bool enabled) {
    a->long_branches = enabled;
}

void a64_jmp_label(X64Asm *a, uint32_t label) {
    x64_add_fixup(a, x64_text_len(a), label, X64_FIXUP_A64_B26);
    ins(a, 0x14000000u);
}

void a64_branch(X64Asm *a, uint32_t word, uint32_t negate, uint32_t label) {
    if (a->long_branches) {
        ins(a, (word ^ negate) | (2u << 5)); /* skip the B */
        a64_jmp_label(a, label);
        return;
    }
    x64_add_fixup(a, x64_text_len(a), label, X64_FIXUP_A64_B19);
    ins(a, word);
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

/* ------------------------------------------------------------------ */
/* Blocks of memory                                                    */
/* ------------------------------------------------------------------ */

void a64_lea(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    add_disp(a, r(dst), r(base), disp);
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

/* Unrolled copy. */
static void copy_unrolled(X64Asm *a, uint32_t db, int64_t dd, uint32_t sb,
                          int64_t sd, uint32_t size) {
    uint32_t left = size;
    while (left > 0u) {
        uint32_t log2;
        uint32_t n = piece(left, &log2);
        uint32_t at = size - left;
        if (left >= 16u && pair_ok(sd + at) && pair_ok(dd + at)) {
            pair(a, true, A64_X17, A64_X15, sb, sd + at);
            pair(a, false, A64_X17, A64_X15, db, dd + at);
            left -= 16u;
            continue;
        }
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
              int32_t src_disp, uint32_t size) {
    uint32_t top;
    if (size <= A64_UNROLL_MAX) {
        copy_unrolled(a, r(dst_base), dst_disp, r(src_base), src_disp, size);
        return;
    }
    a64_lea(a, (XReg)A64_X13, dst_base, dst_disp);
    a64_lea(a, (XReg)A64_X14, src_base, src_disp);
    top = loop_begin(a, size / 16u);
    ins(a, 0xA8C145D0u); /* ldp x16, x17, [x14], #16 */
    ins(a, 0xA88145B0u); /* stp x16, x17, [x13], #16 */
    loop_end(a, top);
    copy_unrolled(a, A64_X13, 0, A64_X14, 0, size % 16u);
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
    uint32_t top;
    if (size <= A64_UNROLL_MAX) {
        zero_unrolled(a, r(base), disp, size);
        return;
    }
    a64_lea(a, (XReg)A64_X13, base, disp);
    top = loop_begin(a, size / 16u);
    ins(a, 0xA8817DBFu); /* stp xzr, xzr, [x13], #16 */
    loop_end(a, top);
    zero_unrolled(a, A64_X13, 0, size % 16u);
}
