#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "codegen/nir_build.h"
#include "ir/layout.h"
#include "runtime/rt.h"
#include "sema/sema.h"

/* Lowering of the bytecode operations. The operand stack is symbolic: popping
 * yields values, and only effects produce instructions. */

static void fail(NirB *b, const char *msg) { (void)nir_fail(b->f, msg); }

static TypeKind kind_of(const NirB *b, TypeId id) {
    return (size_t)id < b->mod->ntypes ? (TypeKind)b->mod->types[id].kind
                                       : TY_VOID;
}

static bool is_ptr(const NirB *b, TypeId id) {
    TypeKind k = kind_of(b, id);
    return k == TY_PTR || k == TY_PTR_MUT;
}

static void push1(NirB *b, TypeId ty, NVal v) { nb_push(b, nb_scalar(ty, v)); }

static NVal pop1(NirB *b) { return nb_pop(b).v[0]; }

/* ------------------------------------------------------------------ */
/* Growable buffers: every slot operation goes through this section.    */
/* ------------------------------------------------------------------ */

/* The slot storage reserves RT_BUF_SLOT_SIZE bytes a slot; elements are
 * packed with their own size as the stride. Element accesses may alias
 * references, the header is written by the runtime only. */

static NirMem slot_header(NVal buf) { return nb_pointer(buf, NS_BUF); }

static NVal slot_capacity(NirB *b, NVal buf) {
    NirMem h = slot_header(buf);
    return nb_load(b, &h, NT_I64, 8u, (int64_t)offsetof(RtBuf, cap));
}

/* The element at index, which is known to be below the capacity. */
static NirMem slot_place(NirB *b, NVal buf, NVal index, TypeId ty) {
    NirMem h = slot_header(buf);
    NVal slots = nb_load(b, &h, NT_I64, 8u, (int64_t)offsetof(RtBuf, slots));
    return nb_index(b, nb_pointer(slots, NS_ANY), index, nb_type(b, ty)->size);
}

/* Trap R0000 on a null buffer and R0010 on an index outside of it. */
static NirMem slot_checked(NirB *b, NVal buf, NVal index, TypeId ty) {
    nb_chk(b, XCC_JE, 8u, buf, 0, 0, (uint32_t)RT_TRAP_R0000);
    nb_chk(b, XCC_JAE, 8u, index, slot_capacity(b, buf), 0,
           (uint32_t)RT_TRAP_R0010);
    return slot_place(b, buf, index, ty);
}

static void lower_slot_load(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->operand;
    NVal index = pop1(b);
    NVal buf = pop1(b);
    NirMem m = slot_checked(b, buf, index, ty);
    nb_push(b, nb_load_val(b, &m, ty));
}

static void lower_slot_store(NirB *b, const BcInstr *ins) {
    NirVal v = nb_pop(b);
    NVal index = pop1(b);
    NVal buf = pop1(b);
    NirMem m = slot_checked(b, buf, index, (TypeId)ins->operand);
    nb_clobber_refs(b);
    nb_store_val(b, &m, &v);
}

/* Go to yes when index is below both the limit and the capacity of a non-null
 * buffer, else to no. index <s limit and index <u capacity together imply
 * 0 <= index and 0 < limit, because a capacity is below 2^63. */
static void slot_range(NirB *b, NVal buf, NVal index, NVal limit, uint32_t yes,
                       uint32_t no) {
    uint32_t t = nb_block(b);
    nb_branch(b, XCC_JL, 8u, index, limit, 0, t, no);
    b->s->cur = t;
    t = nb_block(b);
    nb_branch(b, XCC_JNE, 8u, buf, 0, 0, t, no);
    b->s->cur = t;
    nb_branch(b, XCC_JB, 8u, index, slot_capacity(b, buf), 0, yes, no);
}

/* slot_get_opt(buf, index, limit) -> Option[T]; None is tag 0. */
static void fork_get_opt(NirB *b, const BcInstr *ins, uint32_t yes,
                         uint32_t no) {
    TypeId ty = (TypeId)ins->operand;
    TypeId opt = (TypeId)ins->imm;
    NVal limit = pop1(b);
    NVal index = pop1(b);
    NVal buf = pop1(b);
    const NirTypeInfo *oi = nb_type(b, opt);
    TypeId pty = TID_VOID;
    uint32_t off = nb_payload_offset(b, opt, 1u, 0u, &pty);
    NirVal r;
    NirMem m;
    slot_range(b, buf, index, limit, yes, no);
    b->s->cur = no;
    nb_push(b, nb_zero_val(b, opt));
    nb_save_stack(b, no);
    (void)nb_pop(b);
    b->s->cur = yes;
    m = slot_place(b, buf, index, ty);
    if (oi->mem) {
        NirVal v = nb_load_val(b, &m, ty);
        memset(&r, 0, sizeof(r));
        r.ty = opt;
        r.mem = true;
        r.at = nb_object(b, oi->size, oi->align);
        nb_store(b, &r.at, nb_i32(b, 1), 4u, 0);
        m = nb_offset(r.at, off);
        nb_store_val(b, &m, &v);
    } else {
        NirVal v = nb_load_val(b, &m, ty);
        r = nb_zero_val(b, opt);
        r.v[0] = nb_i32(b, 1);
        nb_insert(b, &r, off, &v);
    }
    nb_push(b, r);
    nb_save_stack(b, yes);
}

/* slot_try_push(buf, len, limit, v) -> len + 1, or -1 when it does not fit. */
static void fork_try_push(NirB *b, const BcInstr *ins, uint32_t yes,
                          uint32_t no) {
    NirVal v = nb_pop(b);
    NVal limit = pop1(b);
    NVal index = pop1(b);
    NVal buf = pop1(b);
    NirMem m;
    NVal next;
    nb_clobber_refs(b);
    slot_range(b, buf, index, limit, yes, no);
    b->s->cur = no;
    push1(b, TID_I64, nb_i64(b, -1));
    nb_save_stack(b, no);
    (void)nb_pop(b);
    b->s->cur = yes;
    m = slot_place(b, buf, index, (TypeId)ins->operand);
    nb_store_val(b, &m, &v);
    next = nb_ins(b, N_ADD, NT_I64, index, 0, 1);
    if (b->f->ins[next].op == (uint8_t)N_ADD) {
        b->f->ins[next].flags |= NF_NONNEG;
    }
    push1(b, TID_I64, next);
    nb_save_stack(b, yes);
}

void nir_lower_fork(NirB *b, const BcInstr *ins, uint32_t yes, uint32_t no) {
    if (ins->op == (uint8_t)BC_SLOT_GET_OPT) {
        fork_get_opt(b, ins, yes, no);
    } else {
        fork_try_push(b, ins, yes, no);
    }
}

static void lower_slot_reserve(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->operand;
    NVal args[3];
    args[1] = pop1(b);
    args[0] = pop1(b);
    args[2] = nb_i64(b, (int64_t)nb_type(b, ty)->size);
    nb_rt_void(b, NRT_rt_buf_reserve_sized, 3u, args);
}

static void lower_slot_ref(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->operand;
    NVal index = pop1(b);
    NVal buf = pop1(b);
    NirMem m = slot_checked(b, buf, index, ty);
    NirVal r = nb_scalar(bc_ref_type(b->mod, ty, (ins->imm & 1u) != 0u),
                         nb_address(b, &m));
    r.pointee = ty;
    nb_push(b, r);
}

static void lower_field_ref(NirB *b, const BcInstr *ins) {
    TypeId st = (TypeId)ins->operand;
    uint32_t field = (uint32_t)(ins->imm >> 32);
    TypeId ft = TID_VOID;
    uint32_t off = nb_field_offset(b, st, field, &ft);
    NVal base = pop1(b);
    NirMem m;
    NirVal r;
    if (layout_type_is_recursive(b->mod, st)) {
        NirMem box = nb_pointer(base, NS_ANY);
        base = nb_load(b, &box, NT_I64, 8u, 0);
    }
    m = nb_offset(nb_pointer(base, NS_ANY), (int64_t)off);
    r = nb_scalar(bc_ref_type(b->mod, ft, (ins->imm & 1u) != 0u),
                  nb_address(b, &m));
    r.pointee = ft;
    nb_push(b, r);
}

static bool lower_slot_op(NirB *b, const BcInstr *ins) {
    switch ((BcOp)ins->op) {
    case BC_SLOT_LOAD: lower_slot_load(b, ins); return true;
    case BC_SLOT_STORE: lower_slot_store(b, ins); return true;
    case BC_SLOT_RESERVE: lower_slot_reserve(b, ins); return true;
    case BC_SLOT_REF: lower_slot_ref(b, ins); return true;
    case BC_FIELD_REF: lower_field_ref(b, ins); return true;
    default: return false;
    }
}

/* ------------------------------------------------------------------ */
/* Arithmetic                                                           */
/* ------------------------------------------------------------------ */

typedef enum ArKind {
    AR_ADD, AR_SUB, AR_MUL, AR_DIV, AR_MOD, AR_AND, AR_OR, AR_XOR, AR_SHL,
    AR_SHR, AR_CMP
} ArKind;

typedef struct ArOp {
    uint8_t kind;
    uint8_t ty; /* NirTy */
    bool is_signed;
    uint8_t cc;
} ArOp;

static bool arith_op(BcOp op, ArOp *out) {
#define AR4(NAME, KIND)                                                       \
    case BC_##NAME##_I32: *out = (ArOp){ KIND, NT_I32, true, 0 }; return true; \
    case BC_##NAME##_I64: *out = (ArOp){ KIND, NT_I64, true, 0 }; return true; \
    case BC_##NAME##_U32: *out = (ArOp){ KIND, NT_I32, false, 0 }; return true; \
    case BC_##NAME##_U64: *out = (ArOp){ KIND, NT_I64, false, 0 }; return true
#define CMP4(NAME, S, U)                                                      \
    case BC_##NAME##_I32: *out = (ArOp){ AR_CMP, NT_I32, true, S }; return true; \
    case BC_##NAME##_I64: *out = (ArOp){ AR_CMP, NT_I64, true, S }; return true; \
    case BC_##NAME##_U32: *out = (ArOp){ AR_CMP, NT_I32, false, U }; return true; \
    case BC_##NAME##_U64: *out = (ArOp){ AR_CMP, NT_I64, false, U }; return true; \
    case BC_##NAME##_F32: *out = (ArOp){ AR_CMP, NT_F32, false, U }; return true; \
    case BC_##NAME##_F64: *out = (ArOp){ AR_CMP, NT_F64, false, U }; return true
#define ARF(NAME, KIND)                                                       \
    case BC_##NAME##_F32: *out = (ArOp){ KIND, NT_F32, false, 0 }; return true; \
    case BC_##NAME##_F64: *out = (ArOp){ KIND, NT_F64, false, 0 }; return true
    switch (op) {
    AR4(ADD, AR_ADD);
    AR4(SUB, AR_SUB);
    AR4(MUL, AR_MUL);
    AR4(DIV, AR_DIV);
    AR4(MOD, AR_MOD);
    AR4(AND, AR_AND);
    AR4(OR, AR_OR);
    AR4(XOR, AR_XOR);
    AR4(SHL, AR_SHL);
    AR4(SHR, AR_SHR);
    CMP4(EQ, XCC_JE, XCC_JE);
    CMP4(NE, XCC_JNE, XCC_JNE);
    CMP4(LT, XCC_JL, XCC_JB);
    CMP4(LE, XCC_JLE, XCC_JBE);
    CMP4(GT, XCC_JG, XCC_JA);
    CMP4(GE, XCC_JGE, XCC_JAE);
    ARF(ADD, AR_ADD);
    ARF(SUB, AR_SUB);
    ARF(MUL, AR_MUL);
    ARF(DIV, AR_DIV);
    default: return false;
    }
#undef AR4
#undef CMP4
#undef ARF
}

static NVal lower_div(NirB *b, const ArOp *o, NVal x, NVal y, bool nocheck) {
    uint32_t size = o->ty == (uint8_t)NT_I64 ? 8u : 4u;
    bool is_div = o->kind == (uint8_t)AR_DIV;
    if (!nocheck) {
        nb_chk(b, XCC_JE, size, y, 0, 0,
               is_div ? (uint32_t)RT_TRAP_R0001_DIV
                      : (uint32_t)RT_TRAP_R0001_MOD);
        if (o->is_signed) {
            NVal v = nir_new_ins(b->f, N_CHKDIVO, NT_NONE);
            if (v == 0u) {
                return 0;
            }
            b->f->ins[v].size = (uint8_t)size;
            b->f->ins[v].a = x;
            b->f->ins[v].b = y;
            b->f->ins[v].aux = (uint32_t)RT_TRAP_R0002;
            b->f->ins[v].loc = b->s->loc;
            nir_append(b->f, b->s->cur, v);
            (void)nir_simplify(b->f, v);
            if (b->f->ins[v].op == (uint8_t)N_NOP) {
                nir_unlink(b->f, v);
            }
        }
    }
    return nb_bin(b, o->is_signed ? (is_div ? N_SDIV : N_SMOD)
                                  : (is_div ? N_UDIV : N_UMOD),
                  (NirTy)o->ty, x, y);
}

static void lower_arith(NirB *b, const BcInstr *ins, const ArOp *o) {
    static const NirOp plain[] = { N_ADD, N_SUB, N_MUL };
    static const NirOp checked[] = { N_ADDO, N_SUBO, N_MULO };
    static const NirOp fp[] = { N_FADD, N_FSUB, N_FMUL, N_FDIV };
    static const NirOp bits[] = { N_AND, N_OR, N_XOR };
    NirVal yv = nb_pop(b);
    NirVal xv = nb_pop(b);
    NVal x = xv.v[0];
    NVal y = yv.v[0];
    NirTy ty = (NirTy)o->ty;
    uint32_t size = ty == NT_I64 || ty == NT_F64 ? 8u : 4u;
    bool is_fp = ty == NT_F32 || ty == NT_F64;
    bool nocheck = (ins->operand & BC_OPF_NOCHECK) != 0u;
    NVal r;
    switch ((ArKind)o->kind) {
    case AR_CMP:
        if (is_fp) {
            r = nir_new_ins(b->f, N_FSETCC, NT_I32);
            b->f->ins[r].a = x;
            b->f->ins[r].b = y;
            b->f->ins[r].cc = o->cc;
            b->f->ins[r].size = (uint8_t)size;
            b->f->ins[r].flags = NF_NONNEG;
            b->f->ins[r].loc = b->s->loc;
            nir_append(b->f, b->s->cur, r);
        } else {
            r = nb_cmp(b, (XCond)o->cc, size, x, y);
        }
        push1(b, TID_BOOL, r);
        return;
    case AR_ADD: case AR_SUB: case AR_MUL:
        r = nb_bin(b,
                   is_fp ? fp[o->kind]
                         : (o->is_signed && !nocheck ? checked[o->kind]
                                                     : plain[o->kind]),
                   ty, x, y);
        break;
    case AR_DIV: case AR_MOD:
        r = is_fp ? nb_bin(b, N_FDIV, ty, x, y)
                  : lower_div(b, o, x, y, nocheck);
        break;
    case AR_AND: case AR_OR: case AR_XOR:
        r = nb_bin(b, bits[o->kind - (uint8_t)AR_AND], ty, x, y);
        break;
    default:
        nb_chk(b, XCC_JAE, size, y, 0, (int64_t)size * 8,
               (uint32_t)RT_TRAP_R0002);
        r = nb_bin(b,
                   o->kind == (uint8_t)AR_SHL ? N_SHL
                                              : (o->is_signed ? N_SAR : N_SHR),
                   ty, x, y);
        break;
    }
    push1(b, xv.ty, r);
}

static void lower_cast(NirB *b, const BcInstr *ins) {
    TypeId dst = (TypeId)ins->operand;
    NirVal v = nb_pop(b);
    TypeKind sk = v.ty == TID_INVALID ? TY_REF_SHARED : kind_of(b, v.ty);
    TypeKind dk = kind_of(b, dst);
    NVal x = v.v[0];
    bool to64 = dk == TY_I64 || dk == TY_U64;
    if (dk == TY_PTR || dk == TY_PTR_MUT) {
        push1(b, dst, x);
        return;
    }
    if (dk == TY_REF_SHARED || dk == TY_REF_MUT || dk == TY_SLICE_SHARED ||
        dk == TY_SLICE_MUT) {
        v.ty = dst; /* the same view with another permission */
        nb_push(b, v);
        return;
    }
    if (sk == TY_F32 || sk == TY_F64) {
        if (sk == dk) {
            push1(b, dst, x);
            return;
        }
        if (sk == TY_F32) {
            x = nb_ins(b, N_FEXT, NT_F64, x, 0, 0);
        }
        if (dk == TY_F32) {
            x = nb_ins(b, N_FTRUNC, NT_F32, x, 0, 0);
        } else if (dk != TY_F64) {
            NVal r = nir_new_ins(b->f, N_FTOI, to64 ? NT_I64 : NT_I32);
            b->f->ins[r].a = x;
            b->f->ins[r].aux = (uint32_t)dk;
            b->f->ins[r].loc = b->s->loc;
            nir_append(b->f, b->s->cur, r);
            x = r;
        }
        push1(b, dst, x);
        return;
    }
    if (sk != TY_BOOL && sk != TY_I32 && sk != TY_I64 && sk != TY_U32 &&
        sk != TY_U64) {
        fail(b, "invalid cast source");
        return;
    }
    if (dk == TY_F32 || dk == TY_F64) {
        if (sk != TY_I64 && sk != TY_U64) {
            x = nb_ins(b, sk == TY_I32 ? N_SEXT : N_ZEXT, NT_I64, x, 0, 0);
        }
        x = nb_ins(b, sk == TY_U64 ? N_UTOF : N_ITOF,
                   dk == TY_F32 ? NT_F32 : NT_F64, x, 0, 0);
    } else if (to64) {
        if (sk != TY_I64 && sk != TY_U64) {
            x = nb_ins(b, sk == TY_I32 ? N_SEXT : N_ZEXT, NT_I64, x, 0, 0);
        }
    } else if (sk == TY_I64 || sk == TY_U64) {
        x = nb_ins(b, N_TRUNC, NT_I32, x, 0, 0);
    }
    push1(b, dst, x);
}

/* ------------------------------------------------------------------ */
/* Aggregates                                                           */
/* ------------------------------------------------------------------ */

static NVal box_alloc(NirB *b, TypeId id) {
    TypeLayout body;
    NVal size;
    if (!layout_aggregate_body(b->mod, id, &body)) {
        fail(b, "invalid aggregate body layout");
        return 0;
    }
    size = nb_i64(b, body.size);
    return nb_rt(b, NRT_rt_box_alloc_owned, TID_U64, 1u, &size);
}

/* Pop the operands of a constructor into an array of the stack itself. */
static const NirVal *pop_many(NirB *b, uint32_t n) {
    if (n > b->s->sp) {
        fail(b, "operand stack underflow in native backend");
        return b->s->st;
    }
    b->s->sp -= n;
    return &b->s->st[b->s->sp];
}

/* Build a struct, enum, or array from its members. */
static void lower_aggregate(NirB *b, const BcInstr *ins) {
    TypeId id = (TypeId)ins->operand;
    const BcTypeDef *td = &b->mod->types[id];
    const NirTypeInfo *ti = nb_type(b, id);
    bool is_enum = ins->op == (uint8_t)BC_ENUM_NEW;
    bool is_array = ins->op == (uint8_t)BC_ARRAY_NEW;
    uint32_t variant = is_enum ? (uint32_t)(ins->imm & UINT32_MAX) : 0u;
    uint32_t n = is_enum ? (uint32_t)(ins->imm >> 32)
                         : (is_array ? td->array_len : td->nfields);
    uint32_t stride = is_array ? nb_type(b, td->base)->size : 0u;
    NirVal *args = NULL;
    NirVal r;
    NirMem m;
    bool placed = false;
    uint32_t i;
    memset(&r, 0, sizeof(r));
    memset(&m, 0, sizeof(m));
    r.ty = id;
    if (n > 0u) {
        const NirVal *src = pop_many(b, n);
        args = (NirVal *)malloc((size_t)n * sizeof(NirVal));
        if (args == NULL || b->f->err != NULL) {
            free(args);
            fail(b, "out of memory in native code generation");
            return;
        }
        memcpy(args, src, (size_t)n * sizeof(NirVal));
    }
    if (ti->boxed) {
        /* Values in user memory must be read before the allocation call only
         * if it could change them; it cannot. */
        r.v[0] = box_alloc(b, id);
        m = nb_pointer(r.v[0], NS_ANY);
    } else if (ti->mem) {
        placed = nb_result_place(b, id, args, n, &m);
        r.mem = true;
        r.at = m;
    } else {
        for (i = 0; i < ti->nleaf; i++) {
            r.v[i] = nir_const(b->f, (NirTy)ti->leaf[i].ty, 0);
        }
    }
    if (is_enum) {
        if (ti->mem || ti->boxed) {
            nb_store(b, &m, nb_i32(b, variant), 4u, 0);
        } else {
            r.v[0] = nb_i32(b, variant);
        }
    }
    for (i = 0; i < n && b->f->err == NULL; i++) {
        TypeId fty = TID_VOID;
        uint32_t off = is_array ? i * stride
                       : is_enum
                           ? nb_payload_offset(b, id, variant, i, &fty)
                           : nb_field_offset(b, id, i, &fty);
        if (ti->mem || ti->boxed) {
            NirMem at = nb_offset(m, off);
            nb_store_val(b, &at, &args[i]);
        } else {
            nb_insert(b, &r, off, &args[i]);
        }
    }
    free(args);
    if (!placed) {
        nb_push(b, r);
    }
}

/* Read a member of a value, going through the pointer of a boxed one. */
static void push_member(NirB *b, const NirVal *agg, TypeId id, uint32_t off,
                        TypeId fty) {
    if (nb_type(b, id)->boxed) {
        NirMem m = nb_offset(nb_pointer(agg->v[0], NS_ANY), off);
        nb_push(b, nb_load_val(b, &m, fty));
        return;
    }
    nb_push(b, nb_extract(b, agg, off, fty));
}

static void lower_enum_tag(NirB *b, const BcInstr *ins) {
    NirVal v = nb_pop(b);
    const NirTypeInfo *ti = nb_type(b, (TypeId)ins->operand);
    if (ti->boxed) {
        NirMem m = nb_pointer(v.v[0], NS_ANY);
        push1(b, TID_U32, nb_load(b, &m, NT_I32, 4u, 0));
    } else if (v.mem) {
        push1(b, TID_U32, nb_load(b, &v.at, NT_I32, 4u, 0));
    } else {
        push1(b, TID_U32, v.v[0]);
    }
}

/* ------------------------------------------------------------------ */
/* Locals                                                               */
/* ------------------------------------------------------------------ */

static NirVal read_local(NirB *b, uint32_t l) {
    TypeId ty = b->fn->local_types[l];
    const NirLocal *lo = &b->s->locals[l];
    const NirTypeInfo *ti = nb_type(b, ty);
    NirVal r;
    uint32_t k;
    if (lo->kind != (uint8_t)LK_VARS) {
        return nb_load_val(b, &lo->at, ty);
    }
    memset(&r, 0, sizeof(r));
    r.ty = ty;
    for (k = 0; k < ti->nleaf; k++) {
        r.v[k] = nir_ssa_read(b->f, &b->s->ssa, b->s->gcur, lo->var + k,
                              (NirTy)ti->leaf[k].ty);
    }
    return r;
}

static void write_local(NirB *b, uint32_t l, const NirVal *v) {
    const NirLocal *lo = &b->s->locals[l];
    const NirTypeInfo *ti = nb_type(b, b->fn->local_types[l]);
    uint32_t k;
    if (lo->kind != (uint8_t)LK_VARS) {
        nb_clobber_object(b, lo->at.obj);
        nb_store_val(b, &lo->at, v);
        return;
    }
    for (k = 0; k < ti->nleaf; k++) {
        nir_ssa_write(b->f, &b->s->ssa, b->s->gcur, lo->var + k, v->v[k]);
    }
}

static void lower_field_set_local(NirB *b, const BcInstr *ins) {
    uint32_t l = (uint32_t)(ins->imm & UINT32_MAX);
    TypeId id = (TypeId)ins->operand;
    TypeId fty = TID_VOID;
    uint32_t off = nb_field_offset(b, id, (uint32_t)(ins->imm >> 32), &fty);
    NirVal v = nb_pop(b);
    const NirLocal *lo;
    if (l >= b->fn->local_count) {
        fail(b, "invalid local field set");
        return;
    }
    lo = &b->s->locals[l];
    if (nb_type(b, id)->boxed) {
        NirVal box = read_local(b, l);
        NirMem m = nb_offset(nb_pointer(box.v[0], NS_ANY), off);
        nb_clobber_refs(b);
        nb_store_val(b, &m, &v);
    } else if (lo->kind == (uint8_t)LK_VARS) {
        NirVal agg = read_local(b, l);
        nb_insert(b, &agg, off, &v);
        write_local(b, l, &agg);
    } else {
        NirMem m = nb_offset(lo->at, off);
        nb_clobber_object(b, lo->at.obj);
        nb_store_val(b, &m, &v);
    }
}

/* ------------------------------------------------------------------ */
/* References, arrays, slices                                           */
/* ------------------------------------------------------------------ */

static NirMem deref(NirB *b, const NirVal *ref, TypeId *base) {
    if (ref->ty == TID_INVALID) {
        *base = ref->pointee;
    } else {
        *base = (size_t)ref->ty < b->mod->ntypes ? b->mod->types[ref->ty].base
                                                 : (TypeId)TID_VOID;
        if (is_ptr(b, ref->ty)) {
            nb_chk(b, XCC_JE, 8u, ref->v[0], 0, 0, (uint32_t)RT_TRAP_R0014);
        }
    }
    return nb_pointer(ref->v[0], NS_ANY);
}

static void lower_array(NirB *b, const BcInstr *ins) {
    TypeId id = (TypeId)ins->operand;
    const BcTypeDef *td = &b->mod->types[id];
    uint32_t size = nb_type(b, td->base)->size;
    bool store = ins->op == (uint8_t)BC_ARRAY_SET_LOCAL ||
                 ins->op == (uint8_t)BC_ARRAY_SET_LOCAL_NC;
    bool check = ins->op == (uint8_t)BC_ARRAY_GET ||
                 ins->op == (uint8_t)BC_ARRAY_SET_LOCAL;
    NirVal v;
    NVal index;
    NirMem m;
    memset(&v, 0, sizeof(v));
    if (store) {
        v = nb_pop(b);
    }
    index = pop1(b);
    if (check) {
        nb_chk(b, XCC_JAE, 8u, index, 0, td->array_len,
               (uint32_t)RT_TRAP_R0010);
    }
    if (store) {
        const NirLocal *lo;
        if ((uint32_t)ins->imm >= b->fn->local_count) {
            fail(b, "invalid local array set");
            return;
        }
        lo = &b->s->locals[(uint32_t)ins->imm];
        nb_clobber_object(b, lo->at.obj);
        m = nb_index(b, lo->at, index, size);
        nb_store_val(b, &m, &v);
        return;
    }
    v = nb_pop(b);
    if (!v.mem) {
        fail(b, "array value is not in memory");
        return;
    }
    m = nb_index(b, v.at, index, size);
    nb_push(b, nb_load_val(b, &m, td->base));
}

static NirMem slice_place(NirB *b, const NirVal *sl, NVal index) {
    TypeId elem = b->mod->types[sl->ty].base;
    nb_chk(b, XCC_JAE, 8u, index, sl->v[1], 0, (uint32_t)RT_TRAP_R0010);
    nb_chk(b, XCC_JE, 8u, sl->v[0], 0, 0, (uint32_t)RT_TRAP_R0010);
    return nb_index(b, nb_pointer(sl->v[0], NS_ANY), index,
                    nb_type(b, elem)->size);
}

static NirVal slice_val(TypeId ty, NVal ptr, NVal len) {
    NirVal r = nb_scalar(ty, ptr);
    r.v[1] = len;
    return r;
}

static void lower_slice_range(NirB *b) {
    NVal hi = pop1(b);
    NVal lo = pop1(b);
    NirVal sl = nb_pop(b);
    NVal bytes;
    NVal moved;
    uint32_t from;
    uint32_t yes;
    uint32_t join;
    nb_chk(b, XCC_JL, 8u, lo, 0, 0, (uint32_t)RT_TRAP_R0010);
    nb_chk(b, XCC_JL, 8u, hi, lo, 0, (uint32_t)RT_TRAP_R0010);
    nb_chk(b, XCC_JA, 8u, hi, sl.v[1], 0, (uint32_t)RT_TRAP_R0010);
    bytes = nb_ins(b, N_MUL, NT_I64, lo, 0,
                   nb_type(b, b->mod->types[sl.ty].base)->size);
    /* A null slice stays null. */
    yes = nb_block(b);
    join = nb_block(b);
    from = nb_block(b);
    nb_branch(b, XCC_JNE, 8u, sl.v[0], 0, 0, yes, from);
    b->s->cur = from;
    nb_jump(b, join);
    b->s->cur = yes;
    moved = nb_bin(b, N_ADD, NT_I64, sl.v[0], bytes);
    nb_jump(b, join);
    b->s->cur = join;
    moved = nb_phi2(b, NT_I64, yes, moved, from, nb_i64(b, 0));
    nb_push(b, slice_val(sl.ty, moved, nb_bin(b, N_SUB, NT_I64, hi, lo)));
}

static void lower_slice_new(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->operand;
    uint32_t n = (uint32_t)ins->imm;
    uint32_t size = nb_type(b, b->mod->types[ty].base)->size;
    NVal args[2];
    NirMem m;
    uint32_t i;
    args[0] = nb_i64(b, n);
    args[1] = nb_i64(b, size);
    /* The elements stay on the stack during the call. */
    m = nb_pointer(nb_rt(b, NRT_rt_slice_alloc, TID_U64, 2u, args), NS_ANY);
    if (n > b->s->sp) {
        fail(b, "operand stack underflow in native backend");
        return;
    }
    for (i = 0; i < n; i++) {
        NirMem at = nb_offset(m, (int64_t)i * size);
        NirVal v = b->s->st[b->s->sp - n + i];
        nb_store_val(b, &at, &v);
    }
    b->s->sp -= n;
    nb_push(b, slice_val(ty, m.a, nb_i64(b, n)));
}

static void lower_ptr_offset(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->operand;
    uint32_t size = nb_type(b, b->mod->types[ty].base)->size;
    NVal args[3];
    NVal n = pop1(b);
    NVal p = pop1(b);
    if (ins->op == (uint8_t)BC_PTR_SUB) {
        nb_chk(b, XCC_JE, 8u, n, nb_i64(b, INT64_MIN), 0,
               (uint32_t)RT_TRAP_R0002);
        n = nb_ins(b, N_NEG, NT_I64, n, 0, 0);
    }
    args[0] = p;
    args[1] = n;
    args[2] = nb_i64(b, size);
    push1(b, ty, nb_rt(b, NRT_rt_ptr_add, TID_U64, 3u, args));
}

/* ------------------------------------------------------------------ */
/* Strings                                                              */
/* ------------------------------------------------------------------ */

static NVal str_real_len(NirB *b, NVal len) {
    return nb_ins(b, N_AND, NT_I32, len, nb_i32(b, (int32_t)RT_STR_LEN_MASK), 0);
}

static NVal str_byte(NirB *b, const NirVal *s, NVal index) {
    NirMem m;
    NVal rlen = str_real_len(b, s->v[1]);
    nb_chk(b, XCC_JAE, 8u, index, nb_ins(b, N_ZEXT, NT_I64, rlen, 0, 0), 0,
           (uint32_t)RT_TRAP_R0011);
    nb_chk(b, XCC_JE, 8u, s->v[0], 0, 0, (uint32_t)RT_TRAP_R0011);
    m = nb_index(b, nb_pointer(s->v[0], NS_CONST), index, 1u);
    return nb_load(b, &m, NT_I32, 1u, 0);
}

/* Lengths differ often enough to compare them before calling. */
static NVal str_eq(NirB *b, const NirVal *x, const NirVal *y) {
    uint32_t same = nb_block(b);
    uint32_t differ = nb_block(b);
    uint32_t join = nb_block(b);
    uint32_t end;
    NVal args[4];
    NVal r;
    NVal xl = str_real_len(b, x->v[1]);
    NVal yl = str_real_len(b, y->v[1]);
    nb_branch(b, XCC_JE, 4u, xl, yl, 0, same, differ);
    b->s->cur = differ;
    nb_jump(b, join);
    b->s->cur = same;
    args[0] = x->v[0];
    args[1] = xl;
    args[2] = y->v[0];
    args[3] = yl;
    r = nb_rt(b, NRT_rt_str_eq, TID_BOOL, 4u, args);
    end = b->s->cur;
    nb_jump(b, join);
    b->s->cur = join;
    return nb_phi2(b, NT_I32, end, r, differ, nb_i32(b, 0));
}

/* Call a runtime function that returns a string through two pointers. */
static NirVal str_result(NirB *b, NirRt fn, uint32_t nargs, NVal *args) {
    NirMem m = nb_object(b, 16u, 8u);
    NirMem len = nb_offset(m, 8);
    args[nargs] = nb_address(b, &m);
    args[nargs + 1u] = nb_address(b, &len);
    nb_rt_void(b, fn, nargs + 2u, args);
    return nb_load_val(b, &m, TID_STR);
}

static void lower_str_from(NirB *b, const BcInstr *ins) {
    static const struct {
        TypeKind kind;
        NirRt from;
        NirRt fmt;
    } fns[] = {
        { TY_BOOL, NRT_rt_str_from_bool, NRT_rt_str_fmt_bool },
        { TY_I32, NRT_rt_str_from_i32, NRT_rt_str_fmt_i32 },
        { TY_I64, NRT_rt_str_from_i64, NRT_rt_str_fmt_i64 },
        { TY_U32, NRT_rt_str_from_u32, NRT_rt_str_fmt_u32 },
        { TY_U64, NRT_rt_str_from_u64, NRT_rt_str_fmt_u64 },
        { TY_F32, NRT_rt_str_from_f32, NRT_rt_str_fmt_f32 },
        { TY_F64, NRT_rt_str_from_f64, NRT_rt_str_fmt_f64 }
    };
    NirVal v = nb_pop(b);
    NVal args[6];
    uint32_t n = 0;
    size_t i;
    NirRt fn = NRT_rt_str_fmt_str;
    args[n++] = v.v[0];
    if (ins->operand == (uint32_t)TID_STR) {
        args[n++] = v.v[1];
        args[n++] = nb_i64(b, (int64_t)ins->imm);
    } else {
        for (i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
            if (fns[i].kind == kind_of(b, (TypeId)ins->operand)) {
                break;
            }
        }
        if (i == sizeof(fns) / sizeof(fns[0])) {
            fail(b, "invalid str_from source type");
            return;
        }
        fn = ins->imm != 0u ? fns[i].fmt : fns[i].from;
        if (ins->imm != 0u) {
            args[n++] = nb_i64(b, (int64_t)ins->imm);
        }
    }
    nb_push(b, str_result(b, fn, n, args));
}

static void lower_str_compare(NirB *b, const BcInstr *ins) {
    NirVal y = nb_pop(b);
    NirVal x = nb_pop(b);
    NVal args[4];
    XCond cc = ins->op == (uint8_t)BC_LT_STR   ? XCC_JL
               : ins->op == (uint8_t)BC_LE_STR ? XCC_JLE
               : ins->op == (uint8_t)BC_GT_STR ? XCC_JG
                                               : XCC_JGE;
    if (ins->op == (uint8_t)BC_EQ_STR || ins->op == (uint8_t)BC_NE_STR) {
        NVal r = str_eq(b, &x, &y);
        if (ins->op == (uint8_t)BC_NE_STR) {
            r = nb_ins(b, N_XOR, NT_I32, r, 0, 1);
        }
        push1(b, TID_BOOL, r);
        return;
    }
    args[0] = x.v[0];
    args[1] = x.v[1];
    args[2] = y.v[0];
    args[3] = y.v[1];
    push1(b, TID_BOOL,
          nb_cmp(b, cc, 4u, nb_rt(b, NRT_rt_str_cmp, TID_I32, 4u, args),
                 nb_i32(b, 0)));
}

/* ------------------------------------------------------------------ */
/* Globals and atomics                                                  */
/* ------------------------------------------------------------------ */

/* A sequentially consistent (or weaker, for stores) operation on [p + off]. */
static NVal atomic_ins(NirB *b, NirOp op, NirTy ty, NVal p, int64_t off,
                       uint32_t size, NVal expected, NVal value,
                       uint32_t order) {
    NVal v = nir_new_ins(b->f, op, ty);
    NirIns *in = &b->f->ins[v];
    in->a = p;
    in->b = expected;
    in->c = value;
    in->imm = off;
    in->size = (uint8_t)size;
    in->cc = (uint8_t)order;
    in->loc = b->s->loc;
    nb_clobber_refs(b);
    nir_append(b->f, b->s->cur, v);
    return v;
}

static NirTy int_of(NirTy ty) {
    return ty == NT_F32 ? NT_I32 : (ty == NT_F64 ? NT_I64 : ty);
}

static void lower_global(NirB *b, const BcInstr *ins) {
    bool store = ins->op == (uint8_t)BC_GLOBAL_STORE;
    const BcGlobal *g;
    const NirTypeInfo *ti;
    uint32_t sym;
    NirVal v;
    uint32_t k;
    if (ins->operand >= b->mod->nglobals) {
        fail(b, "invalid global");
        return;
    }
    g = &b->mod->globals[ins->operand];
    ti = nb_type(b, g->type);
    sym = b->f->m->global_syms[ins->operand];
    memset(&v, 0, sizeof(v));
    v.ty = g->type;
    if (store) {
        v = nb_pop(b);
    }
    if ((g->flags & BC_GLOBAL_TLS) != 0u) {
        for (k = 0; k < ti->nleaf; k++) {
            const NirLeaf *l = &ti->leaf[k];
            NVal x = store ? nb_canon(b, v.v[k]) : 0u;
            NVal i = nir_new_ins(b->f, store ? N_TLSSTORE : N_TLSLOAD,
                                 store ? NT_NONE : (NirTy)l->ty);
            NirIns *in = &b->f->ins[i];
            in->aux = sym;
            in->cc = (uint8_t)l->off;
            in->size = l->size;
            in->c = x;
            in->loc = b->s->loc;
            nir_append(b->f, b->s->cur, i);
            v.v[k] = store ? 0u : i;
        }
        if (ti->mem) {
            fail(b, "invalid thread-local global layout");
        }
    } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0u) {
        NVal p = nir_remat(b->f, N_SYM, NT_I64, sym, 0);
        NirTy ty = (NirTy)ti->leaf[0].ty;
        uint32_t size = ti->leaf[0].size;
        if (ti->mem || ti->nleaf != 1u) {
            fail(b, "invalid atomic global type");
            return;
        }
        if (store) {
            NVal x = nb_canon(b, v.v[0]);
            if (ty != int_of(ty)) {
                x = nb_ins(b, N_BITCAST, int_of(ty), x, 0, 0);
            }
            (void)atomic_ins(b, N_ASTORE, NT_NONE, p, 0, size, 0, x, 4u);
        } else {
            v.v[0] = atomic_ins(b, N_ALOAD, int_of(ty), p, 0, size, 0, 0, 4u);
            if (ty != int_of(ty)) {
                v.v[0] = nb_ins(b, N_BITCAST, ty, v.v[0], 0, 0);
            }
        }
    } else {
        NirMem m = nb_pointer(nir_remat(b->f, N_SYM, NT_I64, sym, 0), NS_ANY);
        nb_rt_void(b, NRT_rt_global_lock, 0, NULL);
        if (store) {
            nb_store_val(b, &m, &v);
        } else if (ti->mem) {
            NirMem tmp = nb_object(b, ti->size, ti->align);
            nb_copy(b, &tmp, &m, ti->size);
            v.mem = true;
            v.at = tmp;
        } else {
            v = nb_load_val(b, &m, g->type);
        }
        nb_rt_void(b, NRT_rt_global_unlock, 0, NULL);
    }
    if (!store) {
        nb_push(b, v);
    }
}

static void lower_atomic(NirB *b, BuiltinId bid, TypeId ty, uint32_t order) {
    const NirTypeInfo *ti = nb_type(b, ty);
    uint32_t bytes = ti->size;
    NirTy nt = (NirTy)ti->leaf[0].ty;
    int64_t off = bytes == 8u ? (int64_t)offsetof(RtAtomic, v64)
                              : (int64_t)offsetof(RtAtomic, v32);
    uint32_t size = bytes == 8u ? 8u : 4u;
    NVal x[4];
    NVal r = 0;
    bool load = bid == BI_ATOMIC_LOAD || bid == BI_ATOMIC_LOAD_ORD;
    bool stor = bid == BI_ATOMIC_STORE || bid == BI_ATOMIC_STORE_ORD;
    bool add = bid == BI_ATOMIC_ADD || bid == BI_ATOMIC_ADD_ORD;
    uint32_t n = load ? 1u : (stor || add ? 2u : 3u);
    bool valid = (load && (order == 0u || order == 1u || order == 4u)) ||
                 (stor && (order == 0u || order == 2u || order == 4u)) ||
                 (add && order <= 4u && bytes != 1u) ||
                 (!load && !stor && !add && order <= 4u);
    uint32_t i;
    TypeKind k = kind_of(b, ty);
    if (k != TY_BOOL && k != TY_I32 && k != TY_U32 && k != TY_I64 &&
        k != TY_U64) {
        fail(b, "invalid atomic payload type");
        return;
    }
    for (i = n; i > 0u; i--) {
        x[i - 1u] = pop1(b);
    }
    if (!valid) {
        /* The runtime reports the misuse. */
        NirRt fn = load ? NRT_rt_atomic_load_ord
                   : stor ? NRT_rt_atomic_store_ord
                   : add  ? NRT_rt_atomic_add_ord
                          : NRT_rt_atomic_cas_ord;
        x[n] = nb_i32(b, order);
        if (stor) {
            nb_rt_void(b, fn, n + 1u, x);
            return;
        }
        r = nb_rt(b, fn, TID_U64, n + 1u, x);
        if (bytes != 8u) {
            r = nb_ins(b, N_TRUNC, NT_I32, r, 0, 0);
        }
    } else {
        nb_chk(b, XCC_JE, 8u, x[0], 0, 0,
               load   ? NIR_TRAP_ATOMIC_LOAD
               : stor ? NIR_TRAP_ATOMIC_STORE
               : add  ? NIR_TRAP_ATOMIC_ADD
                      : NIR_TRAP_ATOMIC_CAS);
        if (load) {
            r = atomic_ins(b, N_ALOAD, nt, x[0], off, size, 0, 0, order);
        } else if (stor) {
            (void)atomic_ins(b, N_ASTORE, NT_NONE, x[0], off, size, 0, x[1],
                             order);
            return;
        } else if (add) {
            r = atomic_ins(b, N_AADD, nt, x[0], off, size, 0, x[1], order);
        } else {
            r = atomic_ins(b, N_ACAS, nt, x[0], off, size, x[1], x[2], order);
        }
    }
    if (bytes == 1u) {
        r = nb_cmp(b, XCC_JNE, 4u, nb_ins(b, N_ZEXT8, NT_I32, r, 0, 0),
                   nb_i32(b, 0));
    }
    push1(b, ty, r);
}

static void lower_ptr_atomic(NirB *b, BuiltinId bid) {
    uint32_t n = bid == BI_PTR_ATOMIC_LOAD  ? 1u
                 : bid == BI_PTR_ATOMIC_CAS ? 3u
                                            : 2u;
    NVal x[3];
    uint32_t i;
    for (i = n; i > 0u; i--) {
        x[i - 1u] = pop1(b);
    }
    nb_chk(b, XCC_JE, 8u, x[0], 0, 0, (uint32_t)RT_TRAP_R0014);
    switch (bid) {
    case BI_PTR_ATOMIC_LOAD:
        push1(b, TID_I64,
              atomic_ins(b, N_ALOAD, NT_I64, x[0], 0, 8u, 0, 0, 4u));
        break;
    case BI_PTR_ATOMIC_STORE:
        (void)atomic_ins(b, N_ASTORE, NT_NONE, x[0], 0, 8u, 0, x[1], 4u);
        break;
    case BI_PTR_ATOMIC_ADD:
        push1(b, TID_I64,
              atomic_ins(b, N_AADD, NT_I64, x[0], 0, 8u, 0, x[1], 4u));
        break;
    default:
        push1(b, TID_I64,
              atomic_ins(b, N_ACAS, NT_I64, x[0], 0, 8u, x[1], x[2], 4u));
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Builtins                                                             */
/* ------------------------------------------------------------------ */

/* Address of a copy of a value, for the runtime to read. */
static NVal by_address(NirB *b, const NirVal *v) {
    NirMem m = nb_in_memory(b, v, true);
    return nb_address(b, &m);
}

/* Builtins that are one runtime call with the operands passed as they are. */
typedef struct SimpleRt {
    uint8_t bid;
    uint8_t fn;
} SimpleRt;

static const SimpleRt simple_rt[] = {
    { BI_PRINT_I32, NRT_rt_print_i32 },
    { BI_PRINT_I64, NRT_rt_print_i64 },
    { BI_PRINT_U32, NRT_rt_print_u32 },
    { BI_PRINT_U64, NRT_rt_print_u64 },
    { BI_PRINT_F32, NRT_rt_print_f32 },
    { BI_PRINT_F64, NRT_rt_print_f64 },
    { BI_PRINT_STR, NRT_rt_print_str },
    { BI_PRINT_BOOL, NRT_rt_print_bool },
    { BI_PRINT_NL, NRT_rt_print_nl },
    { BI_CHAN_RECV, NRT_rt_chan_recv_bytes },
    { BI_CHAN_TRY_RECV, NRT_rt_chan_try_recv_bytes },
    { BI_CHAN_CLOSE, NRT_rt_chan_close },
    { BI_CHAN_IS_CLOSED, NRT_rt_chan_is_closed },
    { BI_MUTEX_LOCK, NRT_rt_mutex_lock },
    { BI_MUTEX_UNLOCK, NRT_rt_mutex_unlock },
    { BI_MUTEX_GET, NRT_rt_mutex_get },
    { BI_ATOMIC_WAIT, NRT_rt_atomic_wait },
    { BI_ATOMIC_WAKE_ONE, NRT_rt_atomic_wake_one },
    { BI_ATOMIC_WAKE_ALL, NRT_rt_atomic_wake_all },
    { BI_JOIN, NRT_rt_thread_join },
    { BI_AWAIT, NRT_rt_thread_join },
    { BI_DETACH, NRT_rt_thread_detach },
    { BI_TASK_CANCELLED, NRT_rt_task_cancelled },
    { BI_TASK_SLEEP_MS, NRT_rt_task_sleep_ms },
    { BI_TASK_SET_WORKERS, NRT_rt_task_set_workers },
    { BI_THREAD_YIELD, NRT_rt_thread_yield },
    { BI_CLOCK_NOW_MS, NRT_rt_clock_now_ms },
    { BI_TIMER_AFTER, NRT_rt_timer_after },
    { BI_TIMER_EXPIRED, NRT_rt_timer_expired },
    { BI_TIMER_REMAINING_MS, NRT_rt_timer_remaining_ms },
    { BI_TIMER_WAIT, NRT_rt_timer_wait },
    { BI_RAW_ALLOC, NRT_rt_raw_alloc },
    { BI_RAW_FREE, NRT_rt_raw_free },
    { BI_PTR_FROM_ADDR, NRT_rt_ptr_from_addr },
    { BI_THREAD_ALLOC_SETUP, NRT_rt_thread_allocator_enable },
    { BI_THREAD_ALLOC_RESET, NRT_rt_thread_allocator_reset },
    { BI_THREAD_ALLOC_ACTIVE, NRT_rt_thread_allocator_active },
    { BI_THREAD_ALLOC_COUNT, NRT_rt_thread_alloc_count },
    { BI_THREAD_ALLOC_BYTES, NRT_rt_thread_alloc_bytes },
    { BI_BUF_NEW, NRT_rt_buf_new },
    { BI_BUF_RESERVE, NRT_rt_buf_reserve },
    { BI_FS_WRITE_FILE, NRT_rt_fs_write_file },
    { BI_FS_EXISTS, NRT_rt_fs_exists },
    { BI_ARG_COUNT, NRT_rt_arg_count }
};

static bool lower_simple_builtin(NirB *b, BuiltinId bid, uint32_t np,
                                 TypeId ret) {
    NVal args[8];
    uint32_t n = 0;
    uint32_t i;
    uint32_t k;
    size_t e;
    const NirVal *ops;
    for (e = 0; e < sizeof(simple_rt) / sizeof(simple_rt[0]); e++) {
        if (simple_rt[e].bid == (uint8_t)bid) {
            break;
        }
    }
    if (e == sizeof(simple_rt) / sizeof(simple_rt[0])) {
        return false;
    }
    ops = pop_many(b, np);
    for (i = 0; i < np && b->f->err == NULL; i++) {
        const NirTypeInfo *ti =
            nb_type(b, ops[i].ty == TID_INVALID ? (TypeId)TID_U64 : ops[i].ty);
        if (ti->mem || n + ti->nleaf > 6u) {
            fail(b, "invalid builtin operand");
            return true;
        }
        for (k = 0; k < ti->nleaf; k++) {
            args[n++] = ops[i].v[k];
        }
    }
    if (ret == (TypeId)TID_VOID) {
        nb_rt_void(b, (NirRt)simple_rt[e].fn, n, args);
    } else {
        push1(b, ret, nb_rt(b, (NirRt)simple_rt[e].fn, ret, n, args));
    }
    return true;
}

static void lower_builtin(NirB *b, const BcInstr *ins) {
    BuiltinId bid = (BuiltinId)ins->operand;
    TypeId h = (TypeId)BC_BUILTIN_IMM_H(ins->imm);
    uint32_t aux = BC_BUILTIN_IMM_AUX(ins->imm);
    uint32_t np = 0;
    TypeId ret = TID_VOID;
    TypeId t;
    NVal args[8];
    NirVal x;
    NirVal y;
    if (!bc_builtin_shape(b->mod, ins->operand, ins->imm, &np, &ret) ||
        np > b->s->sp) {
        fail(b, "invalid builtin shape");
        return;
    }
    if (bid == BI_BUF_FREE) {
        args[0] = pop1(b);
        nb_rt_void(b, ins->imm != 0 ? NRT_rt_buf_release : NRT_rt_buf_free,
                   1u, args);
        return;
    }
    if (lower_simple_builtin(b, bid, np, ret)) {
        return;
    }
    t = bc_builtin_is_generic_shape(ins->operand) && bid != BI_ATOMIC_FENCE_ORD
            ? bc_handle_payload(b->mod, h)
            : (TypeId)TID_INVALID;
    switch (bid) {
    case BI_CHAN_CREATE:
        args[0] = pop1(b);
        args[1] = nb_i32(b, nb_type(b, t)->size);
        push1(b, ret, nb_rt(b, NRT_rt_chan_create_typed, ret, 2u, args));
        break;
    case BI_CHAN_SEND: case BI_CHAN_TRY_SEND:
        y = nb_pop(b);
        args[0] = pop1(b);
        args[1] = by_address(b, &y);
        push1(b, ret,
              nb_rt(b, bid == BI_CHAN_SEND ? NRT_rt_chan_send_bytes
                                           : NRT_rt_chan_try_send_bytes,
                    ret, 2u, args));
        break;
    case BI_MUTEX_CREATE:
        if (h == (TypeId)TID_MUTEX) {
            push1(b, ret, nb_rt(b, NRT_rt_mutex_create, ret, 0, NULL));
            break;
        }
        x = nb_pop(b);
        args[0] = nb_i64(b, nb_type(b, t)->size);
        args[1] = by_address(b, &x);
        push1(b, ret, nb_rt(b, NRT_rt_mutex_create_payload, ret, 2u, args));
        break;
    case BI_MUTEX_SWAP: {
        const NirTypeInfo *ti = nb_type(b, t);
        NirMem out;
        y = nb_pop(b);
        args[0] = pop1(b);
        args[1] = by_address(b, &y);
        out = nb_object(b, ti->size, ti->align);
        args[2] = nb_address(b, &out);
        nb_rt_void(b, NRT_rt_mutex_swap, 3u, args);
        nb_push(b, nb_load_val(b, &out, t));
        break;
    }
    case BI_ATOMIC_CREATE: {
        const NirTypeInfo *ti = nb_type(b, t);
        args[0] = pop1(b);
        if (ti->mem || ti->nleaf != 1u) {
            fail(b, "invalid atomic payload type");
            break;
        }
        args[1] = nb_i32(b, ti->size * 8);
        push1(b, ret, nb_rt(b, NRT_rt_atomic_create_typed, ret, 2u, args));
        break;
    }
    case BI_ATOMIC_LOAD: case BI_ATOMIC_STORE: case BI_ATOMIC_ADD:
    case BI_ATOMIC_CAS:
        lower_atomic(b, bid, t, 4u);
        break;
    case BI_ATOMIC_LOAD_ORD: case BI_ATOMIC_STORE_ORD: case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
        lower_atomic(b, bid, t, aux);
        break;
    case BI_ATOMIC_FENCE_ORD:
        args[0] = nb_i32(b, aux);
        nb_rt_void(b, NRT_rt_atomic_fence_ord, 1u, args);
        break;
    case BI_TASK_CANCEL: case BI_TASK_AWAIT_TIMEOUT: {
        /* The first operand is a reference to the thread handle. */
        NirMem m;
        if (bid == BI_TASK_AWAIT_TIMEOUT) {
            args[1] = pop1(b);
        }
        m = nb_pointer(pop1(b), NS_ANY);
        args[0] = nb_load(b, &m, NT_I64, 8u, 0);
        push1(b, ret,
              bid == BI_TASK_CANCEL
                  ? nb_rt(b, NRT_rt_task_cancel, ret, 1u, args)
                  : nb_rt(b, NRT_rt_task_await_timeout, ret, 2u, args));
        break;
    }
    case BI_PTR_ADDR:
        push1(b, ret, pop1(b));
        break;
    case BI_PTR_ATOMIC_LOAD: case BI_PTR_ATOMIC_STORE: case BI_PTR_ATOMIC_CAS:
    case BI_PTR_ATOMIC_ADD:
        lower_ptr_atomic(b, bid);
        break;
    case BI_STR_LEN:
        x = nb_pop(b);
        push1(b, ret, nb_ins(b, N_ZEXT, NT_I64, str_real_len(b, x.v[1]), 0, 0));
        break;
    case BI_SLICE_LEN:
        x = nb_pop(b);
        push1(b, ret, x.v[1]);
        break;
    case BI_STR_BYTE:
        args[0] = pop1(b);
        x = nb_pop(b);
        push1(b, ret, str_byte(b, &x, args[0]));
        break;
    case BI_STR_SLICE:
        args[3] = pop1(b);
        args[2] = pop1(b);
        x = nb_pop(b);
        args[0] = x.v[0];
        args[1] = x.v[1];
        nb_push(b, str_result(b, NRT_rt_str_slice, 4u, args));
        break;
    case BI_STR_CONCAT:
        y = nb_pop(b);
        x = nb_pop(b);
        args[0] = x.v[0];
        args[1] = x.v[1];
        args[2] = y.v[0];
        args[3] = y.v[1];
        nb_push(b, str_result(b, NRT_rt_str_concat, 4u, args));
        break;
    case BI_STR_EQ:
        y = nb_pop(b);
        x = nb_pop(b);
        push1(b, ret, str_eq(b, &x, &y));
        break;
    case BI_ASSERT:
        nb_chk(b, XCC_JE, 4u, pop1(b), 0, 0, (uint32_t)RT_TRAP_R0012);
        break;
    case BI_EPRINT_STR:
        x = nb_pop(b);
        args[0] = x.v[0];
        args[1] = nb_ins(b, N_ZEXT, NT_I64, str_real_len(b, x.v[1]), 0, 0);
        nb_rt_void(b, NRT_rt_write_stderr, 2u, args);
        break;
    case BI_EPRINT_NL:
        args[0] = nir_remat(b->f, N_SYM, NT_I64, b->f->m->nl_sym, 0);
        args[1] = nb_i32(b, 1);
        nb_rt_void(b, NRT_rt_write_stderr, 2u, args);
        break;
    case BI_FS_READ_FILE: {
        /* Store the contents through the reference only on success. */
        NirMem tmp = nb_object(b, 16u, 8u);
        NirMem len = nb_offset(tmp, 8);
        NirMem out;
        uint32_t yes = nb_block(b);
        uint32_t join = nb_block(b);
        NVal ok;
        out = nb_pointer(pop1(b), NS_ANY);
        x = nb_pop(b);
        args[0] = x.v[0];
        args[1] = x.v[1];
        args[2] = nb_address(b, &tmp);
        args[3] = nb_address(b, &len);
        ok = nb_rt(b, NRT_rt_fs_read_file, ret, 4u, args);
        nb_branch_bool(b, ok, yes, join);
        b->s->cur = yes;
        x = nb_load_val(b, &tmp, TID_STR);
        nb_store_val(b, &out, &x);
        nb_jump(b, join);
        b->s->cur = join;
        push1(b, ret, ok);
        break;
    }
    case BI_ARG_AT:
        args[0] = pop1(b);
        nb_push(b, str_result(b, NRT_rt_arg_at, 1u, args));
        break;
    default:
        fail(b, "unknown builtin in native backend");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Calls, closures, threads, exceptions                                 */
/* ------------------------------------------------------------------ */

static NirVal *take_args(NirB *b, uint32_t n) {
    const NirVal *src = pop_many(b, n);
    NirVal *args = (NirVal *)malloc(((size_t)n + 1u) * sizeof(NirVal));
    if (args == NULL) {
        fail(b, "out of memory in native code generation");
        return NULL;
    }
    if (n > 0u && b->f->err == NULL) {
        memcpy(args, src, (size_t)n * sizeof(NirVal));
    }
    return args;
}

static void push_result(NirB *b, TypeId ret, NirVal r) {
    if (ret == (TypeId)TID_VOID) {
        return;
    }
    if (b->s->skip_next) {
        return; /* already in its local */
    }
    nb_push(b, r);
}

static void lower_call(NirB *b, const BcInstr *ins) {
    const BcFunction *callee = &b->mod->funcs[ins->operand];
    NirVal *args = take_args(b, callee->nparams);
    if (args != NULL && b->f->err == NULL) {
        NirVal r = nb_call(b, ins->operand, args, callee->nparams);
        push_result(b, callee->ret_type, r);
    }
    free(args);
}

static void lower_call_indirect(NirB *b, const BcInstr *ins) {
    const BcTypeDef *ftd;
    NirVal *args;
    if (kind_of(b, (TypeId)ins->operand) != TY_FN_PTR) {
        fail(b, "invalid indirect call type");
        return;
    }
    ftd = &b->mod->types[ins->operand];
    args = take_args(b, ftd->nfields);
    if (args != NULL && b->f->err == NULL) {
        NVal target = pop1(b);
        nb_chk(b, XCC_JE, 8u, target, 0, 0, (uint32_t)RT_TRAP_R0014);
        push_result(b, (TypeId)ftd->base,
                    nb_call_c(b, NCK_REG, 0, target, true, (TypeId)ftd->base,
                              ftd->field_types, args, ftd->nfields));
    }
    free(args);
}

static NVal label_address(NirB *b, uint32_t label) {
    return nir_remat(b->f, N_LABEL, NT_I64, label, 0);
}

static void lower_make_closure(NirB *b, const BcInstr *ins) {
    TypeId ft = BC_CLOSURE_IMM_TYPE(ins->imm);
    uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
    const BcFunction *callee = &b->mod->funcs[ins->operand];
    uint32_t nexp = b->mod->types[ft].nfields;
    uint32_t off = 0;
    uint32_t i;
    NVal env = nb_i64(b, 0);
    if (nexp + ncap > callee->local_count || ncap > b->s->sp) {
        fail(b, "invalid closure creation");
        return;
    }
    if (ncap > 0u) {
        uint32_t align = 1u;
        NVal size;
        NirMem m;
        for (i = 0; i < ncap; i++) {
            const NirTypeInfo *ti = nb_type(b, callee->local_types[nexp + i]);
            off = (off + ti->align - 1u) / ti->align * ti->align + ti->size;
            align = ti->align > align ? ti->align : align;
        }
        off = (off + align - 1u) / align * align;
        size = nb_i64(b, off == 0u ? 1 : off);
        /* The captures stay on the stack during the call. */
        env = nb_rt(b, NRT_rt_box_alloc, TID_U64, 1u, &size);
        m = nb_pointer(env, NS_ANY);
        off = 0;
        for (i = 0; i < ncap; i++) {
            const NirTypeInfo *ti = nb_type(b, callee->local_types[nexp + i]);
            NirVal v = b->s->st[b->s->sp - ncap + i];
            NirMem at;
            off = (off + ti->align - 1u) / ti->align * ti->align;
            at = nb_offset(m, off);
            nb_store_val(b, &at, &v);
            off += ti->size;
        }
        b->s->sp -= ncap;
    }
    nb_push(b, slice_val(ft, label_address(
                                 b, b->f->m->closure_labels[ins->operand]),
                         env));
}

static void lower_call_fn(NirB *b, const BcInstr *ins) {
    const BcTypeDef *ftd;
    NirVal fnv;
    NirVal *args;
    NirMem list;
    NirMem ret;
    NVal a[3];
    TypeId types[3] = { TID_U64, TID_U64, TID_U64 };
    NirVal av[3];
    uint32_t i;
    if (kind_of(b, (TypeId)ins->operand) != TY_FN) {
        fail(b, "invalid function call value type");
        return;
    }
    ftd = &b->mod->types[ins->operand];
    fnv = nb_pop(b);
    args = take_args(b, ftd->nfields);
    if (args == NULL || b->f->err != NULL) {
        free(args);
        return;
    }
    nb_chk(b, XCC_JE, 8u, fnv.v[0], 0, 0, (uint32_t)RT_TRAP_R0014);
    a[0] = fnv.v[1];
    a[1] = nb_i64(b, 0);
    a[2] = nb_i64(b, 0);
    if (ftd->nfields > 0u) {
        list = nb_object(b, ftd->nfields * 8u, 8u);
        for (i = 0; i < ftd->nfields; i++) {
            nb_store(b, &list, by_address(b, &args[i]), 8u, (int64_t)i * 8);
        }
        a[1] = nb_address(b, &list);
    }
    memset(&ret, 0, sizeof(ret));
    if (ftd->base != (TypeId)TID_VOID) {
        const NirTypeInfo *ri = nb_type(b, (TypeId)ftd->base);
        ret = nb_object(b, ri->size, ri->align);
        a[2] = nb_address(b, &ret);
    }
    for (i = 0; i < 3u; i++) {
        av[i] = nb_scalar(TID_U64, a[i]);
    }
    (void)nb_call_c(b, NCK_REG, 0, fnv.v[0], false, TID_VOID, types, av, 3u);
    if (ftd->base != (TypeId)TID_VOID) {
        nb_push(b, nb_load_val(b, &ret, (TypeId)ftd->base));
    }
    free(args);
}

static void lower_spawn(NirB *b, const BcInstr *ins) {
    const BcFunction *callee = &b->mod->funcs[ins->operand];
    uint32_t n = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
    bool is_async = (ins->imm & BC_SPAWN_ASYNC_FLAG) != 0u;
    const NirModule *m = b->f->m;
    uint32_t off = 0;
    uint32_t align = 1u;
    uint32_t i;
    NVal a[2];
    NirMem block;
    if (n > callee->nparams || n > b->s->sp) {
        fail(b, "invalid spawn argument count");
        return;
    }
    for (i = 0; i < callee->nparams; i++) {
        const NirTypeInfo *ti = nb_type(b, callee->local_types[i]);
        off = (off + ti->align - 1u) / ti->align * ti->align + ti->size;
        align = ti->align > align ? ti->align : align;
    }
    off = (off + align - 1u) / align * align;
    a[0] = nb_i64(b, off == 0u ? 1 : off);
    a[1] = nb_rt(b, NRT_rt_alloc_checked, TID_U64, 1u, a);
    block = nb_pointer(a[1], NS_ANY);
    off = 0;
    for (i = 0; i < n; i++) {
        const NirTypeInfo *ti = nb_type(b, callee->local_types[i]);
        NirVal v = b->s->st[b->s->sp - n + i];
        NirMem at;
        off = (off + ti->align - 1u) / ti->align * ti->align;
        at = nb_offset(block, off);
        nb_store_val(b, &at, &v);
        off += ti->size;
    }
    b->s->sp -= n;
    if (m->tramp_labels[ins->operand] == UINT32_MAX) {
        m->tramp_labels[ins->operand] = x64_new_label(m->as);
    }
    a[0] = label_address(b, m->tramp_labels[ins->operand]);
    push1(b, TID_THREAD,
          nb_rt(b, is_async ? NRT_rt_task_spawn : NRT_rt_thread_spawn,
                TID_THREAD, 2u, a));
}

static void lower_select_arm(NirB *b, const BcInstr *ins) {
    NVal a[2];
    switch (ins->operand) {
    case 0u:
        a[1] = pop1(b);
        a[0] = pop1(b);
        nb_rt_void(b, NRT_rt_select_add_recv, 2u, a);
        break;
    case 1u: {
        /* The value must stay in place until the select runs. */
        NirVal v = nb_pop(b);
        const NirTypeInfo *ti = nb_type(b, v.ty);
        NirMem m = nb_object(b, ti->size, ti->align);
        b->f->objs[m.obj].escapes = true;
        m.space = (uint8_t)NS_ANY;
        nb_store_val(b, &m, &v);
        a[0] = pop1(b);
        a[1] = nb_address(b, &m);
        nb_rt_void(b, NRT_rt_select_add_send, 2u, a);
        break;
    }
    case 2u:
        a[0] = pop1(b);
        nb_rt_void(b, NRT_rt_select_add_closed, 1u, a);
        break;
    case 3u:
        nb_rt_void(b, NRT_rt_select_add_default, 0, NULL);
        break;
    default:
        fail(b, "invalid select arm");
        break;
    }
}

/* An exception is an enum whose variant 0 carries a string and whose other
 * variants carry an i64. */
static void lower_throw(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->operand;
    NirVal v = nb_pop(b);
    uint32_t off0 = 0;
    uint32_t off1 = 0;
    NirMem m;
    NVal tag;
    NVal a[3];
    uint32_t str = nb_block(b);
    uint32_t num = nb_block(b);
    uint32_t join = nb_block(b);
    if (!layout_enum_variant(b->mod, ty, 0, &off0, NULL) ||
        !layout_enum_variant(b->mod, ty, 1, &off1, NULL)) {
        fail(b, "invalid exception enum type");
        return;
    }
    m = nb_in_memory(b, &v, false);
    tag = nb_load(b, &m, NT_I32, 4u, 0);
    nb_branch(b, XCC_JE, 4u, tag, 0, 0, str, num);
    b->s->cur = str;
    a[0] = nb_i32(b, 0);
    a[1] = nb_load(b, &m, NT_I64, 8u, off0);
    a[2] = nb_load(b, &m, NT_I32, 4u, (int64_t)off0 + 8);
    nb_rt_void(b, NRT_rt_exc_throw_str, 3u, a);
    nb_jump(b, join);
    b->s->cur = num;
    a[0] = tag;
    a[1] = nb_load(b, &m, NT_I64, 8u, off1);
    nb_rt_void(b, NRT_rt_exc_throw_i64, 2u, a);
    nb_jump(b, join);
    b->s->cur = join;
}

static void lower_exc_take(NirB *b, const BcInstr *ins) {
    TypeId ty = (TypeId)ins->imm;
    const NirTypeInfo *ti = nb_type(b, ty);
    uint32_t off0 = 0;
    uint32_t off1 = 0;
    NirMem ex = nb_object(b, (uint32_t)sizeof(RtException), 8u);
    NirMem tmp = nb_object(b, ti->size < 24u ? 24u : ti->size, ti->align);
    NirVal v;
    NVal tag;
    uint32_t str = nb_block(b);
    uint32_t num = nb_block(b);
    uint32_t join = nb_block(b);
    if (ins->operand >= b->fn->local_count ||
        !layout_enum_variant(b->mod, ty, 0, &off0, NULL) ||
        !layout_enum_variant(b->mod, ty, 1, &off1, NULL)) {
        fail(b, "invalid exception take");
        return;
    }
    nb_rt_struct(b, NRT_rt_exc_take, nb_address(b, &ex));
    nb_zero(b, &tmp, ti->size);
    tag = nb_load(b, &ex, NT_I32, 4u, (int64_t)offsetof(RtException, tag));
    nb_store(b, &tmp, tag, 4u, 0);
    nb_branch(b, XCC_JE, 4u, tag, 0, 0, str, num);
    b->s->cur = str;
    nb_store(b, &tmp,
             nb_load(b, &ex, NT_I64, 8u, (int64_t)offsetof(RtException, str)),
             8u, off0);
    nb_store(b, &tmp,
             nb_load(b, &ex, NT_I32, 4u,
                     (int64_t)offsetof(RtException, str_len)),
             4u, (int64_t)off0 + 8);
    nb_jump(b, join);
    b->s->cur = num;
    nb_store(b, &tmp,
             nb_load(b, &ex, NT_I64, 8u, (int64_t)offsetof(RtException, i64)),
             8u, off1);
    nb_jump(b, join);
    b->s->cur = join;
    v = nb_load_val(b, &tmp, ty);
    write_local(b, ins->operand, &v);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                             */
/* ------------------------------------------------------------------ */

static void lower_contract(NirB *b, const BcInstr *ins) {
    RtTrap trap;
    switch ((ContractKind)ins->operand) {
    case CONTRACT_REQUIRES: trap = RT_TRAP_R0006; break;
    case CONTRACT_ENSURES: trap = RT_TRAP_R0007; break;
    case CONTRACT_INVARIANT: trap = RT_TRAP_R0008; break;
    case CONTRACT_DECREASES: trap = RT_TRAP_R0009; break;
    default:
        fail(b, "invalid contract kind");
        return;
    }
    nb_chk(b, XCC_JE, 4u, pop1(b), 0, 0, (uint32_t)trap);
}

void nir_lower_op(NirB *b, const BcInstr *ins) {
    BcOp op = (BcOp)ins->op;
    ArOp ar;
    TypeId ty = TID_VOID;
    if (lower_slot_op(b, ins)) {
        return;
    }
    if (arith_op(op, &ar)) {
        lower_arith(b, ins, &ar);
        return;
    }
    switch (op) {
    case BC_NOP:
        break;
    case BC_PUSH_I32: push1(b, TID_I32, nb_i32(b, (int64_t)ins->imm)); break;
    case BC_PUSH_U32: push1(b, TID_U32, nb_i32(b, (int64_t)ins->imm)); break;
    case BC_PUSH_I64: push1(b, TID_I64, nb_i64(b, (int64_t)ins->imm)); break;
    case BC_PUSH_U64: push1(b, TID_U64, nb_i64(b, (int64_t)ins->imm)); break;
    case BC_PUSH_F32:
        push1(b, TID_F32, nir_const(b->f, NT_F32, (int64_t)ins->imm));
        break;
    case BC_PUSH_F64:
        push1(b, TID_F64, nir_const(b->f, NT_F64, (int64_t)ins->imm));
        break;
    case BC_PUSH_BOOL:
        push1(b, TID_BOOL, nb_i32(b, ins->imm != 0u ? 1 : 0));
        break;
    case BC_PUSH_STR:
        if (ins->operand >= b->mod->nstrings) {
            fail(b, "invalid string operand");
            break;
        }
        nb_push(b, slice_val(TID_STR,
                             nir_remat(b->f, N_SYM, NT_I64,
                                       b->f->m->str_syms[ins->operand], 0),
                             nb_i32(b, b->mod->strings[ins->operand].len)));
        break;
    case BC_LOAD:
        if (ins->operand < b->fn->local_count) {
            nb_push(b, read_local(b, ins->operand));
        } else {
            fail(b, "invalid local");
        }
        break;
    case BC_STORE: {
        NirVal v = nb_pop(b);
        if (ins->operand < b->fn->local_count) {
            write_local(b, ins->operand, &v);
        } else {
            fail(b, "invalid local");
        }
        break;
    }
    case BC_POP: (void)nb_pop(b); break;
    case BC_GLOBAL_LOAD: case BC_GLOBAL_STORE:
        lower_global(b, ins);
        break;
    case BC_MAKE_GLOBAL_REF: {
        NirVal r;
        const BcGlobal *g;
        if (ins->operand >= b->mod->nglobals) {
            fail(b, "invalid global reference");
            break;
        }
        g = &b->mod->globals[ins->operand];
        if ((g->flags & BC_GLOBAL_TLS) != 0u) {
            NVal v = nir_new_ins(b->f, N_TLSADDR, NT_I64);
            b->f->ins[v].aux = b->f->m->global_syms[ins->operand];
            b->f->ins[v].loc = b->s->loc;
            nir_append(b->f, b->s->cur, v);
            r = nb_scalar(TID_INVALID, v);
        } else {
            r = nb_scalar(TID_INVALID,
                          nir_remat(b->f, N_SYM, NT_I64,
                                    b->f->m->global_syms[ins->operand], 0));
        }
        r.pointee = g->type;
        nb_push(b, r);
        break;
    }
    case BC_MAKE_REF: {
        NirVal r;
        if (ins->operand >= b->fn->local_count) {
            fail(b, "invalid local reference");
            break;
        }
        r = nb_scalar(TID_INVALID, b->s->locals[ins->operand].at.a);
        r.pointee = b->fn->local_types[ins->operand];
        nb_push(b, r);
        break;
    }
    case BC_NEG_I32: case BC_NEG_I64: {
        bool nocheck = (ins->operand & BC_OPF_NOCHECK) != 0u;
        NirTy nt = op == BC_NEG_I32 ? NT_I32 : NT_I64;
        NVal v = pop1(b);
        int64_t k;
        if (nir_is_const(b->f, v, &k) &&
            k != (nt == NT_I32 ? (int64_t)INT32_MIN : INT64_MIN)) {
            nocheck = true;
        }
        push1(b, op == BC_NEG_I32 ? TID_I32 : TID_I64,
              nb_ins(b, nocheck ? N_NEG : N_NEGO, nt, v, 0, 0));
        break;
    }
    case BC_NEG_F32: case BC_NEG_F64: {
        /* Only the sign bit changes, so a NaN must be canonical before. */
        NVal v = nb_canon(b, pop1(b));
        push1(b, op == BC_NEG_F32 ? TID_F32 : TID_F64,
              nb_ins(b, N_FNEG, op == BC_NEG_F32 ? NT_F32 : NT_F64, v, 0, 0));
        break;
    }
    case BC_NOT_BOOL:
        push1(b, TID_BOOL, nb_ins(b, N_XOR, NT_I32, pop1(b), 0, 1));
        break;
    case BC_BITNOT_I32: case BC_BITNOT_U32: case BC_BITNOT_I64:
    case BC_BITNOT_U64: {
        NirVal v = nb_pop(b);
        push1(b, v.ty,
              nb_ins(b, N_NOT,
                     op == BC_BITNOT_I32 || op == BC_BITNOT_U32 ? NT_I32
                                                                : NT_I64,
                     v.v[0], 0, 0));
        break;
    }
    case BC_EQ_BOOL: case BC_NE_BOOL: {
        NVal y = pop1(b);
        NVal x = pop1(b);
        push1(b, TID_BOOL,
              nb_cmp(b, op == BC_EQ_BOOL ? XCC_JE : XCC_JNE, 4u, x, y));
        break;
    }
    case BC_CAST: lower_cast(b, ins); break;
    case BC_CALL:
        if (ins->operand >= b->mod->nfuncs) {
            fail(b, "invalid call target");
            break;
        }
        lower_call(b, ins);
        break;
    case BC_CALL_BUILTIN: lower_builtin(b, ins); break;
    case BC_PUSH_FN: {
        const NirModule *m = b->f->m;
        const BcFunction *fn;
        if (ins->operand >= b->mod->nfuncs) {
            fail(b, "invalid function reference");
            break;
        }
        fn = &b->mod->funcs[ins->operand];
        push1(b, (TypeId)ins->imm,
              (fn->flags & BC_FUNC_EXTERN) != 0u
                  ? nir_remat(b->f, N_SYM, NT_I64,
                              nb_extern_sym(b, ins->operand), 0)
                  : label_address(b, m->func_labels[ins->operand]));
        break;
    }
    case BC_CALL_INDIRECT: lower_call_indirect(b, ins); break;
    case BC_MAKE_CLOSURE: lower_make_closure(b, ins); break;
    case BC_CALL_FN: lower_call_fn(b, ins); break;
    case BC_CONTRACT_CHECK: lower_contract(b, ins); break;
    case BC_STRUCT_NEW: case BC_ENUM_NEW: case BC_ARRAY_NEW:
        lower_aggregate(b, ins);
        break;
    case BC_FIELD_GET: {
        uint32_t off = nb_field_offset(b, (TypeId)ins->operand,
                                       (uint32_t)ins->imm, &ty);
        NirVal v = nb_pop(b);
        push_member(b, &v, (TypeId)ins->operand, off, ty);
        break;
    }
    case BC_ENUM_PAYLOAD: {
        uint32_t off = nb_payload_offset(b, (TypeId)ins->operand,
                                         (uint32_t)(ins->imm & UINT32_MAX),
                                         (uint32_t)(ins->imm >> 32), &ty);
        NirVal v = nb_pop(b);
        push_member(b, &v, (TypeId)ins->operand, off, ty);
        break;
    }
    case BC_ENUM_TAG: lower_enum_tag(b, ins); break;
    case BC_FIELD_SET: {
        /* Changes the operand copy, which only matters for a boxed one. */
        uint32_t off = nb_field_offset(b, (TypeId)ins->operand,
                                       (uint32_t)ins->imm, &ty);
        NirVal v = nb_pop(b);
        NirVal agg = nb_pop(b);
        if (nb_type(b, (TypeId)ins->operand)->boxed) {
            NirMem m = nb_offset(nb_pointer(agg.v[0], NS_ANY), off);
            nb_clobber_refs(b);
            nb_store_val(b, &m, &v);
        }
        break;
    }
    case BC_FIELD_SET_LOCAL: lower_field_set_local(b, ins); break;
    case BC_FIELD_SET_REF: {
        uint32_t off = nb_field_offset(b, (TypeId)ins->operand,
                                       (uint32_t)ins->imm, &ty);
        NirVal v = nb_pop(b);
        NVal p = pop1(b);
        NirMem m = nb_pointer(p, NS_ANY);
        if (nb_type(b, (TypeId)ins->operand)->boxed) {
            m = nb_pointer(nb_load(b, &m, NT_I64, 8u, 0), NS_ANY);
        }
        m.off = off;
        nb_clobber_refs(b);
        nb_store_val(b, &m, &v);
        break;
    }
    case BC_DEREF_LOAD: {
        NirVal ref = nb_pop(b);
        NirMem m = deref(b, &ref, &ty);
        nb_push(b, nb_load_val(b, &m, ty));
        break;
    }
    case BC_DEREF_STORE: {
        NirVal v = nb_pop(b);
        NirVal ref = nb_pop(b);
        NirMem m = deref(b, &ref, &ty);
        nb_clobber_refs(b);
        nb_store_val(b, &m, &v);
        break;
    }
    case BC_EQ_STR: case BC_NE_STR: case BC_LT_STR: case BC_LE_STR:
    case BC_GT_STR: case BC_GE_STR:
        lower_str_compare(b, ins);
        break;
    case BC_STR_GET: {
        NVal index = pop1(b);
        NirVal s = nb_pop(b);
        push1(b, TID_I32, str_byte(b, &s, index));
        break;
    }
    case BC_STR_FROM: lower_str_from(b, ins); break;
    case BC_ARRAY_GET: case BC_ARRAY_GET_NC: case BC_ARRAY_SET_LOCAL:
    case BC_ARRAY_SET_LOCAL_NC:
        lower_array(b, ins);
        break;
    case BC_MAKE_SLICE: {
        uint32_t l = (uint32_t)ins->imm;
        if (l >= b->fn->local_count) {
            fail(b, "invalid slice creation");
            break;
        }
        nb_push(b, slice_val((TypeId)ins->operand, b->s->locals[l].at.a,
                             nb_i64(b, b->mod->types[b->fn->local_types[l]]
                                           .array_len)));
        break;
    }
    case BC_SLICE_NEW: lower_slice_new(b, ins); break;
    case BC_SLICE_GET: {
        NVal index = pop1(b);
        NirVal sl = nb_pop(b);
        NirMem m = slice_place(b, &sl, index);
        nb_push(b, nb_load_val(b, &m, b->mod->types[sl.ty].base));
        break;
    }
    case BC_SLICE_SET: {
        NirVal v = nb_pop(b);
        NVal index = pop1(b);
        NirVal sl = nb_pop(b);
        NirMem m = slice_place(b, &sl, index);
        nb_clobber_refs(b);
        nb_store_val(b, &m, &v);
        break;
    }
    case BC_SLICE_RANGE: lower_slice_range(b); break;
    case BC_SLICE_LEN: {
        NirVal sl = nb_pop(b);
        push1(b, TID_I64, sl.v[1]);
        break;
    }
    case BC_PTR_NULL: push1(b, (TypeId)ins->operand, nb_i64(b, 0)); break;
    case BC_PTR_ADD: case BC_PTR_SUB: lower_ptr_offset(b, ins); break;
    case BC_SPAWN: lower_spawn(b, ins); break;
    case BC_SCOPE_ENTER: nb_rt_void(b, NRT_rt_scope_enter, 0, NULL); break;
    case BC_SCOPE_EXIT: nb_rt_void(b, NRT_rt_scope_exit, 0, NULL); break;
    case BC_SCOPE_TRACK:
        if (b->s->sp > 0u) {
            NVal h = b->s->st[b->s->sp - 1u].v[0];
            nb_rt_void(b, NRT_rt_scope_track, 1u, &h);
        }
        break;
    case BC_SELECT_BEGIN: nb_rt_void(b, NRT_rt_select_begin, 0, NULL); break;
    case BC_SELECT_ARM: lower_select_arm(b, ins); break;
    case BC_SELECT_RUN:
        push1(b, TID_I64, nb_rt(b, NRT_rt_select_run, TID_I64, 0, NULL));
        break;
    case BC_THROW: lower_throw(b, ins); break;
    case BC_EXC_TAKE: lower_exc_take(b, ins); break;
    case BC_ZERO: nb_push(b, nb_zero_val(b, (TypeId)ins->operand)); break;
    case BC_BOX_FREE: {
        NVal p = pop1(b);
        nb_rt_void(b, NRT_rt_box_free, 1u, &p);
        break;
    }
    case BC_BOX_NONNULL: {
        NVal p = pop1(b);
        push1(b, TID_BOOL, nb_cmp(b, XCC_JNE, 8u, p, 0));
        break;
    }
    case BC_STR_RETAIN: {
        NirVal s = nb_pop(b);
        NVal args[2] = { s.v[0], s.v[1] };
        nb_rt_void(b, NRT_rt_str_retain, 2u, args);
        nb_push(b, s);
        break;
    }
    case BC_STR_RELEASE: {
        NirVal s = nb_pop(b);
        NVal args[2] = { s.v[0], s.v[1] };
        nb_rt_void(b, NRT_rt_str_release, 2u, args);
        break;
    }
    default:
        fail(b, "unsupported opcode in native backend");
        break;
    }
}
