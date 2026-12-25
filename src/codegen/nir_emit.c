#include "codegen/nir_emit.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool reserve(NirEmit *e, void **p, uint32_t *cap, uint64_t n,
                    size_t sz) {
    uint64_t nc = *cap == 0u ? 32u : *cap;
    void *q;
    if (n <= *cap) {
        return true;
    }
    while (nc < n) {
        nc *= 2u;
    }
    q = nc > UINT32_MAX ? NULL : realloc(*p, (size_t)nc * sz);
    if (q == NULL) {
        nir_emit_fail(e, "out of memory in native code generation");
        return false;
    }
    *p = q;
    *cap = (uint32_t)nc;
    return true;
}

void nir_emit_fail(NirEmit *e, const char *msg) { (void)nir_fail(e->f, msg); }

void nir_emit_init(NirEmit *e, NirFn *f) {
    memset(e, 0, sizeof(*e));
    e->f = f;
    e->a = f->m->as;
    e->be = f->m->target->arm64 ? &nir_arm64_backend : &nir_x64_backend;
}

void nir_emit_free(NirEmit *e) {
    free(e->labels);
    free(e->target);
    free(e->stubs);
    free(e->par);
    free(e->pool);
    memset(e, 0, sizeof(*e));
}

NirLoc nir_operand(const NirEmit *e, uint32_t pos, uint32_t k) {
    return e->f->locs[4u * pos + k];
}

uint32_t nir_block_label(NirEmit *e, uint32_t block) {
    if (e->labels[block] == UINT32_MAX) {
        e->labels[block] = x64_new_label(e->a);
    }
    return e->labels[block];
}

uint32_t nir_stub_label(NirEmit *e, uint32_t trap, uint32_t loc) {
    const NirFn *f = e->f;
    uint32_t line = 0;
    uint32_t col = 0;
    uint32_t i;
    NirStub *s;
    if (f->m->track_frames && f->bc != NULL && loc != UINT32_MAX) {
        line = f->bc->code[loc].line;
        col = f->bc->code[loc].col;
    }
    for (i = e->nstubs; i > 0u && e->nstubs - i < 16u; i--) {
        s = &e->stubs[i - 1u];
        if (s->trap == trap && s->line == line && s->col == col) {
            return s->label;
        }
    }
    if (!reserve(e, (void **)&e->stubs, &e->cap_stubs,
                 (uint64_t)e->nstubs + 1u, sizeof(NirStub))) {
        return 0;
    }
    s = &e->stubs[e->nstubs++];
    s->label = x64_new_label(e->a);
    s->trap = trap;
    s->line = line;
    s->col = col;
    return s->label;
}

static uint32_t pool_hash(uint64_t bits) {
    return (uint32_t)((bits * UINT64_C(0x9E3779B97F4A7C15)) >> 32);
}

uint32_t nir_pool_sym(NirEmit *e, uint64_t bits) {
    uint32_t h = pool_hash(bits);
    uint8_t data[8];
    char name[32];
    uint32_t i;
    if (e->npool * 2u >= e->cap_pool) {
        uint32_t ncap = e->cap_pool == 0u ? 64u : e->cap_pool * 2u;
        NirPoolEntry *t = (NirPoolEntry *)calloc(ncap, sizeof(NirPoolEntry));
        if (t == NULL) {
            nir_emit_fail(e, "out of memory in native code generation");
            return 0;
        }
        for (i = 0; i < e->cap_pool; i++) {
            if (e->pool[i].used) {
                uint32_t k = pool_hash(e->pool[i].bits);
                while (t[k & (ncap - 1u)].used) {
                    k++;
                }
                t[k & (ncap - 1u)] = e->pool[i];
            }
        }
        free(e->pool);
        e->pool = t;
        e->cap_pool = ncap;
    }
    while (e->pool[h & (e->cap_pool - 1u)].used) {
        if (e->pool[h & (e->cap_pool - 1u)].bits == bits) {
            return e->pool[h & (e->cap_pool - 1u)].sym;
        }
        h++;
    }
    for (i = 0; i < 8u; i++) {
        data[i] = (uint8_t)((bits >> (8u * i)) & 0xFFu);
    }
    snprintf(name, sizeof(name), "ag_fp_%016" PRIx64, bits);
    e->pool[h & (e->cap_pool - 1u)].used = true;
    e->pool[h & (e->cap_pool - 1u)].bits = bits;
    e->pool[h & (e->cap_pool - 1u)].sym =
        x64_rodata_sym(e->a, name, data, sizeof(data), 8u);
    e->npool++;
    return e->pool[h & (e->cap_pool - 1u)].sym;
}

/* ------------------------------------------------------------------ */
/* Parallel moves                                                       */
/* ------------------------------------------------------------------ */

static bool same_place(NirLoc a, NirLoc b) {
    return a.kind == b.kind && a.idx == b.idx;
}

void nir_emit_parallel(NirEmit *e, NirMove *m, uint32_t n) {
    uint32_t i;
    uint32_t k;
    uint32_t left = 0;
    if (n == 1u) {
        e->be->move(e, m[0].dst, m[0].src);
        return;
    }
    /* Constants and addresses depend on nothing: they go last. */
    for (i = 0; i < n; i++) {
        if (m[i].src.kind != (uint8_t)NL_REMAT &&
            !same_place(m[i].src, m[i].dst)) {
            NirMove t = m[left];
            m[left++] = m[i];
            m[i] = t;
        }
    }
    k = left;
    while (left > 0u) {
        bool progress = false;
        for (i = 0; i < left;) {
            uint32_t j;
            for (j = 0; j < left; j++) {
                if (j != i && same_place(m[j].src, m[i].dst)) {
                    break;
                }
            }
            if (j < left) {
                i++;
                continue;
            }
            e->be->move(e, m[i].dst, m[i].src);
            m[i] = m[--left];
            progress = true;
        }
        if (!progress) {
            /* Only cycles are left. Free one place. */
            NirLoc at = m[0].dst;
            NirLoc t = e->be->temp(at);
            for (i = 0; !same_place(m[i].src, at); i++) {
            }
            t.ty = m[i].src.ty;
            e->be->move(e, t, at.kind == (uint8_t)NL_SLOT ? at : m[i].src);
            for (i = 0; i < left; i++) {
                if (same_place(m[i].src, at)) {
                    m[i].src = t;
                }
            }
        }
    }
    for (i = k; i < n; i++) {
        if (m[i].src.kind == (uint8_t)NL_REMAT) {
            e->be->move(e, m[i].dst, m[i].src);
        }
    }
}

static NirLoc arg_place(uint32_t l, uint8_t ty) {
    NirLoc r;
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    r.idx = NIR_LOC_INDEX(l);
    r.kind = NIR_LOC_KIND(l) == NIR_LOC_IS_GPR   ? (uint8_t)NL_GPR
             : NIR_LOC_KIND(l) == NIR_LOC_IS_FPR ? (uint8_t)NL_FPR
                                                 : (uint8_t)NL_OUT;
    return r;
}

void nir_emit_fixed_args(NirEmit *e, uint32_t args, uint32_t n, NirLoc target,
                         uint32_t target_reg) {
    const NirFn *f = e->f;
    uint32_t i;
    uint32_t c = 0;
    if (!reserve(e, (void **)&e->par, &e->cap_par, (uint64_t)n + 1u,
                 sizeof(NirMove))) {
        return;
    }
    memset(e->par, 0, ((size_t)n + 1u) * sizeof(NirMove));
    for (i = 0; i < n; i++) {
        uint32_t x = args + 2u * i;
        NirLoc src = f->arg_locs[x];
        NirLoc dst = arg_place(f->args.v[x + 1u], f->ins[f->args.v[x]].ty);
        if (src.kind == (uint8_t)NL_NONE || same_place(src, dst)) {
            continue;
        }
        e->par[c].src = src;
        e->par[c++].dst = dst;
    }
    if (target.kind != (uint8_t)NL_NONE) {
        e->par[c].src = target;
        e->par[c++].dst =
            arg_place(NIR_LOC_GPR(target_reg), (uint8_t)NT_I64);
    }
    if (c > 0u) {
        nir_emit_parallel(e, e->par, c);
    }
}

/* ------------------------------------------------------------------ */
/* Functions                                                            */
/* ------------------------------------------------------------------ */

/* Follow blocks that only jump. */
static void find_targets(NirEmit *e) {
    const NirFn *f = e->f;
    uint32_t i;
    uint32_t mv = 0;
    for (i = 0; i < f->nblocks; i++) {
        e->labels[i] = UINT32_MAX;
        e->target[i] = i;
    }
    for (i = 0; i < f->order.n; i++) {
        uint32_t id = f->order.v[i];
        const NirBlock *b = &f->blocks[id];
        bool moves;
        while (mv < f->nmoves && f->moves[mv].key / 4u < b->pos_first) {
            mv++;
        }
        moves = mv < f->nmoves && f->moves[mv].key / 4u <= b->pos_last;
        if (i > 0u && !moves && b->pos_first == b->pos_last &&
            f->ins[f->linear.v[b->pos_first]].op == (uint8_t)N_JMP) {
            e->target[id] = b->succ[0];
        }
    }
    for (i = 0; i < f->order.n; i++) {
        uint32_t id = f->order.v[i];
        uint32_t t = id;
        uint32_t steps = 0;
        while (e->target[t] != t && steps++ <= f->nblocks) {
            t = e->target[t];
        }
        /* An empty endless loop has to stay. */
        e->target[id] = e->target[t] == t ? t : id;
    }
}

static void layout_frame(NirEmit *e) {
    NirFn *f = e->f;
    uint32_t at = f->out_bytes;
    uint32_t i;
    for (i = 0; i < f->nobjs; i++) {
        NirObj *o = &f->objs[i];
        uint32_t align = o->align < 8u ? 8u : o->align;
        if (!o->live) {
            continue;
        }
        if (align > 16u || o->size > (1u << 30) || at > (1u << 30)) {
            nir_emit_fail(e, "stack frame too large in native backend");
            return;
        }
        at = (at + align - 1u) / align * align;
        o->disp = at;
        at += o->size;
    }
    at = (at + 7u) / 8u * 8u;
    e->slots = at;
    at += 8u * f->nslots;
    if (at > (1u << 30)) {
        nir_emit_fail(e, "stack frame too large in native backend");
    }
    e->frame = at;
}

/* Emit the moves with one key; returns the index behind them. */
static uint32_t flush(NirEmit *e, uint32_t mv, uint64_t key) {
    NirFn *f = e->f;
    uint32_t first = mv;
    while (mv < f->nmoves && f->moves[mv].key == key) {
        mv++;
    }
    if (mv > first) {
        nir_emit_parallel(e, &f->moves[first], mv - first);
    }
    return mv;
}

bool nir_emit_function(NirEmit *e, uint32_t label, uint32_t sym) {
    NirFn *f = e->f;
    size_t start = x64_text_len(e->a);
    uint32_t mv = 0;
    uint32_t i;
    uint32_t lcap = e->cap_blocks;
    if (!reserve(e, (void **)&e->labels, &lcap, (uint64_t)f->nblocks + 1u,
                 sizeof(uint32_t)) ||
        !reserve(e, (void **)&e->target, &e->cap_blocks,
                 (uint64_t)f->nblocks + 1u, sizeof(uint32_t))) {
        return false;
    }
    e->nstubs = 0;
    find_targets(e);
    layout_frame(e);
    if (f->err != NULL) {
        return false;
    }
    x64_bind_label(e->a, label);
    if (f->bc != NULL && f->bc->code_len > 0u) {
        x64_debug_line(e->a, f->bc->code[0].line, f->bc->code[0].col);
    }
    e->be->prologue(e);
    for (i = 0; i < f->order.n && f->err == NULL; i++) {
        uint32_t id = f->order.v[i];
        const NirBlock *b = &f->blocks[id];
        uint32_t p;
        uint32_t k = i + 1u;
        if (e->target[id] != id) {
            continue;
        }
        while (k < f->order.n && e->target[f->order.v[k]] != f->order.v[k]) {
            k++;
        }
        e->next = k < f->order.n ? f->order.v[k] : UINT32_MAX;
        x64_bind_label(e->a, nir_block_label(e, id));
        while (mv < f->nmoves && f->moves[mv].key / 4u < b->pos_first) {
            mv++;
        }
        for (p = b->pos_first; p <= b->pos_last && f->err == NULL; p++) {
            const NirIns *in = &f->ins[f->linear.v[p]];
            if (mv < f->nmoves && f->moves[mv].key / 4u == p) {
                mv = flush(e, mv, NIR_MOVE_KEY(p, NIR_MOVE_ENTER));
                mv = flush(e, mv, NIR_MOVE_KEY(p, NIR_MOVE_SPLIT));
                mv = flush(e, mv, NIR_MOVE_KEY(p, NIR_MOVE_LEAVE));
            }
            if (f->bc != NULL && in->loc != UINT32_MAX &&
                in->op != (uint8_t)N_JMP) {
                x64_debug_line(e->a, f->bc->code[in->loc].line,
                               f->bc->code[in->loc].col);
            }
            if (in->op == (uint8_t)N_JMP) {
                uint32_t t = e->target[b->succ[0]];
                if (t != e->next) {
                    e->be->jump(e, nir_block_label(e, t));
                }
                continue;
            }
            e->be->ins(e, in, p);
        }
    }
    for (i = 0; i < e->nstubs && f->err == NULL; i++) {
        const NirStub *s = &e->stubs[i];
        x64_bind_label(e->a, s->label);
        e->be->trap(e, s->trap, s->line, s->col);
    }
    if (f->err == NULL && sym != UINT32_MAX) {
        x64_define_func_sym(e->a, sym, start, x64_text_len(e->a) - start);
    }
    return f->err == NULL;
}
