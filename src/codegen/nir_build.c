#include "codegen/nir_build.h"

#include <stdlib.h>
#include <string.h>

#include "ir/layout.h"
#include "runtime/rt.h"
#include "sema/sema.h"

/* Bytecode to NIR: control-flow preparation on whole bytecode blocks, then one
 * walk in reverse postorder that evaluates the operand stack symbolically and
 * emits SSA. Operations are lowered in nir_lower.c. */

#define TAIL_DUP_MAX 24u
#define INVERT_MAX 32u
#define INLINE_COPY_MAX 128u

static bool oom(NirFn *f) {
    return nir_fail(f, "out of memory in native code generation");
}

/* Grow *p so that index n is valid. */
static bool reserve(NirFn *f, void **p, uint32_t *cap, uint64_t n, size_t sz) {
    uint64_t nc = *cap == 0u ? 32u : *cap;
    void *q;
    if (n < *cap) {
        return true;
    }
    while (nc <= n) {
        nc *= 2u;
    }
    if (nc > UINT32_MAX) {
        return oom(f);
    }
    q = realloc(*p, (size_t)nc * sz);
    if (q == NULL) {
        return oom(f);
    }
    *p = q;
    *cap = (uint32_t)nc;
    return true;
}

static uint32_t align_up(uint32_t v, uint32_t a) {
    return a <= 1u ? v : (v + a - 1u) / a * a;
}

/* ------------------------------------------------------------------ */
/* Types                                                                */
/* ------------------------------------------------------------------ */

struct NirTypeInfo *nir_types_new(uint32_t ntypes) {
    return (NirTypeInfo *)calloc((size_t)ntypes + 1u, sizeof(NirTypeInfo));
}

static void scalar_info(NirTypeInfo *ti, NirTy ty, uint32_t size) {
    ti->state = 1u;
    ti->size = size;
    ti->align = size;
    ti->nleaf = 1u;
    ti->leaf[0].ty = (uint8_t)ty;
    ti->leaf[0].size = (uint8_t)size;
}

static void pair_info(NirTypeInfo *ti, NirTy second, uint32_t size2) {
    scalar_info(ti, NT_I64, 8u);
    ti->size = 16u;
    ti->nleaf = 2u;
    ti->leaf[1].off = 8u;
    ti->leaf[1].ty = (uint8_t)second;
    ti->leaf[1].size = (uint8_t)size2;
}

/* Add the leaves of a member at off. In an enum, members of different variants
 * share bytes: equal offsets are merged into the wider integer leaf, partial
 * overlap makes the whole type a memory type. */
static bool add_member(NirTypeInfo *ti, const NirTypeInfo *mi, uint32_t off,
                       bool merge) {
    uint32_t i;
    uint32_t j;
    if (mi->mem) {
        return false;
    }
    for (i = 0; i < mi->nleaf; i++) {
        NirLeaf l = mi->leaf[i];
        NirLeaf *hit = NULL;
        l.off += off;
        for (j = 0; merge && j < ti->nleaf; j++) {
            if (ti->leaf[j].off == l.off) {
                hit = &ti->leaf[j];
            }
        }
        if (hit == NULL) {
            if (ti->nleaf == NIR_MAX_LEAVES) {
                return false;
            }
            hit = &ti->leaf[ti->nleaf++];
            *hit = l;
        } else if (hit->ty != l.ty || hit->size != l.size) {
            if (l.size > hit->size) {
                hit->size = l.size;
            }
            hit->ty = (uint8_t)(hit->size == 8u ? NT_I64 : NT_I32);
        }
        for (j = 0; merge && j < ti->nleaf; j++) {
            const NirLeaf *o = &ti->leaf[j];
            if (o != hit && o->off < hit->off + hit->size &&
                hit->off < o->off + o->size) {
                return false;
            }
        }
    }
    return true;
}

static void aggregate_info(NirB *b, TypeId id, NirTypeInfo *ti) {
    const BcTypeDef *td = &b->mod->types[id];
    NirTypeInfo t = *ti;
    uint32_t i;
    uint32_t v;
    bool leaves = true;
    t.nleaf = 0;
    if (td->kind == (uint32_t)TY_STRUCT) {
        for (i = 0; i < td->nfields && leaves; i++) {
            uint32_t off = 0;
            TypeLayout fl;
            const NirTypeInfo *mi = nb_type(b, td->field_types[i]);
            if (!layout_struct_field(b->mod, id, i, &off, &fl)) {
                ti->state = 2u;
                return;
            }
            leaves = add_member(&t, mi, off, false);
        }
    } else {
        t.leaf[0].off = 0;
        t.leaf[0].ty = (uint8_t)NT_I32;
        t.leaf[0].size = 4u;
        t.nleaf = 1u;
        for (v = 0; v < td->nvariants && leaves; v++) {
            for (i = 0; i < td->variants[v].nfields && leaves; i++) {
                TypeId fty = TID_INVALID;
                uint32_t off = nb_payload_offset(b, id, v, i, &fty);
                leaves = add_member(&t, nb_type(b, fty), off, true);
            }
        }
    }
    *ti = t;
    if (!leaves) {
        ti->mem = true;
        ti->nleaf = 0;
    }
}

const NirTypeInfo *nb_type(NirB *b, TypeId id) {
    NirTypeInfo *ti;
    TypeLayout tl;
    if ((size_t)id >= b->mod->ntypes) {
        id = TID_VOID;
        (void)nir_fail(b->f, "invalid type in native backend");
    }
    ti = &b->f->m->types[id];
    if (ti->state != 0u) {
        if (ti->state == 2u) {
            (void)nir_fail(b->f, "invalid type layout in native backend");
        }
        return ti;
    }
    ti->state = 1u;
    if (!layout_type(b->mod, id, &tl)) {
        ti->state = 2u;
        (void)nir_fail(b->f, "invalid type layout in native backend");
        return ti;
    }
    switch ((TypeKind)b->mod->types[id].kind) {
    case TY_VOID: case TY_CTOR:
        break;
    case TY_BOOL: scalar_info(ti, NT_I32, 1u); break;
    case TY_I32: case TY_U32: scalar_info(ti, NT_I32, 4u); break;
    case TY_F32: scalar_info(ti, NT_F32, 4u); break;
    case TY_F64: scalar_info(ti, NT_F64, 8u); break;
    case TY_STR: pair_info(ti, NT_I32, 4u); break;
    case TY_SLICE_SHARED: case TY_SLICE_MUT: case TY_FN:
        pair_info(ti, NT_I64, 8u);
        break;
    case TY_STRUCT: case TY_ENUM:
        if (layout_type_is_recursive(b->mod, id)) {
            scalar_info(ti, NT_I64, 8u);
            ti->boxed = true;
        } else {
            aggregate_info(b, id, ti);
        }
        break;
    case TY_ARRAY:
        ti->mem = true;
        break;
    default: scalar_info(ti, NT_I64, 8u); break;
    }
    ti->size = tl.size;
    ti->align = tl.align == 0u ? 1u : tl.align;
    return ti;
}

uint32_t nb_field_offset(NirB *b, TypeId id, uint32_t field, TypeId *fty) {
    uint32_t off = 0;
    TypeLayout fl;
    if ((size_t)id >= b->mod->ntypes || field >= b->mod->types[id].nfields ||
        !layout_struct_field(b->mod, id, field, &off, &fl)) {
        (void)nir_fail(b->f, "invalid struct field in native backend");
        *fty = TID_VOID;
        return 0;
    }
    *fty = b->mod->types[id].field_types[field];
    return off;
}

uint32_t nb_payload_offset(NirB *b, TypeId id, uint32_t variant,
                           uint32_t field, TypeId *fty) {
    const BcVariantDef *vd;
    uint32_t base = 0;
    uint32_t rel = 0;
    uint32_t i;
    *fty = TID_VOID;
    if ((size_t)id >= b->mod->ntypes ||
        variant >= b->mod->types[id].nvariants ||
        field >= b->mod->types[id].variants[variant].nfields ||
        !layout_enum_variant(b->mod, id, variant, &base, NULL)) {
        (void)nir_fail(b->f, "invalid enum payload in native backend");
        return 0;
    }
    vd = &b->mod->types[id].variants[variant];
    for (i = 0; i <= field; i++) {
        TypeLayout fl;
        if (!layout_type(b->mod, vd->field_types[i], &fl)) {
            (void)nir_fail(b->f, "invalid enum payload in native backend");
            return 0;
        }
        rel = align_up(rel, fl.align);
        if (i < field) {
            rel += fl.size;
        }
    }
    *fty = vd->field_types[field];
    return base + rel;
}

/* ------------------------------------------------------------------ */
/* Instructions                                                         */
/* ------------------------------------------------------------------ */

static NVal add_ins(NirB *b, NVal v) {
    NVal r;
    b->f->ins[v].loc = b->s->loc;
    nir_append(b->f, b->s->cur, v);
    r = nir_simplify(b->f, v);
    if (r != v || b->f->ins[v].op == (uint8_t)N_NOP) {
        nir_unlink(b->f, v);
    }
    return r;
}

NVal nb_ins(NirB *b, NirOp op, NirTy ty, NVal a, NVal c, int64_t imm) {
    NVal v = nir_new_ins(b->f, op, ty);
    b->f->ins[v].a = a;
    b->f->ins[v].b = c;
    b->f->ins[v].imm = imm;
    return v == 0u ? 0u : add_ins(b, v);
}

NVal nb_bin(NirB *b, NirOp op, NirTy ty, NVal x, NVal y) {
    return nb_ins(b, op, ty, x, y, 0);
}

NVal nb_cmp(NirB *b, XCond cc, uint32_t size, NVal x, NVal y) {
    NVal v = nir_new_ins(b->f, N_SETCC, NT_I32);
    b->f->ins[v].a = x;
    b->f->ins[v].b = y;
    b->f->ins[v].cc = (uint8_t)cc;
    b->f->ins[v].size = (uint8_t)size;
    return v == 0u ? 0u : add_ins(b, v);
}

void nb_chk(NirB *b, XCond cc, uint32_t size, NVal x, NVal y, int64_t imm,
            uint32_t trap) {
    NVal v = nir_new_ins(b->f, N_CHK, NT_NONE);
    b->f->ins[v].a = x;
    b->f->ins[v].b = y;
    b->f->ins[v].imm = imm;
    b->f->ins[v].cc = (uint8_t)cc;
    b->f->ins[v].size = (uint8_t)size;
    b->f->ins[v].aux = trap;
    if (v != 0u) {
        (void)add_ins(b, v);
    }
}

NVal nb_i32(NirB *b, int64_t v) { return nir_const(b->f, NT_I32, v); }
NVal nb_i64(NirB *b, int64_t v) { return nir_const(b->f, NT_I64, v); }

NVal nb_canon(NirB *b, NVal v) {
    const NirIns *in = &b->f->ins[v];
    if (in->ty != (uint8_t)NT_F32 && in->ty != (uint8_t)NT_F64) {
        return v;
    }
    switch ((NirOp)in->op) {
    case N_FADD: case N_FSUB: case N_FMUL: case N_FDIV:
    case N_FEXT: case N_FTRUNC: case N_PHI:
        return nb_ins(b, N_FCANON, (NirTy)in->ty, v, 0, 0);
    default:
        return v;
    }
}

/* ------------------------------------------------------------------ */
/* Control flow inside one bytecode block                               */
/* ------------------------------------------------------------------ */

uint32_t nb_block(NirB *b) {
    NirSsa *s = &b->s->ssa;
    uint32_t id = nir_new_block(b->f);
    if (id >= s->cap_blocks) {
        uint32_t c = s->cap_blocks;
        if (!reserve(b->f, (void **)&s->owner, &c, id, sizeof(uint32_t))) {
            return 0;
        }
        c = s->cap_blocks;
        if (!reserve(b->f, (void **)&s->loop_index, &c, id,
                     sizeof(uint32_t))) {
            return 0;
        }
        c = s->cap_blocks;
        if (!reserve(b->f, (void **)&s->done, &c, id, 1u)) {
            return 0;
        }
        s->cap_blocks = c;
    }
    s->owner[id] = b->s->gcur;
    s->loop_index[id] = UINT32_MAX;
    s->done[id] = 1u;
    return id;
}

void nb_jump(NirB *b, uint32_t to) {
    NVal v = nir_new_ins(b->f, N_JMP, NT_NONE);
    NirBlock *bl = &b->f->blocks[b->s->cur];
    b->f->ins[v].loc = b->s->loc;
    nir_append(b->f, b->s->cur, v);
    bl->nsucc = 1u;
    bl->succ[0] = to;
}

void nb_branch(NirB *b, XCond cc, uint32_t size, NVal x, NVal y, int64_t imm,
               uint32_t yes, uint32_t no) {
    NVal v = nir_new_ins(b->f, N_BR, NT_NONE);
    NirBlock *bl;
    int64_t k;
    if (v == 0u) {
        return;
    }
    b->f->ins[v].a = x;
    b->f->ins[v].b = y;
    b->f->ins[v].imm = imm;
    b->f->ins[v].cc = (uint8_t)cc;
    b->f->ins[v].size = (uint8_t)size;
    (void)add_ins(b, v);
    bl = &b->f->blocks[b->s->cur];
    if (nir_is_const(b->f, b->f->ins[v].a, &k)) {
        nir_unlink(b->f, v);
        nb_jump(b, k != 0 ? yes : no);
        return;
    }
    bl->nsucc = 2u;
    bl->succ[0] = yes;
    bl->succ[1] = no;
}

void nb_branch_bool(NirB *b, NVal cond, uint32_t yes, uint32_t no) {
    const NirIns *in = &b->f->ins[cond];
    while (in->op == (uint8_t)N_XOR && in->b == 0u && in->imm == 1) {
        uint32_t t = yes;
        yes = no;
        no = t;
        cond = in->a;
        in = &b->f->ins[cond];
    }
    if (in->op == (uint8_t)N_FSETCC) {
        NirIns c = *in;
        NVal v = nir_new_ins(b->f, N_FBR, NT_NONE);
        NirIns *br = &b->f->ins[v];
        NirBlock *bl = &b->f->blocks[b->s->cur];
        br->a = c.a;
        br->b = c.b;
        br->cc = c.cc;
        br->size = c.size;
        br->loc = b->s->loc;
        nir_append(b->f, b->s->cur, v);
        bl->nsucc = 2u;
        bl->succ[0] = yes;
        bl->succ[1] = no;
        return;
    }
    nb_branch(b, XCC_JNE, 4u, cond, 0, 0, yes, no);
}

NVal nb_phi2(NirB *b, NirTy ty, uint32_t p0, NVal v0, uint32_t p1, NVal v1) {
    NirBuildState *s = b->s;
    NVal phi = nir_new_ins(b->f, N_PHI, ty);
    if (!reserve(b->f, (void **)&s->jphis, &s->cap_jphis, s->njphis,
                 sizeof(NirJoinPhi)) || phi == 0u) {
        return 0;
    }
    b->f->ins[phi].loc = s->loc;
    nir_append(b->f, s->cur, phi);
    s->jphis[s->njphis].phi = phi;
    s->jphis[s->njphis].pred[0] = p0;
    s->jphis[s->njphis].v[0] = v0;
    s->jphis[s->njphis].pred[1] = p1;
    s->jphis[s->njphis].v[1] = v1;
    s->njphis++;
    return phi;
}

void nb_trap(NirB *b, uint32_t trap) {
    NVal v = nir_new_ins(b->f, N_TRAP, NT_NONE);
    b->f->ins[v].aux = trap;
    b->f->ins[v].loc = b->s->loc;
    nir_append(b->f, b->s->cur, v);
}

/* ------------------------------------------------------------------ */
/* Memory                                                               */
/* ------------------------------------------------------------------ */

NirMem nb_object(NirB *b, uint32_t size, uint32_t align) {
    NirFn *f = b->f;
    NirMem m;
    memset(&m, 0, sizeof(m));
    if (!reserve(f, (void **)&f->objs, &f->cap_objs, f->nobjs,
                 sizeof(NirObj))) {
        return m;
    }
    memset(&f->objs[f->nobjs], 0, sizeof(NirObj));
    f->objs[f->nobjs].size = size == 0u ? 1u : size;
    f->objs[f->nobjs].align = align < 8u ? 8u : align;
    m.obj = f->nobjs++;
    m.space = (uint8_t)NS_FRAME;
    m.a = nir_remat(f, N_OBJ, NT_I64, m.obj, 0);
    return m;
}

NirMem nb_pointer(NVal p, NirSpace space) {
    NirMem m;
    memset(&m, 0, sizeof(m));
    m.a = p;
    m.space = (uint8_t)space;
    m.obj = UINT32_MAX;
    return m;
}

NirMem nb_offset(NirMem m, int64_t off) {
    m.off += off;
    return m;
}

static int64_t check_off(NirB *b, int64_t off) {
    if (!nir_fits_i32(off)) {
        (void)nir_fail(b->f, "object too large for the native backend");
        return 0;
    }
    return off;
}

NVal nb_address(NirB *b, const NirMem *m) {
    NVal p = m->a;
    if (m->b != 0u) {
        NVal i = m->b;
        if (m->shift != 0u) {
            i = nb_ins(b, N_SHL, NT_I64, i, 0, m->shift);
        }
        p = nb_bin(b, N_ADD, NT_I64, p, i);
    }
    return m->off == 0 ? p
                       : nb_ins(b, N_ADD, NT_I64, p, 0, check_off(b, m->off));
}

NirMem nb_index(NirB *b, NirMem m, NVal index, uint32_t size) {
    int64_t k;
    if (nir_is_const(b->f, index, &k)) {
        /* In bounds, or behind a check that traps. */
        if (k >= 0 && k <= INT32_MAX && k * (int64_t)size <= INT32_MAX) {
            m.off += k * (int64_t)size;
            return m;
        }
    }
    if (m.b != 0u) {
        m.a = nb_address(b, &m);
        m.b = 0;
        m.off = 0;
    }
    if (size == 1u || size == 2u || size == 4u || size == 8u) {
        m.b = index;
        m.shift = (uint8_t)(size == 8u ? 3u : size / 2u);
    } else {
        m.b = nb_ins(b, N_MUL, NT_I64, index, 0, size);
        m.shift = 0;
    }
    return m;
}

NVal nb_load(NirB *b, const NirMem *m, NirTy ty, uint32_t size, int64_t off) {
    NVal v = nir_new_ins(b->f, N_LOAD, ty);
    NirIns *in = &b->f->ins[v];
    in->a = m->a;
    in->b = m->b;
    in->cc = m->shift;
    in->size = (uint8_t)size;
    in->space = m->space;
    in->imm = check_off(b, m->off + off);
    return v == 0u ? 0u : add_ins(b, v);
}

void nb_store(NirB *b, const NirMem *m, NVal v, uint32_t size, int64_t off) {
    NVal c = nb_canon(b, v);
    NVal st = nir_new_ins(b->f, N_STORE, NT_NONE);
    NirIns *in = &b->f->ins[st];
    int64_t k;
    in->a = m->a;
    in->b = m->b;
    in->c = c;
    in->cc = m->shift;
    in->size = (uint8_t)size;
    in->space = m->space;
    in->imm = check_off(b, m->off + off);
    if (nir_is_const(b->f, c, &k) && nir_fits_i32(k) &&
        (size < 8u || b->f->ins[c].ty == (uint8_t)NT_I64 || k >= 0)) {
        in->c = 0;
        in->aux = (uint32_t)((uint64_t)k & UINT32_MAX);
    }
    if (st != 0u) {
        (void)add_ins(b, st);
    }
}

static bool same_place(const NirMem *x, const NirMem *y) {
    return x->a == y->a && x->b == y->b && x->off == y->off &&
           (x->b == 0u || x->shift == y->shift);
}

void nb_copy(NirB *b, const NirMem *dst, const NirMem *src, uint32_t size) {
    NirMem d = *dst;
    NirMem s = *src;
    if (size == 0u || same_place(dst, src)) {
        return;
    }
    if (size > INLINE_COPY_MAX) {
        NVal args[3];
        args[0] = nb_address(b, &d);
        args[1] = nb_address(b, &s);
        args[2] = nb_i64(b, size);
        nb_rt_void(b, NRT_memcpy, 3u, args);
        return;
    }
    if (d.b != 0u) {
        d.a = nb_address(b, &d);
        d.b = 0;
        d.off = 0;
    }
    if (s.b != 0u) {
        s.a = nb_address(b, &s);
        s.b = 0;
        s.off = 0;
    }
    {
        NVal v = nir_new_ins(b->f, N_MEMCPY, NT_NONE);
        NirIns *in = &b->f->ins[v];
        in->a = d.a;
        in->b = s.a;
        in->aux = size;
        in->space = d.space;
        in->imm = (int64_t)(((uint64_t)check_off(b, s.off) << 32) |
                            ((uint64_t)check_off(b, d.off) & UINT32_MAX));
        if (v != 0u) {
            (void)add_ins(b, v);
        }
    }
}

void nb_zero(NirB *b, const NirMem *dst, uint32_t size) {
    if (size == 0u) {
        return;
    }
    if (size > INLINE_COPY_MAX) {
        NVal args[3];
        args[0] = nb_address(b, dst);
        args[1] = nb_i32(b, 0);
        args[2] = nb_i64(b, size);
        nb_rt_void(b, NRT_memset, 3u, args);
    } else {
        NirMem d = *dst;
        NVal v;
        if (d.b != 0u) {
            d.a = nb_address(b, &d);
            d.b = 0;
            d.off = 0;
        }
        v = nir_new_ins(b->f, N_MEMZERO, NT_NONE);
        b->f->ins[v].a = d.a;
        b->f->ins[v].imm = check_off(b, d.off);
        b->f->ins[v].aux = size;
        b->f->ins[v].space = d.space;
        if (v != 0u) {
            (void)add_ins(b, v);
        }
    }
}

NirVal nb_load_val(NirB *b, const NirMem *m, TypeId ty) {
    const NirTypeInfo *ti = nb_type(b, ty);
    NirVal r;
    uint32_t i;
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    if (ti->mem) {
        r.mem = true;
        r.at = *m;
        if (m->b != 0u) {
            r.at.a = nb_address(b, m);
            r.at.b = 0;
            r.at.off = 0;
        }
        return r;
    }
    for (i = 0; i < ti->nleaf; i++) {
        r.v[i] = nb_load(b, m, (NirTy)ti->leaf[i].ty, ti->leaf[i].size,
                         ti->leaf[i].off);
    }
    return r;
}

static const NirTypeInfo *val_type(NirB *b, const NirVal *v) {
    return nb_type(b, v->ty == TID_INVALID ? (TypeId)TID_U64 : v->ty);
}

void nb_store_val(NirB *b, const NirMem *m, const NirVal *v) {
    const NirTypeInfo *ti = val_type(b, v);
    uint32_t i;
    if (v->mem) {
        nb_copy(b, m, &v->at, ti->size);
        return;
    }
    for (i = 0; i < ti->nleaf; i++) {
        nb_store(b, m, v->v[i], ti->leaf[i].size, ti->leaf[i].off);
    }
}

/* ------------------------------------------------------------------ */
/* Values                                                               */
/* ------------------------------------------------------------------ */

NirVal nb_scalar(TypeId ty, NVal v) {
    NirVal r;
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    r.v[0] = v;
    return r;
}

NirVal nb_zero_val(NirB *b, TypeId ty) {
    const NirTypeInfo *ti = nb_type(b, ty);
    NirVal r;
    uint32_t i;
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    if (ti->mem) {
        r.mem = true;
        r.at = nb_object(b, ti->size, ti->align);
        nb_zero(b, &r.at, ti->size);
        return r;
    }
    for (i = 0; i < ti->nleaf; i++) {
        r.v[i] = nir_const(b->f, (NirTy)ti->leaf[i].ty, 0);
    }
    return r;
}

/* Convert between a leaf and the shared leaf of an enum that covers it. */
static NVal convert_leaf(NirB *b, NVal v, const NirLeaf *from,
                         const NirLeaf *to) {
    NirTy f = (NirTy)from->ty;
    NirTy t = (NirTy)to->ty;
    if (f == t) {
        return t == NT_I32 && to->size == 1u && from->size != 1u
                   ? nb_ins(b, N_ZEXT8, NT_I32, v, 0, 0)
                   : v;
    }
    if (f == NT_F32 || f == NT_F64) {
        v = nb_canon(b, v);
        v = nb_ins(b, N_BITCAST, f == NT_F32 ? NT_I32 : NT_I64, v, 0, 0);
        f = f == NT_F32 ? NT_I32 : NT_I64;
    }
    if (t == NT_I64 && f == NT_I32) {
        return nb_ins(b, N_ZEXT, NT_I64, v, 0, 0);
    }
    if (f == NT_I64 && (t == NT_I32 || t == NT_F32)) {
        v = nb_ins(b, N_TRUNC, NT_I32, v, 0, 0);
        if (t == NT_I32) {
            return to->size == 1u ? nb_ins(b, N_ZEXT8, NT_I32, v, 0, 0) : v;
        }
    }
    return t == NT_F32 || t == NT_F64 ? nb_ins(b, N_BITCAST, t, v, 0, 0) : v;
}

NirVal nb_extract(NirB *b, const NirVal *agg, uint32_t off, TypeId ty) {
    const NirTypeInfo *ai = val_type(b, agg);
    const NirTypeInfo *ti = nb_type(b, ty);
    NirVal r;
    uint32_t i;
    uint32_t j;
    if (agg->mem) {
        NirMem m = nb_offset(agg->at, off);
        return nb_load_val(b, &m, ty);
    }
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    for (i = 0; i < ti->nleaf; i++) {
        for (j = 0; j < ai->nleaf; j++) {
            if (ai->leaf[j].off == off + ti->leaf[i].off) {
                r.v[i] = convert_leaf(b, agg->v[j], &ai->leaf[j],
                                      &ti->leaf[i]);
                break;
            }
        }
        if (j == ai->nleaf) {
            (void)nir_fail(b->f, "mismatched aggregate member");
        }
    }
    return r;
}

void nb_insert(NirB *b, NirVal *agg, uint32_t off, const NirVal *v) {
    const NirTypeInfo *ai = val_type(b, agg);
    const NirTypeInfo *ti = val_type(b, v);
    uint32_t i;
    uint32_t j;
    for (i = 0; i < ti->nleaf; i++) {
        for (j = 0; j < ai->nleaf; j++) {
            if (ai->leaf[j].off == off + ti->leaf[i].off) {
                agg->v[j] = convert_leaf(b, v->v[i], &ti->leaf[i],
                                         &ai->leaf[j]);
                break;
            }
        }
    }
}

/* Memory nobody else can write while the callee reads it. */
static bool is_private(NirB *b, const NirMem *m) {
    return m->stable ||
           (m->obj != UINT32_MAX && !b->f->objs[m->obj].escapes);
}

NirMem nb_in_memory(NirB *b, const NirVal *v, bool private_copy) {
    const NirTypeInfo *ti = val_type(b, v);
    NirMem m;
    if (v->mem && (!private_copy || is_private(b, &v->at))) {
        return v->at;
    }
    m = nb_object(b, align_up(ti->size, 8u), ti->align);
    nb_store_val(b, &m, v);
    return m;
}

void nb_push(NirB *b, NirVal v) {
    NirBuildState *s = b->s;
    if (reserve(b->f, (void **)&s->st, &s->cap_st, s->sp, sizeof(NirVal))) {
        s->st[s->sp++] = v;
    }
}

NirVal nb_pop(NirB *b) {
    NirBuildState *s = b->s;
    if (s->sp == 0u) {
        NirVal none;
        memset(&none, 0, sizeof(none));
        none.ty = TID_VOID;
        (void)nir_fail(b->f, "operand stack underflow in native backend");
        return none;
    }
    return s->st[--s->sp];
}

static void materialize(NirB *b, NirVal *v) {
    const NirTypeInfo *ti = val_type(b, v);
    NirMem m = nb_object(b, align_up(ti->size, 8u), ti->align);
    nb_copy(b, &m, &v->at, ti->size);
    v->at = m;
}

void nb_clobber_refs(NirB *b) {
    uint32_t i;
    for (i = 0; i < b->s->sp; i++) {
        NirVal *v = &b->s->st[i];
        if (v->mem && !is_private(b, &v->at)) {
            materialize(b, v);
        }
    }
}

void nb_clobber_object(NirB *b, uint32_t obj) {
    uint32_t i;
    if (b->f->objs[obj].escapes) {
        nb_clobber_refs(b);
        return;
    }
    for (i = 0; i < b->s->sp; i++) {
        NirVal *v = &b->s->st[i];
        if (v->mem && v->at.obj == obj) {
            materialize(b, v);
        }
    }
}

bool nb_result_place(NirB *b, TypeId ty, const NirVal *args, uint32_t nargs,
                     NirMem *out) {
    NirBuildState *s = b->s;
    const NirTypeInfo *ti = nb_type(b, ty);
    uint32_t i;
    if (s->peek != NULL && s->peek->op == (uint8_t)BC_STORE &&
        b->fn != NULL && s->peek->operand < b->fn->local_count) {
        const NirLocal *l = &s->locals[s->peek->operand];
        if (l->kind == (uint8_t)LK_OBJ && !l->address_taken) {
            for (i = 0; i < nargs; i++) {
                if (args[i].mem && args[i].at.obj == l->at.obj) {
                    break;
                }
            }
            if (i == nargs) {
                nb_clobber_object(b, l->at.obj);
                *out = l->at;
                s->skip_next = true;
                return true;
            }
        }
    }
    *out = nb_object(b, ti->size, ti->align);
    return false;
}

/* ------------------------------------------------------------------ */
/* Calls                                                                */
/* ------------------------------------------------------------------ */

void nb_setloc(NirB *b) {
    NirBuildState *s = b->s;
    const BcInstr *at;
    NVal v;
    if (!b->f->m->track_frames || b->fn == NULL || s->loc == UINT32_MAX) {
        return;
    }
    at = &b->fn->code[s->loc];
    if (s->loc_block == s->cur && s->loc_line == at->line &&
        s->loc_col == at->col) {
        return;
    }
    v = nir_new_ins(b->f, N_SETLOC, NT_NONE);
    b->f->ins[v].a = s->activation;
    b->f->ins[v].aux = at->line;
    b->f->ins[v].imm = at->col;
    if (v != 0u) {
        (void)add_ins(b, v);
    }
    s->loc_block = s->cur;
    s->loc_line = at->line;
    s->loc_col = at->col;
}

static void add_arg(NirB *b, NVal v, uint32_t loc) {
    NVal c = nb_canon(b, v);
    (void)nir_push32(b->f, &b->s->callargs, c);
    (void)nir_push32(b->f, &b->s->callargs, loc);
}

/* Emit the call with the arguments collected since start. */
static NVal emit_call(NirB *b, NirCallKind kind, uint32_t target, NVal reg,
                      bool variadic_count, uint32_t start, uint32_t out) {
    NirFn *f = b->f;
    NirVec32 *ca = &b->s->callargs;
    NirCall *c;
    NVal v;
    uint32_t i;
    if (!reserve(f, (void **)&f->calls, &f->cap_calls, f->ncalls,
                 sizeof(NirCall))) {
        return 0;
    }
    c = &f->calls[f->ncalls];
    memset(c, 0, sizeof(*c));
    c->kind = (uint8_t)kind;
    c->target = target;
    c->variadic_count = variadic_count;
    c->args = f->args.n;
    c->nargs = (ca->n - start) / 2u;
    for (i = start; i < ca->n; i++) {
        if (((i - start) & 1u) != 0u &&
            NIR_LOC_KIND(ca->v[i]) == NIR_LOC_IS_FPR) {
            c->nfpr++;
        }
        (void)nir_push32(f, &f->args, ca->v[i]);
    }
    ca->n = start;
    if (out > f->out_bytes) {
        f->out_bytes = out;
    }
    f->has_call = true;
    v = nir_new_ins(f, N_CALL, NT_NONE);
    f->ins[v].aux = f->ncalls++;
    f->ins[v].a = reg;
    if (v != 0u) {
        (void)add_ins(b, v);
    }
    return v;
}

static NVal proj(NirB *b, NVal call, NirTy ty, uint32_t loc) {
    NVal v = nir_new_ins(b->f, N_PROJ, ty);
    b->f->ins[v].a = call;
    b->f->ins[v].aux = loc;
    return v == 0u ? 0u : add_ins(b, v);
}

/* A register from C code: the upper bits of narrow integers are undefined. */
static NVal from_c(NirB *b, NVal raw, const NirLeaf *l) {
    if (l->ty != (uint8_t)NT_I32) {
        return raw;
    }
    return nb_ins(b, l->size == 1u ? N_ZEXT8 : N_TRUNC, NT_I32, raw, 0, 0);
}

static NirTy raw_ty(const NirLeaf *l) {
    return l->ty == (uint8_t)NT_I32 ? NT_I64 : (NirTy)l->ty;
}

static NVal rt_call(NirB *b, NirRt fn, uint32_t nargs, const NVal *args) {
    const NirTarget *t = b->f->m->target;
    uint32_t start = b->s->callargs.n;
    uint32_t gi = 0;
    uint32_t fi = 0;
    uint32_t i;
    if (fn != NRT_memcpy && fn != NRT_memset) {
        nb_clobber_refs(b);
        nb_setloc(b);
    }
    for (i = 0; i < nargs; i++) {
        uint8_t ty = b->f->ins[args[i]].ty;
        if (ty == (uint8_t)NT_F32 || ty == (uint8_t)NT_F64) {
            add_arg(b, args[i], NIR_LOC_FPR(fi++));
        } else {
            add_arg(b, args[i], NIR_LOC_GPR(t->arg_gpr[gi++]));
        }
    }
    return emit_call(b, NCK_SYM, nir_rt_sym(b->f->m, fn), 0, false, start, 0);
}

NVal nb_rt(NirB *b, NirRt fn, TypeId ret, uint32_t nargs, const NVal *args) {
    const NirTypeInfo *ti = nb_type(b, ret);
    const NirLeaf *l = &ti->leaf[0];
    NVal call = rt_call(b, fn, nargs, args);
    bool fp = l->ty == (uint8_t)NT_F32 || l->ty == (uint8_t)NT_F64;
    return from_c(b,
                  proj(b, call, raw_ty(l),
                       fp ? NIR_LOC_FPR(0)
                          : NIR_LOC_GPR(b->f->m->target->ret_gpr[0])),
                  l);
}

void nb_rt_void(NirB *b, NirRt fn, uint32_t nargs, const NVal *args) {
    (void)rt_call(b, fn, nargs, args);
}

/* The convention between Aegir functions: every leaf travels in its own
 * register while there are some, then in 8-byte stack slots; memory values are
 * passed as a pointer the callee may only read. */
typedef struct InCursor {
    uint32_t gpr;
    uint32_t fpr;
    uint32_t stack;
} InCursor;

static uint32_t in_place(const NirTarget *t, InCursor *c, uint8_t ty) {
    if (ty == (uint8_t)NT_F32 || ty == (uint8_t)NT_F64) {
        if (c->fpr < t->nargs_fpr) {
            return NIR_LOC_FPR(c->fpr++);
        }
    } else if (c->gpr < t->nargs_gpr) {
        return NIR_LOC_GPR(t->arg_gpr[c->gpr++]);
    }
    c->stack += 8u;
    return NIR_LOC_STK(c->stack - 8u);
}

/* Registers of the result leaves; false when the result goes through memory
 * passed by the caller. */
static bool in_result(const NirTarget *t, const NirTypeInfo *ti,
                      uint32_t *locs) {
    uint32_t gi = 0;
    uint32_t fi = 0;
    uint32_t i;
    if (ti->mem) {
        return false;
    }
    for (i = 0; i < ti->nleaf; i++) {
        if (ti->leaf[i].ty == (uint8_t)NT_F32 ||
            ti->leaf[i].ty == (uint8_t)NT_F64) {
            if (fi == t->nret_fpr) {
                return false;
            }
            locs[i] = NIR_LOC_FPR(fi++);
        } else {
            if (gi == t->nret_gpr) {
                return false;
            }
            locs[i] = NIR_LOC_GPR(t->ret_gpr[gi++]);
        }
    }
    return true;
}

static NirVal call_internal(NirB *b, uint32_t func, const NirVal *args,
                            uint32_t nargs) {
    const NirTarget *t = b->f->m->target;
    const BcFunction *callee = &b->mod->funcs[func];
    const NirTypeInfo *ri = nb_type(b, callee->ret_type);
    uint32_t start = b->s->callargs.n;
    uint32_t locs[NIR_MAX_LEAVES];
    bool regs = in_result(t, ri, locs);
    InCursor c;
    NirMem place;
    NirVal r;
    NVal call;
    uint32_t i;
    uint32_t k;
    memset(&c, 0, sizeof(c));
    memset(&r, 0, sizeof(r));
    memset(&place, 0, sizeof(place));
    r.ty = callee->ret_type;
    nb_clobber_refs(b);
    if (!regs) {
        if (ri->mem) {
            (void)nb_result_place(b, r.ty, args, nargs, &place);
        } else {
            place = nb_object(b, ri->size, ri->align);
        }
        add_arg(b, nb_address(b, &place), in_place(t, &c, (uint8_t)NT_I64));
    }
    for (i = 0; i < nargs; i++) {
        const NirTypeInfo *ti = val_type(b, &args[i]);
        if (ti->mem) {
            NirMem m = nb_in_memory(b, &args[i], true);
            add_arg(b, nb_address(b, &m),
                    in_place(t, &c, (uint8_t)NT_I64));
            continue;
        }
        for (k = 0; k < ti->nleaf; k++) {
            add_arg(b, args[i].v[k], in_place(t, &c, ti->leaf[k].ty));
        }
    }
    nb_setloc(b);
    call = emit_call(b, NCK_FUNC, func, 0, false, start, c.stack);
    if (!regs) {
        return nb_load_val(b, &place, r.ty);
    }
    for (k = 0; k < ri->nleaf; k++) {
        r.v[k] = proj(b, call, (NirTy)ri->leaf[k].ty, locs[k]);
    }
    return r;
}

/* Copy a value so that its register chunks can be read whole. */
static NirMem chunked(NirB *b, const NirVal *v, uint32_t size) {
    NirMem m;
    if (v->mem && (size % 8u == 0u || size % 8u == 4u)) {
        return v->at;
    }
    m = nb_object(b, align_up(size, 8u), 8u);
    if (v->mem) {
        nb_copy(b, &m, &v->at, size);
    } else {
        nb_store_val(b, &m, v);
    }
    return m;
}

static NirTy chunk_ty(const AbiSig *sig, int k, uint32_t *size) {
    uint32_t n = abi_chunk_size(sig, k);
    *size = n <= 4u ? 4u : 8u;
    if (sig->cls[k] == ABI_FP) {
        return n <= 4u ? NT_F32 : NT_F64;
    }
    if (n < 4u) {
        *size = 8u; /* a padded temporary */
        return NT_I64;
    }
    return n == 4u ? NT_I32 : NT_I64;
}

/* Scalars and pairs travel leaf by leaf; true aggregates as raw chunks. */
static bool by_leaves(NirB *b, TypeId id) {
    uint32_t k = b->mod->types[id == TID_INVALID ? (TypeId)TID_U64 : id].kind;
    return (k != (uint32_t)TY_STRUCT && k != (uint32_t)TY_ENUM &&
            k != (uint32_t)TY_ARRAY) ||
           nb_type(b, id)->boxed;
}

static uint32_t place_loc(const AbiPlace *p, const AbiSig *sig, int k) {
    return sig->cls[k] == ABI_FP ? NIR_LOC_FPR(p->regs[k])
                                 : NIR_LOC_GPR(p->regs[k]);
}

NirVal nb_call_c(NirB *b, NirCallKind kind, uint32_t target, NVal reg,
                 bool variadic_count, TypeId ret, const TypeId *types,
                 const NirVal *args, uint32_t nargs) {
    const bool arm64 = b->f->m->target->arm64;
    const NirTypeInfo *ri = nb_type(b, ret);
    uint32_t start = b->s->callargs.n;
    AbiSig rs;
    AbiCursor c;
    NirMem place;
    NirMem outm;
    NirVal r;
    NVal call;
    uint32_t i;
    int k;
    int gi = 0;
    int fi = 0;
    memset(&r, 0, sizeof(r));
    memset(&place, 0, sizeof(place));
    r.ty = ret;
    nb_clobber_refs(b);
    if (!abi_type_sig(b->mod, arm64, ret, &rs)) {
        (void)nir_fail(b->f, "invalid call return type");
        return r;
    }
    c = abi_begin(arm64, rs.memory);
    if (rs.memory) {
        place = nb_object(b, ri->size, ri->align);
        add_arg(b, nb_address(b, &place),
                NIR_LOC_GPR(arm64 ? 8u : b->f->m->target->arg_gpr[0]));
    }
    for (i = 0; i < nargs; i++) {
        AbiSig sig;
        AbiPlace p;
        const NirTypeInfo *ti = nb_type(b, types[i]);
        if (!abi_type_sig(b->mod, arm64, types[i], &sig)) {
            (void)nir_fail(b->f, "invalid call argument type");
            return r;
        }
        p = abi_place_arg(&c, &sig);
        if (sig.size == 0u) {
            continue;
        }
        if (p.by_ref) {
            /* The callee owns the copy. */
            NirMem m = nb_object(b, align_up(sig.size, 8u), ti->align);
            nb_store_val(b, &m, &args[i]);
            add_arg(b, nb_address(b, &m),
                    p.is_stack ? NIR_LOC_STK(p.stack_off)
                               : NIR_LOC_GPR(p.regs[0]));
            continue;
        }
        if (by_leaves(b, types[i])) {
            for (k = 0; k < (int)ti->nleaf; k++) {
                add_arg(b, args[i].v[k],
                        p.is_stack ? NIR_LOC_STK(p.stack_off + 8u * (uint32_t)k)
                                   : place_loc(&p, &sig, k));
            }
            continue;
        }
        if (p.is_stack) {
            outm = nb_pointer(nir_remat(b->f, N_OUT, NT_I64, 0, 0), NS_FRAME);
            outm.off = p.stack_off;
            nb_store_val(b, &outm, &args[i]);
            continue;
        }
        {
            NirMem m = chunked(b, &args[i], sig.size);
            for (k = 0; k < sig.nclass; k++) {
                uint32_t n = 0;
                NirTy ty = chunk_ty(&sig, k, &n);
                add_arg(b, nb_load(b, &m, ty, n, (int64_t)k * sig.stride),
                        place_loc(&p, &sig, k));
            }
        }
    }
    nb_setloc(b);
    call = emit_call(b, kind, target, reg, variadic_count, start,
                     c.stack_bytes);
    if (rs.memory) {
        return nb_load_val(b, &place, ret);
    }
    if (rs.size == 0u) {
        return r;
    }
    if (!by_leaves(b, ret)) {
        place = nb_object(b, align_up(rs.size, 8u), 8u);
    }
    {
        /* Take every result register before anything else happens. */
        NVal raw[NIR_MAX_LEAVES];
        uint32_t sz[NIR_MAX_LEAVES];
        for (k = 0; k < rs.nclass; k++) {
            uint32_t loc = rs.cls[k] == ABI_FP
                               ? NIR_LOC_FPR(fi++)
                               : NIR_LOC_GPR(
                                     b->f->m->target->ret_gpr[gi++]);
            NirTy ty;
            sz[k] = 8u;
            if (by_leaves(b, ret)) {
                ty = raw_ty(&ri->leaf[k]);
            } else {
                ty = chunk_ty(&rs, k, &sz[k]);
            }
            raw[k] = proj(b, call, ty == NT_I32 ? NT_I64 : ty, loc);
        }
        if (by_leaves(b, ret)) {
            for (k = 0; k < rs.nclass; k++) {
                r.v[k] = from_c(b, raw[k], &ri->leaf[k]);
            }
            return r;
        }
        for (k = 0; k < rs.nclass; k++) {
            nb_store(b, &place, raw[k], sz[k], (int64_t)k * rs.stride);
        }
    }
    return nb_load_val(b, &place, ret);
}

uint32_t nb_extern_sym(NirB *b, uint32_t func) {
    const NirModule *m = b->f->m;
    const BcFunction *fn = &b->mod->funcs[func];
    if (m->func_syms[func] == UINT32_MAX) {
        char name[260];
        if (fn->name_len >= sizeof(name)) {
            (void)nir_fail(b->f, "function name too long");
            return 0;
        }
        memcpy(name, fn->name, fn->name_len);
        name[fn->name_len] = '\0';
        m->func_syms[func] = x64_undef_sym(m->as, name);
    }
    return m->func_syms[func];
}

/* Call a runtime function that returns a large struct in *result. */
void nb_rt_struct(NirB *b, NirRt fn, NVal result) {
    const NirTarget *t = b->f->m->target;
    uint32_t start = b->s->callargs.n;
    nb_clobber_refs(b);
    nb_setloc(b);
    add_arg(b, result, NIR_LOC_GPR(t->arm64 ? 8u : t->arg_gpr[0]));
    (void)emit_call(b, NCK_SYM, nir_rt_sym(b->f->m, fn), 0, false, start, 0);
}

NirVal nb_call(NirB *b, uint32_t func, const NirVal *args, uint32_t nargs) {
    const NirModule *m = b->f->m;
    const BcFunction *callee = &b->mod->funcs[func];
    if (nargs != callee->nparams) {
        NirVal none;
        memset(&none, 0, sizeof(none));
        (void)nir_fail(b->f, "wrong argument count in native backend");
        return none;
    }
    if ((callee->flags & BC_FUNC_EXTERN) != 0u) {
        return nb_call_c(b, NCK_SYM, nb_extern_sym(b, func), 0, true,
                         callee->ret_type, callee->local_types, args, nargs);
    }
    if (m->c_abi[func]) {
        return nb_call_c(b, NCK_FUNC, func, 0, false, callee->ret_type,
                         callee->local_types, args, nargs);
    }
    return call_internal(b, func, args, nargs);
}

/* ------------------------------------------------------------------ */
/* Function entry and return                                            */
/* ------------------------------------------------------------------ */

static NVal param(NirB *b, NirTy ty, uint32_t loc) {
    NVal v = nir_new_ins(b->f, N_PARAM, ty);
    b->f->ins[v].aux = loc;
    return v == 0u ? 0u : add_ins(b, v);
}

static uint32_t func_index(const NirB *b) {
    return (uint32_t)(b->fn - b->mod->funcs);
}

static void set_local(NirB *b, uint32_t l, const NirVal *v) {
    const NirTypeInfo *ti = nb_type(b, b->fn->local_types[l]);
    NirLocal *lo = &b->s->locals[l];
    uint32_t k;
    if (lo->kind == (uint8_t)LK_VARS) {
        for (k = 0; k < ti->nleaf; k++) {
            nir_ssa_write(b->f, &b->s->ssa, b->s->gcur, lo->var + k, v->v[k]);
        }
        return;
    }
    nb_store_val(b, &lo->at, v);
}

/* Bind the parameters. All N_PARAM instructions come first, so the values are
 * collected before anything is stored. */
static void enter_function(NirB *b) {
    const BcFunction *fn = b->fn;
    const NirTarget *t = b->f->m->target;
    const bool c_abi = b->f->m->c_abi[func_index(b)];
    const NirTypeInfo *ri = nb_type(b, fn->ret_type);
    NirVal *vals = NULL;
    NVal *raw = NULL;
    uint32_t nraw = 0;
    uint32_t i;
    uint32_t k;
    uint32_t base = 0;
    AbiCursor ac;
    InCursor ic;
    memset(&ac, 0, sizeof(ac));
    memset(&ic, 0, sizeof(ic));
    b->s->sret = 0;
    if (fn->nparams > 0u) {
        for (i = 0; i < fn->nparams; i++) {
            nraw += 2u + nb_type(b, fn->local_types[i])->size / 8u;
            nraw += NIR_MAX_LEAVES;
        }
        vals = (NirVal *)calloc(fn->nparams, sizeof(NirVal));
        raw = (NVal *)calloc(nraw, sizeof(NVal));
        if (vals == NULL || raw == NULL) {
            free(vals);
            free(raw);
            (void)oom(b->f);
            return;
        }
    }
    if (c_abi) {
        AbiSig rs;
        if (!abi_type_sig(b->mod, t->arm64, fn->ret_type, &rs)) {
            (void)nir_fail(b->f, "invalid function return type");
        }
        ac = abi_begin(t->arm64, rs.memory);
        if (rs.memory) {
            b->s->sret = param(b, NT_I64,
                               NIR_LOC_GPR(t->arm64 ? 8u : t->arg_gpr[0]));
        }
    } else {
        uint32_t locs[NIR_MAX_LEAVES];
        if (!in_result(t, ri, locs)) {
            b->s->sret = param(b, NT_I64, in_place(t, &ic, (uint8_t)NT_I64));
        }
    }
    for (i = 0; i < fn->nparams; i++) {
        TypeId ty = fn->local_types[i];
        const NirTypeInfo *ti = nb_type(b, ty);
        vals[i].ty = ty;
        if (!c_abi) {
            if (ti->mem) {
                vals[i].mem = true;
                vals[i].at = nb_pointer(
                    param(b, NT_I64, in_place(t, &ic, (uint8_t)NT_I64)),
                    NS_ANY);
                vals[i].at.stable = true;
            }
            for (k = 0; k < ti->nleaf; k++) {
                vals[i].v[k] = param(b, (NirTy)ti->leaf[k].ty,
                                     in_place(t, &ic, ti->leaf[k].ty));
            }
            continue;
        }
        {
            AbiSig sig;
            AbiPlace p;
            if (!abi_type_sig(b->mod, t->arm64, ty, &sig)) {
                (void)nir_fail(b->f, "invalid parameter type");
            }
            p = abi_place_arg(&ac, &sig);
            if (sig.size == 0u) {
                continue;
            }
            if (p.by_ref) {
                raw[base++] = param(b, NT_I64,
                                    p.is_stack ? NIR_LOC_STK(p.stack_off)
                                               : NIR_LOC_GPR(p.regs[0]));
            } else if (p.is_stack) {
                uint32_t off;
                for (off = 0; off < sig.size; off += 8u) {
                    raw[base++] = param(b, NT_I64,
                                        NIR_LOC_STK(p.stack_off + off));
                }
            } else {
                int j;
                for (j = 0; j < sig.nclass; j++) {
                    uint32_t n = 0;
                    NirTy cty = chunk_ty(&sig, j, &n);
                    raw[base++] = param(b, cty == NT_I32 ? NT_I64 : cty,
                                        place_loc(&p, &sig, j));
                }
            }
        }
    }
    base = 0;
    memset(&ac, 0, sizeof(ac));
    if (c_abi) {
        AbiSig rs;
        (void)abi_type_sig(b->mod, t->arm64, fn->ret_type, &rs);
        ac = abi_begin(t->arm64, rs.memory);
    }
    for (i = 0; i < fn->nparams && c_abi && b->f->err == NULL; i++) {
        TypeId ty = fn->local_types[i];
        const NirTypeInfo *ti = nb_type(b, ty);
        AbiSig sig;
        AbiPlace p;
        NirMem m;
        (void)abi_type_sig(b->mod, t->arm64, ty, &sig);
        p = abi_place_arg(&ac, &sig);
        if (sig.size == 0u) {
            continue;
        }
        if (p.by_ref) {
            m = nb_pointer(raw[base++], NS_ANY);
            m.stable = true;
            vals[i] = nb_load_val(b, &m, ty);
            continue;
        }
        if (by_leaves(b, ty)) {
            for (k = 0; k < ti->nleaf; k++) {
                NVal v = raw[base++];
                const NirLeaf *l = &ti->leaf[k];
                if (p.is_stack && l->ty == (uint8_t)NT_F64) {
                    v = nb_ins(b, N_BITCAST, NT_F64, v, 0, 0);
                } else if (p.is_stack && l->ty == (uint8_t)NT_F32) {
                    v = nb_ins(b, N_TRUNC, NT_I32, v, 0, 0);
                    v = nb_ins(b, N_BITCAST, NT_F32, v, 0, 0);
                }
                vals[i].v[k] = from_c(b, v, l);
            }
            continue;
        }
        m = nb_object(b, align_up(sig.size, 8u), ti->align);
        if (p.is_stack) {
            uint32_t off;
            for (off = 0; off < sig.size; off += 8u) {
                nb_store(b, &m, raw[base++], 8u, off);
            }
        } else {
            int j;
            for (j = 0; j < sig.nclass; j++) {
                uint32_t n = 0;
                (void)chunk_ty(&sig, j, &n);
                nb_store(b, &m, raw[base++], n, (int64_t)j * sig.stride);
            }
        }
        vals[i] = nb_load_val(b, &m, ty);
    }
    if (b->f->m->track_frames && b->f->err == NULL) {
        NVal v = nir_new_ins(b->f, N_FENTER, NT_I64);
        b->s->activation = v;
        b->f->ins[v].aux = b->f->m->funcname_syms[func_index(b)];
        b->f->ins[v].imm = fn->name_len;
        (void)add_ins(b, v);
    }
    for (i = 0; i < fn->nparams && b->f->err == NULL; i++) {
        NirLocal *l = &b->s->locals[i];
        if (l->kind == (uint8_t)LK_PTR) {
            if (vals[i].mem && is_private(b, &vals[i].at)) {
                l->at = vals[i].at;
                l->at.stable = true;
                continue;
            }
            l->kind = (uint8_t)LK_OBJ;
        }
        set_local(b, i, &vals[i]);
    }
    free(vals);
    free(raw);
}

void nb_return(NirB *b, const NirVal *v) {
    NirFn *f = b->f;
    const NirTarget *t = f->m->target;
    uint32_t start = b->s->callargs.n;
    uint32_t base;
    uint32_t n;
    uint32_t i;
    NVal r;
    if (v != NULL) {
        const NirTypeInfo *ti = val_type(b, v);
        if (f->m->c_abi[func_index(b)]) {
            AbiSig sig;
            int k;
            uint32_t gi = 0;
            uint32_t fi = 0;
            if (!abi_type_sig(b->mod, t->arm64, b->fn->ret_type, &sig)) {
                (void)nir_fail(f, "invalid return type");
            }
            if (sig.memory) {
                NirMem m = nb_pointer(b->s->sret, NS_ANY);
                nb_store_val(b, &m, v);
                if (!t->arm64) {
                    add_arg(b, b->s->sret, NIR_LOC_GPR(t->ret_gpr[0]));
                }
            } else if (sig.size != 0u) {
                bool leaves = by_leaves(b, b->fn->ret_type);
                NirMem m;
                memset(&m, 0, sizeof(m));
                if (!leaves) {
                    m = chunked(b, v, sig.size);
                }
                for (k = 0; k < sig.nclass; k++) {
                    uint32_t sz = 0;
                    NirTy ty = chunk_ty(&sig, k, &sz);
                    NVal x = leaves ? v->v[k]
                                    : nb_load(b, &m, ty, sz,
                                              (int64_t)k * sig.stride);
                    add_arg(b, x,
                            sig.cls[k] == ABI_FP
                                ? NIR_LOC_FPR(fi++)
                                : NIR_LOC_GPR(t->ret_gpr[gi++]));
                }
            }
        } else if (b->s->sret != 0u) {
            NirMem m = nb_pointer(b->s->sret, NS_ANY);
            nb_store_val(b, &m, v);
        } else {
            uint32_t locs[NIR_MAX_LEAVES];
            (void)in_result(t, ti, locs);
            for (i = 0; i < ti->nleaf; i++) {
                add_arg(b, v->v[i], locs[i]);
            }
        }
    }
    if (f->m->track_frames) {
        NVal l = nir_new_ins(f, N_FLEAVE, NT_NONE);
        f->ins[l].a = b->s->activation;
        (void)add_ins(b, l);
    }
    base = f->args.n;
    n = (b->s->callargs.n - start) / 2u;
    for (i = start; i < b->s->callargs.n; i++) {
        (void)nir_push32(f, &f->args, b->s->callargs.v[i]);
    }
    b->s->callargs.n = start;
    r = nir_new_ins(f, N_RET, NT_NONE);
    f->ins[r].aux = base;
    f->ins[r].imm = n;
    f->ins[r].loc = b->s->loc;
    nir_append(f, b->s->cur, r);
}

/* ------------------------------------------------------------------ */
/* Bytecode control flow                                                */
/* ------------------------------------------------------------------ */

static uint32_t new_g(NirB *b) {
    NirBuildState *s = b->s;
    uint32_t id = nir_new_block(b->f);
    if (!reserve(b->f, (void **)&s->g, &s->cap_g, id, sizeof(NirGBlock))) {
        return 0;
    }
    memset(&s->g[id], 0, sizeof(NirGBlock));
    s->g[id].first = UINT32_MAX;
    s->g[id].last = UINT32_MAX;
    s->ng = id + 1u;
    return id;
}

static void add_range(NirB *b, uint32_t g, uint32_t start, uint32_t end) {
    NirBuildState *s = b->s;
    if (start == end ||
        !reserve(b->f, (void **)&s->ranges, &s->cap_ranges, s->nranges,
                 sizeof(NirRange))) {
        return;
    }
    s->ranges[s->nranges].start = start;
    s->ranges[s->nranges].end = end;
    s->ranges[s->nranges].next = UINT32_MAX;
    if (s->g[g].last != UINT32_MAX) {
        s->ranges[s->g[g].last].next = s->nranges;
    } else {
        s->g[g].first = s->nranges;
    }
    s->g[g].last = s->nranges++;
    s->g[g].len += end - start;
}

/* Append a copy of the code and the outcome of block from. */
static void append_code(NirB *b, uint32_t to, uint32_t from) {
    NirBuildState *s = b->s;
    uint32_t r = s->g[from].first;
    while (r != UINT32_MAX) {
        uint32_t next = s->ranges[r].next;
        add_range(b, to, s->ranges[r].start, s->ranges[r].end);
        r = next;
    }
    s->g[to].term = s->g[from].term;
    b->f->blocks[to].nsucc = b->f->blocks[from].nsucc;
    b->f->blocks[to].succ[0] = b->f->blocks[from].succ[0];
    b->f->blocks[to].succ[1] = b->f->blocks[from].succ[1];
}

static uint32_t block_at(NirB *b, uint32_t pc) {
    NirBuildState *s = b->s;
    if (pc >= b->fn->code_len) {
        (void)nir_fail(b->f, "jump out of range in native backend");
        return 0;
    }
    if (s->pc_block[pc] >= UINT32_MAX - 1u) {
        s->pc_block[pc] = new_g(b);
        (void)nir_push32(b->f, &s->work, pc);
    }
    return s->pc_block[pc];
}

static bool is_fork(uint8_t op) {
    return op == (uint8_t)BC_SLOT_GET_OPT || op == (uint8_t)BC_SLOT_TRY_PUSH;
}

static void mark_leader(NirB *b, uint32_t pc) {
    if (pc < b->fn->code_len) {
        b->s->pc_block[pc] = UINT32_MAX - 1u;
    }
}

static void split_code(NirB *b) {
    const BcFunction *fn = b->fn;
    NirBuildState *s = b->s;
    uint32_t pc;
    uint32_t w;
    if (!reserve(b->f, (void **)&s->pc_block, &s->cap_pc, fn->code_len,
                 sizeof(uint32_t))) {
        return;
    }
    memset(s->pc_block, 0xFF, fn->code_len * sizeof(uint32_t));
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        switch ((BcOp)ins->op) {
        case BC_JMP: case BC_JMP_IF_FALSE: case BC_JMP_IF_TRUE:
        case BC_EXC_CHECK:
            mark_leader(b, ins->operand);
            mark_leader(b, pc + 1u);
            break;
        case BC_RETURN_VALUE: case BC_RETURN_VOID: case BC_TRAP_INTERNAL:
        case BC_SLOT_GET_OPT: case BC_SLOT_TRY_PUSH:
            mark_leader(b, pc + 1u);
            break;
        default:
            break;
        }
    }
    s->work.n = 0;
    s->nranges = 0;
    s->ng = 0;
    (void)new_g(b); /* an entry block without predecessors */
    b->f->blocks[0].nsucc = 1u;
    w = block_at(b, 0);
    b->f->blocks[0].succ[0] = w;
    for (w = 0; w < s->work.n && b->f->err == NULL; w++) {
        uint32_t start = s->work.v[w];
        uint32_t g = s->pc_block[start];
        uint32_t s0 = 0;
        uint32_t s1 = 0;
        const BcInstr *ins;
        pc = start;
        for (;;) {
            uint8_t op;
            if (pc >= fn->code_len) {
                (void)nir_fail(b->f, "code runs past its end");
                return;
            }
            op = fn->code[pc].op;
            if ((pc != start && s->pc_block[pc] != UINT32_MAX) ||
                op == (uint8_t)BC_JMP || op == (uint8_t)BC_JMP_IF_FALSE ||
                op == (uint8_t)BC_JMP_IF_TRUE ||
                op == (uint8_t)BC_EXC_CHECK ||
                op == (uint8_t)BC_RETURN_VALUE ||
                op == (uint8_t)BC_RETURN_VOID ||
                op == (uint8_t)BC_TRAP_INTERNAL || is_fork(op)) {
                break;
            }
            pc++;
        }
        ins = &fn->code[pc];
        s->g[g].term = (uint8_t)GT_JMP;
        if (pc != start && s->pc_block[pc] != UINT32_MAX) {
            add_range(b, g, start, pc);
            s0 = block_at(b, pc);
            b->f->blocks[g].nsucc = 1u;
            b->f->blocks[g].succ[0] = s0;
            continue;
        }
        switch ((BcOp)ins->op) {
        case BC_JMP:
            add_range(b, g, start, pc);
            s0 = block_at(b, ins->operand);
            b->f->blocks[g].nsucc = 1u;
            break;
        case BC_JMP_IF_FALSE: case BC_JMP_IF_TRUE:
            add_range(b, g, start, pc + 1u);
            s->g[g].term = (uint8_t)GT_COND;
            s1 = block_at(b, ins->operand);
            s0 = block_at(b, pc + 1u);
            if (ins->op == (uint8_t)BC_JMP_IF_TRUE) {
                uint32_t t = s0;
                s0 = s1;
                s1 = t;
            }
            b->f->blocks[g].nsucc = 2u;
            break;
        case BC_EXC_CHECK:
            add_range(b, g, start, pc + 1u);
            s->g[g].term = (uint8_t)GT_EXC;
            s0 = block_at(b, ins->operand);
            s1 = block_at(b, pc + 1u);
            b->f->blocks[g].nsucc = 2u;
            break;
        case BC_SLOT_GET_OPT: case BC_SLOT_TRY_PUSH: {
            uint32_t rest;
            add_range(b, g, start, pc + 1u);
            s->g[g].term = (uint8_t)GT_FORK;
            rest = block_at(b, pc + 1u);
            s0 = new_g(b);
            s1 = new_g(b);
            b->f->blocks[s0].nsucc = 1u;
            b->f->blocks[s0].succ[0] = rest;
            b->f->blocks[s1].nsucc = 1u;
            b->f->blocks[s1].succ[0] = rest;
            b->f->blocks[g].nsucc = 2u;
            break;
        }
        default:
            add_range(b, g, start, pc + 1u);
            s->g[g].term = (uint8_t)GT_END;
            break;
        }
        b->f->blocks[g].succ[0] = s0;
        b->f->blocks[g].succ[1] = s1;
    }
}

static void count_preds(NirB *b) {
    NirBuildState *s = b->s;
    uint32_t i;
    uint32_t k;
    for (i = 0; i < s->ng; i++) {
        s->g[i].npreds = 0;
    }
    for (i = 0; i < s->ng; i++) {
        for (k = 0; k < b->f->blocks[i].nsucc; k++) {
            s->g[b->f->blocks[i].succ[k]].npreds++;
        }
    }
}

static void merge_blocks(NirB *b) {
    NirBuildState *s = b->s;
    NirFn *f = b->f;
    uint32_t i;
    uint32_t k;
    bool again = true;
    count_preds(b);
    /* Forget code that lost its last way in. */
    while (again) {
        again = false;
        for (i = 1; i < s->ng; i++) {
            if (s->g[i].npreds == 0u && f->blocks[i].nsucc != 0u) {
                for (k = 0; k < f->blocks[i].nsucc; k++) {
                    uint32_t t = f->blocks[i].succ[k];
                    s->g[t].npreds--;
                    again = again || (t < i && s->g[t].npreds == 0u);
                }
                f->blocks[i].nsucc = 0;
            }
        }
    }
    for (i = 0; i < s->ng; i++) {
        while (s->g[i].term == (uint8_t)GT_JMP && f->blocks[i].nsucc == 1u &&
               (i == 0u || s->g[i].npreds != 0u)) {
            uint32_t t = f->blocks[i].succ[0];
            if (t == i || s->g[t].npreds != 1u) {
                break;
            }
            if (s->g[i].last != UINT32_MAX && s->g[t].first != UINT32_MAX) {
                s->ranges[s->g[i].last].next = s->g[t].first;
                s->g[i].last = s->g[t].last;
            } else if (s->g[t].first != UINT32_MAX) {
                s->g[i].first = s->g[t].first;
                s->g[i].last = s->g[t].last;
            }
            s->g[i].len += s->g[t].len;
            s->g[i].term = s->g[t].term;
            f->blocks[i].nsucc = f->blocks[t].nsucc;
            f->blocks[i].succ[0] = f->blocks[t].succ[0];
            f->blocks[i].succ[1] = f->blocks[t].succ[1];
            f->blocks[t].nsucc = 0;
            s->g[t].npreds = 0;
        }
    }
}

/* Copy a short test into the blocks that jump to it when they know, or are
 * likely to know, its outcome: '&&' and '||' chains, and the match on an
 * option that was made on the spot. */
static void duplicate_tests(NirB *b) {
    NirBuildState *s = b->s;
    uint32_t n = s->ng;
    uint32_t i;
    for (i = 0; i < n; i++) {
        uint32_t t;
        uint8_t op = (uint8_t)BC_NOP;
        if (s->g[i].term != (uint8_t)GT_JMP || b->f->blocks[i].nsucc != 1u ||
            (i != 0u && s->g[i].npreds == 0u)) {
            continue;
        }
        t = b->f->blocks[i].succ[0];
        if (s->g[t].term != (uint8_t)GT_COND || s->g[t].npreds < 2u ||
            t == i) {
            continue;
        }
        if (s->g[i].last != UINT32_MAX) {
            op = b->fn->code[s->ranges[s->g[i].last].end - 1u].op;
        }
        if (s->g[t].len <= 2u ||
            (s->g[t].len <= TAIL_DUP_MAX &&
             ((s->g[i].len == 0u && i != 0u) || op == (uint8_t)BC_ENUM_NEW ||
              op == (uint8_t)BC_PUSH_BOOL))) {
            append_code(b, i, t);
        }
    }
}

/* while (c) body  ==>  if (c) do body while (c) */
static void invert_loops(NirB *b) {
    NirBuildState *s = b->s;
    NirFn *f = b->f;
    uint32_t n = s->ng;
    uint32_t h;
    uint32_t i;
    uint32_t k;
    for (h = 1; h < n; h++) {
        bool in0;
        bool in1;
        uint32_t copy;
        if (f->blocks[h].rpo == UINT32_MAX || f->blocks[h].loop != h ||
            s->g[h].term != (uint8_t)GT_COND || s->g[h].len > INVERT_MAX) {
            continue;
        }
        in0 = nir_in_loop(f, f->blocks[h].succ[0], h);
        in1 = nir_in_loop(f, f->blocks[h].succ[1], h);
        if (in0 == in1 || f->blocks[h].succ[in0 ? 0 : 1] == h) {
            continue;
        }
        copy = new_g(b);
        append_code(b, copy, h);
        for (k = 0; k < f->blocks[h].npreds; k++) {
            uint32_t p = f->preds.v[f->blocks[h].preds + k];
            if (nir_in_loop(f, p, h)) {
                continue;
            }
            for (i = 0; i < f->blocks[p].nsucc; i++) {
                if (f->blocks[p].succ[i] == h) {
                    f->blocks[p].succ[i] = copy;
                }
            }
        }
    }
}

static void split_critical_edges(NirB *b) {
    NirBuildState *s = b->s;
    uint32_t n = s->ng;
    uint32_t i;
    uint32_t k;
    count_preds(b);
    for (i = 0; i < n; i++) {
        if (b->f->blocks[i].nsucc != 2u) {
            continue;
        }
        for (k = 0; k < 2u; k++) {
            uint32_t t = b->f->blocks[i].succ[k];
            if (s->g[t].npreds >= 2u) {
                uint32_t e = new_g(b);
                b->f->blocks[e].nsucc = 1u;
                b->f->blocks[e].succ[0] = t;
                b->f->blocks[i].succ[k] = e;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Locals and the walk                                                  */
/* ------------------------------------------------------------------ */

static uint32_t written_local(const BcInstr *ins) {
    switch ((BcOp)ins->op) {
    case BC_STORE: case BC_EXC_TAKE: return ins->operand;
    case BC_FIELD_SET_LOCAL: return (uint32_t)(ins->imm & UINT32_MAX);
    case BC_ARRAY_SET_LOCAL: case BC_ARRAY_SET_LOCAL_NC:
        return (uint32_t)ins->imm;
    default: return UINT32_MAX;
    }
}

static void prepare_locals(NirB *b) {
    const BcFunction *fn = b->fn;
    NirBuildState *s = b->s;
    uint32_t i;
    if (!reserve(b->f, (void **)&s->locals, &s->cap_locals, fn->local_count,
                 sizeof(NirLocal))) {
        return;
    }
    memset(s->locals, 0, (size_t)(fn->local_count + 1u) * sizeof(NirLocal));
    for (i = 0; i < fn->code_len; i++) {
        const BcInstr *ins = &fn->code[i];
        uint32_t l = written_local(ins);
        if (l < fn->local_count) {
            s->locals[l].written = true;
        }
        l = ins->op == (uint8_t)BC_MAKE_REF ? ins->operand
            : ins->op == (uint8_t)BC_MAKE_SLICE ? (uint32_t)ins->imm
                                                : UINT32_MAX;
        if (l < fn->local_count) {
            s->locals[l].address_taken = true;
        }
    }
    s->nvars = 0;
    for (i = 0; i < fn->local_count && b->f->err == NULL; i++) {
        NirLocal *l = &s->locals[i];
        const NirTypeInfo *ti = nb_type(b, fn->local_types[i]);
        if (!ti->mem && !l->address_taken) {
            l->kind = (uint8_t)LK_VARS;
            l->var = s->nvars;
            s->nvars += ti->nleaf;
            continue;
        }
        l->at = nb_object(b, ti->size, ti->align);
        if (l->address_taken) {
            b->f->objs[l->at.obj].escapes = true;
            l->at.space = (uint8_t)NS_ANY;
        }
        l->kind = (uint8_t)(i < fn->nparams && !l->written &&
                                    !l->address_taken
                                ? LK_PTR
                                : LK_OBJ);
    }
}

static void note_writes(NirB *b) {
    const BcFunction *fn = b->fn;
    NirBuildState *s = b->s;
    uint32_t i;
    for (i = 0; i < b->f->rpo.n; i++) {
        uint32_t g = b->f->rpo.v[i];
        uint32_t r;
        if (b->f->blocks[g].loop == UINT32_MAX) {
            continue;
        }
        for (r = s->g[g].first; r != UINT32_MAX; r = s->ranges[r].next) {
            uint32_t pc;
            for (pc = s->ranges[r].start; pc < s->ranges[r].end; pc++) {
                uint32_t l = written_local(&fn->code[pc]);
                uint32_t k;
                if (l >= fn->local_count ||
                    s->locals[l].kind != (uint8_t)LK_VARS) {
                    continue;
                }
                for (k = 0; k < nb_type(b, fn->local_types[l])->nleaf; k++) {
                    nir_ssa_note_write(b->f, &s->ssa, g,
                                       s->locals[l].var + k);
                }
            }
        }
    }
}

static uint32_t stack_var(const NirBuildState *s, uint32_t slot, uint32_t k) {
    return s->nvars + slot * NIR_MAX_LEAVES + k;
}

/* Hand the operand stack over to a successor. Joins receive it in variables
 * and in one object per memory value. */
void nb_save_stack(NirB *b, uint32_t block) {
    NirBuildState *s = b->s;
    NirGBlock *g = &s->g[block];
    bool join = b->f->blocks[block].npreds >= 2u;
    uint32_t i;
    uint32_t k;
    if (!g->has_stack) {
        g->has_stack = true;
        g->depth = s->sp;
        g->stack = s->nsaved;
        if (s->sp > 0u &&
            !reserve(b->f, (void **)&s->saved, &s->cap_saved,
                     (uint64_t)s->nsaved + s->sp, sizeof(NirVal))) {
            return;
        }
        for (i = 0; i < s->sp; i++) {
            NirVal v = s->st[i];
            if (join && v.mem) {
                const NirTypeInfo *ti = val_type(b, &v);
                v.at = nb_object(b, ti->size, ti->align);
            }
            s->saved[g->stack + i] = v;
        }
        s->nsaved += s->sp;
    }
    if (!join) {
        return;
    }
    if (g->depth != s->sp) {
        (void)nir_fail(b->f, "inconsistent operand stack in native backend");
        return;
    }
    for (i = 0; i < s->sp; i++) {
        for (k = 0; k < s->sp && s->st[i].mem; k++) {
            if (k != i && s->saved[g->stack + k].mem &&
                s->saved[g->stack + k].at.obj == s->st[i].at.obj) {
                materialize(b, &s->st[i]);
            }
        }
    }
    for (i = 0; i < s->sp; i++) {
        const NirTypeInfo *ti = val_type(b, &s->st[i]);
        if (s->st[i].mem) {
            nb_copy(b, &s->saved[g->stack + i].at, &s->st[i].at, ti->size);
            continue;
        }
        for (k = 0; k < ti->nleaf; k++) {
            nir_ssa_write(b->f, &s->ssa, s->gcur, stack_var(s, i, k),
                          s->st[i].v[k]);
        }
    }
}

static void restore_stack(NirB *b, uint32_t block) {
    NirBuildState *s = b->s;
    const NirGBlock *g = &s->g[block];
    bool join = b->f->blocks[block].npreds >= 2u;
    uint32_t i;
    uint32_t k;
    s->sp = 0;
    for (i = 0; i < g->depth; i++) {
        NirVal v = s->saved[g->stack + i];
        if (join && !v.mem) {
            const NirTypeInfo *ti = val_type(b, &v);
            for (k = 0; k < ti->nleaf; k++) {
                v.v[k] = nir_ssa_read(b->f, &s->ssa, block,
                                      stack_var(s, i, k),
                                      (NirTy)ti->leaf[k].ty);
            }
        }
        nb_push(b, v);
    }
}

static void lower_block(NirB *b, uint32_t g) {
    NirBuildState *s = b->s;
    const BcFunction *fn = b->fn;
    NirBlock *bl = &b->f->blocks[g];
    uint32_t succ[2];
    uint32_t nsucc = bl->nsucc;
    uint32_t r = s->g[g].first;
    uint32_t pc = r != UINT32_MAX ? s->ranges[r].start : 0u;
    succ[0] = bl->succ[0];
    succ[1] = bl->succ[1];
    bl->nsucc = 0;
    s->cur = g;
    s->gcur = g;
    s->loc = UINT32_MAX;
    s->loc_block = UINT32_MAX;
    if (g == 0u) {
        s->sp = 0;
        enter_function(b);
    } else {
        restore_stack(b, g);
    }
    while (r != UINT32_MAX && b->f->err == NULL) {
        const BcInstr *ins = &fn->code[pc];
        if (ins->line != 0u) {
            s->loc = pc;
        }
        pc++;
        if (pc == s->ranges[r].end) {
            r = s->ranges[r].next;
            pc = r != UINT32_MAX ? s->ranges[r].start : 0u;
        }
        s->peek = r != UINT32_MAX ? &fn->code[pc] : NULL;
        s->skip_next = false;
        switch ((BcOp)ins->op) {
        case BC_JMP_IF_FALSE: case BC_JMP_IF_TRUE: {
            NirVal c = nb_pop(b);
            nb_save_stack(b, succ[0]);
            nb_save_stack(b, succ[1]);
            nb_branch_bool(b, c.v[0], succ[0], succ[1]);
            return;
        }
        case BC_EXC_CHECK: {
            NVal v = nir_new_ins(b->f, N_TLSLOAD, NT_I32);
            uint32_t sp = s->sp;
            b->f->ins[v].aux = nir_rt_sym(b->f->m, NRT_rt_exception_pending);
            b->f->ins[v].size = 1u;
            v = add_ins(b, v);
            nb_save_stack(b, succ[1]);
            s->sp = 0;
            nb_save_stack(b, succ[0]);
            s->sp = sp;
            nb_branch(b, XCC_JNE, 4u, v, 0, 0, succ[0], succ[1]);
            return;
        }
        case BC_RETURN_VALUE: {
            NirVal v = nb_pop(b);
            nb_return(b, &v);
            return;
        }
        case BC_RETURN_VOID:
            nb_return(b, NULL);
            return;
        case BC_TRAP_INTERNAL:
            nb_trap(b, (uint32_t)RT_TRAP_R0000);
            return;
        case BC_SLOT_GET_OPT: case BC_SLOT_TRY_PUSH:
            nir_lower_fork(b, ins, succ[0], succ[1]);
            return;
        default:
            nir_lower_op(b, ins);
            break;
        }
        if (s->skip_next && r != UINT32_MAX) {
            pc++;
            if (pc == s->ranges[r].end) {
                r = s->ranges[r].next;
                pc = r != UINT32_MAX ? s->ranges[r].start : 0u;
            }
        }
    }
    if (nsucc != 1u) {
        (void)nir_fail(b->f, "unterminated block in native backend");
        return;
    }
    nb_save_stack(b, succ[0]);
    nb_jump(b, succ[0]);
}

static bool begin(NirFn *f, NirB *b, const BcFunction *fn) {
    if (f->bs == NULL) {
        f->bs = (NirBuildState *)calloc(1, sizeof(NirBuildState));
        if (f->bs == NULL) {
            return oom(f);
        }
    }
    if (!nir_fn_begin(f, fn)) {
        return false;
    }
    b->f = f;
    b->s = f->bs;
    b->mod = f->m->mod;
    b->fn = fn;
    b->s->sp = 0;
    b->s->nsaved = 0;
    b->s->njphis = 0;
    b->s->callargs.n = 0;
    b->s->loc = UINT32_MAX;
    b->s->loc_block = UINT32_MAX;
    b->s->peek = NULL;
    b->s->skip_next = false;
    return true;
}

static bool finish(NirB *b) {
    NirFn *f = b->f;
    uint32_t i;
    uint32_t k;
    if (f->err != NULL || !nir_analyze_cfg(f, true)) {
        return false;
    }
    for (i = 0; i < b->s->njphis; i++) {
        const NirJoinPhi *p = &b->s->jphis[i];
        const NirBlock *bl = &f->blocks[f->ins[p->phi].block];
        f->ins[p->phi].aux = f->args.n;
        for (k = 0; k < bl->npreds; k++) {
            uint32_t from = f->preds.v[bl->preds + k];
            (void)nir_push32(f, &f->args,
                             p->v[from == p->pred[0] ? 0 : 1]);
        }
        if (bl->npreds == 1u) {
            nir_unlink(f, p->phi);
            f->ins[p->phi].op = (uint8_t)N_COPY;
            f->ins[p->phi].a = f->args.v[f->ins[p->phi].aux];
        }
    }
    if (f->err != NULL || !nir_ssa_finish(f, &b->s->ssa)) {
        return false;
    }
    {
        uint32_t n = f->nblocks;
        bool split = false;
        for (i = 0; i < n && f->err == NULL; i++) {
            if (f->blocks[i].nsucc != 2u) {
                continue;
            }
            for (k = 0; k < 2u; k++) {
                uint32_t t = f->blocks[i].succ[k];
                if (f->blocks[t].npreds >= 2u) {
                    uint32_t e = nir_new_block(f);
                    NVal j;
                    if (f->err != NULL) {
                        return false;
                    }
                    j = nir_new_ins(f, N_JMP, NT_NONE);
                    if (j == 0u) {
                        return false;
                    }
                    nir_append(f, e, j);
                    f->blocks[e].nsucc = 1u;
                    f->blocks[e].succ[0] = t;
                    f->blocks[i].succ[k] = e;
                    split = true;
                }
            }
        }
        if (split && !nir_analyze_cfg(f, true)) {
            return false;
        }
    }
    return f->err == NULL;
}

bool nir_build_function(NirFn *f, uint32_t func_index_) {
    NirB nb;
    NirB *b = &nb;
    NirBuildState *s;
    uint32_t i;
    if (!begin(f, b, &f->m->mod->funcs[func_index_])) {
        return false;
    }
    s = b->s;
    split_code(b);
    if (f->err != NULL) {
        return false;
    }
    merge_blocks(b);
    duplicate_tests(b);
    merge_blocks(b);
    if (!nir_analyze_cfg(f, true)) {
        return false;
    }
    invert_loops(b);
    merge_blocks(b);
    split_critical_edges(b);
    if (f->err != NULL || !nir_analyze_cfg(f, true)) {
        return false;
    }
    prepare_locals(b);
    if (f->err != NULL || !nir_ssa_begin(f, &s->ssa, s->nvars)) {
        return false;
    }
    note_writes(b);
    for (i = 0; i < f->rpo.n && f->err == NULL; i++) {
        uint32_t g = f->rpo.v[i];
        /* A block behind a branch that turned out to be decided is lowered
         * all the same: the order of the blocks was chosen with that edge. */
        lower_block(b, g);
        s->ssa.done[g] = 1u;
    }
    return finish(b);
}

/* ------------------------------------------------------------------ */
/* Generated glue                                                       */
/* ------------------------------------------------------------------ */

static bool begin_glue(NirFn *f, NirB *b) {
    if (!begin(f, b, NULL)) {
        return false;
    }
    (void)new_g(b);
    b->s->nvars = 0;
    if (f->err != NULL || !nir_analyze_cfg(f, true) ||
        !nir_ssa_begin(f, &b->s->ssa, 0)) {
        return false;
    }
    b->s->cur = 0;
    b->s->gcur = 0;
    b->s->ssa.done[0] = 1u;
    return true;
}

static void return_plain(NirB *b, NVal v) {
    NVal r = nir_new_ins(b->f, N_RET, NT_NONE);
    b->f->ins[r].aux = b->f->args.n;
    if (v != 0u) {
        b->f->ins[r].imm = 1;
        (void)nir_push32(b->f, &b->f->args, v);
        (void)nir_push32(b->f, &b->f->args,
                         NIR_LOC_GPR(b->f->m->target->ret_gpr[0]));
    }
    b->f->ins[r].loc = UINT32_MAX;
    nir_append(b->f, b->s->cur, r);
}

/* void entry(void *block): call the target with the arguments copied into
 * the block by the spawning thread, then free it. */
bool nir_build_spawn_entry(NirFn *f, uint32_t func) {
    NirB nb;
    NirB *b = &nb;
    const BcFunction *fn = &f->m->mod->funcs[func];
    NirVal *args;
    NVal block;
    uint32_t off = 0;
    uint32_t i;
    if (!begin_glue(f, b)) {
        return false;
    }
    args = (NirVal *)calloc((size_t)fn->nparams + 1u, sizeof(NirVal));
    if (args == NULL) {
        return oom(f);
    }
    block = param(b, NT_I64, NIR_LOC_GPR(f->m->target->arg_gpr[0]));
    for (i = 0; i < fn->nparams; i++) {
        const NirTypeInfo *ti = nb_type(b, fn->local_types[i]);
        NirMem m = nb_pointer(block, NS_ANY);
        off = align_up(off, ti->align);
        m.off = off;
        m.stable = true;
        args[i] = nb_load_val(b, &m, fn->local_types[i]);
        off += ti->size;
    }
    (void)nb_call(b, func, args, fn->nparams);
    free(args);
    nb_rt_void(b, NRT_rt_free, 1u, &block);
    return_plain(b, 0);
    return finish(b);
}

/* void invoke(void *env, void **args, void *result) */
bool nir_build_closure_entry(NirFn *f, uint32_t func, TypeId fn_type,
                             uint32_t ncap) {
    NirB nb;
    NirB *b = &nb;
    const BcFunction *fn = &f->m->mod->funcs[func];
    uint32_t nexp = f->m->mod->types[fn_type].nfields;
    NirVal *args;
    NVal in[3];
    NirVal r;
    uint32_t off = 0;
    uint32_t i;
    if (!begin_glue(f, b)) {
        return false;
    }
    if (nexp + ncap != fn->nparams) {
        return nir_fail(f, "invalid closure invoke layout");
    }
    args = (NirVal *)calloc((size_t)fn->nparams + 1u, sizeof(NirVal));
    if (args == NULL) {
        return oom(f);
    }
    for (i = 0; i < 3u; i++) {
        in[i] = param(b, NT_I64, NIR_LOC_GPR(f->m->target->arg_gpr[i]));
    }
    for (i = 0; i < fn->nparams; i++) {
        const NirTypeInfo *ti = nb_type(b, fn->local_types[i]);
        NirMem m;
        if (i < nexp) {
            NirMem list = nb_pointer(in[1], NS_ANY);
            m = nb_pointer(nb_load(b, &list, NT_I64, 8u, (int64_t)i * 8),
                           NS_ANY);
        } else {
            off = align_up(off, ti->align);
            m = nb_pointer(in[0], NS_ANY);
            m.off = off;
            off += ti->size;
        }
        m.stable = true;
        args[i] = nb_load_val(b, &m, fn->local_types[i]);
    }
    r = nb_call(b, func, args, fn->nparams);
    free(args);
    if (fn->ret_type != (TypeId)TID_VOID) {
        NirMem m = nb_pointer(in[2], NS_ANY);
        nb_store_val(b, &m, &r);
    }
    return_plain(b, 0);
    return finish(b);
}

bool nir_build_main(NirFn *f, uint32_t main_index, uint32_t init_index,
                    uint32_t fini_index, bool trap_frames) {
    NirB nb;
    NirB *b = &nb;
    NVal args[2];
    NVal st;
    NVal pending;
    NirVal r;
    uint32_t yes;
    uint32_t no;
    if (!begin_glue(f, b)) {
        return false;
    }
    args[0] = param(b, NT_I64, NIR_LOC_GPR(f->m->target->arg_gpr[0]));
    args[1] = param(b, NT_I64, NIR_LOC_GPR(f->m->target->arg_gpr[1]));
    args[0] = nb_ins(b, N_TRUNC, NT_I32, args[0], 0, 0);
    st = nir_new_ins(f, N_TLSSTORE, NT_NONE);
    f->ins[st].aux = nir_rt_sym(f->m, NRT_rt_trap_report_frames);
    f->ins[st].size = 1u;
    f->ins[st].imm = trap_frames ? 1 : 0;
    (void)add_ins(b, st);
    nb_rt_void(b, NRT_rt_set_program_args, 2u, args);
    if (init_index != UINT32_MAX) {
        (void)nb_call(b, init_index, NULL, 0);
    }
    r = nb_call(b, main_index, NULL, 0);
    if (fini_index != UINT32_MAX) {
        (void)nb_call(b, fini_index, NULL, 0);
    }
    pending = nir_new_ins(f, N_TLSLOAD, NT_I32);
    f->ins[pending].aux = nir_rt_sym(f->m, NRT_rt_exception_pending);
    f->ins[pending].size = 1u;
    pending = add_ins(b, pending);
    yes = nb_block(b);
    no = nb_block(b);
    nb_branch(b, XCC_JNE, 4u, pending, 0, 0, yes, no);
    b->s->cur = yes;
    nb_rt_void(b, NRT_rt_exc_trap_uncaught, 0, NULL);
    nb_trap(b, (uint32_t)RT_TRAP_R0000);
    b->s->cur = no;
    if (f->m->mod->funcs[main_index].ret_type == (TypeId)TID_VOID) {
        r.v[0] = nb_i32(b, 0);
    }
    return_plain(b, nb_ins(b, N_AND, NT_I32, r.v[0], 0, 0xFF));
    return finish(b);
}

void nir_build_free(NirFn *f) {
    NirBuildState *s = f->bs;
    if (s == NULL) {
        return;
    }
    nir_ssa_free(&s->ssa);
    free(s->ranges);
    free(s->g);
    free(s->pc_block);
    free(s->work.v);
    free(s->locals);
    free(s->st);
    free(s->saved);
    free(s->jphis);
    free(s->callargs.v);
    free(s);
    f->bs = NULL;
}
