#include <stdlib.h>
#include <string.h>

#include "codegen/nir.h"

/* Register allocation: linear scan over SSA live intervals with holes, with
 * splitting (after Wimmer, Mossenbock, and Franz).
 *
 * Positions: instruction i of the linear order covers 4i .. 4i+3.
 *   4i    moves inserted in front of the instruction
 *   4i+1  operands are read
 *   4i+2  registers are clobbered and the result is written; operands that
 *         must not share the result register are still being read
 *   4i+3  results that arrive in fixed registers (calls, x86 division)
 *
 * An interval is one piece of a value's lifetime with one location: a
 * register, or the value's spill slot. A value moves between its pieces
 * either by a store right after its definition, or by stores where it leaves
 * its register, whichever runs less often. */

#define NONE UINT32_MAX
#define NOREG 255u
#define SCAN_BLOCKS 256u /* bound of the search for a split position */

typedef struct RaRange {
    uint32_t from;
    uint32_t to;
} RaRange;

typedef struct RaUse {
    uint32_t pos;
    uint32_t loc; /* index into locs, or into arg_locs with the high bit */
    uint8_t reg;  /* wanted register, or NOREG */
    uint8_t need; /* 0: any location, 1: better a register, 2: a register */
} RaUse;

#define ARG_LOC 0x80000000u

typedef struct RaIv {
    uint32_t value;
    uint32_t start;
    uint32_t end;
    uint32_t r0; /* ranges, clipped to start .. end */
    uint32_t rn;
    uint32_t cur; /* first range that ends after the current position */
    uint32_t u0;  /* uses */
    uint32_t un;
    uint32_t next; /* next piece of the value, or NONE */
    uint8_t reg;
    bool split; /* not the first piece */
} RaIv;

typedef struct RaVal {
    uint32_t def; /* position of the definition; NONE without one */
    uint32_t use0;
    uint32_t usen;
    uint32_t iv; /* first piece */
    uint32_t phi; /* a phi this value flows into */
    uint32_t slot;
    float weight;
    uint8_t phi_reg; /* phis: register of a member of the web */
    uint8_t last_reg;
} RaVal;

typedef struct RaBlk {
    uint32_t stamp; /* value + 1 that is live here */
    uint32_t to;
    bool in;
} RaBlk;

typedef struct RaClob {
    uint32_t *pos;
    uint32_t n;
    uint32_t cap;
} RaClob;

typedef struct RaClass {
    uint32_t regs; /* allocatable */
    uint32_t caller;
    uint32_t busy;       /* registers with an active interval */
    uint32_t active[32];
    uint32_t *idle; /* min-heap by the start of the next range */
    uint32_t nidle;
    uint32_t cap_idle;
} RaClass;

typedef struct NirRaState {
    RaVal *vals;
    uint32_t cap_vals;
    RaUse *uses;
    uint32_t cap_uses;
    RaRange *ranges;
    uint32_t nranges;
    uint32_t cap_ranges;
    RaIv *ivs;
    uint32_t nivs;
    uint32_t cap_ivs;
    RaBlk *blk;
    uint32_t cap_blk;
    uint32_t *index; /* block id -> layout index */
    uint32_t cap_index;
    uint32_t *heap; /* pieces still to be processed */
    uint32_t nheap;
    uint32_t cap_heap;
    NirVec32 order; /* values by definition */
    NirVec32 work;
    NirVec32 touched;
    RaClob calls;
    RaClob fixed[32];
    RaClass cls[2];
    uint32_t *slot_end;
    uint32_t cap_slot_end;
} NirRaState;

static bool reserve(NirFn *f, void **p, uint32_t *cap, uint64_t n, size_t sz) {
    uint64_t nc = *cap == 0u ? 64u : *cap;
    void *q;
    if (n <= *cap) {
        return true;
    }
    while (nc < n) {
        nc *= 2u;
    }
    q = nc > UINT32_MAX / 2u ? NULL : realloc(*p, (size_t)nc * sz);
    if (q == NULL) {
        return nir_fail(f, "out of memory in native code generation");
    }
    *p = q;
    *cap = (uint32_t)nc;
    return true;
}

static bool is_fp(uint8_t ty) {
    return ty == (uint8_t)NT_F32 || ty == (uint8_t)NT_F64;
}

/* ------------------------------------------------------------------ */
/* Constraints                                                          */
/* ------------------------------------------------------------------ */

void nir_constraints(const NirFn *f, const NirIns *in, NirCons *c) {
    bool arm64 = f->m->target->arm64;
    memset(c, 0, sizeof(*c));
    c->fixed[0] = NOREG;
    c->fixed[1] = NOREG;
    c->out = NOREG;
    switch ((NirOp)in->op) {
    case N_LOAD: case N_MEMCPY: case N_MEMZERO: case N_ALOAD:
        c->must = 3u;
        break;
    case N_STORE:
        c->must = 7u;
        break;
    case N_ASTORE:
        c->must = 1u;
        break;
    case N_TLSSTORE:
        c->must = 4u;
        break;
    case N_AADD:
        c->must = 1u;
        c->late = arm64 ? 5u : 1u;
        break;
    case N_ACAS:
        c->must = 5u;
        if (arm64) {
            c->late = 7u;
        } else {
            c->fixed[1] = (uint8_t)XRAX;
            c->out = (uint8_t)XRAX;
            c->clobber = 1u << XRAX;
        }
        break;
    case N_FENTER: case N_SETLOC:
        c->must = 1u;
        break;
    default:
        break;
    }
    if (arm64) {
        return;
    }
    switch ((NirOp)in->op) {
    case N_SUB: case N_SUBO: case N_FSUB: case N_FDIV:
        c->late = 2u;
        break;
    case N_SHL: case N_SHR: case N_SAR:
        if (in->b != 0u) {
            c->fixed[1] = (uint8_t)XRCX;
            c->clobber = 1u << XRCX;
        }
        break;
    case N_SDIV: case N_UDIV: case N_SMOD: case N_UMOD:
        c->fixed[0] = (uint8_t)XRAX;
        c->late = 2u;
        c->clobber = (1u << XRAX) | (1u << XRDX);
        c->out = in->op == (uint8_t)N_SDIV || in->op == (uint8_t)N_UDIV
                     ? (uint8_t)XRAX
                     : (uint8_t)XRDX;
        break;
    case N_SMULH: case N_UMULH:
        c->fixed[0] = (uint8_t)XRAX;
        c->late = 2u;
        c->clobber = (1u << XRAX) | (1u << XRDX);
        c->out = (uint8_t)XRDX;
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Preparation                                                          */
/* ------------------------------------------------------------------ */

static uint32_t resolve(const NirFn *f, uint32_t v) {
    while (f->ins[v].op == (uint8_t)N_COPY) {
        v = f->ins[v].a;
    }
    return v;
}

/* An I32 value is zero-extended in its register, so N_ZEXT is a new name for
 * its operand. Give results and parameters their place next to the call or at
 * the start of the function. */
static void prepare(NirFn *f) {
    uint32_t i;
    uint32_t k;
    bool copies = false;
    for (i = 0; i < f->order.n; i++) {
        uint32_t id = f->order.v[i];
        NVal v = f->blocks[id].first;
        while (v != 0u) {
            NirIns *in = &f->ins[v];
            NVal next = in->next;
            if (in->op == (uint8_t)N_ZEXT) {
                nir_unlink(f, v);
                in->op = (uint8_t)N_COPY;
                copies = true;
            } else if (in->op == (uint8_t)N_PROJ && in->prev != in->a &&
                       f->ins[in->prev].op != (uint8_t)N_PROJ) {
                NVal at = f->ins[in->a].next;
                nir_unlink(f, v);
                nir_insert_before(f, at, v);
            } else if (in->op == (uint8_t)N_PARAM && in->prev != 0u &&
                       f->ins[in->prev].op != (uint8_t)N_PARAM) {
                nir_unlink(f, v);
                nir_insert_before(f, f->blocks[id].first, v);
            }
            v = next;
        }
    }
    if (!copies) {
        return;
    }
    for (i = 0; i < f->order.n; i++) {
        const NirBlock *b = &f->blocks[f->order.v[i]];
        NVal v;
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            NirIns *in = &f->ins[v];
            uint32_t *a = NULL;
            uint32_t n = 0;
            uint32_t step = 1;
            in->a = resolve(f, in->a);
            in->b = resolve(f, in->b);
            in->c = resolve(f, in->c);
            if (in->op == (uint8_t)N_PHI) {
                a = &f->args.v[in->aux];
                n = b->npreds;
            } else if (in->op == (uint8_t)N_CALL) {
                a = &f->args.v[f->calls[in->aux].args];
                n = f->calls[in->aux].nargs;
                step = 2u;
            } else if (in->op == (uint8_t)N_RET) {
                a = &f->args.v[in->aux];
                n = (uint32_t)in->imm;
                step = 2u;
            }
            for (k = 0; k < n; k++) {
                a[k * step] = resolve(f, a[k * step]);
            }
        }
    }
}

static bool takes_position(const NirIns *in) {
    return in->op != (uint8_t)N_PHI && in->op != (uint8_t)N_PARAM &&
           in->op != (uint8_t)N_PROJ;
}

/* Number the instructions and the blocks. */
static bool number(NirFn *f, NirRaState *s) {
    uint32_t i;
    f->linear.n = 0;
    if (!reserve(f, (void **)&s->index, &s->cap_index, f->nblocks,
                 sizeof(uint32_t)) ||
        !reserve(f, (void **)&s->blk, &s->cap_blk, f->nblocks,
                 sizeof(RaBlk))) {
        return false;
    }
    memset(s->blk, 0, f->nblocks * sizeof(RaBlk));
    for (i = 0; i < f->order.n; i++) {
        uint32_t id = f->order.v[i];
        NirBlock *b = &f->blocks[id];
        NVal v;
        s->index[id] = i;
        b->pos_first = f->linear.n;
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            if (takes_position(&f->ins[v]) &&
                !nir_push32(f, &f->linear, v)) {
                return false;
            }
        }
        if (f->linear.n == b->pos_first) {
            return nir_fail(f, "block without terminator in native backend");
        }
        b->pos_last = f->linear.n - 1u;
    }
    if (f->order.n > 0u && f->blocks[f->order.v[0]].npreds != 0u) {
        return nir_fail(f, "entry block with predecessors in native backend");
    }
    return true;
}

static bool add_clob(NirFn *f, RaClob *c, uint32_t pos) {
    if (!reserve(f, (void **)&c->pos, &c->cap, (uint64_t)c->n + 1u,
                 sizeof(uint32_t))) {
        return false;
    }
    c->pos[c->n++] = pos;
    return true;
}

/* ------------------------------------------------------------------ */
/* Uses and live ranges                                                 */
/* ------------------------------------------------------------------ */

typedef struct UseVisitor {
    NirFn *f;
    NirRaState *s;
    bool count;
} UseVisitor;

static void use(UseVisitor *u, NVal v, uint32_t pos, uint32_t loc, uint8_t reg,
                uint8_t need, float freq) {
    NirFn *f = u->f;
    RaVal *val;
    RaUse *p;
    if (v == 0u) {
        return;
    }
    if (nir_is_remat(&f->ins[v])) {
        if (!u->count) {
            NirLoc *l = (loc & ARG_LOC) != 0u ? &f->arg_locs[loc & ~ARG_LOC]
                                              : &f->locs[loc];
            l->kind = (uint8_t)NL_REMAT;
            l->ty = f->ins[v].ty;
            l->idx = v;
        }
        return;
    }
    val = &u->s->vals[v];
    if (u->count) {
        val->usen++;
        val->weight += freq;
        return;
    }
    p = &u->s->uses[val->use0 + val->usen++];
    p->pos = pos;
    p->loc = loc;
    p->reg = reg;
    p->need = need;
}

/* Visit every use in linear order. */
static bool visit_uses(UseVisitor *u) {
    NirFn *f = u->f;
    NirRaState *s = u->s;
    uint32_t i;
    for (i = 0; i < f->order.n; i++) {
        uint32_t id = f->order.v[i];
        const NirBlock *b = &f->blocks[id];
        float freq = 1.0f;
        uint32_t p;
        uint32_t k;
        for (k = 0; k < b->depth && k < 8u; k++) {
            freq *= 8.0f;
        }
        if (b->cold) {
            freq = 0.0f;
        }
        for (p = b->pos_first; p <= b->pos_last; p++) {
            const NirIns *in = &f->ins[f->linear.v[p]];
            uint32_t at = 4u * p + 1u;
            if (in->op == (uint8_t)N_CALL) {
                const NirCall *c = &f->calls[in->aux];
                for (k = 0; k < c->nargs; k++) {
                    uint32_t x = c->args + 2u * k;
                    uint32_t l = f->args.v[x + 1u];
                    use(u, f->args.v[x], at, ARG_LOC | x,
                        NIR_LOC_KIND(l) == NIR_LOC_IS_STK
                            ? (uint8_t)NOREG
                            : (uint8_t)NIR_LOC_INDEX(l),
                        0u, freq);
                }
                use(u, in->a, at, 4u * p, (uint8_t)NOREG, 0u, freq);
                if (!u->count && !c->noreturn &&
                    !add_clob(f, &s->calls, at + 1u)) {
                    return false;
                }
                continue;
            }
            if (in->op == (uint8_t)N_RET) {
                for (k = 0; k < (uint32_t)in->imm; k++) {
                    uint32_t x = in->aux + 2u * k;
                    use(u, f->args.v[x], at, ARG_LOC | x,
                        (uint8_t)NIR_LOC_INDEX(f->args.v[x + 1u]), 0u, freq);
                }
                continue;
            }
            {
                NirCons c;
                const NVal ops[3] = { in->a, in->b, in->c };
                nir_constraints(f, in, &c);
                for (k = 0; k < 3u; k++) {
                    uint32_t pos = at + (((unsigned)c.late >> k & 1u) != 0u ? 1u : 0u);
                    uint8_t reg = k < 2u ? c.fixed[k] : (uint8_t)NOREG;
                    if (reg != NOREG) {
                        /* Copied in front of the instruction. */
                        use(u, ops[k], at - 1u, 4u * p + k, reg, 0u, freq);
                    } else {
                        use(u, ops[k], pos, 4u * p + k, reg,
                            ((unsigned)c.must >> k & 1u) != 0u ? 2u : 1u, freq);
                    }
                }
                if (!u->count && c.clobber != 0u) {
                    uint32_t r;
                    for (r = 0; r < 32u; r++) {
                        if ((c.clobber >> r & 1u) != 0u &&
                            !add_clob(f, &s->fixed[r], at)) {
                            return false;
                        }
                    }
                }
            }
        }
        if (b->nsucc == 1u) {
            uint32_t t = b->succ[0];
            const NirBlock *tb = &f->blocks[t];
            NVal v = tb->first;
            if (v != 0u && f->ins[v].op == (uint8_t)N_PHI) {
                for (k = 0; f->preds.v[tb->preds + k] != id; k++) {
                }
                for (; v != 0u && f->ins[v].op == (uint8_t)N_PHI;
                     v = f->ins[v].next) {
                    uint32_t x = f->ins[v].aux + k;
                    NVal a = f->args.v[x];
                    use(u, a, 4u * b->pos_last + 3u, ARG_LOC | x,
                        (uint8_t)NOREG, 0u, freq);
                    if (u->count && s->vals[a].phi == 0u) {
                        s->vals[a].phi = v;
                    }
                }
            }
        }
    }
    return f->err == NULL;
}

static bool define(NirFn *f, NirRaState *s, NVal v, uint32_t pos) {
    s->vals[v].def = pos;
    return nir_push32(f, &s->order, v);
}

/* Definitions, in the order of their positions. */
static bool collect_defs(NirFn *f, NirRaState *s) {
    uint32_t i;
    s->order.n = 0;
    for (i = 0; i < f->order.n; i++) {
        const NirBlock *b = &f->blocks[f->order.v[i]];
        uint32_t p = b->pos_first;
        uint32_t call = 0;
        NVal v;
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            const NirIns *in = &f->ins[v];
            if (in->op == (uint8_t)N_PHI || in->op == (uint8_t)N_PARAM) {
                if (!define(f, s, v, 4u * b->pos_first)) {
                    return false;
                }
                continue;
            }
            if (in->op == (uint8_t)N_PROJ) {
                if (!define(f, s, v, 4u * call + 3u)) {
                    return false;
                }
                continue;
            }
            if (in->ty != (uint8_t)NT_NONE) {
                NirCons c;
                nir_constraints(f, in, &c);
                if (!define(f, s, v, 4u * p + (c.out != NOREG ? 3u : 2u))) {
                    return false;
                }
            }
            call = p++;
        }
    }
    return true;
}

static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static bool touch(NirFn *f, NirRaState *s, uint32_t i, uint32_t v,
                  uint32_t to) {
    RaBlk *b = &s->blk[i];
    if (b->stamp != v + 1u) {
        b->stamp = v + 1u;
        b->to = 0;
        b->in = false;
        if (!nir_push32(f, &s->touched, i)) {
            return false;
        }
    }
    if (to > b->to) {
        b->to = to;
    }
    return true;
}

/* Live ranges of one value: walk from its uses back to its definition. */
static bool build_ranges(NirFn *f, NirRaState *s, NVal v, uint32_t pos_block) {
    const RaVal *val = &s->vals[v];
    uint32_t first = s->nranges;
    uint32_t i;
    uint32_t block = pos_block; /* layout index, follows the uses */
    uint32_t def_end = 4u * f->blocks[f->order.v[pos_block]].pos_last + 4u;
    /* Most values live in one block only. */
    if (!reserve(f, (void **)&s->ranges, &s->cap_ranges,
                 (uint64_t)s->nranges + 1u, sizeof(RaRange))) {
        return false;
    }
    if (val->usen == 0u ||
        s->uses[val->use0 + val->usen - 1u].pos < def_end) {
        uint32_t to = val->def + 1u;
        bool back = false;
        if (val->usen > 0u) {
            /* A phi argument on a back edge into this very block is a use at
             * its end, which needs no special care. */
            uint32_t last = s->uses[val->use0 + val->usen - 1u].pos + 1u;
            back = s->uses[val->use0].pos < val->def;
            to = last > to ? last : to;
        }
        if (!back) {
            s->ranges[s->nranges].from = val->def;
            s->ranges[s->nranges].to = to;
            s->nranges++;
            return true;
        }
    }
    s->touched.n = 0;
    s->work.n = 0;
    if (!touch(f, s, pos_block, v, val->def + 1u)) {
        return false;
    }
    for (i = 0; i < val->usen; i++) {
        uint32_t pos = s->uses[val->use0 + i].pos;
        while (pos >= 4u * f->blocks[f->order.v[block]].pos_last + 4u) {
            block++;
        }
        if (pos < 4u * f->blocks[f->order.v[block]].pos_first) {
            return nir_fail(f, "use before definition in native backend");
        }
        if (!touch(f, s, block, v, pos + 1u)) {
            return false;
        }
        if (block != pos_block && !s->blk[block].in) {
            s->blk[block].in = true;
            if (!nir_push32(f, &s->work, block)) {
                return false;
            }
        }
    }
    while (s->work.n > 0u) {
        const NirBlock *b = &f->blocks[f->order.v[s->work.v[--s->work.n]]];
        for (i = 0; i < b->npreds; i++) {
            uint32_t p = f->preds.v[b->preds + i];
            uint32_t pi = s->index[p];
            if (!touch(f, s, pi, v, 4u * f->blocks[p].pos_last + 4u)) {
                return false;
            }
            if (pi != pos_block && !s->blk[pi].in) {
                s->blk[pi].in = true;
                if (!nir_push32(f, &s->work, pi)) {
                    return false;
                }
            }
        }
        if (b->npreds == 0u) {
            return nir_fail(f, "value live into the entry of a function");
        }
    }
    if (s->touched.n > 1u) {
        qsort(s->touched.v, s->touched.n, sizeof(uint32_t), cmp_u32);
    }
    if (!reserve(f, (void **)&s->ranges, &s->cap_ranges,
                 (uint64_t)s->nranges + s->touched.n, sizeof(RaRange))) {
        return false;
    }
    if (s->touched.v[0] != pos_block) {
        return nir_fail(f, "value live before its definition");
    }
    for (i = 0; i < s->touched.n; i++) {
        uint32_t bi = s->touched.v[i];
        uint32_t from = bi == pos_block
                            ? val->def
                            : 4u * f->blocks[f->order.v[bi]].pos_first;
        uint32_t to = s->blk[bi].to;
        if (s->nranges > first && s->ranges[s->nranges - 1u].to == from) {
            s->ranges[s->nranges - 1u].to = to;
        } else {
            s->ranges[s->nranges].from = from;
            s->ranges[s->nranges].to = to;
            s->nranges++;
        }
    }
    return true;
}

static uint32_t new_iv(NirFn *f, NirRaState *s) {
    if (!reserve(f, (void **)&s->ivs, &s->cap_ivs, (uint64_t)s->nivs + 1u,
                 sizeof(RaIv))) {
        return NONE;
    }
    memset(&s->ivs[s->nivs], 0, sizeof(RaIv));
    s->ivs[s->nivs].next = NONE;
    s->ivs[s->nivs].reg = (uint8_t)NOREG;
    return s->nivs++;
}

static bool build_intervals(NirFn *f, NirRaState *s) {
    UseVisitor u;
    uint32_t i;
    uint32_t total = 0;
    uint32_t block = 0;
    u.f = f;
    u.s = s;
    u.count = true;
    if (!reserve(f, (void **)&s->vals, &s->cap_vals, f->nins, sizeof(RaVal)) ||
        !reserve(f, (void **)&f->locs, &f->cap_locs,
                 (uint64_t)f->linear.n * 4u, sizeof(NirLoc)) ||
        !reserve(f, (void **)&f->arg_locs, &f->cap_arg_locs,
                 (uint64_t)f->args.n + 1u, sizeof(NirLoc))) {
        return false;
    }
    memset(f->locs, 0, (size_t)f->linear.n * 4u * sizeof(NirLoc));
    memset(f->arg_locs, 0, f->args.n * sizeof(NirLoc));
    memset(s->vals, 0, f->nins * sizeof(RaVal));
    for (i = 0; i < f->nins; i++) {
        s->vals[i].def = NONE;
        s->vals[i].iv = NONE;
        s->vals[i].slot = NONE;
        s->vals[i].phi_reg = (uint8_t)NOREG;
        s->vals[i].last_reg = (uint8_t)NOREG;
    }
    if (!visit_uses(&u) || !collect_defs(f, s)) {
        return false;
    }
    for (i = 0; i < f->nins; i++) {
        RaVal *v = &s->vals[i];
        v->use0 = total;
        total += v->usen;
        if (v->usen > 0u && v->def == NONE) {
            return nir_fail(f, "use of an undefined value in native backend");
        }
        v->usen = 0;
    }
    if (!reserve(f, (void **)&s->uses, &s->cap_uses, (uint64_t)total + 1u,
                 sizeof(RaUse))) {
        return false;
    }
    u.count = false;
    if (!visit_uses(&u)) {
        return false;
    }
    s->nranges = 0;
    s->nivs = 0;
    for (i = 0; i < s->order.n; i++) {
        NVal v = s->order.v[i];
        RaVal *val = &s->vals[v];
        uint32_t first = s->nranges;
        uint32_t iv;
        while (val->def >
               4u * f->blocks[f->order.v[block]].pos_last + 3u) {
            block++;
        }
        if (!build_ranges(f, s, v, block)) {
            return false;
        }
        iv = new_iv(f, s);
        if (iv == NONE) {
            return false;
        }
        val->iv = iv;
        s->ivs[iv].value = v;
        s->ivs[iv].r0 = first;
        s->ivs[iv].cur = first;
        s->ivs[iv].rn = s->nranges;
        s->ivs[iv].u0 = val->use0;
        s->ivs[iv].un = val->use0 + val->usen;
        s->ivs[iv].start = s->ranges[first].from;
        s->ivs[iv].end = s->ranges[s->nranges - 1u].to;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Linear scan                                                          */
/* ------------------------------------------------------------------ */

static uint32_t range_from(const NirRaState *s, const RaIv *iv, uint32_t r) {
    uint32_t from = s->ranges[r].from;
    return from > iv->start ? from : iv->start;
}

static uint32_t range_to(const NirRaState *s, const RaIv *iv, uint32_t r) {
    uint32_t to = s->ranges[r].to;
    return to < iv->end ? to : iv->end;
}

static bool heap_push(NirFn *f, uint32_t **h, uint32_t *n, uint32_t *cap,
                      uint32_t iv, const NirRaState *s, bool by_range) {
    uint32_t i = *n;
    uint32_t key;
    if (!reserve(f, (void **)h, cap, (uint64_t)*n + 1u, sizeof(uint32_t))) {
        return false;
    }
    key = by_range ? range_from(s, &s->ivs[iv], s->ivs[iv].cur)
                   : s->ivs[iv].start;
    (*n)++;
    while (i > 0u) {
        uint32_t up = (i - 1u) / 2u;
        const RaIv *p = &s->ivs[(*h)[up]];
        uint32_t k = by_range ? range_from(s, p, p->cur) : p->start;
        if (k <= key) {
            break;
        }
        (*h)[i] = (*h)[up];
        i = up;
    }
    (*h)[i] = iv;
    return true;
}

static uint32_t heap_pop(uint32_t *h, uint32_t *n, const NirRaState *s,
                         bool by_range) {
    uint32_t top = h[0];
    uint32_t last = h[--*n];
    const RaIv *li = &s->ivs[last];
    uint32_t key = by_range ? range_from(s, li, li->cur) : li->start;
    uint32_t i = 0;
    for (;;) {
        uint32_t c = 2u * i + 1u;
        uint32_t k;
        const RaIv *p;
        if (c >= *n) {
            break;
        }
        p = &s->ivs[h[c]];
        k = by_range ? range_from(s, p, p->cur) : p->start;
        if (c + 1u < *n) {
            const RaIv *q = &s->ivs[h[c + 1u]];
            uint32_t k2 = by_range ? range_from(s, q, q->cur) : q->start;
            if (k2 < k) {
                c++;
                k = k2;
            }
        }
        if (k >= key) {
            break;
        }
        h[i] = h[c];
        i = c;
    }
    if (*n > 0u) {
        h[i] = last;
    }
    return top;
}

/* Update which intervals hold their registers at pos. */
static bool advance(NirFn *f, NirRaState *s, RaClass *c, uint32_t pos) {
    uint32_t m = c->busy;
    uint32_t r;
    for (r = 0; m != 0u; r++, m >>= 1) {
        RaIv *iv;
        if ((m & 1u) == 0u) {
            continue;
        }
        iv = &s->ivs[c->active[r]];
        if (iv->end <= pos) {
            c->busy &= ~(1u << r);
            continue;
        }
        while (s->ranges[iv->cur].to <= pos) {
            iv->cur++;
        }
        if (range_from(s, iv, iv->cur) > pos) {
            c->busy &= ~(1u << r);
            if (!heap_push(f, &c->idle, &c->nidle, &c->cap_idle, c->active[r],
                           s, true)) {
                return false;
            }
        }
    }
    while (c->nidle > 0u) {
        uint32_t id = c->idle[0];
        RaIv *iv = &s->ivs[id];
        if (range_from(s, iv, iv->cur) > pos) {
            break;
        }
        (void)heap_pop(c->idle, &c->nidle, s, true);
        if (iv->end <= pos) {
            continue;
        }
        while (s->ranges[iv->cur].to <= pos) {
            iv->cur++;
        }
        if (range_from(s, iv, iv->cur) > pos) {
            if (!heap_push(f, &c->idle, &c->nidle, &c->cap_idle, id, s,
                           true)) {
                return false;
            }
            continue;
        }
        if ((c->busy >> iv->reg & 1u) != 0u) {
            return nir_fail(f, "register allocation conflict");
        }
        c->busy |= 1u << iv->reg;
        c->active[iv->reg] = id;
    }
    return true;
}

/* First position where both intervals are live, or NONE. */
static uint32_t intersection(const NirRaState *s, const RaIv *a,
                             const RaIv *b) {
    uint32_t i = a->cur;
    uint32_t j = b->cur;
    while (i < a->rn && j < b->rn) {
        uint32_t af = range_from(s, a, i);
        uint32_t at = range_to(s, a, i);
        uint32_t bf = range_from(s, b, j);
        uint32_t bt = range_to(s, b, j);
        uint32_t from = af > bf ? af : bf;
        uint32_t to = at < bt ? at : bt;
        if (from < to) {
            return from;
        }
        if (at <= bt) {
            i++;
        } else {
            j++;
        }
    }
    return NONE;
}

/* First clobbered position inside the interval, or NONE. */
static uint32_t first_clobber(const NirRaState *s, const RaClob *c,
                              const RaIv *iv) {
    uint32_t r;
    if (c->n == 0u || c->pos[c->n - 1u] < iv->start) {
        return NONE;
    }
    for (r = iv->cur; r < iv->rn; r++) {
        uint32_t from = range_from(s, iv, r);
        uint32_t to = range_to(s, iv, r);
        uint32_t lo = 0;
        uint32_t hi = c->n;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (c->pos[mid] < from) {
                lo = mid + 1u;
            } else {
                hi = mid;
            }
        }
        if (lo == c->n) {
            return NONE;
        }
        if (c->pos[lo] < to) {
            return c->pos[lo];
        }
    }
    return NONE;
}

/* Fixed clobbers last from the operand read to the result: 4i+1 .. 4i+2. */
static uint32_t first_fixed(const NirRaState *s, uint32_t r, const RaIv *iv) {
    const RaClob *c = &s->fixed[r];
    uint32_t at = first_clobber(s, c, iv);
    if (c->n > 0u && (iv->start & 3u) == 2u) {
        /* The interval starts at the result of a clobbering instruction. */
        uint32_t lo = 0;
        uint32_t hi = c->n;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (c->pos[mid] < iv->start - 1u) {
                lo = mid + 1u;
            } else {
                hi = mid;
            }
        }
        if (lo < c->n && c->pos[lo] == iv->start - 1u) {
            return iv->start;
        }
    }
    return at;
}

/* Position up to which every register is free for iv. */
static void hard_limits(const NirRaState *s, uint32_t cls, const RaIv *iv,
                        uint32_t limit[32]) {
    const RaClass *c = &s->cls[cls];
    uint32_t call = first_clobber(s, &s->calls, iv);
    uint32_t r;
    for (r = 0; r < 32u; r++) {
        if ((c->regs >> r & 1u) == 0u) {
            limit[r] = 0;
            continue;
        }
        limit[r] = (c->caller >> r & 1u) != 0u ? call : NONE;
        if (cls == 0u && s->fixed[r].n > 0u) {
            uint32_t at = first_fixed(s, r, iv);
            if (at < limit[r]) {
                limit[r] = at;
            }
        }
    }
}

static uint32_t block_of(const NirFn *f, uint32_t pos) {
    uint32_t lo = 0;
    uint32_t hi = f->order.n - 1u;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo + 1u) / 2u;
        if (4u * f->blocks[f->order.v[mid]].pos_first <= pos) {
            lo = mid;
        } else {
            hi = mid - 1u;
        }
    }
    return lo;
}

/* How often moves at the start of a block run. The ones at a loop header run
 * on the way into the loop, unless the value also changes inside. */
static uint32_t boundary_depth(const NirFn *f, uint32_t i) {
    const NirBlock *b = &f->blocks[f->order.v[i]];
    if (b->cold) {
        return 0;
    }
    return b->depth - (b->loop == f->order.v[i] ? 1u : 0u);
}

/* The cheapest position p with lo < p <= hi to change the location: a block
 * boundary outside of the loops around hi, or hi itself. */
static uint32_t split_position(const NirFn *f, uint32_t lo, uint32_t hi) {
    uint32_t i = block_of(f, hi);
    uint32_t best = hi;
    uint32_t depth = f->blocks[f->order.v[i]].cold
                         ? 0u
                         : f->blocks[f->order.v[i]].depth;
    uint32_t n;
    for (n = 0; n < SCAN_BLOCKS && depth > 0u; n++) {
        uint32_t at = 4u * f->blocks[f->order.v[i]].pos_first;
        uint32_t d;
        if (at <= lo) {
            break;
        }
        d = boundary_depth(f, i);
        if (d < depth && at <= hi) {
            depth = d;
            best = at;
        }
        if (i == 0u) {
            break;
        }
        i--;
    }
    return best;
}

/* Split iv before pos; returns the piece from pos on, or NONE. */
static uint32_t split(NirFn *f, NirRaState *s, uint32_t id, uint32_t pos) {
    uint32_t nid = new_iv(f, s);
    RaIv *iv = &s->ivs[id];
    RaIv *n;
    uint32_t r;
    uint32_t lo;
    uint32_t hi;
    if (nid == NONE) {
        return NONE;
    }
    n = &s->ivs[nid];
    if (pos <= iv->start || pos >= iv->end) {
        (void)nir_fail(f, "invalid split in native register allocator");
        return NONE;
    }
    *n = *iv;
    n->split = true;
    n->reg = (uint8_t)NOREG;
    r = iv->cur;
    while (r > iv->r0 && s->ranges[r].from > pos) {
        r--;
    }
    while (s->ranges[r].to <= pos) {
        r++;
    }
    n->r0 = r;
    n->cur = r;
    if (s->ranges[r].from < pos) {
        n->start = pos;
        iv->end = pos;
        iv->rn = r + 1u;
    } else {
        n->start = s->ranges[r].from;
        iv->rn = r;
        iv->end = s->ranges[r - 1u].to;
    }
    lo = iv->u0;
    hi = iv->un;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (s->uses[mid].pos < pos) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    iv->un = lo;
    if (iv->cur >= iv->rn) {
        iv->cur = iv->rn - 1u;
    }
    n->u0 = lo;
    iv->next = nid;
    return nid;
}

static bool queue(NirFn *f, NirRaState *s, uint32_t iv) {
    return iv != NONE &&
           heap_push(f, &s->heap, &s->nheap, &s->cap_heap, iv, s, false);
}

/* First use at or after pos that wants a register at least this much. */
static uint32_t next_use(const NirRaState *s, const RaIv *iv, uint32_t pos,
                         uint8_t need) {
    uint32_t lo = iv->u0;
    uint32_t hi = iv->un;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (s->uses[mid].pos < pos) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    while (lo < iv->un && s->uses[lo].need < need) {
        lo++;
    }
    return lo < iv->un ? s->uses[lo].pos : NONE;
}

static uint32_t last_use_before(const NirRaState *s, const RaIv *iv,
                                uint32_t pos) {
    uint32_t lo = iv->u0;
    uint32_t hi = iv->un;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (s->uses[mid].pos < pos) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo > iv->u0 ? s->uses[lo - 1u].pos : iv->start;
}

/* The next use as the loop around pos sees it: a value that was used earlier
 * in the loop and stays live to its end is needed again after the back edge. */
static uint32_t next_use_in_loop(const NirFn *f, const NirRaState *s,
                                 const RaIv *iv, uint32_t pos,
                                 uint32_t loop_start, uint32_t loop_end) {
    uint32_t u = next_use(s, iv, pos, 1u);
    (void)f;
    if (u > loop_end && loop_end != 0u && iv->end >= loop_end) {
        const RaVal *v = &s->vals[iv->value];
        uint32_t lo = v->use0;
        uint32_t hi = v->use0 + v->usen;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (s->uses[mid].pos < loop_start) {
                lo = mid + 1u;
            } else {
                hi = mid;
            }
        }
        if (lo < v->use0 + v->usen && s->uses[lo].pos < pos) {
            return loop_end + (s->uses[lo].pos - loop_start);
        }
    }
    return u;
}

/* Put iv, or its rest, into memory until the next use that wants a register. */
static bool spill(NirFn *f, NirRaState *s, uint32_t id) {
    RaIv *iv = &s->ivs[id];
    uint32_t from = iv->start;
    uint32_t u = next_use(s, iv, (from | 3u) + 1u, 1u);
    iv->reg = (uint8_t)NOREG;
    if (next_use(s, iv, from, 2u) <= (from | 3u)) {
        return nir_fail(f, "no register for an operand");
    }
    if (u != NONE) {
        uint32_t hi = u & ~3u;
        uint32_t at;
        at = split_position(f, from, hi);
        return queue(f, s, split(f, s, id, at));
    }
    return true;
}

static void note_reg(NirFn *f, NirRaState *s, uint32_t cls, RaIv *iv,
                     uint32_t r) {
    RaVal *v = &s->vals[iv->value];
    iv->reg = (uint8_t)r;
    v->last_reg = (uint8_t)r;
    if (f->ins[iv->value].op == (uint8_t)N_PHI && v->phi_reg == NOREG) {
        v->phi_reg = (uint8_t)r;
    }
    if (v->phi != 0u && s->vals[v->phi].phi_reg == NOREG) {
        s->vals[v->phi].phi_reg = (uint8_t)r;
    }
    if (cls == 0u) {
        f->used_gpr |= 1u << r;
    } else {
        f->used_fpr |= 1u << r;
    }
}

static bool assign(NirFn *f, NirRaState *s, uint32_t cls, uint32_t id,
                   uint32_t r) {
    RaClass *c = &s->cls[cls];
    if ((c->busy >> r & 1u) != 0u) {
        return nir_fail(f, "register allocation conflict");
    }
    note_reg(f, s, cls, &s->ivs[id], r);
    c->busy |= 1u << r;
    c->active[r] = id;
    return true;
}

/* Registers worth trying first. */
static uint32_t hints(const NirFn *f, const NirRaState *s, const RaIv *iv,
                      uint8_t out[6]) {
    const RaVal *v = &s->vals[iv->value];
    const NirIns *in = &f->ins[iv->value];
    uint32_t n = 0;
    if (iv->un > iv->u0 && s->uses[iv->un - 1u].reg != NOREG) {
        out[n++] = s->uses[iv->un - 1u].reg;
    }
    if (iv->split) {
        if (v->last_reg != NOREG) {
            out[n++] = v->last_reg;
        }
        return n;
    }
    if (in->op == (uint8_t)N_PHI && v->phi_reg != NOREG) {
        out[n++] = v->phi_reg;
    }
    if (v->phi != 0u && s->vals[v->phi].phi_reg != NOREG) {
        out[n++] = s->vals[v->phi].phi_reg;
    }
    if (in->op == (uint8_t)N_PARAM || in->op == (uint8_t)N_PROJ) {
        if (NIR_LOC_KIND(in->aux) != NIR_LOC_IS_STK) {
            out[n++] = (uint8_t)NIR_LOC_INDEX(in->aux);
        }
    } else if (in->op != (uint8_t)N_PHI && in->op != (uint8_t)N_LOAD) {
        NirCons c;
        nir_constraints(f, in, &c);
        if (c.out != NOREG) {
            out[n++] = c.out;
        }
        if (in->a != 0u && s->vals[in->a].last_reg != NOREG &&
            is_fp(f->ins[in->a].ty) == is_fp(in->ty)) {
            out[n++] = s->vals[in->a].last_reg;
        }
    }
    return n;
}

static bool try_free(NirFn *f, NirRaState *s, uint32_t cls, uint32_t id,
                     bool *done) {
    static const uint8_t x64_order[16] = { XRAX, XRSI, XRDI, XR8,
                                           XR9,  XR10, XRDX, XRCX,
                                           XRBX, XRBP, XR12, XR13,
                                           XR14, XR15, XRSP, XR11 };
    RaClass *c = &s->cls[cls];
    RaIv *iv = &s->ivs[id];
    uint32_t limit[32];
    uint8_t want[6];
    uint32_t nwant;
    uint32_t i;
    uint32_t best = NOREG;
    uint32_t used = cls == 0u ? f->used_gpr : f->used_fpr;
    *done = false;
    hard_limits(s, cls, iv, limit);
    for (i = 0; i < 32u; i++) {
        if ((c->busy >> i & 1u) != 0u) {
            limit[i] = 0;
        }
    }
    if (iv->split) {
        for (i = 0; i < c->nidle; i++) {
            const RaIv *o = &s->ivs[c->idle[i]];
            if (limit[o->reg] > iv->start) {
                uint32_t at = intersection(s, iv, o);
                if (at < limit[o->reg]) {
                    limit[o->reg] = at;
                }
            }
        }
    }
    nwant = hints(f, s, iv, want);
    for (i = 0; i < nwant; i++) {
        if (want[i] < 32u && limit[want[i]] >= iv->end) {
            *done = true;
            return assign(f, s, cls, id, want[i]);
        }
    }
    for (i = 0; i < 32u; i++) {
        uint32_t r = i;
        if (cls == 0u && !f->m->target->arm64) {
            if (i >= 16u) {
                break;
            }
            r = x64_order[i];
        }
        if (limit[r] == 0u) {
            continue;
        }
        if (best == NOREG) {
            best = r;
            continue;
        }
        if (limit[r] >= iv->end) {
            /* Prefer registers that cost no save in the prologue. */
            bool r_free = (c->caller >> r & 1u) != 0u || (used >> r & 1u) != 0u;
            bool b_free =
                (c->caller >> best & 1u) != 0u || (used >> best & 1u) != 0u;
            if (limit[best] < iv->end || (r_free && !b_free)) {
                best = r;
            }
        } else if (limit[best] < iv->end && limit[r] > limit[best]) {
            best = r;
        }
    }
    if (best == NOREG) {
        return true;
    }
    if (limit[best] < iv->end) {
        uint32_t hi = limit[best] & ~3u;
        uint32_t lo;
        uint32_t at;
        if (hi <= iv->start) {
            return true;
        }
        lo = last_use_before(s, iv, hi + 1u);
        if (next_use(s, iv, iv->start + 1u, 1u) >= hi &&
            (iv->start & 3u) != 2u) {
            return true; /* nothing gained before it is lost again */
        }
        at = split_position(f, lo > iv->start ? lo : iv->start, hi);
        if (!queue(f, s, split(f, s, id, at))) {
            return false;
        }
    }
    *done = true;
    return assign(f, s, cls, id, best);
}

/* Take the register of the interval at active[r] from pos on. */
static bool evict(NirFn *f, NirRaState *s, uint32_t cls, uint32_t victim,
                  uint32_t pos) {
    RaClass *c = &s->cls[cls];
    RaIv *v = &s->ivs[victim];
    uint32_t r = v->reg;
    bool active = (c->busy >> r & 1u) != 0u && c->active[r] == victim;
    uint32_t at;
    uint32_t rest;
    if (active) {
        c->busy &= ~(1u << r);
    }
    if (v->start == pos) {
        return spill(f, s, victim);
    }
    at = split_position(f, last_use_before(s, v, pos), pos);
    if (at <= v->start) {
        at = pos;
    }
    rest = split(f, s, victim, at);
    if (rest == NONE) {
        return false;
    }
    if (s->ivs[rest].start > pos) {
        return queue(f, s, rest); /* pos is in a hole */
    }
    return spill(f, s, rest);
}

static bool blocked(NirFn *f, NirRaState *s, uint32_t cls, uint32_t id) {
    RaClass *c = &s->cls[cls];
    RaIv *iv = &s->ivs[id];
    uint32_t start = iv->start;
    uint32_t limit[32];
    uint32_t far[32];
    uint32_t r;
    uint32_t i;
    uint32_t best = NOREG;
    uint32_t first;
    uint32_t loop_start = 0;
    uint32_t loop_end = 0;
    uint32_t bi = block_of(f, start);
    const NirBlock *b = &f->blocks[f->order.v[bi]];
    bool def = !iv->split && (start & 3u) == 2u;
    bool must = def || next_use(s, iv, start, 2u) <= (start | 3u);
    if (b->loop != UINT32_MAX) {
        uint32_t e = bi;
        loop_start = 4u * f->blocks[b->loop].pos_first;
        while (e + 1u < f->order.n && e - bi < SCAN_BLOCKS &&
               nir_in_loop(f, f->order.v[e + 1u], b->loop)) {
            e++;
        }
        loop_end = 4u * f->blocks[f->order.v[e]].pos_last + 4u;
    }
    hard_limits(s, cls, iv, limit);
    for (r = 0; r < 32u; r++) {
        far[r] = limit[r] == 0u ? 0u : NONE;
        if ((c->busy >> r & 1u) != 0u && limit[r] != 0u) {
            const RaIv *a = &s->ivs[c->active[r]];
            uint32_t u = next_use_in_loop(f, s, a, start, loop_start,
                                          loop_end);
            if (a->start == start && (f->ins[a->value].ty != NT_NONE) &&
                next_use(s, a, start, 2u) <= (start | 3u)) {
                u = 0;
            }
            /* Operands of this very instruction stay where they are. */
            far[r] = u <= (start | 3u) ? 0u : u;
        }
    }
    if (iv->split) {
        for (i = 0; i < c->nidle; i++) {
            const RaIv *o = &s->ivs[c->idle[i]];
            uint32_t at;
            if (far[o->reg] == 0u) {
                continue;
            }
            at = intersection(s, iv, o);
            if (at != NONE) {
                uint32_t u = next_use(s, o, at, 1u);
                if (u < far[o->reg]) {
                    far[o->reg] = u;
                }
            }
        }
    }
    first = def ? start
                : next_use_in_loop(f, s, iv, start, loop_start, loop_end);
    for (r = 0; r < 32u; r++) {
        uint32_t reach = limit[r] < far[r] ? limit[r] : far[r];
        /* The register has to last beyond this instruction. */
        if (reach == 0u ||
            ((limit[r] & ~3u) <= start && limit[r] < iv->end)) {
            continue;
        }
        if (best == NOREG ||
            reach > (limit[best] < far[best] ? limit[best] : far[best])) {
            best = r;
        }
    }
    if (!must && (best == NOREG || far[best] <= first ||
                  (limit[best] <= first && limit[best] < iv->end))) {
        return spill(f, s, id);
    }
    if (best == NOREG) {
        return nir_fail(f, "no register for an operand");
    }
    if (limit[best] < iv->end) {
        uint32_t hi = limit[best] & ~3u;
        uint32_t lo = last_use_before(s, iv, hi + 1u);
        uint32_t at = split_position(f, lo > start ? lo : start, hi);
        if (!queue(f, s, split(f, s, id, at))) {
            return false;
        }
    }
    if ((c->busy >> best & 1u) != 0u &&
        !evict(f, s, cls, c->active[best], start)) {
        return false;
    }
    if (s->ivs[id].split) {
        i = 0;
        while (i < c->nidle) {
            uint32_t o = c->idle[i];
            if (s->ivs[o].reg == best &&
                intersection(s, &s->ivs[id], &s->ivs[o]) != NONE) {
                /* It keeps the register up to its current hole. */
                uint32_t rest = split(f, s, o, start);
                uint32_t k;
                if (rest == NONE || !queue(f, s, rest)) {
                    return false;
                }
                /* What is left ends before start: rebuild the heap. */
                c->idle[i] = c->idle[--c->nidle];
                {
                    uint32_t n = c->nidle;
                    c->nidle = 0;
                    for (k = 0; k < n; k++) {
                        uint32_t x = c->idle[k];
                        if (!heap_push(f, &c->idle, &c->nidle, &c->cap_idle,
                                       x, s, true)) {
                            return false;
                        }
                    }
                }
                i = 0;
                continue;
            }
            i++;
        }
    }
    return assign(f, s, cls, id, best);
}

static bool scan(NirFn *f, NirRaState *s) {
    uint32_t next = 0;
    uint32_t n = s->order.n;
    s->nheap = 0;
    while (next < n || s->nheap > 0u) {
        uint32_t id;
        uint32_t cls;
        bool done;
        if (s->nheap > 0u &&
            (next == n || s->ivs[s->heap[0]].start <= s->ivs[next].start)) {
            id = heap_pop(s->heap, &s->nheap, s, false);
        } else {
            id = next++; /* the first pieces are numbered in this order */
        }
        cls = is_fp(f->ins[s->ivs[id].value].ty) ? 1u : 0u;
        if (!advance(f, s, &s->cls[cls], s->ivs[id].start) ||
            !try_free(f, s, cls, id, &done) ||
            (!done && !blocked(f, s, cls, id))) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Resolution                                                           */
/* ------------------------------------------------------------------ */

static NirLoc piece_loc(const NirFn *f, const NirRaState *s, uint32_t iv) {
    const RaIv *p = &s->ivs[iv];
    NirLoc l;
    memset(&l, 0, sizeof(l));
    l.ty = f->ins[p->value].ty;
    if (p->reg != NOREG) {
        l.kind = is_fp(l.ty) ? (uint8_t)NL_FPR : (uint8_t)NL_GPR;
        l.idx = p->reg;
    } else {
        l.kind = (uint8_t)NL_SLOT;
        l.idx = s->vals[p->value].slot;
    }
    return l;
}

static bool add_move(NirFn *f, uint64_t key, NirLoc src, NirLoc dst) {
    NirMove *m;
    if (src.kind == (uint8_t)NL_NONE ||
        (src.kind == dst.kind && src.idx == dst.idx)) {
        return true;
    }
    if (!reserve(f, (void **)&f->moves, &f->cap_moves,
                 (uint64_t)f->nmoves + 1u, sizeof(NirMove))) {
        return false;
    }
    m = &f->moves[f->nmoves++];
    m->key = key;
    m->src = src;
    m->dst = dst;
    return true;
}

static float frequency(const NirFn *f, uint32_t block) {
    const NirBlock *b = &f->blocks[f->order.v[block]];
    float w = b->cold ? 0.001f : 1.0f;
    uint32_t k;
    for (k = 0; k < b->depth && k < 8u; k++) {
        w *= 8.0f;
    }
    return w;
}

/* A slot is free again once its value is dead for good. */
static bool assign_slot(NirFn *f, NirRaState *s, RaVal *v, uint32_t end) {
    uint32_t i;
    for (i = f->nslots; i > 0u && f->nslots - i < 64u; i--) {
        if (s->slot_end[i - 1u] <= s->ivs[v->iv].start) {
            break;
        }
    }
    if (i == 0u || f->nslots - i >= 64u) {
        if (!reserve(f, (void **)&s->slot_end, &s->cap_slot_end,
                     (uint64_t)f->nslots + 1u, sizeof(uint32_t))) {
            return false;
        }
        i = ++f->nslots;
    }
    v->slot = i - 1u;
    s->slot_end[i - 1u] = end;
    return true;
}

/* Pieces are looked up at increasing positions along a chain. */
static uint32_t piece_at(const NirRaState *s, uint32_t from, uint32_t pos) {
    uint32_t p = from;
    while (s->ivs[p].next != NONE && s->ivs[s->ivs[p].next].start <= pos) {
        p = s->ivs[p].next;
    }
    return p;
}

/* Moves of a value that lives in more than one place. The first pass (emit
 * false) only adds up how often it would be stored. */
static bool connect(NirFn *f, NirRaState *s, uint32_t v, bool emit,
                    bool at_def, float *cost) {
    const RaVal *val = &s->vals[v];
    uint32_t p;
    uint32_t r;
    const RaIv *first = &s->ivs[val->iv];
    uint32_t range_end = first->rn;
    uint32_t def_block = block_of(f, val->def);
    for (p = val->iv; s->ivs[p].next != NONE; p = s->ivs[p].next) {
        uint32_t q = s->ivs[p].next;
        uint32_t at = s->ivs[q].start;
        uint32_t bi;
        NirLoc a;
        NirLoc b;
        range_end = s->ivs[q].rn;
        if (s->ivs[p].end < at) {
            continue; /* a hole between them: block edges connect them */
        }
        bi = block_of(f, at);
        if (at == 4u * f->blocks[f->order.v[bi]].pos_first) {
            continue;
        }
        a = piece_loc(f, s, p);
        b = piece_loc(f, s, q);
        if (b.kind == (uint8_t)NL_SLOT && a.kind != (uint8_t)NL_SLOT) {
            *cost += frequency(f, bi);
            if (at_def) {
                continue;
            }
        }
        if (emit && !add_move(f, NIR_MOVE_KEY(at / 4u, NIR_MOVE_SPLIT), a,
                              b)) {
            return false;
        }
    }
    /* Every block the value is live into. */
    p = val->iv;
    for (r = first->r0; r < range_end; r++) {
        uint32_t from = s->ranges[r].from;
        uint32_t to = s->ranges[r].to;
        uint32_t bi = block_of(f, from);
        if (from != 4u * f->blocks[f->order.v[bi]].pos_first ||
            bi == def_block) {
            bi++;
        }
        for (; bi < f->order.n; bi++) {
            uint32_t id = f->order.v[bi];
            const NirBlock *b = &f->blocks[id];
            uint32_t at = 4u * b->pos_first;
            NirLoc in;
            uint32_t k;
            if (at >= to) {
                break;
            }
            p = piece_at(s, p, at);
            in = piece_loc(f, s, p);
            for (k = 0; k < b->npreds; k++) {
                uint32_t pred = f->preds.v[b->preds + k];
                uint32_t end = 4u * f->blocks[pred].pos_last + 3u;
                NirLoc out = piece_loc(
                    f, s, piece_at(s, end >= at ? p : val->iv, end));
                uint64_t key;
                if (out.kind == in.kind && out.idx == in.idx) {
                    continue;
                }
                if (in.kind == (uint8_t)NL_SLOT) {
                    *cost += frequency(f, b->npreds == 1u ? bi
                                                          : s->index[pred]);
                    if (at_def) {
                        continue;
                    }
                }
                key = b->npreds == 1u
                          ? NIR_MOVE_KEY(b->pos_first, NIR_MOVE_ENTER)
                          : NIR_MOVE_KEY(f->blocks[pred].pos_last,
                                         NIR_MOVE_LEAVE);
                if (emit && !add_move(f, key, out, in)) {
                    return false;
                }
            }
        }
    }
    return true;
}

static int cmp_move(const void *a, const void *b) {
    const NirMove *x = (const NirMove *)a;
    const NirMove *y = (const NirMove *)b;
    if (x->key != y->key) {
        return x->key < y->key ? -1 : 1;
    }
    if (x->dst.kind != y->dst.kind) {
        return x->dst.kind < y->dst.kind ? -1 : 1;
    }
    return x->dst.idx < y->dst.idx ? -1 : (x->dst.idx > y->dst.idx ? 1 : 0);
}

static NirLoc fixed_loc(uint32_t l, uint8_t ty) {
    NirLoc r;
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    r.idx = NIR_LOC_INDEX(l);
    r.kind = NIR_LOC_KIND(l) == NIR_LOC_IS_GPR   ? (uint8_t)NL_GPR
             : NIR_LOC_KIND(l) == NIR_LOC_IS_FPR ? (uint8_t)NL_FPR
                                                 : (uint8_t)NL_IN;
    return r;
}

static bool resolve_moves(NirFn *f, NirRaState *s) {
    uint32_t i;
    uint32_t k;
    f->nmoves = 0;
    f->nslots = 0;
    for (i = 0; i < s->order.n; i++) {
        uint32_t v = s->order.v[i];
        RaVal *val = &s->vals[v];
        bool memory = false;
        bool split_up = s->ivs[val->iv].next != NONE;
        uint32_t end = 0;
        uint32_t p;
        for (p = val->iv; p != NONE; p = s->ivs[p].next) {
            memory = memory || s->ivs[p].reg == NOREG;
            end = s->ivs[p].end;
        }
        if (memory && !assign_slot(f, s, val, end)) {
            return false;
        }
        for (p = val->iv; p != NONE; p = s->ivs[p].next) {
            NirLoc l = piece_loc(f, s, p);
            for (k = s->ivs[p].u0; k < s->ivs[p].un; k++) {
                const RaUse *u = &s->uses[k];
                if ((u->loc & ARG_LOC) != 0u) {
                    f->arg_locs[u->loc & ~ARG_LOC] = l;
                } else {
                    f->locs[u->loc] = l;
                }
            }
        }
        if (split_up) {
            float cost = 0.0f;
            bool at_def = memory; /* a value defined in its slot stays there */
            if (memory && s->ivs[val->iv].reg != NOREG) {
                uint32_t at = val->def / 4u;
                uint32_t bi = block_of(f, val->def);
                NirLoc slot;
                if (!connect(f, s, v, false, false, &cost)) {
                    return false;
                }
                at_def = cost >= frequency(f, bi);
                if (at_def) {
                    if ((val->def & 3u) != 0u) {
                        at++;
                    }
                    slot = piece_loc(f, s, val->iv);
                    slot.kind = (uint8_t)NL_SLOT;
                    slot.idx = val->slot;
                    if (!add_move(f, NIR_MOVE_KEY(at, NIR_MOVE_SPLIT),
                                  piece_loc(f, s, val->iv), slot)) {
                        return false;
                    }
                }
            }
            if (!connect(f, s, v, true, at_def, &cost)) {
                return false;
            }
        }
    }
    /* Results, parameters, and phis. */
    for (i = 0; i < f->order.n; i++) {
        const NirBlock *b = &f->blocks[f->order.v[i]];
        uint32_t p = b->pos_first;
        NVal v;
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            const NirIns *in = &f->ins[v];
            NirLoc dst;
            if (in->ty == (uint8_t)NT_NONE) {
                p += takes_position(in) ? 1u : 0u;
                continue;
            }
            dst = piece_loc(f, s, s->vals[v].iv);
            if (in->op == (uint8_t)N_PHI) {
                for (k = 0; k < b->npreds; k++) {
                    uint32_t pred = f->preds.v[b->preds + k];
                    if (!add_move(f,
                                  NIR_MOVE_KEY(f->blocks[pred].pos_last,
                                               NIR_MOVE_LEAVE),
                                  f->arg_locs[in->aux + k], dst)) {
                        return false;
                    }
                }
            } else if (in->op == (uint8_t)N_PARAM ||
                       in->op == (uint8_t)N_PROJ) {
                if (s->vals[v].usen > 0u &&
                    !add_move(f, NIR_MOVE_KEY(p, NIR_MOVE_ENTER),
                              fixed_loc(in->aux, in->ty), dst)) {
                    return false;
                }
            } else {
                NirCons c;
                nir_constraints(f, in, &c);
                f->locs[4u * p + 3u] = dst;
                p++;
                if (c.out != NOREG &&
                    !add_move(f, NIR_MOVE_KEY(p, NIR_MOVE_ENTER),
                              fixed_loc(NIR_LOC_GPR(c.out), in->ty), dst)) {
                    return false;
                }
            }
        }
    }
    if (f->nmoves > 1u) {
        qsort(f->moves, f->nmoves, sizeof(NirMove), cmp_move);
    }
    return true;
}

bool nir_allocate(NirFn *f) {
    NirRaState *s = f->rs;
    const NirTarget *t = f->m->target;
    uint32_t i;
    if (s == NULL) {
        s = (NirRaState *)calloc(1, sizeof(NirRaState));
        if (s == NULL) {
            return nir_fail(f, "out of memory in native code generation");
        }
        f->rs = s;
    }
    f->used_gpr = 0;
    f->used_fpr = 0;
    s->calls.n = 0;
    for (i = 0; i < 32u; i++) {
        s->fixed[i].n = 0;
    }
    for (i = 0; i < 2u; i++) {
        s->cls[i].busy = 0;
        s->cls[i].nidle = 0;
    }
    s->cls[0].caller = t->gpr_caller;
    s->cls[0].regs = t->gpr_caller | t->gpr_callee;
    s->cls[1].caller = t->fpr_caller;
    s->cls[1].regs = t->fpr_caller | t->fpr_callee;
    prepare(f);
    return f->err == NULL && number(f, s) && build_intervals(f, s) &&
           scan(f, s) && resolve_moves(f, s);
}

void nir_allocate_free(NirFn *f) {
    NirRaState *s = f->rs;
    uint32_t i;
    if (s == NULL) {
        return;
    }
    free(s->vals);
    free(s->uses);
    free(s->ranges);
    free(s->ivs);
    free(s->blk);
    free(s->index);
    free(s->heap);
    free(s->order.v);
    free(s->work.v);
    free(s->touched.v);
    free(s->calls.pos);
    for (i = 0; i < 32u; i++) {
        free(s->fixed[i].pos);
    }
    free(s->cls[0].idle);
    free(s->cls[1].idle);
    free(s->slot_end);
    free(s);
    f->rs = NULL;
}
