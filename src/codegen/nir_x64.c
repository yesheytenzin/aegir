#include <stddef.h>
#include <string.h>

#include "codegen/nir_emit.h"
#include "runtime/rt.h"
#include "sema/sema.h"

/* x86-64 encoder for allocated NIR. R11, XMM14, and XMM15 are scratch: moves
 * between memory places go through XMM15, so a cycle can wait in R11 or
 * XMM14. */

#define SCRATCH ((uint32_t)XR11)
#define XTEMP 14u
#define XSCRATCH 15u
#define CALL_REG ((uint32_t)XR10)

#define RELOC_PC32 2u
#define RELOC_TPOFF32 23u

#define RT_FRAME_SHIFT 5u
_Static_assert(sizeof(RtTrapFrame) == 32u, "trap frame layout");

typedef enum RmKind {
    RM_REG = 0,
    RM_MEM, /* [base + index << shift + disp] */
    RM_SYM, /* [rip + sym + disp] */
    RM_ABS, /* [index << shift + disp32] */
    RM_TLS  /* fs:[index + sym@tpoff + disp] */
} RmKind;

/* The register-or-memory operand of an instruction. */
typedef struct Rm {
    uint8_t kind;
    uint8_t reg; /* register, or base */
    uint8_t index; /* 255: none */
    uint8_t shift;
    int32_t disp;
    uint32_t sym;
} Rm;

#define NOX 255u

/* ------------------------------------------------------------------ */
/* Encoding                                                             */
/* ------------------------------------------------------------------ */

typedef struct Buf {
    uint8_t b[24];
    uint32_t n;
} Buf;

static void put(Buf *b, uint32_t v) { b->b[b->n++] = (uint8_t)(v & 0xFFu); }

static void put32(Buf *b, uint32_t v) {
    put(b, v);
    put(b, v >> 8);
    put(b, v >> 16);
    put(b, v >> 24);
}

#define OP_W 0x100u     /* REX.W */
#define OP_BYTE 0x200u  /* reg is a byte register: SPL..DIL need a REX */
#define OP_BYTEM 0x400u /* the same for a register in rm */

/* [prefix] [REX] [0F] opcode modrm [sib] [disp] [imm]. escape is 0, 0x0F. */
static void op_rm(NirEmit *e, uint32_t prefix, uint32_t flags, uint32_t escape,
                  uint32_t opcode, uint32_t reg, const Rm *m,
                  uint32_t imm_size, uint32_t imm) {
    Buf b;
    uint32_t rex = 0;
    uint32_t reloc_at = 0;
    uint32_t reloc = 0;
    uint32_t i;
    b.n = 0;
    if (m->kind == (uint8_t)RM_TLS) {
        put(&b, 0x64u);
    }
    if (prefix != 0u) {
        put(&b, prefix);
    }
    if ((flags & OP_W) != 0u) {
        rex |= 0x48u;
    }
    if (reg >= 8u) {
        rex |= 0x44u;
    }
    if ((flags & OP_BYTE) != 0u && reg >= 4u) {
        rex |= 0x40u;
    }
    if (m->kind == (uint8_t)RM_REG || m->kind == (uint8_t)RM_MEM) {
        if (m->reg >= 8u) {
            rex |= 0x41u;
        }
        if (m->kind == (uint8_t)RM_REG && (flags & OP_BYTEM) != 0u &&
            m->reg >= 4u) {
            rex |= 0x40u;
        }
    }
    if (m->kind != (uint8_t)RM_REG && m->kind != (uint8_t)RM_SYM &&
        m->index != NOX && m->index >= 8u) {
        rex |= 0x42u;
    }
    if (rex != 0u) {
        put(&b, rex);
    }
    if (escape != 0u) {
        put(&b, escape);
    }
    put(&b, opcode);
    reg = (reg & 7u) << 3;
    switch ((RmKind)m->kind) {
    case RM_REG:
        put(&b, 0xC0u | reg | (m->reg & 7u));
        break;
    case RM_MEM: {
        uint32_t base = m->reg & 7u;
        uint32_t mod = 0x80u;
        if (m->disp == 0 && base != 5u) {
            mod = 0u;
        } else if (m->disp >= -128 && m->disp <= 127) {
            mod = 0x40u;
        }
        if (m->index != NOX) {
            put(&b, mod | reg | 4u);
            put(&b, ((uint32_t)m->shift << 6) | ((m->index & 7u) << 3) | base);
        } else if (base == 4u) {
            put(&b, mod | reg | 4u);
            put(&b, 0x24u);
        } else {
            put(&b, mod | reg | base);
        }
        if (mod == 0x40u) {
            put(&b, (uint32_t)m->disp);
        } else if (mod == 0x80u) {
            put32(&b, (uint32_t)m->disp);
        }
        break;
    }
    case RM_SYM:
        put(&b, reg | 5u);
        reloc_at = b.n;
        reloc = RELOC_PC32;
        put32(&b, 0);
        break;
    case RM_ABS:
    case RM_TLS:
        put(&b, reg | 4u);
        put(&b, m->index == NOX
                    ? 0x25u
                    : ((uint32_t)m->shift << 6) | ((m->index & 7u) << 3) | 5u);
        if (m->kind == (uint8_t)RM_TLS) {
            reloc_at = b.n;
            reloc = RELOC_TPOFF32;
            put32(&b, 0);
        } else {
            put32(&b, (uint32_t)m->disp);
        }
        break;
    }
    for (i = 0; i < imm_size; i++) {
        put(&b, imm >> (8u * i));
    }
    if (reloc != 0u) {
        int64_t addend = m->disp;
        if (reloc == RELOC_TPOFF32 && m->sym < e->a->nsyms) {
            e->a->syms[m->sym].type = (uint8_t)XSYM_TYPE_TLS;
        }
        if (reloc == RELOC_PC32) {
            addend -= (int64_t)(b.n - reloc_at);
        }
        x64_add_reloc(e->a, x64_text_len(e->a) + reloc_at, m->sym, reloc,
                      addend);
    }
    x64_emit_bytes(e->a, b.b, b.n);
}

static Rm rm_reg(uint32_t r) {
    Rm m;
    memset(&m, 0, sizeof(m));
    m.reg = (uint8_t)r;
    m.index = NOX;
    return m;
}

static Rm rm_mem(uint32_t base, int32_t disp) {
    Rm m = rm_reg(base);
    m.kind = (uint8_t)RM_MEM;
    m.disp = disp;
    return m;
}

static Rm rm_sym(uint32_t sym, int32_t disp) {
    Rm m = rm_reg(0);
    m.kind = (uint8_t)RM_SYM;
    m.sym = sym;
    m.disp = disp;
    return m;
}

static Rm rm_tls(uint32_t sym, uint32_t index, int32_t disp) {
    Rm m = rm_reg(0);
    m.kind = (uint8_t)RM_TLS;
    m.sym = sym;
    m.index = (uint8_t)index;
    m.disp = disp;
    return m;
}

static bool is_reg(const Rm *m, uint32_t r) {
    return m->kind == (uint8_t)RM_REG && m->reg == r;
}

static uint32_t wide(bool is64) { return is64 ? OP_W : 0u; }

static void mov_rr(NirEmit *e, bool is64, uint32_t dst, uint32_t src) {
    Rm m = rm_reg(src);
    op_rm(e, 0, wide(is64), 0, 0x8Bu, dst, &m, 0, 0);
}

/* mov dst, rm */
static void mov_load(NirEmit *e, bool is64, uint32_t dst, const Rm *m) {
    op_rm(e, 0, wide(is64), 0, 0x8Bu, dst, m, 0, 0);
}

static void mov_store(NirEmit *e, bool is64, const Rm *m, uint32_t src) {
    op_rm(e, 0, wide(is64), 0, 0x89u, src, m, 0, 0);
}

static void lea(NirEmit *e, bool is64, uint32_t dst, const Rm *m) {
    op_rm(e, 0, wide(is64), 0, 0x8Du, dst, m, 0, 0);
}

/* The low 32 bits of an I32 constant, or all bits of an I64 one. */
static void mov_ri(NirEmit *e, bool is64, uint32_t dst, int64_t imm) {
    Rm m = rm_reg(dst);
    uint64_t v = is64 ? (uint64_t)imm : (uint64_t)(uint32_t)imm;
    if (v == 0u) {
        op_rm(e, 0, 0, 0, 0x31u, dst, &m, 0, 0);
    } else if (v <= UINT32_MAX) {
        x64_mov_ri32(e->a, (XReg)dst, (uint32_t)v);
    } else if (nir_fits_i32(imm)) {
        op_rm(e, 0, OP_W, 0, 0xC7u, 0, &m, 4u, (uint32_t)v);
    } else {
        x64_mov_ri64(e->a, (XReg)dst, v);
    }
}

typedef enum Alu {
    ALU_ADD = 0, ALU_OR = 1, ALU_AND = 4, ALU_SUB = 5, ALU_XOR = 6, ALU_CMP = 7
} Alu;

static void alu_rm(NirEmit *e, Alu op, bool is64, uint32_t dst, const Rm *m) {
    op_rm(e, 0, wide(is64), 0, ((uint32_t)op << 3) | 3u, dst, m, 0, 0);
}

static void alu_imm(NirEmit *e, Alu op, bool is64, const Rm *m, int32_t imm) {
    if (imm >= -128 && imm <= 127) {
        op_rm(e, 0, wide(is64), 0, 0x83u, (uint32_t)op, m, 1u, (uint32_t)imm);
    } else {
        op_rm(e, 0, wide(is64), 0, 0x81u, (uint32_t)op, m, 4u, (uint32_t)imm);
    }
}

/* Short forward jumps inside one operation. */
static size_t jcc_short(NirEmit *e, XCond cc) {
    x64_emit_u8(e->a, (uint8_t)(0x70u | (uint32_t)cc));
    x64_emit_u8(e->a, 0);
    return x64_text_len(e->a);
}

static size_t jmp_short(NirEmit *e) {
    x64_emit_u8(e->a, 0xEBu);
    x64_emit_u8(e->a, 0);
    return x64_text_len(e->a);
}

static void land(NirEmit *e, size_t from) {
    size_t d = x64_text_len(e->a) - from;
    if (d > 127u) {
        nir_emit_fail(e, "short jump out of range in native backend");
    } else if (!e->a->failed) {
        e->a->text[from - 1u] = (uint8_t)d;
    }
}

/* ------------------------------------------------------------------ */
/* Floating point encodings                                             */
/* ------------------------------------------------------------------ */

static uint32_t fp_prefix(bool f64) { return f64 ? 0xF2u : 0xF3u; }

static void movaps(NirEmit *e, uint32_t dst, uint32_t src) {
    Rm m = rm_reg(src);
    if (dst != src) {
        op_rm(e, 0, 0, 0x0Fu, 0x28u, dst, &m, 0, 0);
    }
}

/* Load a scalar; the rest of the register becomes zero. */
static void fp_load(NirEmit *e, bool f64, uint32_t dst, const Rm *m) {
    if (m->kind == (uint8_t)RM_REG) {
        movaps(e, dst, m->reg);
    } else {
        op_rm(e, fp_prefix(f64), 0, 0x0Fu, 0x10u, dst, m, 0, 0);
    }
}

static void fp_store(NirEmit *e, bool f64, const Rm *m, uint32_t src) {
    op_rm(e, fp_prefix(f64), 0, 0x0Fu, 0x11u, src, m, 0, 0);
}

static void fp_op(NirEmit *e, bool f64, uint32_t opcode, uint32_t dst,
                  const Rm *m) {
    op_rm(e, fp_prefix(f64), 0, 0x0Fu, opcode, dst, m, 0, 0);
}

static void ucomis(NirEmit *e, bool f64, uint32_t a, const Rm *m) {
    op_rm(e, f64 ? 0x66u : 0u, 0, 0x0Fu, 0x2Eu, a, m, 0, 0);
}

static void xorps_zero(NirEmit *e, uint32_t r) {
    Rm m = rm_reg(r);
    op_rm(e, 0, 0, 0x0Fu, 0x57u, r, &m, 0, 0);
}

static void movups_load(NirEmit *e, uint32_t dst, const Rm *m) {
    op_rm(e, 0, 0, 0x0Fu, 0x10u, dst, m, 0, 0);
}

static void movups_store(NirEmit *e, const Rm *m, uint32_t src) {
    op_rm(e, 0, 0, 0x0Fu, 0x11u, src, m, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Operands                                                             */
/* ------------------------------------------------------------------ */

static bool ty64(uint8_t ty) {
    return ty == (uint8_t)NT_I64 || ty == (uint8_t)NT_F64;
}

static Rm frame_rm(uint32_t disp) { return rm_mem(XRSP, (int32_t)disp); }

/* The address a rematerializable value stands for. */
static bool remat_rm(const NirEmit *e, const NirIns *r, Rm *m) {
    switch ((NirOp)r->op) {
    case N_OBJ:
        *m = frame_rm(e->f->objs[r->aux].disp);
        m->disp += (int32_t)r->imm;
        return true;
    case N_OUT:
        *m = frame_rm(0);
        m->disp = (int32_t)r->imm;
        return true;
    case N_SYM:
        *m = rm_sym(r->aux, 0);
        return true;
    default:
        return false;
    }
}

static void remat(NirEmit *e, uint32_t dst, NVal v) {
    const NirIns *r = &e->f->ins[v];
    Rm m;
    if (r->op == (uint8_t)N_CONST) {
        mov_ri(e, ty64(r->ty), dst, r->imm);
    } else if (r->op == (uint8_t)N_LABEL) {
        x64_lea_label(e->a, (XReg)dst, r->aux);
    } else if (remat_rm(e, r, &m)) {
        lea(e, true, dst, &m);
    } else {
        nir_emit_fail(e, "invalid rematerialization in native backend");
    }
}

static uint64_t const_bits(const NirIns *r) {
    return ty64(r->ty) ? (uint64_t)r->imm : (uint64_t)(uint32_t)r->imm;
}

static Rm slot_rm(const NirEmit *e, uint32_t slot) {
    return frame_rm(e->slots + 8u * slot);
}

/* A general operand; constants and addresses are built in scratch. */
static Rm rm_of(NirEmit *e, NirLoc l, uint32_t scratch) {
    const NirIns *r;
    switch ((NirLocKind)l.kind) {
    case NL_GPR: case NL_FPR:
        return rm_reg(l.idx);
    case NL_SLOT:
        return slot_rm(e, l.idx);
    case NL_REMAT:
        r = &e->f->ins[l.idx];
        if (r->ty == (uint8_t)NT_F32 || r->ty == (uint8_t)NT_F64) {
            return rm_sym(nir_pool_sym(e, const_bits(r)), 0);
        }
        remat(e, scratch, l.idx);
        return rm_reg(scratch);
    default:
        nir_emit_fail(e, "missing operand location in native backend");
        return rm_reg(scratch);
    }
}

static uint32_t reg_of(NirEmit *e, NirLoc l, uint32_t scratch) {
    if (l.kind == (uint8_t)NL_GPR || l.kind == (uint8_t)NL_FPR) {
        return l.idx;
    }
    if (l.ty == (uint8_t)NT_F32 || l.ty == (uint8_t)NT_F64) {
        Rm m = rm_of(e, l, 0);
        fp_load(e, l.ty == (uint8_t)NT_F64, scratch, &m);
        return scratch;
    }
    if (l.kind == (uint8_t)NL_REMAT) {
        remat(e, scratch, l.idx);
    } else {
        Rm m = rm_of(e, l, 0);
        mov_load(e, true, scratch, &m);
    }
    return scratch;
}

static uint32_t result(NirEmit *e, uint32_t pos) {
    NirLoc l = nir_operand(e, pos, 3u);
    if (l.kind != (uint8_t)NL_GPR && l.kind != (uint8_t)NL_FPR) {
        nir_emit_fail(e, "result without a register in native backend");
        return 0;
    }
    return l.idx;
}

/* Address of a memory operation with operands 0 and 1 and displacement. May
 * use SCRATCH; *used tells whether it did. */
static Rm address(NirEmit *e, const NirIns *in, uint32_t pos, bool *used) {
    NirLoc a = nir_operand(e, pos, 0);
    NirLoc b = nir_operand(e, pos, 1u);
    int64_t disp = in->imm;
    Rm m;
    *used = false;
    if (in->b == 0u) {
        b.kind = (uint8_t)NL_NONE;
    } else if (b.kind == (uint8_t)NL_REMAT &&
               e->f->ins[b.idx].op == (uint8_t)N_CONST) {
        /* An offset beyond 2 GiB cannot pass the bounds check before it. */
        disp += (int64_t)((uint64_t)e->f->ins[b.idx].imm << in->cc);
        b.kind = (uint8_t)NL_NONE;
    } else if (b.kind != (uint8_t)NL_GPR) {
        nir_emit_fail(e, "index without a register in native backend");
    }
    if (a.kind == (uint8_t)NL_GPR) {
        m = rm_mem(a.idx, 0);
    } else if (a.kind == (uint8_t)NL_REMAT) {
        const NirIns *r = &e->f->ins[a.idx];
        if (r->op == (uint8_t)N_CONST && nir_fits_i32(r->imm)) {
            m = rm_reg(0);
            m.kind = (uint8_t)RM_ABS;
            disp += r->imm;
        } else if (!remat_rm(e, r, &m) ||
                   (m.kind == (uint8_t)RM_SYM &&
                    b.kind != (uint8_t)NL_NONE)) {
            remat(e, SCRATCH, a.idx);
            *used = true;
            m = rm_mem(SCRATCH, 0);
        }
    } else {
        nir_emit_fail(e, "address without a register in native backend");
        m = rm_mem(XRSP, 0);
    }
    if (b.kind == (uint8_t)NL_GPR) {
        m.index = (uint8_t)b.idx;
        m.shift = in->cc;
    }
    m.disp = (int32_t)(uint32_t)((uint64_t)(m.disp + disp) & UINT32_MAX);
    return m;
}

/* A plain address: base operand k plus a displacement. */
static Rm base_rm(NirEmit *e, uint32_t pos, uint32_t k, int64_t disp,
                  bool *used) {
    NirIns at;
    NirLoc l = nir_operand(e, pos, k);
    Rm m;
    memset(&at, 0, sizeof(at));
    *used = false;
    if (l.kind == (uint8_t)NL_GPR) {
        return rm_mem(l.idx, (int32_t)disp);
    }
    if (l.kind == (uint8_t)NL_REMAT &&
        remat_rm(e, &e->f->ins[l.idx], &m)) {
        m.disp += (int32_t)disp;
        return m;
    }
    if (l.kind == (uint8_t)NL_REMAT && !*used) {
        remat(e, SCRATCH, l.idx);
        *used = true;
        return rm_mem(SCRATCH, (int32_t)disp);
    }
    nir_emit_fail(e, "address without a register in native backend");
    return rm_mem(XRSP, 0);
}

/* ------------------------------------------------------------------ */
/* Moves                                                                */
/* ------------------------------------------------------------------ */

static void x64_move(NirEmit *e, NirLoc dst, NirLoc src) {
    bool is64 = ty64(src.ty);
    Rm d;
    Rm s;
    if (dst.kind == src.kind && dst.idx == src.idx) {
        return;
    }
    if (dst.kind == (uint8_t)NL_GPR) {
        if (src.kind == (uint8_t)NL_GPR) {
            mov_rr(e, is64, dst.idx, src.idx);
        } else if (src.kind == (uint8_t)NL_REMAT) {
            remat(e, dst.idx, src.idx);
        } else if (src.kind == (uint8_t)NL_IN) {
            s = frame_rm(e->incoming + src.idx);
            mov_load(e, is64, dst.idx, &s);
        } else if (src.kind == (uint8_t)NL_SLOT) {
            s = slot_rm(e, src.idx);
            mov_load(e, is64, dst.idx, &s);
        } else if (src.kind == (uint8_t)NL_FPR) {
            /* An integer from a spill slot that waited in XTEMP. */
            d = rm_reg(dst.idx);
            op_rm(e, 0x66u, OP_W, 0x0Fu, 0x7Eu, src.idx, &d, 0, 0);
        } else {
            nir_emit_fail(e, "invalid move in native backend");
        }
        return;
    }
    if (dst.kind == (uint8_t)NL_FPR) {
        bool f64 = src.ty != (uint8_t)NT_F32;
        if (src.kind == (uint8_t)NL_REMAT &&
            const_bits(&e->f->ins[src.idx]) == 0u) {
            xorps_zero(e, dst.idx);
            return;
        }
        s = src.kind == (uint8_t)NL_IN
                ? frame_rm(e->incoming + src.idx)
                : rm_of(e, src, SCRATCH);
        fp_load(e, f64, dst.idx, &s);
        return;
    }
    if (dst.kind != (uint8_t)NL_SLOT && dst.kind != (uint8_t)NL_OUT) {
        nir_emit_fail(e, "invalid move in native backend");
        return;
    }
    d = dst.kind == (uint8_t)NL_SLOT ? slot_rm(e, dst.idx)
                                     : frame_rm(dst.idx);
    switch ((NirLocKind)src.kind) {
    case NL_GPR:
        mov_store(e, true, &d, src.idx);
        break;
    case NL_FPR:
        fp_store(e, true, &d, src.idx);
        break;
    case NL_REMAT: {
        const NirIns *r = &e->f->ins[src.idx];
        if (r->op == (uint8_t)N_CONST &&
            nir_fits_i32((int64_t)const_bits(r))) {
            op_rm(e, 0, OP_W, 0, 0xC7u, 0, &d, 4u, (uint32_t)const_bits(r));
        } else if (r->op == (uint8_t)N_CONST) {
            mov_ri(e, true, SCRATCH, (int64_t)const_bits(r));
            mov_store(e, true, &d, SCRATCH);
        } else {
            remat(e, SCRATCH, src.idx);
            mov_store(e, true, &d, SCRATCH);
        }
        break;
    }
    case NL_SLOT:
    case NL_IN:
        /* An incoming I32 may carry garbage above its low half. */
        s = src.kind == (uint8_t)NL_SLOT ? slot_rm(e, src.idx)
                                         : frame_rm(e->incoming + src.idx);
        fp_load(e, src.kind == (uint8_t)NL_SLOT || is64, XSCRATCH, &s);
        fp_store(e, true, &d, XSCRATCH);
        break;
    default:
        nir_emit_fail(e, "invalid move in native backend");
        break;
    }
}

static NirLoc x64_temp(NirLoc like) {
    NirLoc t = like;
    if (like.kind == (uint8_t)NL_GPR) {
        t.idx = SCRATCH;
    } else {
        t.kind = (uint8_t)NL_FPR;
        t.idx = XTEMP;
    }
    return t;
}

/* ------------------------------------------------------------------ */
/* Integer operations                                                   */
/* ------------------------------------------------------------------ */

static void load_int(NirEmit *e, bool is64, uint32_t dst, NirLoc l) {
    if (l.kind == (uint8_t)NL_REMAT) {
        remat(e, dst, l.idx);
    } else {
        Rm m = rm_of(e, l, SCRATCH);
        if (!is_reg(&m, dst)) {
            mov_load(e, is64, dst, &m);
        }
    }
}

static bool commutes(NirOp op) {
    return op == N_ADD || op == N_MUL || op == N_AND || op == N_OR ||
           op == N_XOR || op == N_ADDO || op == N_MULO || op == N_FADD ||
           op == N_FMUL;
}

static void alu_op(NirEmit *e, NirOp op, bool is64, uint32_t dst,
                   const Rm *m) {
    switch (op) {
    case N_ADD: case N_ADDO: alu_rm(e, ALU_ADD, is64, dst, m); break;
    case N_SUB: case N_SUBO: alu_rm(e, ALU_SUB, is64, dst, m); break;
    case N_AND: alu_rm(e, ALU_AND, is64, dst, m); break;
    case N_OR: alu_rm(e, ALU_OR, is64, dst, m); break;
    case N_XOR: alu_rm(e, ALU_XOR, is64, dst, m); break;
    default: op_rm(e, 0, wide(is64), 0x0Fu, 0xAFu, dst, m, 0, 0); break;
    }
}

static void binary(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirOp op = (NirOp)in->op;
    bool is64 = in->ty == (uint8_t)NT_I64;
    uint32_t dst = result(e, pos);
    NirLoc a = nir_operand(e, pos, 0);
    NirLoc b = nir_operand(e, pos, 1u);
    Rm m;
    if (in->b == 0u && !nir_fits_i32(in->imm)) {
        if (op == N_AND && in->imm == (int64_t)UINT32_MAX) {
            m = rm_of(e, a, SCRATCH);
            mov_load(e, false, dst, &m);
            return;
        }
        mov_ri(e, true, SCRATCH, in->imm);
        load_int(e, is64, dst, a);
        m = rm_reg(SCRATCH);
        alu_op(e, op, is64, dst, &m);
        return;
    }
    if (in->b == 0u) {
        int32_t imm = (int32_t)in->imm;
        if (op == N_MUL || op == N_MULO) {
            m = rm_of(e, a, SCRATCH);
            if (op == N_MUL && m.kind == (uint8_t)RM_REG &&
                (imm == 3 || imm == 5 || imm == 9)) {
                Rm s = rm_mem(m.reg, 0);
                s.index = m.reg;
                s.shift = imm == 3 ? 1u : (imm == 5 ? 2u : 3u);
                lea(e, is64, dst, &s);
                return;
            }
            if (imm >= -128 && imm <= 127) {
                op_rm(e, 0, wide(is64), 0, 0x6Bu, dst, &m, 1u, (uint32_t)imm);
            } else {
                op_rm(e, 0, wide(is64), 0, 0x69u, dst, &m, 4u, (uint32_t)imm);
            }
            return;
        }
        if (a.kind == (uint8_t)NL_GPR && a.idx != dst &&
            (op == N_ADD || (op == N_SUB && imm != INT32_MIN))) {
            m = rm_mem(a.idx, op == N_ADD ? imm : -imm);
            lea(e, is64, dst, &m);
            return;
        }
        if (op == N_AND && imm == 0xFF) {
            m = rm_of(e, a, SCRATCH);
            op_rm(e, 0, OP_BYTEM, 0x0Fu, 0xB6u, dst, &m, 0, 0);
            return;
        }
        load_int(e, is64, dst, a);
        m = rm_reg(dst);
        alu_imm(e,
                op == N_ADD || op == N_ADDO   ? ALU_ADD
                : op == N_SUB || op == N_SUBO ? ALU_SUB
                : op == N_AND                 ? ALU_AND
                : op == N_OR                  ? ALU_OR
                                              : ALU_XOR,
                is64 && !(op == N_AND && imm >= 0), &m, imm);
        return;
    }
    if (commutes(op) && b.kind == (uint8_t)NL_GPR && b.idx == dst) {
        NirLoc t = a;
        a = b;
        b = t;
    }
    if (op == N_ADD && a.kind == (uint8_t)NL_GPR &&
        b.kind == (uint8_t)NL_GPR && a.idx != dst) {
        m = rm_mem(a.idx, 0);
        m.index = (uint8_t)b.idx;
        lea(e, is64, dst, &m);
        return;
    }
    if (b.kind == (uint8_t)NL_GPR && b.idx == dst && a.idx != dst) {
        nir_emit_fail(e, "result overwrites an operand in native backend");
        return;
    }
    m = rm_of(e, b, SCRATCH);
    load_int(e, is64, dst, a);
    alu_op(e, op, is64, dst, &m);
}

static void shift(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->ty == (uint8_t)NT_I64;
    uint32_t dst = result(e, pos);
    NirLoc a = nir_operand(e, pos, 0);
    uint32_t ext = in->op == (uint8_t)N_SHL   ? 4u
                   : in->op == (uint8_t)N_SHR ? 5u
                                              : 7u;
    Rm m;
    if (in->b == 0u) {
        uint32_t n = (uint32_t)in->imm & (is64 ? 63u : 31u);
        if (ext == 4u && n == 1u && a.kind == (uint8_t)NL_GPR &&
            a.idx != dst) {
            m = rm_mem(a.idx, 0);
            m.index = (uint8_t)a.idx;
            lea(e, is64, dst, &m);
            return;
        }
        load_int(e, is64, dst, a);
        m = rm_reg(dst);
        if (n != 0u) {
            op_rm(e, 0, wide(is64), 0, 0xC1u, ext, &m, 1u, n);
        }
        return;
    }
    x64_move(e,
             (NirLoc){ (uint8_t)NL_GPR, (uint8_t)NT_I64, 0, (uint32_t)XRCX },
             nir_operand(e, pos, 1u));
    load_int(e, is64, dst, a);
    m = rm_reg(dst);
    op_rm(e, 0, wide(is64), 0, 0xD3u, ext, &m, 0, 0);
}

static void to_rax(NirEmit *e, NirLoc l) {
    NirLoc rax = l;
    rax.kind = (uint8_t)NL_GPR;
    rax.idx = (uint32_t)XRAX;
    x64_move(e, rax, l);
}

static void divide(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->ty == (uint8_t)NT_I64;
    bool is_signed = in->op == (uint8_t)N_SDIV || in->op == (uint8_t)N_SMOD;
    Rm d;
    to_rax(e, nir_operand(e, pos, 0));
    d = rm_of(e, nir_operand(e, pos, 1u), SCRATCH);
    if (!is_signed) {
        mov_ri(e, false, XRDX, 0);
    } else if (is64) {
        x64_cqo(e->a);
    } else {
        x64_cdq(e->a);
    }
    op_rm(e, 0, wide(is64), 0, 0xF7u, is_signed ? 7u : 6u, &d, 0, 0);
}

/* Set the flags for a cc b (or a cc imm). */
static void compare(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->size == 8u;
    NirLoc a = nir_operand(e, pos, 0);
    NirLoc b = nir_operand(e, pos, 1u);
    Rm m;
    if (in->b == 0u && nir_fits_i32(in->imm)) {
        m = rm_of(e, a, SCRATCH);
        if (in->imm == 0 && m.kind == (uint8_t)RM_REG) {
            op_rm(e, 0, wide(is64), 0, 0x85u, m.reg, &m, 0, 0);
        } else {
            alu_imm(e, ALU_CMP, is64, &m, (int32_t)in->imm);
        }
        return;
    }
    if (in->b == 0u) {
        mov_ri(e, true, SCRATCH, in->imm);
        m = rm_of(e, a, SCRATCH);
        op_rm(e, 0, wide(is64), 0, 0x39u, SCRATCH, &m, 0, 0);
        return;
    }
    if (a.kind == (uint8_t)NL_GPR) {
        m = rm_of(e, b, SCRATCH);
        alu_rm(e, ALU_CMP, is64, a.idx, &m);
    } else if (b.kind == (uint8_t)NL_GPR && a.kind == (uint8_t)NL_SLOT) {
        m = rm_of(e, a, SCRATCH);
        op_rm(e, 0, wide(is64), 0, 0x39u, b.idx, &m, 0, 0);
    } else if (b.kind == (uint8_t)NL_REMAT) {
        uint32_t r = reg_of(e, b, SCRATCH);
        m = rm_of(e, a, SCRATCH);
        if (a.kind == (uint8_t)NL_REMAT) {
            nir_emit_fail(e, "comparison of constants in native backend");
        }
        op_rm(e, 0, wide(is64), 0, 0x39u, r, &m, 0, 0);
    } else {
        uint32_t r = reg_of(e, a, SCRATCH);
        m = rm_of(e, b, SCRATCH);
        alu_rm(e, ALU_CMP, is64, r, &m);
    }
}

static void setcc_reg(NirEmit *e, XCond cc, uint32_t dst) {
    Rm m = rm_reg(dst);
    op_rm(e, 0, OP_BYTEM, 0x0Fu, 0x90u | (uint32_t)cc, 0, &m, 0, 0);
}

static void widen_byte(NirEmit *e, uint32_t dst) {
    Rm m = rm_reg(dst);
    op_rm(e, 0, OP_BYTEM, 0x0Fu, 0xB6u, dst, &m, 0, 0);
}

static void setcc(NirEmit *e, const NirIns *in, uint32_t pos) {
    uint32_t dst = result(e, pos);
    NirLoc a = nir_operand(e, pos, 0);
    NirLoc b = nir_operand(e, pos, 1u);
    bool reads = (a.kind == (uint8_t)NL_GPR && a.idx == dst) ||
                 (in->b != 0u && b.kind == (uint8_t)NL_GPR && b.idx == dst);
    if (!reads) {
        mov_ri(e, false, dst, 0);
    }
    compare(e, in, pos);
    setcc_reg(e, (XCond)in->cc, dst);
    if (reads) {
        widen_byte(e, dst);
    }
}

static void check_div_overflow(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool is64 = in->size == 8u;
    Rm m = rm_of(e, nir_operand(e, pos, 1u), SCRATCH);
    size_t skip;
    alu_imm(e, ALU_CMP, is64, &m, -1);
    skip = jcc_short(e, XCC_JNE);
    if (is64) {
        NirLoc a = nir_operand(e, pos, 0);
        if (a.kind == (uint8_t)NL_REMAT) {
            /* Only the minimum gets here, see nir_simplify. */
            x64_jmp_label(e->a, nir_stub_label(e, in->aux, in->loc));
            land(e, skip);
            return;
        }
        mov_ri(e, true, SCRATCH, INT64_MIN);
        m = rm_of(e, a, SCRATCH);
        op_rm(e, 0, OP_W, 0, 0x39u, SCRATCH, &m, 0, 0);
    } else {
        m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
        alu_imm(e, ALU_CMP, false, &m, INT32_MIN);
    }
    x64_jcc_label(e->a, XCC_JE, nir_stub_label(e, in->aux, in->loc));
    land(e, skip);
}

/* ------------------------------------------------------------------ */
/* Floating point operations                                            */
/* ------------------------------------------------------------------ */

static void fp_binary(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool f64 = in->ty == (uint8_t)NT_F64;
    uint32_t dst = result(e, pos);
    NirLoc a = nir_operand(e, pos, 0);
    NirLoc b = nir_operand(e, pos, 1u);
    uint32_t opcode = in->op == (uint8_t)N_FADD   ? 0x58u
                      : in->op == (uint8_t)N_FSUB ? 0x5Cu
                      : in->op == (uint8_t)N_FMUL ? 0x59u
                                                  : 0x5Eu;
    Rm m;
    if (commutes((NirOp)in->op) && b.kind == (uint8_t)NL_FPR &&
        b.idx == dst) {
        NirLoc t = a;
        a = b;
        b = t;
    }
    if (b.kind == (uint8_t)NL_FPR && b.idx == dst && a.idx != dst) {
        nir_emit_fail(e, "result overwrites an operand in native backend");
        return;
    }
    m = rm_of(e, a, SCRATCH);
    fp_load(e, f64, dst, &m);
    m = rm_of(e, b, SCRATCH);
    fp_op(e, f64, opcode, dst, &m);
}

/* Compare so that one or two conditions decide it; false when unordered,
 * except for !=. */
static void fp_compare(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool f64 = in->size == 8u;
    NirLoc a = nir_operand(e, pos, 0);
    NirLoc b = nir_operand(e, pos, 1u);
    uint32_t r;
    Rm m;
    if (in->cc == (uint8_t)XCC_JB || in->cc == (uint8_t)XCC_JBE) {
        NirLoc t = a;
        a = b;
        b = t;
    }
    r = reg_of(e, a, XSCRATCH);
    m = rm_of(e, b, SCRATCH);
    ucomis(e, f64, r, &m);
}

static void fp_setcc(NirEmit *e, const NirIns *in, uint32_t pos) {
    uint32_t dst = result(e, pos);
    fp_compare(e, in, pos);
    if (in->cc == (uint8_t)XCC_JE || in->cc == (uint8_t)XCC_JNE) {
        bool eq = in->cc == (uint8_t)XCC_JE;
        Rm m = rm_reg(SCRATCH);
        setcc_reg(e, eq ? XCC_JNP : XCC_JP, dst);
        setcc_reg(e, eq ? XCC_JE : XCC_JNE, SCRATCH);
        alu_rm(e, eq ? ALU_AND : ALU_OR, false, dst, &m);
    } else {
        bool strict = in->cc == (uint8_t)XCC_JB || in->cc == (uint8_t)XCC_JA;
        setcc_reg(e, strict ? XCC_JA : XCC_JAE, dst);
    }
    widen_byte(e, dst);
}

static void load_bits(NirEmit *e, uint32_t dst, bool f64, uint64_t bits) {
    Rm m = rm_sym(nir_pool_sym(e, bits), 0);
    fp_load(e, f64, dst, &m);
}

static void canonical_nan(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool f64 = in->ty == (uint8_t)NT_F64;
    uint32_t dst = result(e, pos);
    Rm m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
    size_t ok;
    fp_load(e, f64, dst, &m);
    m = rm_reg(dst);
    ucomis(e, f64, dst, &m);
    ok = jcc_short(e, XCC_JNP);
    load_bits(e, dst, f64,
              f64 ? UINT64_C(0x7FF8000000000000) : UINT64_C(0x7FC00000));
    land(e, ok);
}

static void negate_fp(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool f64 = in->ty == (uint8_t)NT_F64;
    uint32_t dst = result(e, pos);
    Rm m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
    Rm mask = rm_reg(XSCRATCH);
    load_bits(e, XSCRATCH, f64,
              f64 ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000));
    fp_load(e, f64, dst, &m);
    op_rm(e, 0, 0, 0x0Fu, 0x57u, dst, &mask, 0, 0);
}

static void int_to_fp(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool f64 = in->ty == (uint8_t)NT_F64;
    uint32_t dst = result(e, pos);
    Rm m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
    if (in->op == (uint8_t)N_UTOF) {
        /* Halve large values, keeping the lost bit for the rounding. */
        Rm s = rm_reg(SCRATCH);
        Rm d = rm_reg(dst);
        size_t big;
        size_t done;
        size_t even;
        if (!is_reg(&m, SCRATCH)) {
            mov_load(e, true, SCRATCH, &m);
        }
        xorps_zero(e, dst);
        op_rm(e, 0, OP_W, 0, 0x85u, SCRATCH, &s, 0, 0);
        big = jcc_short(e, XCC_JL);
        op_rm(e, fp_prefix(f64), OP_W, 0x0Fu, 0x2Au, dst, &s, 0, 0);
        done = jmp_short(e);
        land(e, big);
        op_rm(e, 0, OP_W, 0, 0xD1u, 5u, &s, 0, 0);
        even = jcc_short(e, XCC_JAE);
        alu_imm(e, ALU_OR, true, &s, 1);
        land(e, even);
        op_rm(e, fp_prefix(f64), OP_W, 0x0Fu, 0x2Au, dst, &s, 0, 0);
        fp_op(e, f64, 0x58u, dst, &d);
        land(e, done);
        return;
    }
    xorps_zero(e, dst);
    op_rm(e, fp_prefix(f64), OP_W, 0x0Fu, 0x2Au, dst, &m, 0, 0);
}

/* Saturating conversion of an F64; NaN gives zero. */
static void fp_to_int(NirEmit *e, const NirIns *in, uint32_t pos) {
    TypeKind k = (TypeKind)in->aux;
    uint32_t dst = result(e, pos);
    uint32_t x = reg_of(e, nir_operand(e, pos, 0), XSCRATCH);
    Rm xm = rm_reg(x);
    Rm sm = rm_reg(XSCRATCH);
    Rm c;
    size_t j;
    if (k == TY_I32 || k == TY_U32) {
        /* Both bounds are exact doubles. A NaN ends up as the lower or upper
         * bound here and is replaced below. */
        bool is_u = k == TY_U32;
        if (x == XSCRATCH) {
            movaps(e, XTEMP, x);
            x = XTEMP;
            xm = rm_reg(x);
        }
        load_bits(e, XSCRATCH, true,
                  is_u ? UINT64_C(0x41EFFFFFFFE00000)
                       : UINT64_C(0x41DFFFFFFFC00000));
        op_rm(e, 0xF2u, 0, 0x0Fu, 0x5Du, XSCRATCH, &xm, 0, 0); /* minsd */
        c = rm_sym(nir_pool_sym(e, is_u ? 0u : UINT64_C(0xC1E0000000000000)),
                   0);
        op_rm(e, 0xF2u, 0, 0x0Fu, 0x5Fu, XSCRATCH, &c, 0, 0); /* maxsd */
        op_rm(e, 0xF2u, OP_W, 0x0Fu, 0x2Cu, dst, &sm, 0, 0);
        if (!is_u) {
            Rm d = rm_reg(dst);
            mov_load(e, false, dst, &d);
        }
        ucomis(e, true, x, &xm);
        j = jcc_short(e, XCC_JNP);
        mov_ri(e, false, dst, 0);
        land(e, j);
        return;
    }
    if (k == TY_I64) {
        op_rm(e, 0xF2u, OP_W, 0x0Fu, 0x2Cu, dst, &xm, 0, 0);
        c = rm_sym(nir_pool_sym(e, UINT64_C(0x43E0000000000000)), 0);
        ucomis(e, true, x, &c);
        j = jcc_short(e, XCC_JB);
        mov_ri(e, true, dst, INT64_MAX);
        land(e, j);
        ucomis(e, true, x, &xm);
        j = jcc_short(e, XCC_JNP);
        mov_ri(e, false, dst, 0);
        land(e, j);
        return;
    }
    {
        Rm d = rm_reg(dst);
        Rm s = rm_reg(SCRATCH);
        size_t big;
        size_t huge;
        size_t end1;
        size_t end2;
        size_t end3;
        c = rm_sym(nir_pool_sym(e, UINT64_C(0x43E0000000000000)), 0);
        ucomis(e, true, x, &c);
        j = jcc_short(e, XCC_JP); /* NaN */
        big = jcc_short(e, XCC_JAE);
        op_rm(e, 0xF2u, OP_W, 0x0Fu, 0x2Cu, dst, &xm, 0, 0);
        op_rm(e, 0, OP_W, 0, 0x85u, dst, &d, 0, 0);
        end1 = jcc_short(e, XCC_JGE);
        land(e, j);
        mov_ri(e, false, dst, 0);
        end2 = jmp_short(e);
        land(e, big);
        c = rm_sym(nir_pool_sym(e, UINT64_C(0x43F0000000000000)), 0);
        ucomis(e, true, x, &c);
        huge = jcc_short(e, XCC_JAE);
        movaps(e, XSCRATCH, x);
        c = rm_sym(nir_pool_sym(e, UINT64_C(0x43E0000000000000)), 0);
        fp_op(e, true, 0x5Cu, XSCRATCH, &c);
        op_rm(e, 0xF2u, OP_W, 0x0Fu, 0x2Cu, dst, &sm, 0, 0);
        mov_ri(e, true, SCRATCH, INT64_MIN);
        alu_rm(e, ALU_XOR, true, dst, &s);
        end3 = jmp_short(e);
        land(e, huge);
        mov_ri(e, true, dst, -1);
        land(e, end1);
        land(e, end2);
        land(e, end3);
    }
}

static void bitcast(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool to_fp = in->ty == (uint8_t)NT_F32 || in->ty == (uint8_t)NT_F64;
    bool is64 = ty64(in->ty);
    uint32_t dst = result(e, pos);
    NirLoc a = nir_operand(e, pos, 0);
    Rm m = rm_of(e, a, SCRATCH);
    if (m.kind != (uint8_t)RM_REG) {
        if (to_fp) {
            fp_load(e, is64, dst, &m);
        } else {
            mov_load(e, is64, dst, &m);
        }
    } else if (to_fp) {
        op_rm(e, 0x66u, wide(is64), 0x0Fu, 0x6Eu, dst, &m, 0, 0);
    } else {
        Rm d = rm_reg(dst);
        op_rm(e, 0x66u, wide(is64), 0x0Fu, 0x7Eu, m.reg, &d, 0, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Memory                                                               */
/* ------------------------------------------------------------------ */

static void load_mem(NirEmit *e, const NirIns *in, uint32_t dst, const Rm *m) {
    if (in->ty == (uint8_t)NT_F32 || in->ty == (uint8_t)NT_F64) {
        fp_load(e, in->size == 8u, dst, m);
    } else if (in->size == 1u) {
        op_rm(e, 0, 0, 0x0Fu, 0xB6u, dst, m, 0, 0);
    } else {
        mov_load(e, in->size == 8u, dst, m);
    }
}

static void store_mem(NirEmit *e, const NirIns *in, uint32_t pos, const Rm *m,
                      bool scratch_used) {
    NirLoc c = nir_operand(e, pos, 2u);
    bool constant = in->c == 0u;
    int64_t imm = (int64_t)(int32_t)in->aux;
    uint32_t r;
    if (constant && in->op == (uint8_t)N_TLSSTORE) {
        imm = in->imm; /* aux is the symbol */
    }
    if (!constant && c.kind == (uint8_t)NL_REMAT &&
        e->f->ins[c.idx].op == (uint8_t)N_CONST) {
        imm = e->f->ins[c.idx].imm;
        constant = in->size != 8u ||
                   nir_fits_i32((int64_t)const_bits(&e->f->ins[c.idx])) ||
                   (ty64(e->f->ins[c.idx].ty) && nir_fits_i32(imm));
    }
    if (constant) {
        if (in->size == 1u) {
            op_rm(e, 0, 0, 0, 0xC6u, 0, m, 1u, (uint32_t)imm);
        } else {
            op_rm(e, 0, wide(in->size == 8u), 0, 0xC7u, 0, m, 4u,
                  (uint32_t)imm);
        }
        return;
    }
    if (c.kind == (uint8_t)NL_FPR) {
        fp_store(e, in->size == 8u, m, c.idx);
        return;
    }
    if (c.kind == (uint8_t)NL_GPR) {
        r = c.idx;
    } else {
        if (scratch_used) {
            nir_emit_fail(e, "out of scratch registers in native backend");
        }
        if (c.kind == (uint8_t)NL_REMAT &&
            e->f->ins[c.idx].op == (uint8_t)N_CONST) {
            mov_ri(e, true, SCRATCH, (int64_t)const_bits(&e->f->ins[c.idx]));
        } else {
            (void)reg_of(e, c, SCRATCH);
        }
        r = SCRATCH;
    }
    if (in->size == 1u) {
        op_rm(e, 0, OP_BYTE, 0, 0x88u, r, m, 0, 0);
    } else {
        mov_store(e, in->size == 8u, m, r);
    }
}

static Rm advance_rm(const Rm *m, uint32_t by) {
    Rm r = *m;
    r.disp += (int32_t)by;
    return r;
}

static void copy_block(NirEmit *e, const NirIns *in, uint32_t pos) {
    int64_t dd = (int64_t)(int32_t)(uint32_t)((uint64_t)in->imm & UINT32_MAX);
    int64_t sd = (int64_t)(int32_t)(uint32_t)((uint64_t)in->imm >> 32);
    uint32_t n = in->aux;
    uint32_t at = 0;
    bool u1;
    bool u2;
    Rm d = base_rm(e, pos, 0, dd, &u1);
    Rm s = base_rm(e, pos, 1u, sd, &u2);
    if (u1 || u2) {
        nir_emit_fail(e, "block copy through a constant address");
        return;
    }
    while (n - at >= 16u || (at > 0u && n > 16u && n - at > 8u)) {
        /* The last step may overlap the one before. */
        Rm a;
        Rm b;
        if (n - at < 16u) {
            at = n - 16u;
        }
        a = advance_rm(&d, at);
        b = advance_rm(&s, at);
        movups_load(e, XSCRATCH, &b);
        movups_store(e, &a, XSCRATCH);
        at += 16u;
    }
    while (at < n) {
        uint32_t step = n - at >= 8u ? 8u : (n - at >= 4u ? 4u : 1u);
        Rm a = advance_rm(&d, at);
        Rm b = advance_rm(&s, at);
        if (step == 1u) {
            op_rm(e, 0, 0, 0x0Fu, 0xB6u, SCRATCH, &b, 0, 0);
            op_rm(e, 0, OP_BYTE, 0, 0x88u, SCRATCH, &a, 0, 0);
        } else {
            mov_load(e, step == 8u, SCRATCH, &b);
            mov_store(e, step == 8u, &a, SCRATCH);
        }
        at += step;
    }
}

static void zero_block(NirEmit *e, const NirIns *in, uint32_t pos) {
    uint32_t n = in->aux;
    uint32_t at = 0;
    bool used;
    Rm d = base_rm(e, pos, 0, in->imm, &used);
    if (n >= 16u) {
        xorps_zero(e, XSCRATCH);
    }
    while (n - at >= 16u || (at > 0u && n > 16u && n - at > 8u)) {
        Rm a;
        if (n - at < 16u) {
            at = n - 16u;
        }
        a = advance_rm(&d, at);
        movups_store(e, &a, XSCRATCH);
        at += 16u;
    }
    while (at < n) {
        uint32_t step = n - at >= 8u ? 8u : (n - at >= 4u ? 4u : 1u);
        Rm a = advance_rm(&d, at);
        if (step == 1u) {
            op_rm(e, 0, 0, 0, 0xC6u, 0, &a, 1u, 0);
        } else {
            op_rm(e, 0, wide(step == 8u), 0, 0xC7u, 0, &a, 4u, 0);
        }
        at += step;
    }
}

static void atomic(NirEmit *e, const NirIns *in, uint32_t pos) {
    bool used;
    bool is64 = in->size == 8u;
    Rm m = base_rm(e, pos, 0, in->imm, &used);
    NirLoc c = nir_operand(e, pos, 2u);
    uint32_t r;
    switch ((NirOp)in->op) {
    case N_ALOAD:
        load_mem(e, in, result(e, pos), &m);
        return;
    case N_ASTORE:
        if (used) {
            nir_emit_fail(e, "atomic store through a constant address");
        }
        if (in->cc == 4u) {
            /* Sequentially consistent: XCHG is a full barrier. */
            r = reg_of(e, c, SCRATCH);
            if (r != SCRATCH) {
                mov_rr(e, true, SCRATCH, r);
            }
            op_rm(e, 0, in->size == 1u ? OP_BYTE : wide(is64), 0,
                  in->size == 1u ? 0x86u : 0x87u, SCRATCH, &m, 0, 0);
        } else {
            store_mem(e, in, pos, &m, used);
        }
        return;
    case N_AADD:
        r = result(e, pos);
        load_int(e, is64, r, c);
        op_rm(e, 0xF0u, wide(is64), 0x0Fu, 0xC1u, r, &m, 0, 0);
        return;
    default: /* N_ACAS */
        to_rax(e, nir_operand(e, pos, 1u));
        r = reg_of(e, c, SCRATCH);
        op_rm(e, 0xF0u, wide(is64), 0x0Fu, 0xB1u, r, &m, 0, 0);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Frames, calls, control flow                                          */
/* ------------------------------------------------------------------ */

static const uint8_t save_order[] = { XRBX, XRBP, XR12, XR13, XR14, XR15 };

static void x64_prologue(NirEmit *e) {
    const NirTarget *t = e->f->m->target;
    uint32_t pushed = 0;
    uint32_t i;
    uint32_t size;
    Rm sp = rm_reg(XRSP);
    e->save_gpr = e->f->used_gpr & t->gpr_callee;
    for (i = 0; i < sizeof(save_order); i++) {
        if ((e->save_gpr >> save_order[i] & 1u) != 0u) {
            x64_push(e->a, (XReg)save_order[i]);
            pushed += 8u;
        }
    }
    size = (e->frame + 7u) / 8u * 8u;
    if (e->f->has_call && (size + pushed + 8u) % 16u != 0u) {
        size += 8u;
    }
    e->frame = size;
    e->incoming = size + pushed + 8u;
    if (size >= 4096u) {
        /* Touch every page so that a guard page is never skipped. */
        uint32_t pages = size / 4096u;
        Rm at = rm_mem(XRSP, 0);
        if (pages <= 4u) {
            for (i = 0; i < pages; i++) {
                alu_imm(e, ALU_SUB, true, &sp, 4096);
                alu_imm(e, ALU_OR, false, &at, 0);
            }
        } else {
            Rm c = rm_reg(SCRATCH);
            size_t loop;
            size_t back;
            mov_ri(e, false, SCRATCH, pages);
            loop = x64_text_len(e->a);
            alu_imm(e, ALU_SUB, true, &sp, 4096);
            alu_imm(e, ALU_OR, false, &at, 0);
            alu_imm(e, ALU_SUB, false, &c, 1);
            back = jcc_short(e, XCC_JNE);
            if (!e->a->failed) {
                e->a->text[back - 1u] = (uint8_t)(0u - (back - loop));
            }
        }
        size %= 4096u;
    }
    if (size > 0u) {
        alu_imm(e, ALU_SUB, true, &sp, (int32_t)size);
    }
}

static void epilogue(NirEmit *e) {
    Rm sp = rm_reg(XRSP);
    uint32_t i;
    if (e->frame > 0u) {
        alu_imm(e, ALU_ADD, true, &sp, (int32_t)e->frame);
    }
    for (i = (uint32_t)sizeof(save_order); i > 0u; i--) {
        if ((e->save_gpr >> save_order[i - 1u] & 1u) != 0u) {
            x64_pop(e->a, (XReg)save_order[i - 1u]);
        }
    }
    x64_ret(e->a);
}

/* Cold variant for trap stubs: finds the activation through rt_call_depth. */
static void stub_location(NirEmit *e, uint32_t line, uint32_t col) {
    uint32_t frames = nir_rt_sym(e->f->m, NRT_rt_frames);
    Rm m = rm_tls(nir_rt_sym(e->f->m, NRT_rt_call_depth), NOX, 0);
    Rm rax = rm_reg(XRAX);
    mov_load(e, false, XRAX, &m);
    op_rm(e, 0, 0, 0, 0xC1u, 4u, &rax, 1u, RT_FRAME_SHIFT);
    m = rm_tls(frames, XRAX, (int32_t)offsetof(RtTrapFrame, line) - 32);
    op_rm(e, 0, 0, 0, 0xC7u, 0, &m, 4u, line);
    m = rm_tls(frames, XRAX, (int32_t)offsetof(RtTrapFrame, col) - 32);
    op_rm(e, 0, 0, 0, 0xC7u, 0, &m, 4u, col);
}

static void set_location(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirLoc at = nir_operand(e, pos, 0);
    Rm m = rm_tls(nir_rt_sym(e->f->m, NRT_rt_frames), at.idx,
                  (int32_t)offsetof(RtTrapFrame, line));
    if (offsetof(RtTrapFrame, col) != offsetof(RtTrapFrame, line) + 4u) {
        nir_emit_fail(e, "unexpected trap frame layout in native backend");
    }
    mov_ri(e, true, SCRATCH,
           (int64_t)(((uint64_t)in->imm << 32) | (uint64_t)in->aux));
    mov_store(e, true, &m, SCRATCH);
}

static void enter_frame(NirEmit *e, const NirIns *in, uint32_t pos) {
    const NirModule *mod = e->f->m;
    uint32_t frames = nir_rt_sym(mod, NRT_rt_frames);
    Rm depth = rm_tls(nir_rt_sym(mod, NRT_rt_call_depth), NOX, 0);
    uint32_t r = nir_operand(e, pos, 3).idx;
    Rm at = rm_reg(r);
    Rm m;
    mov_load(e, false, r, &depth);
    alu_imm(e, ALU_CMP, false, &at, (int32_t)RT_MAX_FRAMES);
    x64_jcc_label(e->a, XCC_JAE,
                  nir_stub_label(e, (uint32_t)RT_TRAP_R0003, UINT32_MAX));
    m = rm_mem(r, 1);
    lea(e, false, SCRATCH, &m);
    mov_store(e, false, &depth, SCRATCH);
    op_rm(e, 0, 0, 0, 0xC1u, 4u, &at, 1u, RT_FRAME_SHIFT);
    m = rm_sym(mod->srcpath_sym, 0);
    lea(e, true, SCRATCH, &m);
    m = rm_tls(frames, r, (int32_t)offsetof(RtTrapFrame, file));
    mov_store(e, true, &m, SCRATCH);
    m = rm_sym(in->aux, 0);
    lea(e, true, SCRATCH, &m);
    m = rm_tls(frames, r, (int32_t)offsetof(RtTrapFrame, func));
    mov_store(e, true, &m, SCRATCH);
    /* The length and line 0 in one store. */
    m = rm_tls(frames, r, (int32_t)offsetof(RtTrapFrame, func_len));
    op_rm(e, 0, OP_W, 0, 0xC7u, 0, &m, 4u, (uint32_t)in->imm);
    m = rm_tls(frames, r, (int32_t)offsetof(RtTrapFrame, col));
    op_rm(e, 0, 0, 0, 0xC7u, 0, &m, 4u, 0);
}

static void leave_frame(NirEmit *e, uint32_t pos) {
    Rm depth = rm_tls(nir_rt_sym(e->f->m, NRT_rt_call_depth), NOX, 0);
    NirLoc at = nir_operand(e, pos, 0);
    Rm tmp = rm_reg(SCRATCH);
    Rm m = at.kind == (uint8_t)NL_GPR ? rm_reg(at.idx) : slot_rm(e, at.idx);
    mov_load(e, false, SCRATCH, &m);
    op_rm(e, 0, 0, 0, 0xC1u, 5u, &tmp, 1u, RT_FRAME_SHIFT);
    mov_store(e, false, &depth, SCRATCH);
}

static void x64_jump(NirEmit *e, uint32_t label) {
    x64_jmp_label(e->a, label);
}

static void x64_trap(NirEmit *e, uint32_t trap, uint32_t line, uint32_t col) {
    const NirModule *m = e->f->m;
    if (e->incoming % 16u != 0u) {
        /* A leaf function may leave the stack unaligned; this never returns. */
        x64_push(e->a, XRAX);
    }
    if (line != 0u) {
        stub_location(e, line, col);
    }
    if (trap < NIR_TRAP_ATOMIC_LOAD) {
        mov_ri(e, false, XRDI, trap);
        x64_call_sym(e->a, nir_rt_sym(m, NRT_rt_trap));
        return;
    }
    mov_ri(e, false, XRDI, 0);
    mov_ri(e, false, XRSI, trap == NIR_TRAP_ATOMIC_LOAD ? 4 : 0);
    mov_ri(e, false, XRDX, trap == NIR_TRAP_ATOMIC_CAS ? 0 : 4);
    mov_ri(e, false, XRCX, 4);
    x64_call_sym(e->a, nir_rt_sym(m, trap == NIR_TRAP_ATOMIC_LOAD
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
    nir_emit_fixed_args(e, c->args, c->nargs, target, CALL_REG);
    if (c->variadic_count) {
        mov_ri(e, false, XRAX, c->nfpr);
    }
    if (c->kind == (uint8_t)NCK_FUNC) {
        x64_call_label(e->a, e->f->m->func_labels[c->target]);
    } else if (c->kind == (uint8_t)NCK_SYM) {
        x64_call_sym(e->a, c->target);
    } else {
        x64_call_reg(e->a, (XReg)CALL_REG);
    }
}

static void branch(NirEmit *e, const NirIns *in, uint32_t pos) {
    const NirBlock *b = &e->f->blocks[in->block];
    uint32_t yes = e->target[b->succ[0]];
    uint32_t no = e->target[b->succ[1]];
    XCond cc = (XCond)in->cc;
    if (yes == no) {
        if (yes != e->next) {
            x64_jmp_label(e->a, nir_block_label(e, yes));
        }
        return;
    }
    if (in->op == (uint8_t)N_FBR) {
        fp_compare(e, in, pos);
        if (cc == XCC_JE || cc == XCC_JNE) {
            /* Unordered counts as different. */
            uint32_t eq = cc == XCC_JE ? yes : no;
            uint32_t ne = cc == XCC_JE ? no : yes;
            x64_jcc_label(e->a, XCC_JP, nir_block_label(e, ne));
            if (ne == e->next) {
                x64_jcc_label(e->a, XCC_JE, nir_block_label(e, eq));
            } else {
                x64_jcc_label(e->a, XCC_JNE, nir_block_label(e, ne));
                if (eq != e->next) {
                    x64_jmp_label(e->a, nir_block_label(e, eq));
                }
            }
            return;
        }
        cc = cc == XCC_JB || cc == XCC_JA ? XCC_JA : XCC_JAE;
    } else {
        compare(e, in, pos);
    }
    if (yes == e->next) {
        x64_jcc_label(e->a, nir_negate(cc), nir_block_label(e, no));
        return;
    }
    x64_jcc_label(e->a, cc, nir_block_label(e, yes));
    if (no != e->next) {
        x64_jmp_label(e->a, nir_block_label(e, no));
    }
}

static void x64_ins(NirEmit *e, const NirIns *in, uint32_t pos) {
    NirOp op = (NirOp)in->op;
    uint32_t stub = 0;
    uint32_t dst;
    bool used;
    Rm m;
    switch (op) {
    case N_NOP:
        break;
    case N_MAT:
        x64_move(e, nir_operand(e, pos, 3u), nir_operand(e, pos, 0));
        break;
    case N_ADD: case N_SUB: case N_MUL: case N_AND: case N_OR: case N_XOR:
        binary(e, in, pos);
        break;
    case N_ADDO: case N_SUBO: case N_MULO:
        stub = nir_stub_label(e, (uint32_t)RT_TRAP_R0002, in->loc);
        binary(e, in, pos);
        x64_jcc_label(e->a, XCC_JO, stub);
        break;
    case N_NEG: case N_NEGO: case N_NOT:
        dst = result(e, pos);
        load_int(e, in->ty == (uint8_t)NT_I64, dst, nir_operand(e, pos, 0));
        m = rm_reg(dst);
        op_rm(e, 0, wide(in->ty == (uint8_t)NT_I64), 0, 0xF7u,
              op == N_NOT ? 2u : 3u, &m, 0, 0);
        if (op == N_NEGO) {
            x64_jcc_label(e->a, XCC_JO,
                          nir_stub_label(e, (uint32_t)RT_TRAP_R0002,
                                         in->loc));
        }
        break;
    case N_SHL: case N_SHR: case N_SAR:
        shift(e, in, pos);
        break;
    case N_SMULH: case N_UMULH:
        to_rax(e, nir_operand(e, pos, 0));
        m = rm_of(e, nir_operand(e, pos, 1u), SCRATCH);
        op_rm(e, 0, OP_W, 0, 0xF7u, op == N_SMULH ? 5u : 4u, &m, 0, 0);
        break;
    case N_SDIV: case N_SMOD: case N_UDIV: case N_UMOD:
        divide(e, in, pos);
        break;
    case N_SEXT:
        m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
        op_rm(e, 0, OP_W, 0, 0x63u, result(e, pos), &m, 0, 0);
        break;
    case N_ZEXT8:
        m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
        op_rm(e, 0, OP_BYTEM, 0x0Fu, 0xB6u, result(e, pos), &m, 0, 0);
        break;
    case N_ZEXT: case N_TRUNC:
        m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
        mov_load(e, false, result(e, pos), &m);
        break;
    case N_SETCC:
        setcc(e, in, pos);
        break;
    case N_FSETCC:
        fp_setcc(e, in, pos);
        break;
    case N_FADD: case N_FSUB: case N_FMUL: case N_FDIV:
        fp_binary(e, in, pos);
        break;
    case N_FNEG:
        negate_fp(e, in, pos);
        break;
    case N_FCANON:
        canonical_nan(e, in, pos);
        break;
    case N_FEXT: case N_FTRUNC:
        m = rm_of(e, nir_operand(e, pos, 0), SCRATCH);
        op_rm(e, op == N_FEXT ? 0xF3u : 0xF2u, 0, 0x0Fu, 0x5Au,
              result(e, pos), &m, 0, 0);
        break;
    case N_ITOF: case N_UTOF:
        int_to_fp(e, in, pos);
        break;
    case N_FTOI:
        fp_to_int(e, in, pos);
        break;
    case N_BITCAST:
        bitcast(e, in, pos);
        break;
    case N_LOAD:
        m = address(e, in, pos, &used);
        load_mem(e, in, result(e, pos), &m);
        break;
    case N_STORE:
        m = address(e, in, pos, &used);
        store_mem(e, in, pos, &m, used);
        break;
    case N_MEMCPY:
        copy_block(e, in, pos);
        break;
    case N_MEMZERO:
        zero_block(e, in, pos);
        break;
    case N_TLSLOAD:
        m = rm_tls(in->aux, NOX, (int32_t)in->cc);
        load_mem(e, in, result(e, pos), &m);
        break;
    case N_TLSSTORE:
        m = rm_tls(in->aux, NOX, (int32_t)in->cc);
        store_mem(e, in, pos, &m, false);
        break;
    case N_TLSADDR:
        x64_tls_addr(e->a, (XReg)result(e, pos), in->aux);
        break;
    case N_ALOAD: case N_ASTORE: case N_AADD: case N_ACAS:
        atomic(e, in, pos);
        break;
    case N_CHK:
        compare(e, in, pos);
        x64_jcc_label(e->a, (XCond)in->cc,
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
        x64_trap(e, in->aux, line, col);
        break;
    }
    default:
        nir_emit_fail(e, "unsupported operation in x86-64 backend");
        break;
    }
}

const NirBackend nir_x64_backend = {
    .prologue = x64_prologue,
    .ins = x64_ins,
    .move = x64_move,
    .temp = x64_temp,
    .jump = x64_jump,
    .trap = x64_trap
};
