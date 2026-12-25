#include <stdlib.h>
#include <string.h>

#include "codegen/nir_build.h"

/* Passes over NIR, each linear in the size of the function:
 *   promote  frame objects used only through direct loads and stores
 *   gvn      common subexpressions, redundant loads and checks, branches that
 *            an earlier branch or check already decided
 *   licm     loop-invariant code motion
 *   fold     addressing modes
 *   dce      unused code
 * A check is removed only when the same comparison is known from a dominating
 * check or branch; a check moves only out of the start of a loop, in front of
 * which nothing observable is skipped. */

#define MAX_OBJ_SLOTS 64u
#define MAX_AVAIL 24u

typedef struct OptSlot {
    uint32_t next; /* UINT32_MAX at the end */
    uint32_t off;
    uint32_t var;
    uint8_t size;
    uint8_t ty;
    bool bad;
} OptSlot;

typedef struct OptObj {
    uint32_t slots;
    uint32_t nslots;
    bool escapes;
    bool read;
} OptObj;

typedef struct OptBlock {
    uint32_t ver[NS_COUNT]; /* memory versions at the end */
    uint32_t writes;        /* spaces written, as a bit set */
    uint32_t loop_writes;   /* loop headers: in the whole loop */
    bool done;
} OptBlock;

typedef struct OptEntry {
    uint32_t gen;
    uint32_t hash;
    uint32_t block;
    NVal v;      /* the instruction, or the value of a memory entry */
    uint8_t kind;
    uint8_t flag;
    uint8_t cc;
    uint8_t size;
    uint8_t ty;
    uint32_t a;
    uint32_t b;
    uint32_t aux;
    int64_t imm;
} OptEntry;

typedef struct OptAvail {
    uint32_t a;
    uint8_t size;
    uint8_t ty;
    uint8_t space;
    int64_t imm;
    NVal v;
} OptAvail;

typedef struct NirOptState {
    NirSsa ssa;
    OptObj *objs;
    uint32_t cap_objs;
    OptSlot *slots;
    uint32_t nslots;
    uint32_t cap_slots;
    OptBlock *blocks;
    uint32_t cap_blocks;
    OptEntry *tab;
    uint32_t cap_tab;
    uint32_t ntab;
    uint32_t gen;
    OptAvail avail[MAX_AVAIL];
    uint32_t navail;
    NirVec32 work;
    uint8_t *mark;
    uint32_t cap_mark;
    uint32_t *old_preds;
    uint32_t cap_old_preds;
    uint32_t *old_at;
    uint32_t cap_old_at;
} NirOptState;

static bool grow_to(NirFn *f, void **p, uint32_t *cap, uint64_t n, size_t sz) {
    uint64_t nc = *cap == 0u ? 64u : *cap;
    void *q;
    if (n <= *cap) {
        return true;
    }
    while (nc < n) {
        nc *= 2u;
    }
    q = nc > UINT32_MAX ? NULL : realloc(*p, (size_t)nc * sz);
    if (q == NULL) {
        return nir_fail(f, "out of memory in native code generation");
    }
    *p = q;
    *cap = (uint32_t)nc;
    return true;
}

/* ------------------------------------------------------------------ */
/* Promotion of frame objects                                           */
/* ------------------------------------------------------------------ */

static OptSlot *find_slot(NirOptState *o, uint32_t obj, uint32_t off,
                          uint32_t size) {
    uint32_t s;
    for (s = o->objs[obj].slots; s != UINT32_MAX; s = o->slots[s].next) {
        if (o->slots[s].off == off && o->slots[s].size == size) {
            return &o->slots[s];
        }
    }
    return NULL;
}

static void block_range(NirOptState *o, uint32_t obj, int64_t off,
                        uint64_t size) {
    uint32_t s;
    for (s = o->objs[obj].slots; s != UINT32_MAX; s = o->slots[s].next) {
        OptSlot *sl = &o->slots[s];
        if ((int64_t)sl->off < off + (int64_t)size &&
            off < (int64_t)sl->off + sl->size) {
            sl->bad = true;
        }
    }
}

static bool note_access(NirFn *f, NirOptState *o, uint32_t obj, int64_t off,
                        uint32_t size, uint8_t ty) {
    OptObj *ob = &o->objs[obj];
    OptSlot *sl;
    uint32_t s;
    if (off < 0 || off + size > (int64_t)f->objs[obj].size + 7 ||
        ob->nslots >= MAX_OBJ_SLOTS) {
        ob->escapes = ob->escapes || ob->nslots >= MAX_OBJ_SLOTS;
        return true;
    }
    sl = find_slot(o, obj, (uint32_t)off, size);
    if (sl != NULL) {
        if (sl->ty == (uint8_t)NT_NONE) {
            sl->ty = ty;
        } else if (ty != (uint8_t)NT_NONE && sl->ty != ty) {
            sl->bad = true;
        }
        return true;
    }
    if (!grow_to(f, (void **)&o->slots, &o->cap_slots, o->nslots + 1u,
                 sizeof(OptSlot))) {
        return false;
    }
    s = o->nslots++;
    sl = &o->slots[s];
    memset(sl, 0, sizeof(*sl));
    sl->off = (uint32_t)off;
    sl->size = (uint8_t)size;
    sl->ty = ty;
    sl->var = UINT32_MAX;
    {
        uint32_t t;
        for (t = ob->slots; t != UINT32_MAX; t = o->slots[t].next) {
            OptSlot *u = &o->slots[t];
            if (u->off < sl->off + sl->size && sl->off < u->off + u->size) {
                u->bad = true;
                sl->bad = true;
            }
        }
    }
    sl->next = ob->slots;
    ob->slots = s;
    ob->nslots++;
    return true;
}

static uint32_t obj_of(const NirFn *f, NVal v) {
    return f->ins[v].op == (uint8_t)N_OBJ && v != 0u ? f->ins[v].aux
                                                     : UINT32_MAX;
}

static void note_escape(const NirFn *f, NirOptState *o, NVal v) {
    uint32_t ob = obj_of(f, v);
    if (ob != UINT32_MAX) {
        o->objs[ob].escapes = true;
    }
}

/* memcpy operand displacements are packed in imm. */
static int64_t copy_dst(const NirIns *in) {
    return (int64_t)(int32_t)(uint32_t)((uint64_t)in->imm & UINT32_MAX);
}

static int64_t copy_src(const NirIns *in) {
    return (int64_t)(int32_t)(uint32_t)((uint64_t)in->imm >> 32);
}

static bool scan_objects(NirFn *f, NirOptState *o) {
    uint32_t i;
    uint32_t k;
    for (i = 0; i < f->rpo.n; i++) {
        const NirBlock *b = &f->blocks[f->rpo.v[i]];
        NVal v;
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            const NirIns *in = &f->ins[v];
            uint32_t ob;
            switch ((NirOp)in->op) {
            case N_LOAD: case N_STORE: {
                uint8_t ty = in->ty;
                ob = obj_of(f, in->a);
                note_escape(f, o, in->b);
                note_escape(f, o, in->c);
                if (in->op == (uint8_t)N_STORE) {
                    ty = in->c != 0u ? f->ins[in->c].ty : (uint8_t)NT_NONE;
                }
                if (ob == UINT32_MAX) {
                    break;
                }
                if (in->op == (uint8_t)N_LOAD) {
                    o->objs[ob].read = true;
                }
                if (in->b != 0u) {
                    /* Indexed: some element of the object. */
                    o->objs[ob].read = true;
                    if (!note_access(f, o, ob, 0, 1u, (uint8_t)NT_I32)) {
                        return false;
                    }
                    o->objs[ob].nslots = MAX_OBJ_SLOTS;
                    block_range(o, ob, 0, UINT32_MAX);
                    break;
                }
                if (!note_access(f, o, ob, f->ins[in->a].imm + in->imm,
                                 in->size, ty)) {
                    return false;
                }
                break;
            }
            case N_MEMZERO:
                break;
            case N_MEMCPY:
                ob = obj_of(f, in->b);
                if (ob != UINT32_MAX) {
                    o->objs[ob].read = true;
                }
                break;
            case N_PHI:
                for (k = 0; k < b->npreds; k++) {
                    note_escape(f, o, f->args.v[in->aux + k]);
                }
                break;
            case N_CALL: {
                const NirCall *c = &f->calls[in->aux];
                for (k = 0; k < c->nargs; k++) {
                    note_escape(f, o, f->args.v[c->args + 2u * k]);
                }
                note_escape(f, o, in->a);
                break;
            }
            case N_RET:
                for (k = 0; k < (uint32_t)in->imm; k++) {
                    note_escape(f, o, f->args.v[in->aux + 2u * k]);
                }
                break;
            default:
                note_escape(f, o, in->a);
                note_escape(f, o, in->b);
                note_escape(f, o, in->c);
                break;
            }
        }
    }
    /* Block operations overlap slots only once all of these are known. */
    for (i = 0; i < f->rpo.n; i++) {
        const NirBlock *b = &f->blocks[f->rpo.v[i]];
        NVal v;
        for (v = b->first; v != 0u; v = f->ins[v].next) {
            const NirIns *in = &f->ins[v];
            uint32_t ob;
            if (in->op == (uint8_t)N_MEMCPY) {
                ob = obj_of(f, in->a);
                if (ob != UINT32_MAX) {
                    block_range(o, ob, f->ins[in->a].imm + copy_dst(in),
                                in->aux);
                }
                ob = obj_of(f, in->b);
                if (ob != UINT32_MAX) {
                    block_range(o, ob, f->ins[in->b].imm + copy_src(in),
                                in->aux);
                }
            } else if (in->op == (uint8_t)N_MEMZERO) {
                ob = obj_of(f, in->a);
                if (ob != UINT32_MAX) {
                    int64_t at = f->ins[in->a].imm + in->imm;
                    uint32_t s;
                    for (s = o->objs[ob].slots; s != UINT32_MAX;
                         s = o->slots[s].next) {
                        OptSlot *sl = &o->slots[s];
                        bool in_range =
                            (int64_t)sl->off >= at &&
                            (int64_t)sl->off + sl->size <= at + in->aux;
                        bool out = (int64_t)sl->off >= at + in->aux ||
                                   (int64_t)sl->off + sl->size <= at;
                        sl->bad = sl->bad || !(in_range || out);
                    }
                }
            }
        }
    }
    return true;
}

static OptSlot *promoted_slot(const NirFn *f, NirOptState *o,
                              const NirIns *in) {
    uint32_t ob = obj_of(f, in->a);
    OptSlot *sl;
    int64_t off;
    if (ob == UINT32_MAX || in->b != 0u || o->objs[ob].escapes) {
        return NULL;
    }
    off = f->ins[in->a].imm + in->imm;
    sl = off < 0 ? NULL : find_slot(o, ob, (uint32_t)off, in->size);
    return sl != NULL && !sl->bad ? sl : NULL;
}

static NirTy slot_ty(const OptSlot *sl) {
    if (sl->ty != (uint8_t)NT_NONE) {
        return (NirTy)sl->ty;
    }
    return sl->size == 8u ? NT_I64 : NT_I32;
}

/* Returns whether anything was promoted. */
static bool promote(NirFn *f, NirOptState *o) {
    uint32_t nvars = 0;
    uint32_t i;
    uint32_t s;
    bool used = false;
    if (f->nobjs == 0u ||
        !grow_to(f, (void **)&o->objs, &o->cap_objs, f->nobjs,
                 sizeof(OptObj))) {
        return false;
    }
    memset(o->objs, 0, f->nobjs * sizeof(OptObj));
    for (i = 0; i < f->nobjs; i++) {
        o->objs[i].slots = UINT32_MAX;
    }
    o->nslots = 0;
    if (!scan_objects(f, o)) {
        return false;
    }
    for (i = 0; i < f->nobjs; i++) {
        if (o->objs[i].escapes) {
            continue;
        }
        used = true;
        f->objs[i].escapes = false;
        for (s = o->objs[i].slots; s != UINT32_MAX; s = o->slots[s].next) {
            if (!o->slots[s].bad) {
                o->slots[s].var = nvars++;
            }
        }
    }
    if (!used || !nir_ssa_begin(f, &o->ssa, nvars)) {
        return false;
    }
    for (i = 0; i < f->rpo.n && nvars > 0u; i++) {
        uint32_t id = f->rpo.v[i];
        NVal v;
        if (f->blocks[id].loop == UINT32_MAX) {
            continue;
        }
        for (v = f->blocks[id].first; v != 0u; v = f->ins[v].next) {
            const NirIns *in = &f->ins[v];
            if (in->op == (uint8_t)N_STORE) {
                const OptSlot *sl = promoted_slot(f, o, in);
                if (sl != NULL) {
                    nir_ssa_note_write(f, &o->ssa, id, sl->var);
                }
            } else if (in->op == (uint8_t)N_MEMZERO) {
                uint32_t ob = obj_of(f, in->a);
                if (ob == UINT32_MAX || o->objs[ob].escapes) {
                    continue;
                }
                for (s = o->objs[ob].slots; s != UINT32_MAX;
                     s = o->slots[s].next) {
                    if (o->slots[s].var != UINT32_MAX) {
                        nir_ssa_note_write(f, &o->ssa, id, o->slots[s].var);
                    }
                }
            }
        }
    }
    for (i = 0; i < f->rpo.n && f->err == NULL; i++) {
        uint32_t id = f->rpo.v[i];
        NVal v = f->blocks[id].first;
        while (v != 0u) {
            NVal next = f->ins[v].next;
            NirIns *in = &f->ins[v];
            uint32_t ob = obj_of(f, in->a);
            bool local = ob != UINT32_MAX && !o->objs[ob].escapes;
            if (in->op == (uint8_t)N_LOAD && local) {
                const OptSlot *sl = promoted_slot(f, o, in);
                in->space = (uint8_t)NS_FRAME;
                if (sl != NULL) {
                    NVal r = nir_ssa_read(f, &o->ssa, id, sl->var,
                                          slot_ty(sl));
                    nir_unlink(f, v);
                    f->ins[v].op = (uint8_t)N_COPY;
                    f->ins[v].a = r;
                }
            } else if (in->op == (uint8_t)N_STORE && local) {
                const OptSlot *sl = promoted_slot(f, o, in);
                in->space = (uint8_t)NS_FRAME;
                if (sl != NULL) {
                    NVal c = in->c != 0u
                                 ? nir_resolve(f, in->c)
                                 : nir_const(f, slot_ty(sl),
                                             (int64_t)(int32_t)in->aux);
                    nir_ssa_write(f, &o->ssa, id, sl->var, c);
                    nir_unlink(f, v);
                } else if (!o->objs[ob].read) {
                    nir_unlink(f, v);
                }
            } else if (in->op == (uint8_t)N_MEMZERO && local) {
                int64_t at = f->ins[in->a].imm + in->imm;
                int64_t end = at + in->aux;
                bool rest = o->objs[ob].read;
                bool memory = o->objs[ob].slots == UINT32_MAX;
                in->space = (uint8_t)NS_FRAME;
                for (s = o->objs[ob].slots; s != UINT32_MAX;
                     s = o->slots[s].next) {
                    const OptSlot *sl = &o->slots[s];
                    if (sl->bad) {
                        memory = true;
                    } else if ((int64_t)sl->off >= at &&
                               (int64_t)sl->off < end) {
                        nir_ssa_write(f, &o->ssa, id, sl->var,
                                      nir_const(f, slot_ty(sl), 0));
                    }
                }
                /* Still needed when part of the object stays in memory: an
                 * array element, or bytes that a copy reads. */
                (void)memory;
                if (!rest || (!memory && !o->objs[ob].escapes &&
                              f->objs[ob].live)) {
                    nir_unlink(f, v);
                }
            } else if (in->op == (uint8_t)N_MEMCPY && local) {
                in->space = (uint8_t)NS_FRAME;
                if (!o->objs[ob].read) {
                    nir_unlink(f, v);
                }
            }
            v = next;
        }
        o->ssa.done[id] = 1u;
    }
    return f->err == NULL && nir_ssa_finish(f, &o->ssa) && nvars > 0u;
}

/* ------------------------------------------------------------------ */
/* Removing blocks                                                      */
/* ------------------------------------------------------------------ */

/* Recompute the graph after edges were dropped, keeping phi arguments in step
 * with the predecessor lists. */
static bool rebuild_cfg(NirFn *f, NirOptState *o) {
    uint32_t i;
    uint32_t k;
    uint32_t j;
    if (!grow_to(f, (void **)&o->old_preds, &o->cap_old_preds, f->preds.n,
                 sizeof(uint32_t)) ||
        !grow_to(f, (void **)&o->old_at, &o->cap_old_at,
                 (uint64_t)f->nblocks * 2u, sizeof(uint32_t))) {
        return false;
    }
    if (f->preds.n > 0u) {
        memcpy(o->old_preds, f->preds.v, f->preds.n * sizeof(uint32_t));
    }
    for (i = 0; i < f->nblocks; i++) {
        o->old_at[2u * i] = f->blocks[i].preds;
        o->old_at[2u * i + 1u] = f->blocks[i].npreds;
    }
    if (!nir_analyze_cfg(f, true)) {
        return false;
    }
    for (i = 0; i < f->rpo.n; i++) {
        uint32_t id = f->rpo.v[i];
        const NirBlock *b = &f->blocks[id];
        const uint32_t *old = &o->old_preds[o->old_at[2u * id]];
        uint32_t nold = o->old_at[2u * id + 1u];
        NVal v = b->first;
        while (v != 0u && f->ins[v].op == (uint8_t)N_PHI) {
            NVal next = f->ins[v].next;
            uint32_t *args = &f->args.v[f->ins[v].aux];
            /* Surviving predecessors may come in another order. */
            uint32_t base = f->args.n;
            for (k = 0; k < b->npreds; k++) {
                uint32_t p = f->preds.v[b->preds + k];
                for (j = 0; j < nold && old[j] != p; j++) {
                }
                if (!nir_push32(f, &f->args,
                                f->args.v[f->ins[v].aux +
                                          (j < nold ? j : 0u)])) {
                    return false;
                }
            }
            args = &f->args.v[f->ins[v].aux];
            memcpy(args, &f->args.v[base], b->npreds * sizeof(uint32_t));
            f->args.n = base;
            if (b->npreds == 1u) {
                NVal a = args[0];
                nir_unlink(f, v);
                f->ins[v].op = (uint8_t)N_COPY;
                f->ins[v].a = a;
            }
            v = next;
        }
    }
    return true;
}

static void resolve_operands(NirFn *f, NVal v) {
    NirIns *in = &f->ins[v];
    uint32_t k;
    in->a = nir_resolve(f, in->a);
    in->b = nir_resolve(f, in->b);
    in->c = nir_resolve(f, in->c);
    if (in->op == (uint8_t)N_CALL) {
        const NirCall *c = &f->calls[in->aux];
        for (k = 0; k < c->nargs; k++) {
            uint32_t *a = &f->args.v[c->args + 2u * k];
            *a = nir_resolve(f, *a);
        }
    } else if (in->op == (uint8_t)N_RET) {
        for (k = 0; k < (uint32_t)in->imm; k++) {
            uint32_t *a = &f->args.v[in->aux + 2u * k];
            *a = nir_resolve(f, *a);
        }
    } else if (in->op == (uint8_t)N_PHI) {
        for (k = 0; k < f->blocks[in->block].npreds; k++) {
            uint32_t *a = &f->args.v[in->aux + k];
            *a = nir_resolve(f, *a);
        }
    }
}

static void resolve_all(NirFn *f) {
    uint32_t i;
    for (i = 0; i < f->rpo.n; i++) {
        NVal v;
        for (v = f->blocks[f->rpo.v[i]].first; v != 0u; v = f->ins[v].next) {
            resolve_operands(f, v);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Value numbering                                                      */
/* ------------------------------------------------------------------ */

typedef enum EntryKind {
    EK_VALUE = 1, /* v computes the same */
    EK_MEMORY,    /* memory holds v; aux is the version */
    EK_FACT,      /* the comparison is known to be flag */
    EK_EQUAL      /* a equals imm */
} EntryKind;

static uint32_t entry_hash(const OptEntry *e) {
    uint64_t h = (uint64_t)e->imm;
    h = (h ^ e->a) * UINT64_C(0x9E3779B97F4A7C15);
    h = (h ^ (h >> 29) ^ e->b) * UINT64_C(0xBF58476D1CE4E5B9);
    h = (h ^ (h >> 32) ^ e->aux) * UINT64_C(0x94D049BB133111EB);
    h ^= ((uint64_t)e->kind << 40) ^ ((uint64_t)e->cc << 32) ^
         ((uint64_t)e->size << 24) ^ ((uint64_t)e->ty << 16);
    h *= UINT64_C(0xD6E8FEB86659FD93);
    return (uint32_t)(h >> 32);
}

static bool entry_same(const OptEntry *x, const OptEntry *y) {
    return x->hash == y->hash && x->kind == y->kind && x->a == y->a &&
           x->b == y->b && x->imm == y->imm && x->aux == y->aux &&
           x->cc == y->cc && x->size == y->size && x->ty == y->ty;
}

/* The slot of an equal entry, or the free slot where it belongs. */
static OptEntry *entry_find(NirOptState *o, OptEntry *key) {
    uint32_t h;
    key->hash = entry_hash(key);
    h = key->hash;
    for (;;) {
        OptEntry *e = &o->tab[h & (o->cap_tab - 1u)];
        if (e->gen != o->gen || entry_same(e, key)) {
            return e;
        }
        h++;
    }
}

static const OptEntry *lookup(const NirFn *f, NirOptState *o, OptEntry *key,
                              uint32_t block) {
    const OptEntry *e = entry_find(o, key);
    return e->gen == o->gen && nir_dominates(f, e->block, block) ? e : NULL;
}

static bool insert(NirFn *f, NirOptState *o, OptEntry *key, uint32_t block) {
    OptEntry *e;
    if (o->ntab * 2u >= o->cap_tab) {
        uint32_t ncap = o->cap_tab * 2u;
        OptEntry *old = o->tab;
        uint32_t ocap = o->cap_tab;
        uint32_t i;
        o->tab = (OptEntry *)calloc(ncap, sizeof(OptEntry));
        if (o->tab == NULL) {
            o->tab = old;
            return nir_fail(f, "out of memory in native code generation");
        }
        o->cap_tab = ncap;
        for (i = 0; i < ocap; i++) {
            if (old[i].gen == o->gen) {
                *entry_find(o, &old[i]) = old[i];
            }
        }
        free(old);
    }
    e = entry_find(o, key);
    if (e->gen != o->gen) {
        o->ntab++;
    }
    *e = *key;
    e->gen = o->gen;
    e->block = block;
    return true;
}

static OptEntry compare_key(const NirIns *in) {
    OptEntry k;
    memset(&k, 0, sizeof(k));
    k.kind = (uint8_t)EK_FACT;
    k.cc = in->cc;
    k.size = in->size;
    k.a = in->a;
    k.b = in->b;
    k.imm = in->b != 0u ? 0 : in->imm;
    if (k.b != 0u && k.b < k.a) {
        k.a = in->b;
        k.b = in->a;
        k.cc = (uint8_t)nir_swap((XCond)in->cc);
    }
    return k;
}

static bool add_fact(NirFn *f, NirOptState *o, const NirIns *in, bool truth,
                     uint32_t block) {
    OptEntry k = compare_key(in);
    k.flag = truth ? 1u : 0u;
    if (!insert(f, o, &k, block)) {
        return false;
    }
    if (k.b == 0u && ((k.cc == (uint8_t)XCC_JE && truth) ||
                      (k.cc == (uint8_t)XCC_JNE && !truth))) {
        int64_t imm = k.imm;
        memset(&k, 0, sizeof(k));
        k.kind = (uint8_t)EK_EQUAL;
        k.a = in->a;
        k.v = nir_const(f, (NirTy)f->ins[in->a].ty, imm);
        return insert(f, o, &k, block);
    }
    return true;
}

static bool known(const NirFn *f, NirOptState *o, const NirIns *in,
                  uint32_t block, bool *truth) {
    OptEntry k = compare_key(in);
    const OptEntry *e = lookup(f, o, &k, block);
    if (e == NULL) {
        k.cc = (uint8_t)nir_negate((XCond)k.cc);
        e = lookup(f, o, &k, block);
        if (e == NULL) {
            return false;
        }
        *truth = e->flag == 0u;
        return true;
    }
    *truth = e->flag != 0u;
    return true;
}

static OptEntry memory_key(NirOptState *o, const uint32_t *ver,
                           const NirIns *in, uint8_t ty) {
    OptEntry k;
    (void)o;
    memset(&k, 0, sizeof(k));
    k.kind = (uint8_t)EK_MEMORY;
    k.a = in->a;
    k.b = in->b;
    k.cc = in->b != 0u ? in->cc : 0u;
    k.size = in->size;
    k.ty = ty;
    k.imm = in->imm;
    k.aux = ver[in->space] * (uint32_t)NS_COUNT + in->space;
    return k;
}

static void remember(NirOptState *o, const NirIns *in, uint8_t ty, NVal v) {
    OptAvail *a;
    if (in->b != 0u) {
        return;
    }
    if (o->navail == MAX_AVAIL) {
        memmove(&o->avail[0], &o->avail[1],
                (MAX_AVAIL - 1u) * sizeof(OptAvail));
        o->navail--;
    }
    a = &o->avail[o->navail++];
    a->a = in->a;
    a->imm = in->imm;
    a->size = in->size;
    a->space = in->space;
    a->ty = ty;
    a->v = v;
}

/* Whether a store through in leaves the remembered location alone. */
static bool disjoint(const NirFn *f, const OptAvail *a, const NirIns *in) {
    if (in->b != 0u) {
        return false;
    }
    if (a->a == in->a) {
        return a->imm + a->size <= in->imm || in->imm + in->size <= a->imm;
    }
    return f->ins[a->a].op == (uint8_t)N_OBJ &&
           f->ins[in->a].op == (uint8_t)N_OBJ &&
           f->ins[a->a].aux != f->ins[in->a].aux;
}

static uint32_t written_spaces(const NirIns *in) {
    const uint32_t all = ((uint32_t)1 << NS_COUNT) - 1u;
    switch ((NirOp)in->op) {
    case N_STORE: case N_MEMCPY: case N_MEMZERO:
        return (uint32_t)1 << in->space;
    case N_TLSSTORE:
        return (uint32_t)1 << NS_ANY;
    case N_CALL:
        return all & ~((uint32_t)1 << NS_CONST);
    case N_ALOAD: case N_ASTORE: case N_AADD: case N_ACAS:
        /* Another thread's writes become visible. */
        return all & ~((uint32_t)1 << NS_CONST) & ~((uint32_t)1 << NS_FRAME);
    default:
        return 0;
    }
}

static bool hashable(NirOp op) {
    return (op >= N_ADD && op <= N_FTOI) || op == N_BITCAST;
}

static bool forward_store(NirFn *f, NirOptState *o, uint32_t *ver,
                          uint32_t *counter, NVal v, uint32_t block) {
    NirIns in = f->ins[v];
    uint32_t i;
    uint32_t n = 0;
    ver[in.space] = ++*counter;
    for (i = 0; i < o->navail; i++) {
        OptAvail a = o->avail[i];
        if (a.space == in.space) {
            NirIns at;
            OptEntry k;
            if (!disjoint(f, &a, &in)) {
                continue;
            }
            memset(&at, 0, sizeof(at));
            at.a = a.a;
            at.imm = a.imm;
            at.size = a.size;
            at.space = a.space;
            k = memory_key(o, ver, &at, a.ty);
            k.v = a.v;
            if (!insert(f, o, &k, block)) {
                return false;
            }
        }
        o->avail[n++] = a;
    }
    o->navail = n;
    {
        NVal c = in.c;
        OptEntry k;
        if (c == 0u) {
            c = nir_const(f, in.size == 8u ? NT_I64 : NT_I32,
                          (int64_t)(int32_t)in.aux);
        }
        k = memory_key(o, ver, &in, f->ins[c].ty);
        k.v = c;
        if (!insert(f, o, &k, block)) {
            return false;
        }
        remember(o, &in, f->ins[c].ty, c);
    }
    return true;
}

static void replace(NirFn *f, NVal v, NVal by) {
    nir_unlink(f, v);
    f->ins[v].op = (uint8_t)N_COPY;
    f->ins[v].a = by;
}

/* The spaces every loop writes, gathered at its header. */
static void summarize_writes(NirFn *f, NirOptState *o) {
    uint32_t i;
    memset(o->blocks, 0, f->nblocks * sizeof(OptBlock));
    for (i = 0; i < f->rpo.n; i++) {
        uint32_t id = f->rpo.v[i];
        uint32_t w = 0;
        uint32_t h;
        NVal v;
        if (f->blocks[id].loop == UINT32_MAX) {
            continue;
        }
        for (v = f->blocks[id].first; v != 0u; v = f->ins[v].next) {
            w |= written_spaces(&f->ins[v]);
        }
        o->blocks[id].writes = w;
        for (h = f->blocks[id].loop; h != UINT32_MAX;
             h = f->blocks[h].loop_parent) {
            o->blocks[h].loop_writes |= w;
        }
    }
}

static bool gvn_block(NirFn *f, NirOptState *o, uint32_t id, uint32_t *ver,
                      uint32_t *counter, bool *folded) {
    NVal v = f->blocks[id].first;
    while (v != 0u && f->err == NULL) {
        NVal next = f->ins[v].next;
        NirIns *in;
        NirOp op;
        NVal r;
        uint32_t w;
        bool truth = false;
        resolve_operands(f, v);
        in = &f->ins[v];
        op = (NirOp)in->op;
        if (op == N_PHI) {
            uint32_t k;
            NVal same = 0;
            bool trivial = true;
            for (k = 0; k < f->blocks[id].npreds && trivial; k++) {
                NVal a = f->args.v[in->aux + k];
                if (a != v && a != same) {
                    trivial = same == 0u;
                    same = a;
                }
            }
            if (trivial && same != 0u) {
                replace(f, v, same);
            }
            v = next;
            continue;
        }
        if (nir_is_terminator(op) && op != N_BR) {
            break;
        }
        r = nir_simplify(f, v);
        if (r != v) {
            replace(f, v, r);
            v = next;
            continue;
        }
        in = &f->ins[v];
        op = (NirOp)in->op;
        if (op == N_NOP) {
            nir_unlink(f, v);
        } else if (op == N_CHK || op == N_BR || op == N_SETCC) {
            int64_t c;
            if (op == N_BR && nir_is_const(f, in->a, &c)) {
                truth = c != 0;
            } else if (!known(f, o, in, id, &truth)) {
                OptEntry k;
                const OptEntry *e;
                memset(&k, 0, sizeof(k));
                k.kind = (uint8_t)EK_EQUAL;
                k.a = in->a;
                e = in->b == 0u ? lookup(f, o, &k, id) : NULL;
                if (e != NULL) {
                    /* The operand is known here: decide, then look again. */
                    in->a = e->v;
                    v = next == 0u ? v : v;
                    r = nir_simplify(f, v);
                    if (r != v) {
                        replace(f, v, r);
                    } else if (f->ins[v].op == (uint8_t)N_NOP) {
                        nir_unlink(f, v);
                    } else if (op == N_BR &&
                               nir_is_const(f, f->ins[v].a, &c)) {
                        truth = c != 0;
                        goto fold_branch;
                    }
                    v = next;
                    continue;
                }
                if (op == N_CHK) {
                    NirIns copy = *in;
                    if (!add_fact(f, o, &copy, false, id)) {
                        return false;
                    }
                } else if (op == N_SETCC) {
                    goto number;
                }
                v = next;
                continue;
            }
            if (op == N_CHK) {
                if (!truth) {
                    nir_unlink(f, v);
                }
            } else if (op == N_SETCC) {
                replace(f, v, nir_const(f, NT_I32, truth ? 1 : 0));
            } else {
            fold_branch:
                in = &f->ins[v];
                in->op = (uint8_t)N_JMP;
                in->a = 0;
                in->b = 0;
                f->blocks[id].nsucc = 1u;
                if (!truth) {
                    f->blocks[id].succ[0] = f->blocks[id].succ[1];
                }
                *folded = true;
            }
        } else if (op == N_LOAD) {
            OptEntry k = memory_key(o, ver, in, in->ty);
            const OptEntry *e = lookup(f, o, &k, id);
            if (e != NULL) {
                replace(f, v, e->v);
            } else {
                k.v = v;
                remember(o, in, in->ty, v);
                if (!insert(f, o, &k, id)) {
                    return false;
                }
            }
        } else if (hashable(op)) {
            OptEntry k;
            const OptEntry *e;
        number:
            memset(&k, 0, sizeof(k));
            k.kind = (uint8_t)EK_VALUE;
            k.a = in->a;
            k.b = in->b;
            k.cc = in->cc;
            k.size = in->size;
            k.ty = in->ty;
            k.aux = ((uint32_t)in->op << 16) | in->aux;
            k.imm = in->imm;
            if (k.b != 0u && k.b < k.a &&
                (op == N_ADD || op == N_MUL || op == N_AND || op == N_OR ||
                 op == N_XOR || op == N_ADDO || op == N_MULO)) {
                k.a = in->b;
                k.b = in->a;
            }
            e = lookup(f, o, &k, id);
            if (e != NULL) {
                replace(f, v, e->v);
            } else {
                k.v = v;
                if (!insert(f, o, &k, id)) {
                    return false;
                }
            }
        } else if (op == N_STORE) {
            if (!forward_store(f, o, ver, counter, v, id)) {
                return false;
            }
        } else {
            w = written_spaces(in);
            if (w != 0u) {
                uint32_t s;
                uint32_t i;
                uint32_t n = 0;
                for (s = 0; s < (uint32_t)NS_COUNT; s++) {
                    if ((w >> s & 1u) != 0u) {
                        ver[s] = ++*counter;
                    }
                }
                for (i = 0; i < o->navail; i++) {
                    if ((w >> o->avail[i].space & 1u) == 0u) {
                        o->avail[n++] = o->avail[i];
                    }
                }
                o->navail = n;
            }
        }
        v = next;
    }
    return f->err == NULL;
}

static bool gvn(NirFn *f, NirOptState *o) {
    uint32_t counter = 1;
    uint32_t last = UINT32_MAX;
    bool folded = false;
    uint32_t i;
    if (!grow_to(f, (void **)&o->blocks, &o->cap_blocks, f->nblocks,
                 sizeof(OptBlock))) {
        return false;
    }
    if (o->cap_tab == 0u) {
        o->tab = (OptEntry *)calloc(1024u, sizeof(OptEntry));
        if (o->tab == NULL) {
            return nir_fail(f, "out of memory in native code generation");
        }
        o->cap_tab = 1024u;
    }
    o->gen++;
    o->ntab = 0;
    summarize_writes(f, o);
    for (i = 0; i < f->rpo.n && f->err == NULL; i++) {
        uint32_t id = f->rpo.v[i];
        const NirBlock *b = &f->blocks[id];
        uint32_t ver[NS_COUNT];
        uint32_t k;
        uint32_t s;
        bool first = true;
        bool live = i == 0u;
        for (s = 0; s < (uint32_t)NS_COUNT; s++) {
            ver[s] = 0;
        }
        for (k = 0; k < b->npreds; k++) {
            uint32_t p = f->preds.v[b->preds + k];
            const NirBlock *pb = &f->blocks[p];
            if (!o->blocks[p].done) {
                continue; /* back edge, or cut off */
            }
            if (pb->succ[0] != id && (pb->nsucc < 2u || pb->succ[1] != id)) {
                continue;
            }
            live = true;
            for (s = 0; s < (uint32_t)NS_COUNT; s++) {
                if (first) {
                    ver[s] = o->blocks[p].ver[s];
                } else if (ver[s] != o->blocks[p].ver[s]) {
                    ver[s] = UINT32_MAX;
                }
            }
            first = false;
        }
        if (!live) {
            continue;
        }
        for (s = 0; s < (uint32_t)NS_COUNT; s++) {
            if (ver[s] == UINT32_MAX ||
                (b->loop == id && (o->blocks[id].loop_writes >> s & 1u))) {
                ver[s] = ++counter;
            }
        }
        if (b->npreds != 1u || f->preds.v[b->preds] != last) {
            o->navail = 0;
        }
        if (b->npreds == 1u) {
            const NirBlock *pb = &f->blocks[f->preds.v[b->preds]];
            if (pb->nsucc == 2u && f->ins[pb->last].op == (uint8_t)N_BR) {
                NirIns br = f->ins[pb->last];
                if (!add_fact(f, o, &br, pb->succ[0] == id, id)) {
                    return false;
                }
            }
        }
        if (!gvn_block(f, o, id, ver, &counter, &folded)) {
            return false;
        }
        memcpy(o->blocks[id].ver, ver, sizeof(ver));
        o->blocks[id].done = true;
        last = id;
    }
    if (folded && !rebuild_cfg(f, o)) {
        return false;
    }
    resolve_all(f);
    return f->err == NULL;
}

/* ------------------------------------------------------------------ */
/* Loop-invariant code motion                                           */
/* ------------------------------------------------------------------ */

static bool invariant(const NirFn *f, NVal v, uint32_t header) {
    return v == 0u || f->ins[v].block == UINT32_MAX ||
           !nir_in_loop(f, f->ins[v].block, header);
}

static void hoist(NirFn *f, NVal v, uint32_t pre) {
    nir_unlink(f, v);
    nir_insert_before(f, f->blocks[pre].last, v);
}

static void licm(NirFn *f, NirOptState *o) {
    uint32_t i;
    summarize_writes(f, o);
    for (i = f->rpo.n; i > 0u; i--) {
        uint32_t h = f->rpo.v[i - 1u];
        const NirBlock *hb = &f->blocks[h];
        uint32_t pre = UINT32_MAX;
        uint32_t k;
        uint32_t j;
        bool ok = hb->loop == h;
        uint32_t writes = o->blocks[h].loop_writes;
        for (k = 0; k < hb->npreds && ok; k++) {
            uint32_t p = f->preds.v[hb->preds + k];
            if (!nir_in_loop(f, p, h)) {
                ok = pre == UINT32_MAX && f->blocks[p].nsucc == 1u;
                pre = p;
            }
        }
        if (!ok || pre == UINT32_MAX) {
            continue;
        }
        for (j = i - 1u; j < f->rpo.n; j++) {
            uint32_t id = f->rpo.v[j];
            NVal v = f->blocks[id].first;
            /* Everything before this point runs whenever the loop is entered
             * and has no effect. */
            bool start = id == h;
            if (!nir_in_loop(f, id, h)) {
                if (f->blocks[id].depth < hb->depth) {
                    /* Loops are contiguous in this order, except for exits. */
                    if (f->blocks[id].loop != f->blocks[h].loop_parent) {
                        break;
                    }
                }
                continue;
            }
            while (v != 0u) {
                NirIns *in = &f->ins[v];
                NVal next = in->next;
                NirOp op = (NirOp)in->op;
                bool can;
                if (op == N_PHI || nir_is_terminator(op)) {
                    v = next;
                    continue;
                }
                can = invariant(f, in->a, h) && invariant(f, in->b, h) &&
                      invariant(f, in->c, h);
                switch (op) {
                case N_CHK: case N_CHKDIVO: case N_ADDO: case N_SUBO:
                case N_MULO: case N_NEGO:
                    can = can && start;
                    start = can;
                    break;
                case N_LOAD:
                    can = can && start && (writes >> in->space & 1u) == 0u;
                    break;
                case N_SDIV: case N_SMOD: case N_UDIV: case N_UMOD:
                    can = can && start; /* its check may be in the way */
                    break;
                case N_SETCC: case N_PROJ: case N_TLSLOAD: case N_TLSADDR:
                case N_PARAM:
                    can = false;
                    break;
                default:
                    if (!nir_is_pure(in)) {
                        can = false;
                        start = false;
                    }
                    break;
                }
                if (can) {
                    hoist(f, v, pre);
                }
                v = next;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Addressing modes                                                     */
/* ------------------------------------------------------------------ */

static void fold_address(NirFn *f, NirIns *in, bool arm64) {
    uint32_t n;
    for (n = 0; n < 4u; n++) {
        const NirIns *a = &f->ins[in->a];
        const NirIns *b = &f->ins[in->b];
        if (a->op == (uint8_t)N_ADD && a->b == 0u && a->a != 0u &&
            a->ty == (uint8_t)NT_I64 && nir_fits_i32(in->imm + a->imm)) {
            in->imm += a->imm;
            in->a = a->a;
            continue;
        }
        if (in->b == 0u && a->op == (uint8_t)N_ADD && a->b != 0u &&
            a->cc == 0u && (!arm64 || in->imm == 0)) {
            in->b = a->b;
            in->cc = 0;
            in->a = a->a;
            continue;
        }
        if (in->b != 0u && b->op == (uint8_t)N_ADD && b->b == 0u &&
            b->a != 0u && b->ty == (uint8_t)NT_I64 && !arm64 &&
            nir_fits_i32(b->imm) &&
            nir_fits_i32(in->imm + b->imm * ((int64_t)1 << in->cc))) {
            in->imm += b->imm * ((int64_t)1 << in->cc);
            in->b = b->a;
            continue;
        }
        if (in->b != 0u && b->op == (uint8_t)N_SHL && b->b == 0u &&
            b->ty == (uint8_t)NT_I64 && in->cc + b->imm <= 3 &&
            (!arm64 || ((uint32_t)1 << (in->cc + b->imm)) == in->size)) {
            in->cc = (uint8_t)(in->cc + b->imm);
            in->b = b->a;
            continue;
        }
        break;
    }
}

static void fold_addresses(NirFn *f) {
    uint32_t i;
    bool arm64 = f->m->target->arm64;
    for (i = 0; i < f->rpo.n; i++) {
        NVal v;
        for (v = f->blocks[f->rpo.v[i]].first; v != 0u; v = f->ins[v].next) {
            NirIns *in = &f->ins[v];
            if (in->op == (uint8_t)N_LOAD || in->op == (uint8_t)N_STORE) {
                fold_address(f, in, arm64);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Dead code                                                            */
/* ------------------------------------------------------------------ */

static void mark(NirFn *f, NirOptState *o, NVal v) {
    if (v != 0u && o->mark[v] == 0u) {
        o->mark[v] = 1u;
        (void)nir_push32(f, &o->work, v);
    }
}

static bool dce(NirFn *f, NirOptState *o) {
    uint32_t i;
    uint32_t k;
    if (!grow_to(f, (void **)&o->mark, &o->cap_mark, f->nins, 1u)) {
        return false;
    }
    memset(o->mark, 0, f->nins);
    o->work.n = 0;
    for (i = 0; i < f->rpo.n; i++) {
        NVal v;
        for (v = f->blocks[f->rpo.v[i]].first; v != 0u; v = f->ins[v].next) {
            if (!nir_is_pure(&f->ins[v])) {
                mark(f, o, v);
            }
        }
    }
    while (o->work.n > 0u) {
        const NirIns *in = &f->ins[o->work.v[--o->work.n]];
        mark(f, o, in->a);
        mark(f, o, in->b);
        mark(f, o, in->c);
        if (in->op == (uint8_t)N_PHI) {
            for (k = 0; k < f->blocks[in->block].npreds; k++) {
                mark(f, o, f->args.v[in->aux + k]);
            }
        } else if (in->op == (uint8_t)N_CALL) {
            const NirCall *c = &f->calls[in->aux];
            for (k = 0; k < c->nargs; k++) {
                mark(f, o, f->args.v[c->args + 2u * k]);
            }
        } else if (in->op == (uint8_t)N_RET) {
            for (k = 0; k < (uint32_t)in->imm; k++) {
                mark(f, o, f->args.v[in->aux + 2u * k]);
            }
        }
    }
    for (i = 0; i < f->nobjs; i++) {
        f->objs[i].live = false;
    }
    for (i = 1; i < f->nins; i++) {
        if (o->mark[i] == 0u) {
            nir_unlink(f, i);
        } else if (f->ins[i].op == (uint8_t)N_OBJ) {
            f->objs[f->ins[i].aux].live = true;
        }
    }
    return f->err == NULL;
}

bool nir_optimize(NirFn *f) {
    NirOptState *o = f->os;
    if (o == NULL) {
        o = (NirOptState *)calloc(1, sizeof(NirOptState));
        if (o == NULL) {
            return nir_fail(f, "out of memory in native code generation");
        }
        f->os = o;
    }
    if (promote(f, o) && f->err == NULL) {
        /* Addresses that were kept in objects are visible now. */
        (void)promote(f, o);
    }
    if (f->err != NULL || !gvn(f, o)) {
        return false;
    }
    licm(f, o);
    fold_addresses(f);
    return f->err == NULL && dce(f, o);
}

void nir_optimize_free(NirFn *f) {
    NirOptState *o = f->os;
    if (o == NULL) {
        return;
    }
    nir_ssa_free(&o->ssa);
    free(o->objs);
    free(o->slots);
    free(o->blocks);
    free(o->tab);
    free(o->work.v);
    free(o->mark);
    free(o->old_preds);
    free(o->old_at);
    free(o);
    f->os = NULL;
}
