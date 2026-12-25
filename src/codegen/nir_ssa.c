#include <stdlib.h>
#include <string.h>

#include "codegen/nir_build.h"

/* SSA construction after Braun et al., "Simple and Efficient Construction of
 * Static Single Assignment Form" (CC 2013). Blocks are processed in reverse
 * postorder, so only loop headers have unprocessed predecessors; a variable
 * that the loop does not write is read straight through its header. */

#define SSA_READ_DEPTH 200u

static bool ssa_oom(NirFn *f) {
    return nir_fail(f, "out of memory in native code generation");
}

NVal nir_resolve(NirFn *f, NVal v) {
    NVal r = v;
    while (f->ins[r].op == (uint8_t)N_COPY) {
        r = f->ins[r].a;
    }
    while (v != r) {
        NVal n = f->ins[v].a;
        f->ins[v].a = r;
        v = n;
    }
    return r;
}

bool nir_ssa_begin(NirFn *f, NirSsa *s, uint32_t nwvars) {
    uint32_t i;
    uint32_t nloops = 0;
    size_t bits;
    /* Blocks are still being created; leave room and grow on demand. */
    if (s->cap_blocks < f->nblocks) {
        uint32_t cap = f->nblocks * 2u + 64u;
        uint32_t *o = (uint32_t *)realloc(s->owner, cap * sizeof(uint32_t));
        uint8_t *d;
        uint32_t *l;
        if (o == NULL) {
            return ssa_oom(f);
        }
        s->owner = o;
        d = (uint8_t *)realloc(s->done, cap);
        if (d == NULL) {
            return ssa_oom(f);
        }
        s->done = d;
        l = (uint32_t *)realloc(s->loop_index, cap * sizeof(uint32_t));
        if (l == NULL) {
            return ssa_oom(f);
        }
        s->loop_index = l;
        s->cap_blocks = cap;
    }
    memset(s->done, 0, f->nblocks);
    for (i = 0; i < f->nblocks; i++) {
        s->owner[i] = i;
        s->loop_index[i] = UINT32_MAX;
        if (f->blocks[i].loop == i) {
            s->loop_index[i] = nloops++;
        }
    }
    s->nwvars = nwvars;
    s->words = (nwvars + 31u) / 32u;
    bits = (size_t)s->words * nloops;
    if (bits > s->cap_loop_writes) {
        uint32_t *w = (uint32_t *)realloc(s->loop_writes,
                                          bits * 2u * sizeof(uint32_t));
        if (w == NULL) {
            return ssa_oom(f);
        }
        s->loop_writes = w;
        s->cap_loop_writes = (uint32_t)(bits * 2u);
    }
    if (bits > 0u) {
        memset(s->loop_writes, 0, bits * sizeof(uint32_t));
    }
    s->nphis = 0;
    s->ndefs = 0;
    s->gen++;
    return true;
}

void nir_ssa_free(NirSsa *s) {
    free(s->defs);
    free(s->phis);
    free(s->owner);
    free(s->done);
    free(s->loop_index);
    free(s->loop_writes);
    memset(s, 0, sizeof(*s));
}

void nir_ssa_note_write(NirFn *f, NirSsa *s, uint32_t block, uint32_t var) {
    uint32_t h = f->blocks[block].loop;
    while (h != UINT32_MAX) {
        uint32_t *w = &s->loop_writes[(size_t)s->loop_index[h] * s->words +
                                      var / 32u];
        uint32_t bit = (uint32_t)1 << (var % 32u);
        if ((*w & bit) != 0u) {
            return; /* recorded for the enclosing loops too */
        }
        *w |= bit;
        h = f->blocks[h].loop_parent;
    }
}

static uint32_t def_hash(uint64_t key) {
    return (uint32_t)((key * UINT64_C(0x9E3779B97F4A7C15)) >> 32);
}

static NirDef *def_find(NirSsa *s, uint64_t key) {
    uint32_t h;
    if (s->cap_defs == 0u) {
        return NULL;
    }
    h = def_hash(key);
    for (;;) {
        NirDef *d = &s->defs[h & (s->cap_defs - 1u)];
        if (d->gen != s->gen || d->key == key) {
            return d;
        }
        h++;
    }
}

static bool def_grow(NirFn *f, NirSsa *s) {
    uint32_t ncap = s->cap_defs == 0u ? 1024u : s->cap_defs * 2u;
    NirDef *old = s->defs;
    NirDef *t = (NirDef *)calloc(ncap, sizeof(NirDef));
    uint32_t ocap = s->cap_defs;
    uint32_t i;
    if (t == NULL) {
        return ssa_oom(f);
    }
    s->defs = t;
    s->cap_defs = ncap;
    for (i = 0; i < ocap; i++) {
        if (old[i].gen == s->gen) {
            *def_find(s, old[i].key) = old[i];
        }
    }
    free(old);
    return true;
}

void nir_ssa_write(NirFn *f, NirSsa *s, uint32_t block, uint32_t var,
                   NVal v) {
    uint64_t key = ((uint64_t)block << 32) | var;
    NirDef *d;
    if (s->ndefs * 2u >= s->cap_defs && !def_grow(f, s)) {
        return;
    }
    d = def_find(s, key);
    if (d->gen != s->gen) {
        d->gen = s->gen;
        d->key = key;
        s->ndefs++;
    }
    d->v = v;
}

static NVal def_get(NirSsa *s, uint32_t block, uint32_t var) {
    const NirDef *d = def_find(s, ((uint64_t)block << 32) | var);
    return d != NULL && d->gen == s->gen ? d->v : 0u;
}

static NVal new_phi(NirFn *f, NirSsa *s, uint32_t block, uint32_t var,
                    NirTy ty) {
    NVal phi = nir_new_ins(f, N_PHI, ty);
    if (s->nphis == s->cap_phis) {
        uint32_t nc = s->cap_phis == 0u ? 64u : s->cap_phis * 2u;
        NirPendingPhi *p = (NirPendingPhi *)realloc(
            s->phis, nc * sizeof(NirPendingPhi));
        if (p == NULL) {
            (void)ssa_oom(f);
            return 0;
        }
        s->phis = p;
        s->cap_phis = nc;
    }
    if (f->err != NULL) {
        return 0;
    }
    s->phis[s->nphis].phi = phi;
    s->phis[s->nphis].block = block;
    s->phis[s->nphis].var = var;
    s->nphis++;
    f->ins[phi].loc = UINT32_MAX;
    if (f->blocks[block].first != 0u) {
        nir_insert_before(f, f->blocks[block].first, phi);
    } else {
        nir_append(f, block, phi);
    }
    nir_ssa_write(f, s, block, var, phi);
    return phi;
}

static NVal read_rec(NirFn *f, NirSsa *s, uint32_t block, uint32_t var,
                     NirTy ty, uint32_t depth) {
    uint32_t at = block;
    uint32_t b = block;
    NVal v;
    for (;;) {
        const NirBlock *nb = &f->blocks[b];
        uint32_t k;
        uint32_t only = UINT32_MAX;
        bool several = false;
        bool pending = false;
        v = def_get(s, b, var);
        if (v != 0u) {
            v = nir_resolve(f, v);
            break;
        }
        for (k = 0; k < nb->npreds; k++) {
            uint32_t from = f->preds.v[nb->preds + k];
            uint32_t p = s->owner[from];
            if (s->done[p] == 2u) {
                continue;
            }
            if (f->blocks[from].rpo >= nb->rpo) {
                /* Retreating edge. Every cycle has one, so this is where the
                 * recursion ends. */
                uint32_t li = s->loop_index[b];
                if (li == UINT32_MAX || var >= s->nwvars ||
                    !nir_dominates(f, b, from) ||
                    (s->loop_writes[(size_t)li * s->words + var / 32u] >>
                         (var % 32u) &
                     1u) != 0u) {
                    pending = true;
                }
                continue;
            }
            if (only != UINT32_MAX && only != p) {
                several = true;
            }
            only = p;
        }
        if (pending) {
            v = new_phi(f, s, b, var, ty);
            break;
        }
        if (only == UINT32_MAX) {
            /* Entry block: never assigned. */
            v = nir_const(f, ty, 0);
            break;
        }
        if (several) {
            NVal same = 0;
            bool differ = depth >= SSA_READ_DEPTH;
            for (k = 0; k < nb->npreds && !differ; k++) {
                uint32_t from = f->preds.v[nb->preds + k];
                uint32_t p = s->owner[from];
                NVal u;
                if (s->done[p] == 2u || f->blocks[from].rpo >= nb->rpo) {
                    continue;
                }
                u = read_rec(f, s, p, var, ty, depth + 1u);
                nb = &f->blocks[b];
                differ = same != 0u && u != same;
                same = u;
            }
            v = differ ? new_phi(f, s, b, var, ty) : same;
            break;
        }
        b = only;
    }
    /* Remember the answer on the way up. */
    while (at != b) {
        const NirBlock *nb = &f->blocks[at];
        uint32_t k;
        uint32_t up = at;
        nir_ssa_write(f, s, at, var, v);
        for (k = 0; k < nb->npreds; k++) {
            uint32_t from = f->preds.v[nb->preds + k];
            if (s->done[s->owner[from]] != 2u &&
                f->blocks[from].rpo < nb->rpo) {
                up = s->owner[from];
                break;
            }
        }
        if (up == at) {
            break;
        }
        at = up;
    }
    nir_ssa_write(f, s, b, var, v);
    return v;
}

NVal nir_ssa_read(NirFn *f, NirSsa *s, uint32_t block, uint32_t var,
                  NirTy ty) {
    if (f->err != NULL) {
        return 0;
    }
    return read_rec(f, s, block, var, ty, 0);
}

bool nir_ssa_finish(NirFn *f, NirSsa *s) {
    uint32_t i;
    uint32_t k;
    bool changed = true;
    uint32_t rounds = 0;
    for (i = 0; i < f->nblocks; i++) {
        if (s->done[s->owner[i]] == 0u) {
            s->done[s->owner[i]] = f->blocks[i].rpo != UINT32_MAX ? 1u : 2u;
        }
    }
    /* Reading operands may add phis to the list. */
    for (i = 0; i < s->nphis && f->err == NULL; i++) {
        NirPendingPhi p = s->phis[i];
        uint32_t n = f->blocks[p.block].npreds;
        uint32_t base = f->args.n;
        NirTy ty = (NirTy)f->ins[p.phi].ty;
        for (k = 0; k < n; k++) {
            if (!nir_push32(f, &f->args, 0)) {
                return false;
            }
        }
        f->ins[p.phi].aux = base;
        for (k = 0; k < n; k++) {
            uint32_t pr = s->owner[f->preds.v[f->blocks[p.block].preds + k]];
            NVal v = nir_ssa_read(f, s, pr, p.var, ty);
            f->args.v[base + k] = v;
        }
    }
    if (f->err != NULL) {
        return false;
    }
    while (changed && rounds++ < 16u) {
        changed = false;
        for (i = 0; i < s->nphis; i++) {
            NVal phi = s->phis[i].phi;
            NirIns *in = &f->ins[phi];
            uint32_t n = f->blocks[s->phis[i].block].npreds;
            NVal same = 0;
            bool trivial = true;
            if (in->op != (uint8_t)N_PHI) {
                continue;
            }
            for (k = 0; k < n && trivial; k++) {
                NVal v = nir_resolve(f, f->args.v[in->aux + k]);
                f->args.v[in->aux + k] = v;
                if (v == phi || v == same) {
                    continue;
                }
                trivial = same == 0u;
                same = v;
            }
            if (trivial && same != 0u) {
                nir_unlink(f, phi);
                f->ins[phi].op = (uint8_t)N_COPY;
                f->ins[phi].a = same;
                changed = true;
            }
        }
    }
    /* Rewrite operands past the copies. */
    for (i = 1; i < f->nins; i++) {
        NirIns *in = &f->ins[i];
        if (in->block == UINT32_MAX) {
            continue;
        }
        if (in->op == (uint8_t)N_PHI) {
            uint32_t n = f->blocks[in->block].npreds;
            for (k = 0; k < n; k++) {
                f->args.v[in->aux + k] =
                    nir_resolve(f, f->args.v[in->aux + k]);
            }
            continue;
        }
        in->a = nir_resolve(f, in->a);
        in->b = nir_resolve(f, in->b);
        in->c = nir_resolve(f, in->c);
        if (in->op == (uint8_t)N_CALL) {
            const NirCall *c = &f->calls[in->aux];
            for (k = 0; k < c->nargs; k++) {
                f->args.v[c->args + 2u * k] =
                    nir_resolve(f, f->args.v[c->args + 2u * k]);
            }
        } else if (in->op == (uint8_t)N_RET) {
            for (k = 0; k < (uint32_t)in->imm; k++) {
                f->args.v[in->aux + 2u * k] =
                    nir_resolve(f, f->args.v[in->aux + 2u * k]);
            }
        }
    }
    return true;
}
