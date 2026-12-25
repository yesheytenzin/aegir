#include <stddef.h>
#include <string.h>

#include "codegen/native_arm64.h"
#include "codegen/nir_emit.h"
#include "runtime/rt.h"
#include "sema/sema.h"

/* AArch64 encoder for allocated NIR.
 *
 * Scratch registers: OP_A..OP_C hold operands that arrive in a spill slot or
 * have to be built; ADDR holds an address; X16 and X17 belong to single
 * encoder steps (a64_* and the helpers here). V30 and V31 do the same for
 * floating point. A call through a register uses OP_C. */

#define OP_A 12u
#define OP_B 13u
#define OP_C 14u
#define ADDR 15u
#define IP0 16u
#define IP1 17u
#define ZR 31u
#define SP 31u
#define FTEMP 30u
#define FSCRATCH 31u

#define R_AARCH64_TLSLE_ADD_TPREL_HI12 549u
#define R_AARCH64_TLSLE_ADD_TPREL_LO12_NC 551u

/* Shifts by 5 below turn a call depth into an offset. */
_Static_assert(sizeof(RtTrapFrame) == 32u, "trap frame layout");

enum {
    CC_EQ = 0, CC_NE = 1, CC_HS = 2, CC_LO = 3, CC_MI = 4, CC_PL = 5,
    CC_VS = 6, CC_VC = 7, CC_HI = 8, CC_LS = 9, CC_GE = 10, CC_LT = 11,
    CC_GT = 12, CC_LE = 13
};

/* [base + (index << shift) + disp]; base may be SP, index 255 is none. */
typedef struct Mem {
    uint32_t base;
    uint32_t index;
    uint32_t shift;
    int64_t disp;
} Mem;

#define NOX 255u

/* ------------------------------------------------------------------ */
/* Encoding                                                             */
/* ------------------------------------------------------------------ */

static uint32_t sf(bool is64) { return is64 ? 0x80000000u : 0u; }

static void word(NirEmit *e, uint32_t w) { x64_emit_u32(e->a, w); }

/* op | Rm | Rn | Rd */
static void rrr(NirEmit *e, uint32_t op, uint32_t rd, uint32_t rn,
                uint32_t rm) {
    word(e, op | (rm << 16) | (rn << 5) | rd);
}

static void mov_rr(NirEmit *e, uint32_t dst, uint32_t src) {
    if (dst != src) {
        rrr(e, 0xAA000000u, dst, ZR, src);
    }
}

/* All 64 bits; an I32 passes its zero-extended value. */
static void mov_bits(NirEmit *e, uint32_t dst, uint64_t bits) {
    if (bits <= UINT32_MAX) {
        a64_mov_ri32(e->a, (XReg)dst, (uint32_t)bits);
    } else {
        a64_mov_ri64(e->a, (XReg)dst, bits);
    }
}

static void bcond(NirEmit *e, uint32_t cc, uint32_t label) {
    a64_branch(e->a, 0x54000000u | cc, 1u, label);
}

/* A forward branch over the next words, patched by land. */
static size_t skip_if(NirEmit *e, uint32_t cc) {
    size_t at = x64_text_len(e->a);
    word(e, 0x54000000u | cc);
    return at;
}

static void land(NirEmit *e, size_t at) {
    uint32_t n = (uint32_t)((x64_text_len(e->a) - at) / 4u);
    if (!e->a->failed) {
        uint32_t w = (uint32_t)e->a->text[at] | (n << 5);
        e->a->text[at] = (uint8_t)(w & 0xFFu);
        e->a->text[at + 1u] = (uint8_t)((w >> 8) & 0xFFu);
    }
}

/* N:immr:imms of a logical immediate, or false when there is none: a
 * repeated element of 2..64 bits with one rotated run of ones. */
static bool logical_imm(uint64_t v, bool is64, uint32_t *enc) {
    uint32_t size;
    uint32_t ones = 0;
    uint32_t rot = 0;
    uint64_t mask;
    if (!is64) {
        v = (v & UINT32_MAX) | (v << 32);
    }
    if (v == 0u || v == UINT64_MAX) {
        return false;
    }
    for (size = 64u; size > 2u; size /= 2u) {
        uint32_t half = size / 2u;
        uint64_t m = ((uint64_t)1 << half) - 1u;
        if ((v & m) != ((v >> half) & m)) {
            break;
        }
    }
    mask = size == 64u ? UINT64_MAX : ((uint64_t)1 << size) - 1u;
    v &= mask;
    /* Rotate until a run of ones starts at bit 0. */
    while (rot < size && !((v & 1u) != 0u &&
                           (v >> (size - 1u) & 1u) == 0u)) {
        v = ((v >> 1) | (v << (size - 1u))) & mask;
        rot++;
    }
    while ((v & 1u) != 0u) {
        ones++;
        v >>= 1;
    }
    if (v != 0u) {
        return false;
    }
    *enc = ((size == 64u ? 1u : 0u) << 22) |
           (((size - rot) % size) << 16) |
           ((((~(size * 2u - 1u)) & 0x3Fu) | (ones - 1u)) << 10);
    return true;
}

/* ------------------------------------------------------------------ */
/* Operands                                                             */
/* ------------------------------------------------------------------ */

static bool ty64(uint8_t ty) {
    return ty == (uint8_t)NT_I64 || ty == (uint8_t)NT_F64;
}

static bool ty_fp(uint8_t ty) {
    return ty == (uint8_t)NT_F32 || ty == (uint8_t)NT_F64;
}

static uint64_t const_bits(const NirIns *r) {
    return ty64(r->ty) ? (uint64_t)r->imm : (uint64_t)(uint32_t)r->imm;
}

static void lea(NirEmit *e, uint32_t dst, uint32_t base, int64_t disp) {
    if (disp < INT32_MIN || disp > INT32_MAX) {
        nir_emit_fail(e, "displacement out of range in native backend");
        return;
    }
    if (disp != 0 || dst != base) {
        a64_lea(e->a, (XReg)dst, (XReg)base, (int32_t)disp);
    }
}

static void remat(NirEmit *e, uint32_t dst, NVal v) {
    const NirIns *r = &e->f->ins[v];
    switch ((NirOp)r->op) {
    case N_CONST:
        mov_bits(e, dst, const_bits(r));
        break;
    case N_OBJ:
        lea(e, dst, SP, (int64_t)e->f->objs[r->aux].disp + r->imm);
        break;
    case N_OUT:
        lea(e, dst, SP, r->imm);
        break;
    case N_SYM:
        a64_lea_sym(e->a, (XReg)dst, r->aux);
        break;
    case N_LABEL:
        a64_lea_label(e->a, (XReg)dst, r->aux);
        break;
    default:
        nir_emit_fail(e, "invalid rematerialization in native backend");
        break;
    }
}

static int64_t slot_disp(const NirEmit *e, uint32_t slot) {
    return (int64_t)e->slots + 8 * (int64_t)slot;
}

/* Memory access: op is the unsigned-offset encoding, log2 the size. Offsets
 * out of reach go through X16. */
static void ldst(NirEmit *e, uint32_t op, uint32_t log2, uint32_t rt,
                 uint32_t base, int64_t disp) {
    if (disp >= 0 && (disp & ((1 << log2) - 1)) == 0 &&
        (disp >> log2) <= 4095) {
        word(e, op | ((uint32_t)(disp >> log2) << 10) | (base << 5) | rt);
        return;
    }
    op &= ~0x01000000u;
    if (disp >= -256 && disp <= 255) {
        word(e, op | (((uint32_t)disp & 0x1FFu) << 12) | (base << 5) | rt);
        return;
    }
    a64_mov_ri64(e->a, (XReg)IP0, (uint64_t)disp);
    word(e, op | 0x00206800u | (IP0 << 16) | (base << 5) | rt);
}

#define LDRB_W 0x39400000u
#define LDR_W 0xB9400000u
#define LDR_X 0xF9400000u
#define LDR_S 0xBD400000u
#define LDR_D 0xFD400000u
#define STORE_BIT 0x00400000u /* set in loads, clear in stores */

static void load_fp_bits(NirEmit *e, bool f64, uint32_t dst, uint64_t bits) {
    uint32_t parts = 0;
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        parts += ((bits >> (16u * i)) & 0xFFFFu) != 0u ? 1u : 0u;
    }
    if (parts <= 1u) {
        uint32_t src = ZR;
        if (bits != 0u) {
            mov_bits(e, IP1, bits);
            src = IP1;
        }
        word(e, (f64 ? 0x9E670000u : 0x1E270000u) | (src << 5) | dst);
        return;
    }
    a64_lea_sym(e->a, (XReg)IP1, nir_pool_sym(e, bits));
    ldst(e, f64 ? LDR_D : LDR_S, f64 ? 3u : 2u, dst, IP1, 0);
}

/* The operand in a general register; scratch when it has none. */
static uint32_t gpr(NirEmit *e, NirLoc l, uint32_t scratch) {
    switch ((NirLocKind)l.kind) {
    case NL_GPR:
        return l.idx;
    case NL_SLOT:
        ldst(e, LDR_X, 3u, scratch, SP, slot_disp(e, l.idx));
        return scratch;
    case NL_REMAT:
        if (e->f->ins[l.idx].op == (uint8_t)N_CONST &&
            const_bits(&e->f->ins[l.idx]) == 0u) {
            return ZR;
        }
        remat(e, scratch, l.idx);
        return scratch;
    default:
        nir_emit_fail(e, "missing operand location in native backend");
        return scratch;
    }
}

static uint32_t fpr(NirEmit *e, NirLoc l, uint32_t scratch) {
    bool f64 = l.ty == (uint8_t)NT_F64;
    switch ((NirLocKind)l.kind) {
    case NL_FPR:
        return l.idx;
    case NL_SLOT:
        ldst(e, f64 ? LDR_D : LDR_S, f64 ? 3u : 2u, scratch, SP,
             slot_disp(e, l.idx));
        return scratch;
    case NL_REMAT:
        load_fp_bits(e, f64, scratch, const_bits(&e->f->ins[l.idx]));
        return scratch;
    default:
        nir_emit_fail(e, "missing operand location in native backend");
        return scratch;
    }
}

static uint32_t result(NirEmit *e, uint32_t pos) {
    NirLoc l = nir_operand(e, pos, 3u);
    if (l.kind != (uint8_t)NL_GPR && l.kind != (uint8_t)NL_FPR) {
        nir_emit_fail(e, "result without a register in native backend");
        return 0;
    }
    return l.idx;
}

/* Base register of an address operand, with what has to be added to it. */
static uint32_t base_of(NirEmit *e, NirLoc l, uint32_t scratch,
                        int64_t *disp) {
    if (l.kind == (uint8_t)NL_REMAT) {
        const NirIns *r = &e->f->ins[l.idx];
        if (r->op == (uint8_t)N_OBJ) {
            *disp += (int64_t)e->f->objs[r->aux].disp + r->imm;
            return SP;
        }
        if (r->op == (uint8_t)N_OUT) {
            *disp += r->imm;
            return SP;
        }
        remat(e, scratch, l.idx);
        return scratch;
    }
    if (l.kind != (uint8_t)NL_GPR) {
        nir_emit_fail(e, "address without a register in native backend");
        return SP;
    }
    return l.idx;
}

static Mem address(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirLoc b = nir_operand(e, pos, 1u);
    Mem m;
    m.disp = in->imm;
    m.index = NOX;
    m.shift = in->cc;
    if (in->b == 0u) {
        m.shift = 0;
    } else if (b.kind == (uint8_t)NL_REMAT &&
               e->f->ins[b.idx].op == (uint8_t)N_CONST) {
        /* An offset beyond 2 GiB cannot pass the bounds check before it. */
        m.disp = (int64_t)(int32_t)(uint32_t)(
            ((uint64_t)m.disp +
             ((uint64_t)e->f->ins[b.idx].imm << in->cc)) & UINT32_MAX);
    } else if (b.kind == (uint8_t)NL_GPR) {
        m.index = b.idx;
    } else {
        nir_emit_fail(e, "index without a register in native backend");
    }
    m.base = base_of(e, nir_operand(e, pos, 0), ADDR, &m.disp);
    return m;
}

static void access_mem(NirEmit *e, uint32_t op, uint32_t log2, uint32_t rt,
                       Mem m) {
    if (m.index != NOX && m.disp == 0 &&
        (m.shift == 0u || m.shift == log2)) {
        word(e, (op & ~0x01000000u) | 0x00206800u |
                    (m.shift != 0u ? 1u << 12 : 0u) | (m.index << 16) |
                    (m.base << 5) | rt);
        return;
    }
    if (m.index != NOX) {
        /* ADD (extended register, UXTX #shift) accepts SP. */
        rrr(e, 0x8B206000u | (m.shift << 10), ADDR, m.base, m.index);
        m.base = ADDR;
    }
    ldst(e, op, log2, rt, m.base, m.disp);
}

/* ------------------------------------------------------------------ */
/* Moves                                                                */
/* ------------------------------------------------------------------ */

static void arm64_move(NirEmit *e, NirLoc dst, NirLoc src) {
    bool w32 = src.ty == (uint8_t)NT_I32 || src.ty == (uint8_t)NT_F32;
    int64_t at;
    if (dst.kind == src.kind && dst.idx == src.idx) {
        return;
    }
    if (dst.kind == (uint8_t)NL_GPR) {
        switch ((NirLocKind)src.kind) {
        case NL_GPR:
            mov_rr(e, dst.idx, src.idx);
            break;
        case NL_REMAT:
            remat(e, dst.idx, src.idx);
            break;
        case NL_SLOT:
            ldst(e, LDR_X, 3u, dst.idx, SP, slot_disp(e, src.idx));
            break;
        case NL_IN:
            /* An incoming I32 may carry garbage above its low half. */
            ldst(e, w32 ? LDR_W : LDR_X, w32 ? 2u : 3u, dst.idx, SP,
                 (int64_t)e->incoming + src.idx);
            break;
        case NL_FPR:
            word(e, 0x9E660000u | (src.idx << 5) | dst.idx);
            break;
        default:
            nir_emit_fail(e, "invalid move in native backend");
            break;
        }
        return;
    }
    if (dst.kind == (uint8_t)NL_FPR) {
        switch ((NirLocKind)src.kind) {
        case NL_FPR:
            word(e, (src.ty == (uint8_t)NT_F32 ? 0x1E204000u : 0x1E604000u) |
                        (src.idx << 5) | dst.idx);
            break;
        case NL_REMAT:
            load_fp_bits(e, !w32, dst.idx, const_bits(&e->f->ins[src.idx]));
            break;
        case NL_SLOT:
            ldst(e, LDR_D, 3u, dst.idx, SP, slot_disp(e, src.idx));
            break;
        case NL_IN:
            ldst(e, w32 ? LDR_S : LDR_D, w32 ? 2u : 3u, dst.idx, SP,
                 (int64_t)e->incoming + src.idx);
            break;
        default:
            nir_emit_fail(e, "invalid move in native backend");
            break;
        }
        return;
    }
    if (dst.kind != (uint8_t)NL_SLOT && dst.kind != (uint8_t)NL_OUT) {
        nir_emit_fail(e, "invalid move in native backend");
        return;
    }
    at = dst.kind == (uint8_t)NL_SLOT ? slot_disp(e, dst.idx)
                                      : (int64_t)dst.idx;
    switch ((NirLocKind)src.kind) {
    case NL_GPR:
        ldst(e, LDR_X & ~STORE_BIT, 3u, src.idx, SP, at);
        break;
    case NL_FPR:
        ldst(e, LDR_D & ~STORE_BIT, 3u, src.idx, SP, at);
        break;
    case NL_REMAT:
    case NL_SLOT:
    case NL_IN: {
        NirLoc t = src;
        uint32_t r = IP1;
        t.kind = (uint8_t)NL_GPR;
        t.idx = IP1;
        if (src.kind == (uint8_t)NL_REMAT) {
            r = gpr(e, src, IP1);
        } else {
            arm64_move(e, t, src);
        }
        ldst(e, LDR_X & ~STORE_BIT, 3u, r, SP, at);
        break;
    }
    default:
        nir_emit_fail(e, "invalid move in native backend");
        break;
    }
}

static NirLoc arm64_temp(NirLoc like) {
    NirLoc t = like;
    if (like.kind == (uint8_t)NL_GPR) {
        t.idx = ADDR;
    } else {
        t.kind = (uint8_t)NL_FPR;
        t.idx = FTEMP;
    }
    return t;
}

/* ------------------------------------------------------------------ */
/* Integer operations                                                   */
/* ------------------------------------------------------------------ */

/* dst = a +- imm, setting the flags if asked. */
static void add_imm(NirEmit *e, bool is64, bool flags, bool sub, uint32_t dst,
                    uint32_t a, int64_t imm) {
    uint32_t s = flags ? 0x20000000u : 0u;
    if (imm < 0 && imm >= -0xFFFFFF) {
        /* The flags are the same either way for these magnitudes. */
        sub = !sub;
        imm = -imm;
    }
    if (a != ZR && imm >= 0 && imm <= 4095) {
        word(e, (sub ? 0x51000000u : 0x11000000u) | s | sf(is64) |
                    ((uint32_t)imm << 10) | (a << 5) | dst);
        return;
    }
    if (a != ZR && imm >= 0 && imm <= 0xFFFFFF && (imm & 0xFFF) == 0) {
        word(e, (sub ? 0x51400000u : 0x11400000u) | s | sf(is64) |
                    ((uint32_t)(imm >> 12) << 10) | (a << 5) | dst);
        return;
    }
    mov_bits(e, IP1, is64 ? (uint64_t)imm : (uint64_t)(uint32_t)imm);
    rrr(e, (sub ? 0x4B000000u : 0x0B000000u) | s | sf(is64), dst, a, IP1);
}

static void logical(NirEmit *e, NirOp op, bool is64, uint32_t dst, uint32_t a,
                    int64_t imm) {
    uint32_t base = op == N_AND ? 0u : op == N_OR ? 0x20000000u : 0x40000000u;
    uint32_t enc = 0;
    if (a != ZR && logical_imm((uint64_t)imm, is64, &enc)) {
        word(e, 0x12000000u | base | sf(is64) | enc | (a << 5) | dst);
        return;
    }
    mov_bits(e, IP1, is64 ? (uint64_t)imm : (uint64_t)(uint32_t)imm);
    rrr(e, 0x0A000000u | base | sf(is64), dst, a, IP1);
}

/* dst = a * b with the condition NE when the product does not fit. */
static void mul_checked(NirEmit *e, bool is64, uint32_t dst, uint32_t a,
                        uint32_t b) {
    if (is64) {
        rrr(e, 0x9B407C00u, IP0, a, b);           /* smulh */
        rrr(e, 0x9B007C00u, dst, a, b);           /* mul */
        rrr(e, 0xEB80FC00u, ZR, IP0, dst);        /* cmp x16, dst, asr #63 */
    } else {
        rrr(e, 0x9B207C00u, IP0, a, b);           /* smull */
        rrr(e, 0x2A000000u, dst, ZR, IP0);        /* mov w */
        rrr(e, 0xEB20C000u, ZR, IP0, dst);        /* cmp x16, dst, sxtw */
    }
}

static void binary(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirOp op = (NirOp)in->op;
    bool is64 = in->ty == (uint8_t)NT_I64;
    bool flags = op == N_ADDO || op == N_SUBO;
    uint32_t dst = result(e, pos);
    uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
    uint32_t b;
    if (in->b == 0u) {
        int64_t imm = in->imm;
        switch (op) {
        case N_ADD: case N_ADDO: case N_SUB: case N_SUBO:
            add_imm(e, is64, flags, op == N_SUB || op == N_SUBO, dst, a, imm);
            return;
        case N_AND: case N_OR: case N_XOR:
            logical(e, op, is64, dst, a, imm);
            return;
        case N_MUL:
            if (imm == 3 || imm == 5 || imm == 9) {
                uint32_t n = imm == 3 ? 1u : (imm == 5 ? 2u : 3u);
                rrr(e, 0x0B000000u | sf(is64) | (n << 10), dst, a, a);
                return;
            }
            break;
        default:
            break;
        }
        mov_bits(e, OP_B, is64 ? (uint64_t)imm : (uint64_t)(uint32_t)imm);
        b = OP_B;
    } else {
        b = gpr(e, nir_operand(e, pos, 1u), OP_B);
    }
    switch (op) {
    case N_ADD: rrr(e, 0x0B000000u | sf(is64), dst, a, b); break;
    case N_ADDO: rrr(e, 0x2B000000u | sf(is64), dst, a, b); break;
    case N_SUB: rrr(e, 0x4B000000u | sf(is64), dst, a, b); break;
    case N_SUBO: rrr(e, 0x6B000000u | sf(is64), dst, a, b); break;
    case N_AND: rrr(e, 0x0A000000u | sf(is64), dst, a, b); break;
    case N_OR: rrr(e, 0x2A000000u | sf(is64), dst, a, b); break;
    case N_XOR: rrr(e, 0x4A000000u | sf(is64), dst, a, b); break;
    case N_MUL: rrr(e, 0x1B007C00u | sf(is64), dst, a, b); break;
    default: mul_checked(e, is64, dst, a, b); break;
    }
}

static void shift(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->ty == (uint8_t)NT_I64;
    uint32_t dst = result(e, pos);
    uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
    uint32_t op;
    if (in->b == 0u) {
        uint32_t width = is64 ? 64u : 32u;
        uint32_t n = (uint32_t)in->imm & (width - 1u);
        bool left = in->op == (uint8_t)N_SHL;
        op = in->op == (uint8_t)N_SAR ? 0x13000000u : 0x53000000u;
        word(e, op | sf(is64) | (is64 ? 1u << 22 : 0u) |
                    ((left ? (width - n) % width : n) << 16) |
                    ((left ? width - 1u - n : width - 1u) << 10) | (a << 5) |
                    dst); /* UBFM, SBFM */
        return;
    }
    op = in->op == (uint8_t)N_SHL   ? 0x1AC02000u
         : in->op == (uint8_t)N_SHR ? 0x1AC02400u
                                    : 0x1AC02800u;
    rrr(e, op | sf(is64), dst, a, gpr(e, nir_operand(e, pos, 1u), OP_B));
}

static void divide(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->ty == (uint8_t)NT_I64;
    bool is_signed = in->op == (uint8_t)N_SDIV || in->op == (uint8_t)N_SMOD;
    bool rem = in->op == (uint8_t)N_SMOD || in->op == (uint8_t)N_UMOD;
    uint32_t dst = result(e, pos);
    uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
    uint32_t b = gpr(e, nir_operand(e, pos, 1u), OP_B);
    rrr(e, (is_signed ? 0x1AC00C00u : 0x1AC00800u) | sf(is64),
        rem ? IP0 : dst, a, b);
    if (rem) {
        /* msub dst, x16, b, a */
        rrr(e, 0x1B008000u | sf(is64) | (a << 10), dst, IP0, b);
    }
}

static void compare(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->size == 8u;
    uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
    if (in->b == 0u) {
        add_imm(e, is64, true, true, ZR, a, in->imm);
    } else {
        rrr(e, 0x6B000000u | sf(is64), ZR, a,
            gpr(e, nir_operand(e, pos, 1u), OP_B));
    }
}

static uint32_t int_cond(XCond cc) {
    switch (cc) {
    case XCC_JO: case XCC_JP: return CC_VS;
    case XCC_JNO: case XCC_JNP: return CC_VC;
    case XCC_JB: return CC_LO;
    case XCC_JAE: return CC_HS;
    case XCC_JBE: return CC_LS;
    case XCC_JA: return CC_HI;
    case XCC_JE: return CC_EQ;
    case XCC_JNE: return CC_NE;
    case XCC_JL: return CC_LT;
    case XCC_JGE: return CC_GE;
    case XCC_JLE: return CC_LE;
    case XCC_JG: return CC_GT;
    }
    return CC_EQ;
}

/* After FCMP: false when unordered, except for !=. */
static uint32_t fp_cond(XCond cc) {
    switch (cc) {
    case XCC_JB: return CC_MI;
    case XCC_JBE: return CC_LS;
    case XCC_JA: return CC_GT;
    case XCC_JAE: return CC_GE;
    case XCC_JE: return CC_EQ;
    default: return CC_NE;
    }
}

static void cset(NirEmit *e, uint32_t cc, uint32_t dst) {
    word(e, 0x1A9F07E0u | ((cc ^ 1u) << 12) | dst);
}

/* Trap when a is the minimum and b is -1. */
static void check_div_overflow(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->size == 8u;
    uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
    uint32_t b = gpr(e, nir_operand(e, pos, 1u), OP_B);
    if (b == ZR) {
        return;
    }
    word(e, 0x3100041Fu | sf(is64) | (b << 5)); /* cmn b, #1 */
    /* ccmp a, #1, #0, eq: only the minimum overflows. */
    word(e, 0x7A410800u | sf(is64) | (a << 5));
    bcond(e, CC_VS, nir_stub_label(e, in->aux, in->loc));
}

/* ------------------------------------------------------------------ */
/* Floating point operations                                            */
/* ------------------------------------------------------------------ */

static uint32_t fp_type(bool f64) { return f64 ? 0x00400000u : 0u; }

static void fp_binary(NirEmit *e, const NirIns *in, uint32_t pos) {
    uint32_t a = fpr(e, nir_operand(e, pos, 0), FTEMP);
    uint32_t b = fpr(e, nir_operand(e, pos, 1u), FSCRATCH);
    uint32_t op = in->op == (uint8_t)N_FADD   ? 0x1E202800u
                  : in->op == (uint8_t)N_FSUB ? 0x1E203800u
                  : in->op == (uint8_t)N_FMUL ? 0x1E200800u
                                              : 0x1E201800u;
    rrr(e, op | fp_type(in->ty == (uint8_t)NT_F64), result(e, pos), a, b);
}

static void fp_unary(NirEmit *e, uint32_t op, uint32_t dst, uint32_t src) {
    word(e, op | (src << 5) | dst);
}

static void fp_compare(NirEmit *e, const NirIns *in, uint32_t pos) {
    uint32_t a = fpr(e, nir_operand(e, pos, 0), FTEMP);
    uint32_t b = fpr(e, nir_operand(e, pos, 1u), FSCRATCH);
    rrr(e, 0x1E202000u | fp_type(in->size == 8u), 0, a, b);
}

static void canonical_nan(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool f64 = in->ty == (uint8_t)NT_F64;
    uint32_t a = fpr(e, nir_operand(e, pos, 0), FTEMP);
    load_fp_bits(e, f64, FSCRATCH,
                 f64 ? UINT64_C(0x7FF8000000000000) : UINT64_C(0x7FC00000));
    rrr(e, 0x1E202000u | fp_type(f64), 0, a, a);
    rrr(e, 0x1E200C00u | fp_type(f64) | ((uint32_t)CC_VC << 12),
        result(e, pos), a, FSCRATCH); /* fcsel */
}

static void bitcast(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirLoc a = nir_operand(e, pos, 0);
    bool is64 = ty64(in->ty);
    uint32_t dst = result(e, pos);
    if (ty_fp(in->ty)) {
        fp_unary(e, is64 ? 0x9E670000u : 0x1E270000u, dst,
                 gpr(e, a, OP_A));
    } else if (a.kind == (uint8_t)NL_FPR) {
        fp_unary(e, is64 ? 0x9E660000u : 0x1E260000u, dst, a.idx);
    } else if (a.kind == (uint8_t)NL_SLOT) {
        ldst(e, is64 ? LDR_X : LDR_W, is64 ? 3u : 2u, dst, SP,
             slot_disp(e, a.idx));
    } else {
        remat(e, dst, a.idx);
    }
}

static void fp_to_int(NirEmit *e, const NirIns *in, uint32_t pos) {
    TypeKind k = (TypeKind)in->aux;
    uint32_t a = fpr(e, nir_operand(e, pos, 0), FTEMP);
    /* FCVTZS and FCVTZU saturate and turn NaN into zero. */
    uint32_t op = k == TY_I32 || k == TY_I64 ? 0x1E780000u : 0x1E790000u;
    fp_unary(e, op | sf(k != TY_I32 && k != TY_U32), result(e, pos), a);
}

/* ------------------------------------------------------------------ */
/* Memory                                                               */
/* ------------------------------------------------------------------ */

static uint32_t size_log2(uint32_t size) {
    return size == 1u ? 0u : (size == 4u ? 2u : 3u);
}

static uint32_t load_op(uint32_t size, bool fp) {
    if (fp) {
        return size == 8u ? LDR_D : LDR_S;
    }
    return size == 1u ? LDRB_W : (size == 4u ? LDR_W : LDR_X);
}

static void load_mem(NirEmit *e, const NirIns *in, uint32_t pos, Mem m) {
    access_mem(e, load_op(in->size, ty_fp(in->ty)), size_log2(in->size),
               result(e, pos), m);
}

static void store_mem(NirEmit *e, const NirIns *in, uint32_t pos, Mem m) {
    NirLoc c = nir_operand(e, pos, 2u);
    uint32_t r = ZR;
    bool fp = false;
    if (in->c == 0u) {
        int64_t imm = in->op == (uint8_t)N_TLSSTORE
                          ? in->imm
                          : (int64_t)(int32_t)in->aux;
        if (imm != 0) {
            a64_mov_ri64(e->a, (XReg)OP_C, (uint64_t)imm);
            r = OP_C;
        }
    } else if (c.kind == (uint8_t)NL_FPR) {
        fp = true;
        r = c.idx;
    } else {
        r = gpr(e, c, OP_C);
    }
    access_mem(e, load_op(in->size, fp) & ~STORE_BIT, size_log2(in->size), r,
               m);
}

/* ADDR = address of a thread-local symbol of this program. */
static void tls_address(NirEmit *e, uint32_t dst, uint32_t sym, int64_t disp,
                        uint32_t index) {
    X64Asm *a = e->a;
    if ((size_t)sym < a->nsyms && a->syms[sym].section == 0) {
        a->syms[sym].type = (uint8_t)XSYM_TYPE_TLS;
    }
    word(e, 0xD53BD040u | IP0); /* mrs x16, tpidr_el0 */
    x64_add_reloc(a, x64_text_len(a), sym, R_AARCH64_TLSLE_ADD_TPREL_HI12,
                  disp);
    word(e, 0x91400000u | (IP0 << 5) | IP0);
    x64_add_reloc(a, x64_text_len(a), sym, R_AARCH64_TLSLE_ADD_TPREL_LO12_NC,
                  disp);
    word(e, 0x91000000u | (IP0 << 5) | (index == NOX ? dst : IP0));
    if (index != NOX) {
        rrr(e, 0x8B000000u, dst, IP0, index);
    }
}

static Mem tls_mem(NirEmit *e, uint32_t sym, int64_t disp, uint32_t index) {
    Mem m;
    tls_address(e, ADDR, sym, disp, index);
    m.base = ADDR;
    m.index = NOX;
    m.shift = 0;
    m.disp = 0;
    return m;
}

static void copy_block(NirEmit *e, const NirIns *in, uint32_t pos) {
    int64_t dd = (int64_t)(int32_t)(uint32_t)((uint64_t)in->imm & UINT32_MAX);
    int64_t sd = (int64_t)(int32_t)(uint32_t)((uint64_t)in->imm >> 32);
    uint32_t d = base_of(e, nir_operand(e, pos, 0), OP_A, &dd);
    uint32_t s = base_of(e, nir_operand(e, pos, 1u), OP_B, &sd);
    uint32_t left = in->aux;
    /* Pairs of vector registers while both offsets are in reach. */
    while (left >= 32u && dd >= -1024 && dd <= 1008 && sd >= -1024 &&
           sd <= 1008 && (dd & 15) == 0 && (sd & 15) == 0) {
        word(e, 0xAD400000u | (((uint32_t)(sd >> 4) & 0x7Fu) << 15) |
                    (FSCRATCH << 10) | (s << 5) | FTEMP);
        word(e, 0xAD000000u | (((uint32_t)(dd >> 4) & 0x7Fu) << 15) |
                    (FSCRATCH << 10) | (d << 5) | FTEMP);
        left -= 32u;
        dd += 32;
        sd += 32;
    }
    if (left == 0u) {
        return;
    }
    if (left > 128u) {
        /* a64_copy sets up X13 before it reads the source base. */
        lea(e, OP_C, s, 0);
        s = OP_C;
    }
    a64_copy(e->a, (XReg)d, (int32_t)dd, (XReg)s, (int32_t)sd, left);
}

/* Exclusive accesses; there is no guarantee for the LSE instructions. */
static void atomic(NirEmit *e, const NirIns *in, uint32_t pos) {
    int64_t disp = in->imm;
    uint32_t base = base_of(e, nir_operand(e, pos, 0), ADDR, &disp);
    uint32_t width = in->size == 1u ? 0u
                     : in->size == 4u ? 0x80000000u
                                      : 0xC0000000u;
    uint32_t r;
    uint32_t c;
    uint32_t top;
    size_t out = 0;
    if (disp != 0 || base == SP) {
        lea(e, ADDR, base, disp);
        base = ADDR;
    }
    if (in->op == (uint8_t)N_ALOAD) {
        r = result(e, pos);
        if (in->cc == 0u) {
            ldst(e, load_op(in->size, false), size_log2(in->size), r, base,
                 0);
        } else {
            word(e, 0x08DFFC00u | width | (base << 5) | r); /* ldar */
        }
        return;
    }
    c = gpr(e, nir_operand(e, pos, 2u), OP_C);
    if (in->op == (uint8_t)N_ASTORE) {
        if (in->cc == 0u) {
            ldst(e, load_op(in->size, false) & ~STORE_BIT,
                 size_log2(in->size), c, base, 0);
        } else {
            word(e, 0x089FFC00u | width | (base << 5) | c); /* stlr */
        }
        return;
    }
    r = result(e, pos);
    top = x64_new_label(e->a);
    if (in->op == (uint8_t)N_ACAS) {
        uint32_t want = gpr(e, nir_operand(e, pos, 1u), OP_B);
        x64_bind_label(e->a, top);
        word(e, 0x085FFC00u | width | (base << 5) | r); /* ldaxr */
        rrr(e, 0x6B000000u | sf(in->size == 8u), ZR, r, want);
        out = skip_if(e, CC_NE);
        word(e, 0x0800FC00u | width | (IP0 << 16) | (base << 5) | c);
    } else {
        x64_bind_label(e->a, top);
        word(e, 0x085FFC00u | width | (base << 5) | r);
        rrr(e, 0x0B000000u | sf(in->size == 8u), IP1, r, c);
        word(e, 0x0800FC00u | width | (IP0 << 16) | (base << 5) | IP1);
    }
    x64_add_fixup(e->a, x64_text_len(e->a), top, X64_FIXUP_A64_B19);
    word(e, 0x35000000u | IP0); /* cbnz w16, top */
    if (in->op == (uint8_t)N_ACAS) {
        land(e, out);
    }
}

/* ------------------------------------------------------------------ */
/* Frames, calls, control flow                                          */
/* ------------------------------------------------------------------ */

/* Store or load the saved registers at [sp + at]; returns their size. */
static uint32_t saved_regs(NirEmit *e, bool load, int64_t at, bool emit) {
    uint32_t mask[2];
    uint32_t cls;
    uint32_t n = 0;
    mask[0] = e->save_gpr;
    mask[1] = e->save_fpr;
    for (cls = 0; cls < 2u; cls++) {
        uint32_t left = mask[cls];
        uint32_t pair_op = cls == 0u ? 0xA9000000u : 0x6D000000u;
        uint32_t one_op = cls == 0u ? LDR_X : LDR_D;
        while (left != 0u) {
            uint32_t r1 = 0;
            uint32_t r2;
            while ((left >> r1 & 1u) == 0u) {
                r1++;
            }
            left &= left - 1u;
            if (left == 0u) {
                if (emit) {
                    ldst(e, load ? one_op : one_op & ~STORE_BIT, 3u, r1, SP,
                         at + 8 * (int64_t)n);
                }
                n++;
                break;
            }
            r2 = r1 + 1u;
            while ((left >> r2 & 1u) == 0u) {
                r2++;
            }
            left &= left - 1u;
            if (emit) {
                word(e, pair_op | (load ? STORE_BIT : 0u) |
                            (((uint32_t)(at / 8) + n) << 15) | (r2 << 10) |
                            (SP << 5) | r1);
            }
            n += 2u;
        }
    }
    return 8u * n;
}

static void arm64_prologue(NirEmit *e) {
    const NirTarget *t = e->f->m->target;
    uint32_t saved;
    uint32_t size;
    uint32_t i;
    /* A conditional branch reaches 262143 instructions. */
    a64_set_long_branches(e->a, 48u * (uint64_t)e->f->linear.n +
                                        8u * (uint64_t)e->f->nmoves +
                                        8u * (uint64_t)e->f->args.n >
                                    250000u);
    e->save_gpr = e->f->used_gpr & t->gpr_callee;
    if (e->f->has_call) {
        e->save_gpr |= (1u << A64_FP) | (1u << A64_LR);
    }
    e->save_fpr = e->f->used_fpr & t->fpr_callee;
    saved = (saved_regs(e, false, 0, false) + 15u) / 16u * 16u;
    size = (e->frame + 15u) / 16u * 16u;
    e->frame = size;
    e->incoming = size + saved;
    if (saved > 0u) {
        /* The largest saved area is far below a page. */
        lea(e, SP, SP, -(int64_t)saved);
        (void)saved_regs(e, false, 0, true);
    }
    if (e->f->has_call) {
        /* X29 and X30 come last and form the frame record. */
        uint32_t others = 0;
        for (i = 0; i < (uint32_t)A64_FP; i++) {
            others += e->save_gpr >> i & 1u;
        }
        lea(e, A64_FP, SP, 8 * (int64_t)others);
    }
    if (size >= 4096u) {
        /* Touch every page so that a guard page is never skipped. */
        uint32_t pages = size / 4096u;
        if (pages <= 4u) {
            for (i = 0; i < pages; i++) {
                lea(e, SP, SP, -4096);
                word(e, 0xF9000000u | (SP << 5) | ZR);
            }
        } else {
            uint32_t top = x64_new_label(e->a);
            mov_bits(e, IP1, pages);
            x64_bind_label(e->a, top);
            lea(e, SP, SP, -4096);
            word(e, 0xF9000000u | (SP << 5) | ZR); /* str xzr, [sp] */
            word(e, 0xF1000400u | (IP1 << 5) | IP1); /* subs x17, x17, #1 */
            x64_add_fixup(e->a, x64_text_len(e->a), top, X64_FIXUP_A64_B19);
            word(e, 0x54000000u | (uint32_t)CC_NE);
        }
        size %= 4096u;
    }
    if (size > 0u) {
        lea(e, SP, SP, -(int64_t)size);
    }
}

static void epilogue(NirEmit *e) {
    uint32_t saved = e->incoming - e->frame;
    if (e->frame > 0u) {
        lea(e, SP, SP, (int64_t)e->frame);
    }
    if (saved > 0u) {
        (void)saved_regs(e, true, 0, true);
        lea(e, SP, SP, (int64_t)saved);
    }
    a64_ret(e->a);
}

/* Cold variant for trap stubs: finds the activation through rt_call_depth. */
static void stub_location(NirEmit *e, uint32_t line, uint32_t col) {
    const NirModule *m = e->f->m;
    Mem at = tls_mem(e, nir_rt_sym(m, NRT_rt_call_depth), 0, NOX);
    ldst(e, LDR_W, 2u, OP_A, at.base, 0);
    word(e, 0xD37BE800u | (OP_A << 5) | OP_A); /* lsl x, x, #5 */
    at = tls_mem(e, nir_rt_sym(m, NRT_rt_frames), 0, OP_A);
    mov_bits(e, OP_A, line);
    ldst(e, LDR_W & ~STORE_BIT, 2u, OP_A, at.base,
         (int64_t)offsetof(RtTrapFrame, line) - 32);
    mov_bits(e, OP_A, col);
    ldst(e, LDR_W & ~STORE_BIT, 2u, OP_A, at.base,
         (int64_t)offsetof(RtTrapFrame, col) - 32);
}

static void set_location(NirEmit *e, const NirIns *in, uint32_t pos) {
    uint32_t off = gpr(e, nir_operand(e, pos, 0), OP_A);
    Mem at = tls_mem(e, nir_rt_sym(e->f->m, NRT_rt_frames), 0, off);
    mov_bits(e, OP_B, ((uint64_t)in->imm << 32) | (uint64_t)in->aux);
    ldst(e, LDR_X & ~STORE_BIT, 3u, OP_B, at.base,
         (int64_t)offsetof(RtTrapFrame, line));
}

static void enter_frame(NirEmit *e, const NirIns *in, uint32_t pos) {
    const NirModule *mod = e->f->m;
    uint32_t r = result(e, pos);
    Mem at = tls_mem(e, nir_rt_sym(mod, NRT_rt_call_depth), 0, NOX);
    ldst(e, LDR_W, 2u, r, at.base, 0);
    add_imm(e, false, true, true, ZR, r, (int64_t)RT_MAX_FRAMES);
    bcond(e, CC_HS, nir_stub_label(e, (uint32_t)RT_TRAP_R0003, UINT32_MAX));
    add_imm(e, false, false, false, OP_A, r, 1);
    ldst(e, LDR_W & ~STORE_BIT, 2u, OP_A, at.base, 0);
    word(e, 0xD37BE800u | (r << 5) | r); /* lsl r, r, #5 */
    at = tls_mem(e, nir_rt_sym(mod, NRT_rt_frames), 0, r);
    a64_lea_sym(e->a, (XReg)OP_A, mod->srcpath_sym);
    ldst(e, LDR_X & ~STORE_BIT, 3u, OP_A, at.base,
         (int64_t)offsetof(RtTrapFrame, file));
    a64_lea_sym(e->a, (XReg)OP_A, in->aux);
    ldst(e, LDR_X & ~STORE_BIT, 3u, OP_A, at.base,
         (int64_t)offsetof(RtTrapFrame, func));
    /* The length and line 0 in one store. */
    mov_bits(e, OP_A, (uint64_t)(uint32_t)in->imm);
    ldst(e, LDR_X & ~STORE_BIT, 3u, OP_A, at.base,
         (int64_t)offsetof(RtTrapFrame, func_len));
    ldst(e, LDR_W & ~STORE_BIT, 2u, ZR, at.base,
         (int64_t)offsetof(RtTrapFrame, col));
}

static void leave_frame(NirEmit *e, uint32_t pos) {
    uint32_t off = gpr(e, nir_operand(e, pos, 0), OP_A);
    Mem at = tls_mem(e, nir_rt_sym(e->f->m, NRT_rt_call_depth), 0, NOX);
    word(e, 0xD345FC00u | (off << 5) | OP_A); /* lsr x12, off, #5 */
    ldst(e, LDR_W & ~STORE_BIT, 2u, OP_A, at.base, 0);
}

static void arm64_jump(NirEmit *e, uint32_t label) {
    a64_jmp_label(e->a, label);
}

static void arm64_trap(NirEmit *e, uint32_t trap, uint32_t line,
                       uint32_t col) {
    const NirModule *m = e->f->m;
    if (line != 0u) {
        stub_location(e, line, col);
    }
    if (trap < NIR_TRAP_ATOMIC_LOAD) {
        mov_bits(e, 0, trap);
        a64_call_sym(e->a, nir_rt_sym(m, NRT_rt_trap));
        return;
    }
    mov_bits(e, 0, 0);
    mov_bits(e, 1u, trap == NIR_TRAP_ATOMIC_LOAD ? 4u : 0u);
    mov_bits(e, 2u, trap == NIR_TRAP_ATOMIC_CAS ? 0u : 4u);
    mov_bits(e, 3u, 4u);
    a64_call_sym(e->a, nir_rt_sym(m, trap == NIR_TRAP_ATOMIC_LOAD
                                         ? NRT_rt_atomic_load_ord
                                     : trap == NIR_TRAP_ATOMIC_STORE
                                         ? NRT_rt_atomic_store_ord
                                     : trap == NIR_TRAP_ATOMIC_ADD
                                         ? NRT_rt_atomic_add_ord
                                         : NRT_rt_atomic_cas_ord));
}

static void call(NirEmit *e, const NirIns *in, uint32_t pos) {
    const NirCall *c = &e->f->calls[in->aux];
    NirLoc target;
    memset(&target, 0, sizeof(target));
    if (c->kind == (uint8_t)NCK_REG) {
        target = nir_operand(e, pos, 0);
    }
    nir_emit_fixed_args(e, c->args, c->nargs, target, OP_C);
    if (c->kind == (uint8_t)NCK_FUNC) {
        a64_call_label(e->a, e->f->m->func_labels[c->target]);
    } else if (c->kind == (uint8_t)NCK_SYM) {
        a64_call_sym(e->a, c->target);
    } else {
        a64_call_reg(e->a, (XReg)OP_C);
    }
}

static void branch(NirEmit *e, const NirIns *in, uint32_t pos) {
    const NirBlock *b = &e->f->blocks[in->block];
    uint32_t yes = e->target[b->succ[0]];
    uint32_t no = e->target[b->succ[1]];
    XCond cc = (XCond)in->cc;
    uint32_t cond;
    if (yes == no) {
        if (yes != e->next) {
            a64_jmp_label(e->a, nir_block_label(e, yes));
        }
        return;
    }
    if (in->op == (uint8_t)N_FBR) {
        fp_compare(e, in, pos);
        cond = fp_cond(cc);
    } else if (in->b == 0u && in->imm == 0 &&
               (cc == XCC_JE || cc == XCC_JNE)) {
        uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
        bool zero = cc == XCC_JE;
        uint32_t to = yes;
        if (yes == e->next) {
            zero = !zero;
            to = no;
        }
        a64_branch(e->a,
                   0x34000000u | sf(in->size == 8u) |
                       (zero ? 0u : 0x01000000u) | a,
                   0x01000000u, nir_block_label(e, to)); /* cbz, cbnz */
        if (to == yes && no != e->next) {
            a64_jmp_label(e->a, nir_block_label(e, no));
        }
        return;
    } else {
        compare(e, in, pos);
        cond = int_cond(cc);
    }
    if (yes == e->next) {
        bcond(e, cond ^ 1u, nir_block_label(e, no));
        return;
    }
    bcond(e, cond, nir_block_label(e, yes));
    if (no != e->next) {
        a64_jmp_label(e->a, nir_block_label(e, no));
    }
}

static void arm64_ins(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirOp op = (NirOp)in->op;
    bool is64 = in->ty == (uint8_t)NT_I64;
    switch (op) {
    case N_NOP:
        break;
    case N_MAT:
        arm64_move(e, nir_operand(e, pos, 3u), nir_operand(e, pos, 0));
        break;
    case N_ADD: case N_SUB: case N_MUL: case N_AND: case N_OR: case N_XOR:
        binary(e, in, pos);
        break;
    case N_ADDO: case N_SUBO: case N_MULO:
        binary(e, in, pos);
        bcond(e, op == N_MULO ? CC_NE : CC_VS,
              nir_stub_label(e, (uint32_t)RT_TRAP_R0002, in->loc));
        break;
    case N_NEG: case N_NEGO: case N_NOT:
        rrr(e, (op == N_NOT ? 0x2A200000u
                : op == N_NEG ? 0x4B000000u : 0x6B000000u) | sf(is64),
            result(e, pos), ZR, gpr(e, nir_operand(e, pos, 0), OP_A));
        if (op == N_NEGO) {
            bcond(e, CC_VS,
                  nir_stub_label(e, (uint32_t)RT_TRAP_R0002, in->loc));
        }
        break;
    case N_SHL: case N_SHR: case N_SAR:
        shift(e, in, pos);
        break;
    case N_SMULH: case N_UMULH: {
        uint32_t a = gpr(e, nir_operand(e, pos, 0), OP_A);
        uint32_t b = gpr(e, nir_operand(e, pos, 1u), OP_B);
        rrr(e, op == N_SMULH ? 0x9B407C00u : 0x9BC07C00u, result(e, pos), a,
            b);
        break;
    }
    case N_SDIV: case N_SMOD: case N_UDIV: case N_UMOD:
        divide(e, in, pos);
        break;
    case N_SEXT:
        word(e, 0x93407C00u | (gpr(e, nir_operand(e, pos, 0), OP_A) << 5) |
                    result(e, pos));
        break;
    case N_ZEXT8:
        word(e, 0x53001C00u | (gpr(e, nir_operand(e, pos, 0), OP_A) << 5) |
                    result(e, pos));
        break;
    case N_ZEXT: case N_TRUNC:
        rrr(e, 0x2A000000u, result(e, pos), ZR,
            gpr(e, nir_operand(e, pos, 0), OP_A));
        break;
    case N_SETCC:
        compare(e, in, pos);
        cset(e, int_cond((XCond)in->cc), result(e, pos));
        break;
    case N_FSETCC:
        fp_compare(e, in, pos);
        cset(e, fp_cond((XCond)in->cc), result(e, pos));
        break;
    case N_FADD: case N_FSUB: case N_FMUL: case N_FDIV:
        fp_binary(e, in, pos);
        break;
    case N_FNEG:
        fp_unary(e, 0x1E214000u | fp_type(in->ty == (uint8_t)NT_F64),
                 result(e, pos), fpr(e, nir_operand(e, pos, 0), FTEMP));
        break;
    case N_FCANON:
        canonical_nan(e, in, pos);
        break;
    case N_FEXT: case N_FTRUNC:
        fp_unary(e, op == N_FEXT ? 0x1E22C000u : 0x1E624000u, result(e, pos),
                 fpr(e, nir_operand(e, pos, 0), FTEMP));
        break;
    case N_ITOF: case N_UTOF:
        fp_unary(e, (op == N_ITOF ? 0x9E220000u : 0x9E230000u) |
                        fp_type(in->ty == (uint8_t)NT_F64),
                 result(e, pos), gpr(e, nir_operand(e, pos, 0), OP_A));
        break;
    case N_FTOI:
        fp_to_int(e, in, pos);
        break;
    case N_BITCAST:
        bitcast(e, in, pos);
        break;
    case N_LOAD:
        load_mem(e, in, pos, address(e, in, pos));
        break;
    case N_STORE:
        store_mem(e, in, pos, address(e, in, pos));
        break;
    case N_MEMCPY:
        copy_block(e, in, pos);
        break;
    case N_MEMZERO: {
        int64_t disp = in->imm;
        uint32_t d = base_of(e, nir_operand(e, pos, 0), OP_A, &disp);
        a64_zero(e->a, (XReg)d, (int32_t)disp, in->aux);
        break;
    }
    case N_TLSLOAD:
        load_mem(e, in, pos, tls_mem(e, in->aux, (int64_t)in->cc, NOX));
        break;
    case N_TLSSTORE:
        store_mem(e, in, pos, tls_mem(e, in->aux, (int64_t)in->cc, NOX));
        break;
    case N_TLSADDR:
        tls_address(e, result(e, pos), in->aux, 0, NOX);
        break;
    case N_ALOAD: case N_ASTORE: case N_AADD: case N_ACAS:
        atomic(e, in, pos);
        break;
    case N_CHK:
        compare(e, in, pos);
        bcond(e, int_cond((XCond)in->cc),
              nir_stub_label(e, in->aux, in->loc));
        break;
    case N_CHKDIVO:
        check_div_overflow(e, in, pos);
        break;
    case N_CALL:
        call(e, in, pos);
        break;
    case N_SETLOC:
        set_location(e, in, pos);
        break;
    case N_FENTER:
        enter_frame(e, in, pos);
        break;
    case N_FLEAVE:
        leave_frame(e, pos);
        break;
    case N_BR: case N_FBR:
        branch(e, in, pos);
        break;
    case N_RET: {
        NirLoc none;
        memset(&none, 0, sizeof(none));
        nir_emit_fixed_args(e, in->aux, (uint32_t)in->imm, none, 0);
        epilogue(e);
        break;
    }
    case N_TRAP: {
        uint32_t line = 0;
        uint32_t col = 0;
        if (e->f->m->track_frames && e->f->bc != NULL &&
            in->loc != UINT32_MAX) {
            line = e->f->bc->code[in->loc].line;
            col = e->f->bc->code[in->loc].col;
        }
        arm64_trap(e, in->aux, line, col);
        break;
    }
    default:
        nir_emit_fail(e, "unsupported operation in AArch64 backend");
        break;
    }
}

const NirBackend nir_arm64_backend = {
    .prologue = arm64_prologue,
    .ins = arm64_ins,
    .move = arm64_move,
    .temp = arm64_temp,
    .jump = arm64_jump,
    .trap = arm64_trap
};
