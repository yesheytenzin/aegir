#include "codegen/nir.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Targets                                                              */
/* ------------------------------------------------------------------ */

/* RSP holds the frame; R11, XMM14, and XMM15 are emitter scratch. */
static const NirTarget target_x64 = {
    .arm64 = false,
    .gpr_caller = (1u << XRAX) | (1u << XRCX) | (1u << XRDX) | (1u << XRSI) |
                  (1u << XRDI) | (1u << XR8) | (1u << XR9) | (1u << XR10),
    .gpr_callee = (1u << XRBX) | (1u << XRBP) | (1u << XR12) | (1u << XR13) |
                  (1u << XR14) | (1u << XR15),
    .fpr_caller = 0x3FFFu,
    .fpr_callee = 0u,
    .arg_gpr = { XRDI, XRSI, XRDX, XRCX, XR8, XR9, 0, 0 },
    .ret_gpr = { XRAX, XRDX, XRCX, XRSI },
    .nargs_gpr = 6u,
    .nargs_fpr = 8u,
    .nret_gpr = 4u,
    .nret_fpr = 4u
};

/* X12-X15 and V30-V31 are emitter scratch, X16/X17 encoder scratch. X18 is
 * the platform register; X29 and X30 hold the frame record. */
static const NirTarget target_arm64 = {
    .arm64 = true,
    .gpr_caller = 0x0FFFu,
    .gpr_callee = 0x1FF80000u,
    .fpr_caller = 0x3FFF00FFu,
    .fpr_callee = 0x0000FF00u,
    .arg_gpr = { 0, 1, 2, 3, 4, 5, 6, 7 },
    .ret_gpr = { 0, 1, 2, 3 },
    .nargs_gpr = 8u,
    .nargs_fpr = 8u,
    .nret_gpr = 4u,
    .nret_fpr = 4u
};

const NirTarget *nir_target(bool arm64) {
    return arm64 ? &target_arm64 : &target_x64;
}

/* ------------------------------------------------------------------ */
/* Storage                                                              */
/* ------------------------------------------------------------------ */

typedef struct NirIntern {
    uint32_t gen;
    NVal v;
} NirIntern;

bool nir_fail(NirFn *f, const char *msg) {
    if (f->err == NULL) {
        f->err = msg;
    }
    return false;
}

/* Grow *p (n elements of size sz in use) to hold at least need elements. */
static bool grow(void **p, uint32_t *cap, uint64_t need, size_t sz) {
    uint64_t nc = *cap == 0u ? 64u : *cap;
    void *q;
    if (need <= *cap) {
        return true;
    }
    while (nc < need) {
        nc *= 2u;
    }
    if (nc > UINT32_MAX || nc > SIZE_MAX / sz) {
        return false;
    }
    q = realloc(*p, (size_t)nc * sz);
    if (q == NULL) {
        return false;
    }
    *p = q;
    *cap = (uint32_t)nc;
    return true;
}

bool nir_push32(NirFn *f, NirVec32 *vec, uint32_t v) {
    if (vec->n == vec->cap &&
        !grow((void **)&vec->v, &vec->cap, (uint64_t)vec->n + 1u,
              sizeof(uint32_t))) {
        return nir_fail(f, "out of memory in native code generation");
    }
    vec->v[vec->n++] = v;
    return true;
}

uint32_t nir_rt_sym(const NirModule *m, NirRt fn) {
    static const char *const names[NRT_COUNT] = {
#define NIR_RT_NAME(name) #name,
        NIR_RT_LIST(NIR_RT_NAME)
#undef NIR_RT_NAME
    };
    if (m->rt_syms[fn] == UINT32_MAX) {
        m->rt_syms[fn] = x64_undef_sym(m->as, names[fn]);
    }
    return m->rt_syms[fn];
}

void nir_fn_init(NirFn *f, const NirModule *m) {
    memset(f, 0, sizeof(*f));
    f->m = m;
    f->nins = 1u;
}

bool nir_fn_begin(NirFn *f, const BcFunction *bc) {
    f->bc = bc;
    f->err = NULL;
    f->nins = 0;
    f->nblocks = 0;
    f->args.n = 0;
    f->preds.n = 0;
    f->rpo.n = 0;
    f->order.n = 0;
    f->ncalls = 0;
    f->nobjs = 0;
    f->out_bytes = 0;
    f->has_call = false;
    f->intern_gen++;
    (void)nir_new_ins(f, N_NOP, NT_NONE); /* value 0 means "none" */
    return f->err == NULL;
}

void nir_fn_free(NirFn *f) {
    nir_build_free(f);
    nir_optimize_free(f);
    nir_allocate_free(f);
    free(f->ins);
    free(f->blocks);
    free(f->args.v);
    free(f->preds.v);
    free(f->rpo.v);
    free(f->order.v);
    free(f->calls);
    free(f->objs);
    free(f->intern);
    free(f->linear.v);
    free(f->locs);
    free(f->arg_locs);
    free(f->moves);
    memset(f, 0, sizeof(*f));
}

/* Value 0 doubles as the sink for allocation failures, so callers can check
 * f->err once per phase instead of after every instruction. */
NVal nir_new_ins(NirFn *f, NirOp op, NirTy ty) {
    NirIns *in;
    if (f->nins >= f->cap_ins &&
        !grow((void **)&f->ins, &f->cap_ins, (uint64_t)f->nins + 1u,
              sizeof(NirIns))) {
        (void)nir_fail(f, "out of memory in native code generation");
        return 0;
    }
    in = &f->ins[f->nins];
    memset(in, 0, sizeof(*in));
    in->op = (uint8_t)op;
    in->ty = (uint8_t)ty;
    in->block = UINT32_MAX;
    return f->nins++;
}

uint32_t nir_new_block(NirFn *f) {
    NirBlock *b;
    if (f->nblocks >= f->cap_blocks &&
        !grow((void **)&f->blocks, &f->cap_blocks, (uint64_t)f->nblocks + 1u,
              sizeof(NirBlock))) {
        (void)nir_fail(f, "out of memory in native code generation");
        return 0;
    }
    b = &f->blocks[f->nblocks];
    memset(b, 0, sizeof(*b));
    b->rpo = UINT32_MAX;
    b->loop = UINT32_MAX;
    b->loop_parent = UINT32_MAX;
    return f->nblocks++;
}

void nir_append(NirFn *f, uint32_t block, NVal v) {
    NirBlock *b = &f->blocks[block];
    NirIns *in = &f->ins[v];
    if (f->err != NULL) {
        return;
    }
    in->block = block;
    in->prev = b->last;
    in->next = 0;
    if (b->last != 0u) {
        f->ins[b->last].next = v;
    } else {
        b->first = v;
    }
    b->last = v;
}

void nir_insert_before(NirFn *f, NVal at, NVal v) {
    NirIns *ai = &f->ins[at];
    NirIns *in = &f->ins[v];
    NirBlock *b = &f->blocks[ai->block];
    if (f->err != NULL) {
        return;
    }
    in->block = ai->block;
    in->prev = ai->prev;
    in->next = at;
    if (ai->prev != 0u) {
        f->ins[ai->prev].next = v;
    } else {
        b->first = v;
    }
    ai->prev = v;
}

void nir_unlink(NirFn *f, NVal v) {
    NirIns *in = &f->ins[v];
    NirBlock *b;
    if (in->block == UINT32_MAX) {
        return;
    }
    b = &f->blocks[in->block];
    if (in->prev != 0u) {
        f->ins[in->prev].next = in->next;
    } else {
        b->first = in->next;
    }
    if (in->next != 0u) {
        f->ins[in->next].prev = in->prev;
    } else {
        b->last = in->prev;
    }
    in->block = UINT32_MAX;
    in->prev = 0;
    in->next = 0;
}

/* ------------------------------------------------------------------ */
/* Interned values                                                      */
/* ------------------------------------------------------------------ */

static uint32_t intern_hash(NirOp op, NirTy ty, uint32_t aux, int64_t imm) {
    uint64_t h = (uint64_t)imm * UINT64_C(0x9E3779B97F4A7C15);
    h ^= ((uint64_t)aux << 8) ^ ((uint64_t)op << 3) ^ (uint64_t)ty;
    h *= UINT64_C(0xD6E8FEB86659FD93);
    return (uint32_t)(h >> 32);
}

static bool intern_grow(NirFn *f) {
    uint32_t ncap = f->cap_intern == 0u ? 256u : f->cap_intern * 2u;
    NirIntern *old = f->intern;
    NirIntern *t = (NirIntern *)calloc(ncap, sizeof(NirIntern));
    uint32_t i;
    if (t == NULL) {
        return nir_fail(f, "out of memory in native code generation");
    }
    for (i = 0; i < f->cap_intern; i++) {
        const NirIns *in;
        uint32_t h;
        if (old[i].gen != f->intern_gen) {
            continue;
        }
        in = &f->ins[old[i].v];
        h = intern_hash((NirOp)in->op, (NirTy)in->ty, in->aux, in->imm);
        while (t[h & (ncap - 1u)].gen == f->intern_gen) {
            h++;
        }
        t[h & (ncap - 1u)] = old[i];
    }
    free(old);
    f->intern = t;
    f->cap_intern = ncap;
    return true;
}

NVal nir_remat(NirFn *f, NirOp op, NirTy ty, uint32_t aux, int64_t imm) {
    uint32_t h;
    uint32_t used = 0;
    NVal v;
    if (f->cap_intern == 0u && !intern_grow(f)) {
        return 0;
    }
    h = intern_hash(op, ty, aux, imm);
    for (;;) {
        NirIntern *e = &f->intern[h & (f->cap_intern - 1u)];
        const NirIns *in;
        if (e->gen != f->intern_gen) {
            v = nir_new_ins(f, op, ty);
            if (v == 0u) {
                return 0;
            }
            f->ins[v].aux = aux;
            f->ins[v].imm = imm;
            e->gen = f->intern_gen;
            e->v = v;
            break;
        }
        in = &f->ins[e->v];
        if (in->op == (uint8_t)op && in->ty == (uint8_t)ty &&
            in->aux == aux && in->imm == imm) {
            return e->v;
        }
        h++;
        used++;
    }
    if (used > 16u) {
        (void)intern_grow(f);
    }
    return v;
}

NVal nir_const(NirFn *f, NirTy ty, int64_t imm) {
    if (ty == NT_I32 || ty == NT_F32) {
        imm = (int64_t)(int32_t)(uint32_t)((uint64_t)imm & UINT32_MAX);
    }
    return nir_remat(f, N_CONST, ty, 0, imm);
}

bool nir_is_const(const NirFn *f, NVal v, int64_t *out) {
    const NirIns *in = &f->ins[v];
    if (v == 0u || in->op != (uint8_t)N_CONST) {
        return false;
    }
    *out = in->imm;
    return true;
}

bool nir_fits_i32(int64_t v) { return v >= INT32_MIN && v <= INT32_MAX; }

/* ------------------------------------------------------------------ */
/* Operation classes                                                    */
/* ------------------------------------------------------------------ */

bool nir_is_terminator(NirOp op) {
    return op == N_JMP || op == N_BR || op == N_FBR || op == N_RET ||
           op == N_TRAP;
}

bool nir_is_remat(const NirIns *in) {
    return in->op == (uint8_t)N_CONST || in->op == (uint8_t)N_OBJ ||
           in->op == (uint8_t)N_OUT || in->op == (uint8_t)N_SYM ||
           in->op == (uint8_t)N_LABEL;
}

bool nir_is_pure(const NirIns *in) {
    switch ((NirOp)in->op) {
    case N_ADDO: case N_SUBO: case N_MULO: case N_NEGO:
    case N_STORE: case N_MEMCPY: case N_MEMZERO:
    case N_TLSSTORE:
    case N_ALOAD: case N_ASTORE: case N_AADD: case N_ACAS:
    case N_CHK: case N_CHKDIVO:
    case N_CALL: case N_SETLOC: case N_FENTER: case N_FLEAVE:
    case N_JMP: case N_BR: case N_FBR: case N_RET: case N_TRAP:
        return false;
    default:
        return true;
    }
}

XCond nir_negate(XCond cc) { return (XCond)((unsigned)cc ^ 1u); }

XCond nir_swap(XCond cc) {
    switch (cc) {
    case XCC_JB: return XCC_JA;
    case XCC_JA: return XCC_JB;
    case XCC_JAE: return XCC_JBE;
    case XCC_JBE: return XCC_JAE;
    case XCC_JL: return XCC_JG;
    case XCC_JG: return XCC_JL;
    case XCC_JGE: return XCC_JLE;
    case XCC_JLE: return XCC_JGE;
    default: return cc;
    }
}

/* ------------------------------------------------------------------ */
/* Control-flow analysis                                                */
/* ------------------------------------------------------------------ */

bool nir_dominates(const NirFn *f, uint32_t a, uint32_t b) {
    return f->blocks[a].dom_in <= f->blocks[b].dom_in &&
           f->blocks[b].dom_out <= f->blocks[a].dom_out;
}

bool nir_in_loop(const NirFn *f, uint32_t block, uint32_t header) {
    uint32_t h = f->blocks[block].loop;
    while (h != UINT32_MAX) {
        if (h == header) {
            return true;
        }
        h = f->blocks[h].loop_parent;
    }
    return false;
}

static bool build_preds(NirFn *f) {
    uint32_t i;
    uint32_t s;
    uint32_t at = 0;
    for (i = 0; i < f->nblocks; i++) {
        f->blocks[i].npreds = 0;
    }
    for (i = 0; i < f->rpo.n; i++) {
        const NirBlock *b = &f->blocks[f->rpo.v[i]];
        for (s = 0; s < b->nsucc; s++) {
            f->blocks[b->succ[s]].npreds++;
        }
    }
    f->preds.n = 0;
    for (i = 0; i < f->rpo.n; i++) {
        NirBlock *b = &f->blocks[f->rpo.v[i]];
        uint32_t k;
        b->preds = at;
        at += b->npreds;
        for (k = 0; k < b->npreds; k++) {
            if (!nir_push32(f, &f->preds, 0)) {
                return false;
            }
        }
        b->npreds = 0;
    }
    for (i = 0; i < f->rpo.n; i++) {
        uint32_t id = f->rpo.v[i];
        for (s = 0; s < f->blocks[id].nsucc; s++) {
            NirBlock *t = &f->blocks[f->blocks[id].succ[s]];
            f->preds.v[t->preds + t->npreds++] = id;
        }
    }
    return true;
}

/* Depth-first numbering. order_hint: visit the successor that leaves the
 * current loop first, so loops stay contiguous in reverse postorder. */
static bool number_blocks(NirFn *f, uint32_t *stack, uint8_t *phase) {
    uint32_t sp = 0;
    uint32_t n = 0;
    uint32_t i;
    memset(phase, 0, f->nblocks);
    for (i = 0; i < f->nblocks; i++) {
        f->blocks[i].rpo = UINT32_MAX;
    }
    f->rpo.n = 0;
    stack[sp++] = 0;
    phase[0] = 1u;
    while (sp > 0u) {
        uint32_t id = stack[sp - 1u];
        const NirBlock *b = &f->blocks[id];
        uint32_t k = phase[id] - 1u;
        uint32_t t;
        if (k >= b->nsucc) {
            sp--;
            if (!nir_push32(f, &f->rpo, id)) {
                return false;
            }
            n++;
            continue;
        }
        phase[id]++;
        if (b->nsucc == 2u) {
            /* What is visited last comes next in the order: the taken side,
             * unless the other one stays in a deeper loop. */
            uint32_t d0 = f->blocks[b->succ[0]].depth;
            uint32_t d1 = f->blocks[b->succ[1]].depth;
            uint32_t first = d0 >= d1 ? 1u : 0u;
            k = k == 0u ? first : 1u - first;
        }
        t = b->succ[k];
        if (phase[t] == 0u) {
            phase[t] = 1u;
            stack[sp++] = t;
        }
    }
    for (i = 0; i < n / 2u; i++) {
        uint32_t t = f->rpo.v[i];
        f->rpo.v[i] = f->rpo.v[n - 1u - i];
        f->rpo.v[n - 1u - i] = t;
    }
    for (i = 0; i < n; i++) {
        f->blocks[f->rpo.v[i]].rpo = i;
    }
    return true;
}

static void compute_dominators(NirFn *f, uint32_t *stack) {
    bool changed = true;
    uint32_t i;
    uint32_t n = 0;
    uint32_t sp = 0;
    /* Child lists reuse dom_in (first child) and dom_out (next sibling). */
    for (i = 0; i < f->rpo.n; i++) {
        f->blocks[f->rpo.v[i]].idom = UINT32_MAX;
    }
    f->blocks[0].idom = 0;
    while (changed) {
        changed = false;
        for (i = 1; i < f->rpo.n; i++) {
            uint32_t id = f->rpo.v[i];
            NirBlock *b = &f->blocks[id];
            uint32_t d = UINT32_MAX;
            uint32_t k;
            for (k = 0; k < b->npreds; k++) {
                uint32_t p = f->preds.v[b->preds + k];
                if (f->blocks[p].idom == UINT32_MAX) {
                    continue;
                }
                if (d == UINT32_MAX) {
                    d = p;
                    continue;
                }
                while (d != p) {
                    while (f->blocks[p].rpo > f->blocks[d].rpo) {
                        p = f->blocks[p].idom;
                    }
                    while (f->blocks[d].rpo > f->blocks[p].rpo) {
                        d = f->blocks[d].idom;
                    }
                }
            }
            if (d != b->idom) {
                b->idom = d;
                changed = true;
            }
        }
    }
    for (i = 0; i < f->rpo.n; i++) {
        f->blocks[f->rpo.v[i]].dom_in = UINT32_MAX;
        f->blocks[f->rpo.v[i]].dom_out = UINT32_MAX;
    }
    for (i = f->rpo.n; i > 1u; i--) {
        uint32_t id = f->rpo.v[i - 1u];
        NirBlock *b = &f->blocks[id];
        NirBlock *p = &f->blocks[b->idom];
        b->dom_out = p->dom_in;
        p->dom_in = id;
    }
    stack[sp++] = 0;
    while (sp > 0u) {
        uint32_t id = stack[sp - 1u];
        NirBlock *b = &f->blocks[id & 0x7FFFFFFFu];
        uint32_t child;
        if ((id & 0x80000000u) != 0u) {
            b->dom_out = n;
            sp--;
            continue;
        }
        /* Second visits are marked in the stack slot. */
        stack[sp - 1u] = id | 0x80000000u;
        child = b->dom_in;
        b->dom_in = n++;
        while (child != UINT32_MAX) {
            uint32_t next = f->blocks[child].dom_out;
            stack[sp++] = child;
            child = next;
        }
    }
}

/* Natural loops from back edges, innermost first by processing headers in
 * reverse RPO. Bodies are found by walking predecessors; a block already in
 * an inner loop is skipped through its outermost known header. */
static void compute_loops(NirFn *f, uint32_t *stack) {
    uint32_t i;
    for (i = 0; i < f->nblocks; i++) {
        f->blocks[i].loop = UINT32_MAX;
        f->blocks[i].loop_parent = UINT32_MAX;
        f->blocks[i].depth = 0;
    }
    for (i = f->rpo.n; i > 0u; i--) {
        uint32_t h = f->rpo.v[i - 1u];
        NirBlock *hb = &f->blocks[h];
        uint32_t sp = 0;
        uint32_t k;
        bool header = false;
        for (k = 0; k < hb->npreds; k++) {
            uint32_t p = f->preds.v[hb->preds + k];
            if (nir_dominates(f, h, p)) {
                header = true;
                if (p != h) {
                    stack[sp++] = p;
                }
            }
        }
        if (!header) {
            continue;
        }
        /* h itself cannot have been claimed by an inner loop. */
        hb->loop = h;
        while (sp > 0u) {
            uint32_t b = stack[--sp];
            uint32_t top = b;
            const NirBlock *tb;
            if (f->blocks[b].loop != UINT32_MAX) {
                top = f->blocks[b].loop;
                while (f->blocks[top].loop_parent != UINT32_MAX) {
                    top = f->blocks[top].loop_parent;
                }
                if (top == h) {
                    continue;
                }
                f->blocks[top].loop_parent = h;
            } else {
                f->blocks[b].loop = h;
            }
            tb = &f->blocks[top];
            for (k = 0; k < tb->npreds; k++) {
                uint32_t p = f->preds.v[tb->preds + k];
                /* Preds inside the inner loop find their way back to top and
                 * stop there; irreducible entries are not dominated by h. */
                if (p != h && nir_dominates(f, h, p)) {
                    stack[sp++] = p;
                }
            }
        }
    }
    for (i = 0; i < f->rpo.n; i++) {
        NirBlock *b = &f->blocks[f->rpo.v[i]];
        if (b->loop == UINT32_MAX) {
            continue;
        }
        if (b->loop == f->rpo.v[i]) {
            b->depth = b->loop_parent == UINT32_MAX
                           ? 1u
                           : f->blocks[b->loop_parent].depth + 1u;
        } else {
            b->depth = f->blocks[b->loop].depth;
        }
    }
}

static bool layout_order(NirFn *f) {
    uint32_t i;
    uint32_t pass;
    for (i = f->rpo.n; i > 0u; i--) {
        NirBlock *b = &f->blocks[f->rpo.v[i - 1u]];
        const NirIns *t = b->last != 0u ? &f->ins[b->last] : NULL;
        uint32_t s;
        b->cold = b->nsucc > 0u || (t != NULL && t->op == (uint8_t)N_TRAP);
        for (s = 0; s < b->nsucc; s++) {
            const NirBlock *t2 = &f->blocks[b->succ[s]];
            if (t2->rpo <= b->rpo || !t2->cold) {
                b->cold = false;
            }
        }
    }
    f->order.n = 0;
    for (pass = 0; pass < 2u; pass++) {
        for (i = 0; i < f->rpo.n; i++) {
            /* The entry block always comes first. */
            bool late = f->blocks[f->rpo.v[i]].cold && i != 0u;
            if (late == (pass == 1u) &&
                !nir_push32(f, &f->order, f->rpo.v[i])) {
                return false;
            }
        }
    }
    return true;
}

bool nir_analyze_cfg(NirFn *f, bool rebuild_preds) {
    uint32_t *stack = (uint32_t *)malloc((size_t)(f->nblocks + 1u) *
                                         sizeof(uint32_t) * 2u);
    uint8_t *phase = (uint8_t *)malloc(f->nblocks == 0u ? 1u : f->nblocks);
    bool ok = false;
    bool has_loop = false;
    uint32_t i;
    if (stack == NULL || phase == NULL) {
        (void)nir_fail(f, "out of memory in native code generation");
        goto done;
    }
    if (!number_blocks(f, stack, phase) ||
        (rebuild_preds && !build_preds(f))) {
        goto done;
    }
    compute_dominators(f, stack);
    compute_loops(f, stack);
    for (i = 0; i < f->nblocks && !has_loop; i++) {
        has_loop = f->blocks[i].depth != 0u;
    }
    /* With loop depths known, renumber so that loops are contiguous. The
     * dominator tree and loops do not depend on the numbering. */
    if (has_loop && !number_blocks(f, stack, phase)) {
        goto done;
    }
    ok = layout_order(f);
done:
    free(stack);
    free(phase);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Simplification                                                       */
/* ------------------------------------------------------------------ */

typedef struct Simp {
    NirFn *f;
    NVal at;
} Simp;

static NVal s_ins(Simp *s, NirOp op, NirTy ty, NVal a, NVal b, int64_t imm) {
    NVal v = nir_new_ins(s->f, op, ty);
    NirIns *in = &s->f->ins[v];
    NVal r;
    in->a = a;
    in->b = b;
    in->imm = imm;
    in->loc = s->f->ins[s->at].loc;
    nir_insert_before(s->f, s->at, v);
    r = nir_simplify(s->f, v);
    if (r != v) {
        nir_unlink(s->f, v);
    }
    return r;
}

static bool eval_cc(XCond cc, bool is64, int64_t x, int64_t y) {
    uint64_t ux = is64 ? (uint64_t)x : (uint64_t)(uint32_t)x;
    uint64_t uy = is64 ? (uint64_t)y : (uint64_t)(uint32_t)y;
    int64_t sx = is64 ? x : (int64_t)(int32_t)x;
    int64_t sy = is64 ? y : (int64_t)(int32_t)y;
    switch (cc) {
    case XCC_JE: return ux == uy;
    case XCC_JNE: return ux != uy;
    case XCC_JB: return ux < uy;
    case XCC_JAE: return ux >= uy;
    case XCC_JBE: return ux <= uy;
    case XCC_JA: return ux > uy;
    case XCC_JL: return sx < sy;
    case XCC_JGE: return sx >= sy;
    case XCC_JLE: return sx <= sy;
    case XCC_JG: return sx > sy;
    default: return false;
    }
}

static int64_t wrap(NirTy ty, uint64_t v) {
    return ty == NT_I32 ? (int64_t)(int32_t)(uint32_t)v : (int64_t)v;
}

static uint32_t log2_exact(uint64_t v) {
    uint32_t n = 0;
    if (v == 0u || (v & (v - 1u)) != 0u) {
        return UINT32_MAX;
    }
    while ((v >>= 1) != 0u) {
        n++;
    }
    return n;
}

/* Quotient of (hi:lo) / d with hi < d. */
static uint64_t udiv128(uint64_t hi, uint64_t lo, uint64_t d, uint64_t *rem) {
    uint64_t q = 0;
    uint32_t i;
    for (i = 0; i < 64u; i++) {
        bool carry = (hi >> 63) != 0u;
        hi = (hi << 1) | (lo >> 63);
        lo <<= 1;
        q <<= 1;
        if (carry || hi >= d) {
            hi -= d;
            q |= 1u;
        }
    }
    *rem = hi;
    return q;
}

/* Unsigned division by an invariant d (not a power of two), after Granlund
 * and Montgomery: q = floor(n * (2^bits + m) / 2^(bits + shift)) when add is
 * set, or floor(n * m / 2^(bits + shift)). */
static void magic_unsigned(uint64_t d, uint32_t bits, uint64_t *m,
                           uint32_t *shift, bool *add) {
    uint32_t l = 0; /* ceil(log2(d)) */
    uint64_t rem;
    uint64_t q;
    while (l < bits && ((uint64_t)1 << l) < d) {
        l++;
    }
    /* m' = floor(2^(bits + l - 1) / d) + 1 fits in bits bits when its error
     * is small enough; otherwise use one more bit of precision. */
    if (bits == 64u) {
        uint64_t e;
        q = udiv128((uint64_t)1 << (l - 1u), 0, d, &rem);
        e = d - rem;
        if (e <= ((uint64_t)1 << (l - 1u))) {
            *m = q + 1u;
            *shift = l - 1u;
            *add = false;
            return;
        }
        /* 2^64 + m = floor(2^(64 + l) / d) + 1 */
        q = q * 2u + (rem >= d - rem ? 1u : 0u);
        *m = q + 1u;
    } else {
        uint64_t num = (uint64_t)1 << (bits + l - 1u);
        q = num / d;
        rem = num % d;
        if (d - rem <= ((uint64_t)1 << (l - 1u))) {
            *m = q + 1u;
            *shift = l - 1u;
            *add = false;
            return;
        }
        q = q * 2u + (rem >= d - rem ? 1u : 0u);
        *m = (q + 1u) & UINT32_MAX;
    }
    *shift = l;
    *add = true;
}

/* Signed division by |d| >= 2 (Hacker's Delight): q = mulhs(n, m) [+ n] >> s,
 * plus one when n is negative. m is returned sign-extended from bits. */
static void magic_signed(uint64_t ad, uint32_t bits, int64_t *m,
                         uint32_t *shift) {
    uint64_t two = (uint64_t)1 << (bits - 1u);
    uint64_t anc = two - 1u - two % ad;
    uint32_t p = bits - 1u;
    uint64_t q1 = two / anc;
    uint64_t r1 = two - q1 * anc;
    uint64_t q2 = two / ad;
    uint64_t r2 = two - q2 * ad;
    uint64_t delta;
    uint64_t mask = bits == 64u ? UINT64_MAX : UINT32_MAX;
    do {
        p++;
        q1 = (2u * q1) & mask;
        r1 = 2u * r1;
        if (r1 >= anc) {
            q1++;
            r1 -= anc;
        }
        q2 = (2u * q2) & mask;
        r2 = 2u * r2;
        if (r2 >= ad) {
            q2++;
            r2 -= ad;
        }
        delta = ad - r2;
    } while (q1 < delta || (q1 == delta && r1 == 0u));
    q2 = (q2 + 1u) & mask;
    *m = bits == 64u ? (int64_t)q2 : (int64_t)(int32_t)(uint32_t)q2;
    *shift = p - bits;
}

/* n / d for a constant d that is neither 0, 1, nor -1. */
static NVal expand_sdiv(Simp *s, NirTy ty, NVal n, int64_t d) {
    uint32_t bits = ty == NT_I64 ? 64u : 32u;
    uint64_t ad = d < 0 ? 0u - (uint64_t)d : (uint64_t)d;
    uint32_t k;
    NVal q;
    if (bits == 32u) {
        ad &= UINT32_MAX;
    }
    k = log2_exact(ad);
    if (k != UINT32_MAX) {
        if ((s->f->ins[n].flags & NF_NONNEG) != 0u) {
            q = s_ins(s, N_SHR, ty, n, 0, k);
        } else {
            /* Round toward zero: add 2^k - 1 to negative dividends. */
            NVal t = k == 1u ? n : s_ins(s, N_SAR, ty, n, 0, bits - 1u);
            t = s_ins(s, N_SHR, ty, t, 0, bits - k);
            t = s_ins(s, N_ADD, ty, n, t, 0);
            q = s_ins(s, N_SAR, ty, t, 0, k);
        }
    } else {
        int64_t m;
        uint32_t sh;
        magic_signed(ad, bits, &m, &sh);
        if (bits == 32u) {
            NVal w = s_ins(s, N_SEXT, NT_I64, n, 0, 0);
            if (m < 0) {
                /* mulhs(n, m) + n == (n * (m + 2^32)) >> 32 exactly. */
                m += INT64_C(0x100000000);
            }
            w = s_ins(s, N_MUL, NT_I64, w, nir_const(s->f, NT_I64, m), 0);
            w = s_ins(s, N_SAR, NT_I64, w, 0, 32u + sh);
            q = s_ins(s, N_TRUNC, NT_I32, w, 0, 0);
        } else {
            q = s_ins(s, N_SMULH, ty, n, nir_const(s->f, NT_I64, m), 0);
            if (m < 0) {
                q = s_ins(s, N_ADD, ty, q, n, 0);
            }
            q = s_ins(s, N_SAR, ty, q, 0, sh);
        }
        if ((s->f->ins[n].flags & NF_NONNEG) == 0u) {
            NVal sign = s_ins(s, N_SHR, ty, n, 0, bits - 1u);
            q = s_ins(s, N_ADD, ty, q, sign, 0);
        }
    }
    return d < 0 ? s_ins(s, N_NEG, ty, q, 0, 0) : q;
}

/* n / d for a constant d >= 2, unsigned. */
static NVal expand_udiv(Simp *s, NirTy ty, NVal n, uint64_t d) {
    uint32_t bits = ty == NT_I64 ? 64u : 32u;
    uint32_t k = log2_exact(d);
    uint64_t m;
    uint32_t sh;
    bool add;
    NVal q;
    if (k != UINT32_MAX) {
        return s_ins(s, N_SHR, ty, n, 0, k);
    }
    if (bits == 64u && d > ((uint64_t)1 << 63)) {
        NVal c = s_ins(s, N_SETCC, NT_I32, n,
                       nir_const(s->f, NT_I64, (int64_t)d), 0);
        s->f->ins[c].cc = (uint8_t)XCC_JAE;
        s->f->ins[c].size = 8u;
        return s_ins(s, N_ZEXT, NT_I64, c, 0, 0);
    }
    magic_unsigned(d, bits, &m, &sh, &add);
    if (bits == 32u) {
        NVal w = s_ins(s, N_ZEXT, NT_I64, n, 0, 0);
        if (!add) {
            w = s_ins(s, N_MUL, NT_I64, w,
                      nir_const(s->f, NT_I64, (int64_t)m), 0);
            w = s_ins(s, N_SHR, NT_I64, w, 0, 32u + sh);
            return s_ins(s, N_TRUNC, NT_I32, w, 0, 0);
        }
        q = s_ins(s, N_MUL, NT_I64, w, nir_const(s->f, NT_I64, (int64_t)m),
                  0);
        q = s_ins(s, N_SHR, NT_I64, q, 0, 32);
        q = s_ins(s, N_TRUNC, NT_I32, q, 0, 0);
    } else {
        q = s_ins(s, N_UMULH, ty, n, nir_const(s->f, NT_I64, (int64_t)m), 0);
        if (!add) {
            return s_ins(s, N_SHR, ty, q, 0, sh);
        }
    }
    {
        /* (((n - q) >> 1) + q) >> (sh - 1), without a carry out. */
        NVal t = s_ins(s, N_SUB, ty, n, q, 0);
        t = s_ins(s, N_SHR, ty, t, 0, 1);
        t = s_ins(s, N_ADD, ty, t, q, 0);
        return s_ins(s, N_SHR, ty, t, 0, sh - 1u);
    }
}

static NVal simplify_div(NirFn *f, NVal v, int64_t d) {
    NirIns in = f->ins[v];
    NirTy ty = (NirTy)in.ty;
    bool is_signed = in.op == (uint8_t)N_SDIV || in.op == (uint8_t)N_SMOD;
    bool is_mod = in.op == (uint8_t)N_SMOD || in.op == (uint8_t)N_UMOD;
    uint64_t ud = ty == NT_I32 ? (uint64_t)(uint32_t)d : (uint64_t)d;
    Simp s;
    NVal q;
    int64_t n;
    s.f = f;
    s.at = v;
    if (d == 0) {
        return v; /* unreachable behind its check */
    }
    if (nir_is_const(f, in.a, &n)) {
        uint64_t un = ty == NT_I32 ? (uint64_t)(uint32_t)n : (uint64_t)n;
        if (!is_signed) {
            return nir_const(f, ty, (int64_t)(is_mod ? un % ud : un / ud));
        }
        if (d == -1) {
            return is_mod ? nir_const(f, ty, 0)
                          : nir_const(f, ty, wrap(ty, 0u - (uint64_t)n));
        }
        return nir_const(f, ty, is_mod ? n % d : n / d);
    }
    if (ud == 1u) {
        return is_mod ? nir_const(f, ty, 0) : in.a;
    }
    if (is_signed && d == -1) {
        return is_mod ? nir_const(f, ty, 0)
                      : s_ins(&s, N_NEG, ty, in.a, 0, 0);
    }
    if (is_mod && log2_exact(ud) != UINT32_MAX && (d > 0 || !is_signed) &&
        (!is_signed || (f->ins[in.a].flags & NF_NONNEG) != 0u)) {
        return s_ins(&s, N_AND, ty, in.a,
                     nir_const(f, ty, (int64_t)(ud - 1u)), 0);
    }
    q = is_signed ? expand_sdiv(&s, ty, in.a, d)
                  : expand_udiv(&s, ty, in.a, ud);
    if (!is_mod) {
        return q;
    }
    q = s_ins(&s, N_MUL, ty, q, nir_const(f, ty, d), 0);
    return s_ins(&s, N_SUB, ty, in.a, q, 0);
}

static bool foldable_binary(NirOp op) { return op >= N_ADD && op <= N_SAR; }

static int64_t eval_binary(NirOp op, NirTy ty, int64_t a, int64_t b) {
    uint64_t x = (uint64_t)a;
    uint64_t y = (uint64_t)b;
    uint32_t n = (uint32_t)y & (ty == NT_I32 ? 31u : 63u);
    switch (op) {
    case N_ADD: return wrap(ty, x + y);
    case N_SUB: return wrap(ty, x - y);
    case N_MUL: return wrap(ty, x * y);
    case N_AND: return wrap(ty, x & y);
    case N_OR: return wrap(ty, x | y);
    case N_XOR: return wrap(ty, x ^ y);
    case N_SHL: return wrap(ty, x << n);
    case N_SHR:
        return wrap(ty, (ty == NT_I32 ? (uint64_t)(uint32_t)x : x) >> n);
    default: { /* N_SAR */
        uint64_t r = x >> n;
        if (a < 0 && n > 0u) {
            r |= UINT64_MAX << (64u - n);
        }
        return wrap(ty, r);
    }
    }
}

static bool checked_const(NirOp op, NirTy ty, int64_t a, int64_t b,
                          int64_t *out) {
    int64_t r;
    bool ovf;
    if (op == N_ADDO) {
        ovf = __builtin_add_overflow(a, b, &r);
    } else if (op == N_SUBO) {
        ovf = __builtin_sub_overflow(a, b, &r);
    } else {
        ovf = __builtin_mul_overflow(a, b, &r);
    }
    if (ovf || (ty == NT_I32 && !nir_fits_i32(r))) {
        return false;
    }
    *out = r;
    return true;
}

static void simplify_compare(NirFn *f, NirIns *in, bool *known, bool *value) {
    int64_t x;
    int64_t y;
    bool is64 = in->size == 8u;
    XCond cc = (XCond)in->cc;
    *known = false;
    if (nir_is_const(f, in->a, &x) && in->b != 0u) {
        /* Constant on the left: swap. */
        NVal t = in->a;
        in->a = in->b;
        in->b = t;
        cc = nir_swap(cc);
        in->cc = (uint8_t)cc;
    }
    if (in->b != 0u && nir_is_const(f, in->b, &y) &&
        (!is64 || nir_fits_i32(y))) {
        in->b = 0;
        in->imm = y;
    }
    if (in->b != 0u) {
        if (in->a == in->b) {
            *known = true;
            *value = eval_cc(cc, true, 0, 0);
        } else if (nir_is_const(f, in->a, &x) && nir_is_const(f, in->b, &y)) {
            *known = true;
            *value = eval_cc(cc, is64, x, y);
        }
        return;
    }
    y = in->imm;
    if (nir_is_const(f, in->a, &x)) {
        *known = true;
        *value = eval_cc(cc, is64, x, y);
        return;
    }
    if (y == 0 && nir_is_remat(&f->ins[in->a])) {
        /* The address of an object is never null. */
        *known = cc == XCC_JE || cc == XCC_JNE;
        *value = cc == XCC_JNE;
        return;
    }
    if ((f->ins[in->a].flags & NF_NONNEG) != 0u && y <= 0) {
        if ((cc == XCC_JL) || (cc == XCC_JLE && y < 0) ||
            (cc == XCC_JE && y < 0)) {
            *known = true;
            *value = false;
        } else if (cc == XCC_JGE || (cc == XCC_JG && y < 0) ||
                   (cc == XCC_JNE && y < 0)) {
            *known = true;
            *value = true;
        }
    }
    if (!*known && y == 0) {
        if (cc == XCC_JB || cc == XCC_JAE) {
            *known = true;
            *value = cc == XCC_JAE;
        } else if (cc == XCC_JBE || cc == XCC_JA) {
            in->cc = (uint8_t)(cc == XCC_JBE ? XCC_JE : XCC_JNE);
        }
    }
}

/* Rewrite a test of a 0/1 value against 0 or 1 as the comparison itself. */
static void fuse_setcc(NirFn *f, NirIns *in) {
    while (in->b == 0u && (in->imm == 0 || in->imm == 1) &&
           (in->cc == (uint8_t)XCC_JE || in->cc == (uint8_t)XCC_JNE)) {
        const NirIns *t = &f->ins[in->a];
        bool want = (in->cc == (uint8_t)XCC_JNE) == (in->imm == 0);
        if (t->op == (uint8_t)N_ZEXT) {
            t = &f->ins[t->a];
        }
        if (t->op != (uint8_t)N_SETCC) {
            return;
        }
        in->a = t->a;
        in->b = t->b;
        in->imm = t->imm;
        in->size = t->size;
        in->cc = want ? t->cc : (uint8_t)nir_negate((XCond)t->cc);
    }
}

static NVal simplify_binary(NirFn *f, NVal v) {
    NirIns *in = &f->ins[v];
    NirOp op = (NirOp)in->op;
    NirTy ty = (NirTy)in->ty;
    bool commutes = op == N_ADD || op == N_MUL || op == N_AND || op == N_OR ||
                    op == N_XOR || op == N_ADDO || op == N_MULO;
    int64_t x;
    int64_t y;
    if (in->b != 0u && commutes && nir_is_const(f, in->a, &x)) {
        NVal t = in->a;
        in->a = in->b;
        in->b = t;
    }
    if (in->b != 0u && nir_is_const(f, in->b, &y)) {
        if (nir_is_const(f, in->a, &x)) {
            if (foldable_binary(op)) {
                return nir_const(f, ty, eval_binary(op, ty, x, y));
            }
            if (checked_const(op, ty, x, y, &y)) {
                return nir_const(f, ty, y);
            }
            return v;
        }
        if (nir_fits_i32(y)) {
            in->b = 0;
            in->imm = y;
        }
    }
    if (in->b != 0u) {
        if (in->a == in->b) {
            switch (op) {
            case N_SUB: case N_XOR: case N_SUBO: return nir_const(f, ty, 0);
            case N_AND: case N_OR: return in->a;
            default: break;
            }
        }
        if (op == N_SUB && nir_is_const(f, in->a, &x) && x == 0) {
            in->op = (uint8_t)N_NEG;
            in->a = in->b;
            in->b = 0;
        }
        return v;
    }
    y = in->imm;
    if (nir_is_const(f, in->a, &x)) {
        if (foldable_binary(op)) {
            return nir_const(f, ty, eval_binary(op, ty, x, y));
        }
        return checked_const(op, ty, x, y, &y) ? nir_const(f, ty, y) : v;
    }
    switch (op) {
    case N_SUB:
        if (nir_fits_i32(-y)) {
            in->op = (uint8_t)N_ADD;
            in->imm = -y;
            return nir_simplify(f, v);
        }
        return v;
    case N_ADD: {
        const NirIns *l = &f->ins[in->a];
        if (y == 0) {
            return in->a;
        }
        if (l->op == (uint8_t)N_OBJ || l->op == (uint8_t)N_OUT) {
            return nir_remat(f, (NirOp)l->op, NT_I64, l->aux, l->imm + y);
        }
        if (l->op == (uint8_t)N_ADD && l->b == 0u &&
            nir_fits_i32(wrap(ty, (uint64_t)l->imm + (uint64_t)y))) {
            in->a = l->a;
            in->imm = wrap(ty, (uint64_t)l->imm + (uint64_t)y);
            return in->imm == 0 ? in->a : v;
        }
        return v;
    }
    case N_ADDO: case N_SUBO:
        return y == 0 ? in->a : v;
    case N_MULO:
        if (y == 0) {
            return nir_const(f, ty, 0);
        }
        return y == 1 ? in->a : v;
    case N_MUL: {
        uint32_t k;
        if (y == 0) {
            return nir_const(f, ty, 0);
        }
        if (y == 1) {
            return in->a;
        }
        k = y > 0 ? log2_exact((uint64_t)y) : UINT32_MAX;
        if (k != UINT32_MAX) {
            in->op = (uint8_t)N_SHL;
            in->imm = (int64_t)k;
        }
        return v;
    }
    case N_AND:
        if (y == 0) {
            return nir_const(f, ty, 0);
        }
        in->flags |= y > 0 ? NF_NONNEG : 0u;
        return y == -1 ? in->a : v;
    case N_OR:
        return y == 0 ? in->a : v;
    case N_XOR:
        if (y == 0) {
            return in->a;
        }
        if (y == 1 && f->ins[in->a].op == (uint8_t)N_SETCC) {
            NirIns t = f->ins[in->a];
            in->op = (uint8_t)N_SETCC;
            in->a = t.a;
            in->b = t.b;
            in->imm = t.imm;
            in->size = t.size;
            in->cc = (uint8_t)nir_negate((XCond)t.cc);
        }
        return v;
    case N_SHL: case N_SHR: case N_SAR:
        in->imm = y & (ty == NT_I32 ? 31 : 63);
        if (op == N_SHR ||
            (op == N_SAR && (f->ins[in->a].flags & NF_NONNEG) != 0u)) {
            in->flags |= NF_NONNEG;
        }
        return in->imm == 0 ? in->a : v;
    default:
        return v;
    }
}

NVal nir_simplify(NirFn *f, NVal v) {
    NirIns *in = &f->ins[v];
    int64_t x;
    bool known;
    bool value;
    switch ((NirOp)in->op) {
    case N_ADD: case N_SUB: case N_MUL: case N_AND: case N_OR: case N_XOR:
    case N_SHL: case N_SHR: case N_SAR:
    case N_ADDO: case N_SUBO: case N_MULO:
        return simplify_binary(f, v);
    case N_SDIV: case N_SMOD: case N_UDIV: case N_UMOD:
        if (in->b == 0u) {
            x = in->imm;
        } else if (!nir_is_const(f, in->b, &x)) {
            return v;
        }
        return simplify_div(f, v, x);
    case N_NEG:
        return nir_is_const(f, in->a, &x)
                   ? nir_const(f, (NirTy)in->ty, (int64_t)(0u - (uint64_t)x))
                   : v;
    case N_NOT:
        return nir_is_const(f, in->a, &x)
                   ? nir_const(f, (NirTy)in->ty, (int64_t)~(uint64_t)x)
                   : v;
    case N_SEXT:
        if (nir_is_const(f, in->a, &x)) {
            return nir_const(f, NT_I64, x);
        }
        if ((f->ins[in->a].flags & NF_NONNEG) != 0u ||
            f->ins[in->a].op == (uint8_t)N_SETCC) {
            in->op = (uint8_t)N_ZEXT;
            in->flags |= NF_NONNEG;
        }
        return v;
    case N_ZEXT:
        if (nir_is_const(f, in->a, &x)) {
            return nir_const(f, NT_I64, (int64_t)(uint32_t)x);
        }
        in->flags |= NF_NONNEG;
        return v;
    case N_ZEXT8:
        return nir_is_const(f, in->a, &x) ? nir_const(f, NT_I32, x & 0xFF)
                                          : v;
    case N_TRUNC:
        if (nir_is_const(f, in->a, &x)) {
            return nir_const(f, NT_I32, x);
        }
        if (f->ins[in->a].op == (uint8_t)N_ZEXT ||
            f->ins[in->a].op == (uint8_t)N_SEXT) {
            return f->ins[in->a].a;
        }
        return v;
    case N_BITCAST:
        if (nir_is_const(f, in->a, &x)) {
            return nir_const(f, (NirTy)in->ty, x);
        }
        if (f->ins[in->a].op == (uint8_t)N_BITCAST &&
            f->ins[f->ins[in->a].a].ty == in->ty) {
            return f->ins[in->a].a;
        }
        return v;
    case N_SETCC:
        simplify_compare(f, in, &known, &value);
        if (known) {
            return nir_const(f, NT_I32, value ? 1 : 0);
        }
        fuse_setcc(f, in);
        simplify_compare(f, in, &known, &value);
        in->flags |= NF_NONNEG;
        return known ? nir_const(f, NT_I32, value ? 1 : 0) : v;
    case N_CHK:
        fuse_setcc(f, in);
        simplify_compare(f, in, &known, &value);
        if (known && !value) {
            in->op = (uint8_t)N_NOP;
        } else if (known) {
            NVal one = nir_const(f, NT_I32, 1);
            in = &f->ins[v];
            in->a = one;
            in->b = 0;
            in->imm = 0;
            in->size = 4u;
            in->cc = (uint8_t)XCC_JNE;
        }
        return v;
    case N_CHKDIVO: {
        const NirIns *b = &f->ins[in->b];
        if ((nir_is_const(f, in->b, &x) && x != -1) ||
            (nir_is_const(f, in->a, &x) &&
             x != (in->size == 8u ? INT64_MIN : (int64_t)INT32_MIN)) ||
            (b->flags & NF_NONNEG) != 0u) {
            in->op = (uint8_t)N_NOP;
        }
        return v;
    }
    case N_BR:
        fuse_setcc(f, in);
        simplify_compare(f, in, &known, &value);
        if (known) {
            /* Leave a form the caller can recognize as decided. */
            NVal known_v = nir_const(f, NT_I32, value ? 1 : 0);
            in = &f->ins[v];
            in->a = known_v;
            in->b = 0;
            in->imm = 0;
            in->size = 4u;
            in->cc = (uint8_t)XCC_JNE;
        }
        return v;
    default:
        return v;
    }
}

/* ------------------------------------------------------------------ */
/* Debugging                                                            */
/* ------------------------------------------------------------------ */

static const char *const op_names[N_OP_COUNT] = {
    "nop", "copy", "phi", "const", "obj", "out", "sym", "label", "mat",
    "param", "proj", "add", "sub", "mul", "and", "or", "xor", "shl", "shr", "sar",
    "smulh", "umulh", "addo", "subo", "mulo", "nego", "neg", "not", "sdiv",
    "smod", "udiv", "umod", "sext", "zext", "zext8", "trunc", "setcc",
    "fsetcc", "fadd", "fsub", "fmul", "fdiv", "fneg", "fcanon", "fext",
    "ftrunc", "itof", "utof", "ftoi", "bitcast", "load", "store", "memcpy",
    "memzero", "tlsload", "tlsstore", "tlsaddr", "aload", "astore", "aadd",
    "acas", "chk", "chkdivo", "call", "setloc", "fenter", "fleave", "jmp",
    "br", "fbr", "ret", "trap"
};

static void dump_operand(const NirFn *f, NVal v) {
    const NirIns *in = &f->ins[v];
    if (v == 0u) {
        fprintf(stderr, " _");
    } else if (in->op == (uint8_t)N_CONST) {
        fprintf(stderr, " #%" PRId64, in->imm);
    } else if (in->op == (uint8_t)N_OBJ) {
        fprintf(stderr, " &obj%u%+" PRId64, (unsigned)in->aux, in->imm);
    } else {
        fprintf(stderr, " v%u", (unsigned)v);
    }
}

void nir_dump(const NirFn *f) {
    uint32_t i;
    for (i = 0; i < f->order.n; i++) {
        uint32_t id = f->order.v[i];
        const NirBlock *b = &f->blocks[id];
        uint32_t k;
        NVal v;
        fprintf(stderr, "b%u: ; depth %u idom b%u preds", (unsigned)id,
                (unsigned)b->depth, (unsigned)b->idom);
        for (k = 0; k < b->npreds; k++) {
            fprintf(stderr, " b%u", (unsigned)f->preds.v[b->preds + k]);
        }
        fprintf(stderr, "%s\n", b->cold ? " cold" : "");
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            const NirIns *in = &f->ins[v];
            fprintf(stderr, "  v%u:%u = %s cc%u sz%u", (unsigned)v,
                    (unsigned)in->ty, op_names[in->op], (unsigned)in->cc,
                    (unsigned)in->size);
            if (in->op == (uint8_t)N_PHI) {
                for (k = 0; k < b->npreds; k++) {
                    dump_operand(f, f->args.v[in->aux + k]);
                }
            } else {
                dump_operand(f, in->a);
                dump_operand(f, in->b);
                dump_operand(f, in->c);
                fprintf(stderr, " aux=%u imm=%" PRId64, (unsigned)in->aux,
                        in->imm);
            }
            if (in->op == (uint8_t)N_CALL) {
                const NirCall *c = &f->calls[in->aux];
                for (k = 0; k < c->nargs; k++) {
                    dump_operand(f, f->args.v[c->args + 2u * k]);
                }
            } else if (in->op == (uint8_t)N_RET) {
                for (k = 0; k < (uint32_t)in->imm; k++) {
                    dump_operand(f, f->args.v[in->aux + 2u * k]);
                }
            }
            fprintf(stderr, "\n");
        }
        fprintf(stderr, "  ->");
        for (k = 0; k < b->nsucc; k++) {
            fprintf(stderr, " b%u", (unsigned)b->succ[k]);
        }
        fprintf(stderr, "\n");
    }
}
