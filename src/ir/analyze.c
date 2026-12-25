#include "ir/analyze.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"
#include "ir/builtins.h"
#include "sema/sema.h"

/* Bounds for bounded compile-time analysis. Functions larger than these get
 * no proof facts (and therefore keep all runtime checks). */
#define ANALYZE_MAX_STATE_VALUES 2000000u
#define ANALYZE_MAX_STACK 64u
#define ANALYZE_MAX_LOCALS 128u
#define ANALYZE_MAX_ITERS 512u

typedef enum ArgKind {
    AK_NONE = 0,
    AK_I32,
    AK_I64,
    AK_U32,
    AK_U64
} ArgKind;

typedef struct Interval {
    uint64_t lo;
    uint64_t hi;
} Interval;

#define ANALYZE_MAX_COND_BOUNDS 8u

typedef struct CondBound {
    uint32_t slot;
    uint32_t ver;
    Interval iv;
} CondBound;

typedef struct Val {
    TypeId type;
    Interval iv;
    bool has_origin;
    uint32_t origin_slot;
    uint32_t origin_ver;
    bool has_bool_const;
    bool bool_const;
    bool has_cmp;
    BcOp cmp_op;
    Interval cmp_lhs_iv;
    Interval cmp_rhs_iv;
    bool cmp_lhs_origin;
    uint32_t cmp_lhs_slot;
    uint32_t cmp_lhs_ver;
    bool cmp_rhs_origin;
    uint32_t cmp_rhs_slot;
    uint32_t cmp_rhs_ver;
    CondBound true_bounds[ANALYZE_MAX_COND_BOUNDS];
    uint8_t ntrue;
    CondBound false_bounds[ANALYZE_MAX_COND_BOUNDS];
    uint8_t nfalse;
} Val;

typedef struct Work {
    Interval *locs;
    uint32_t *vers;
    Val *stack;
    uint32_t sp;
} Work;

typedef struct Analyzer {
    const BcModule *mod;
    const BcFunction *fn;
    uint32_t nloc;
    uint32_t maxd;
    uint32_t npc;
    bool *escaped;
    uint8_t *flags;
    Interval *locs;      /* [npc * nloc] */
    uint32_t *vers;      /* [npc * nloc] */
    Val *stack;          /* [npc * maxd] */
    uint32_t *sp;        /* [npc] */
    uint8_t *visited;    /* [npc] */
    uint8_t *in_queue;   /* [npc] */
    uint32_t *queue;     /* [npc] */
    uint32_t *visits;    /* [npc] */
    uint32_t qhead;
    uint32_t qtail;
    uint32_t qcount;
    uint32_t iters;
} Analyzer;

static int64_t s_of(uint64_t u) {
    int64_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static uint64_t u_of(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static ArgKind kind_of_int_type(TypeId t) {
    if (t == (TypeId)TID_I32) return AK_I32;
    if (t == (TypeId)TID_I64) return AK_I64;
    if (t == (TypeId)TID_U32) return AK_U32;
    if (t == (TypeId)TID_U64) return AK_U64;
    return AK_NONE;
}

static TypeId type_of_kind(ArgKind k) {
    switch (k) {
    case AK_I32: return (TypeId)TID_I32;
    case AK_I64: return (TypeId)TID_I64;
    case AK_U32: return (TypeId)TID_U32;
    case AK_U64: return (TypeId)TID_U64;
    default: return (TypeId)TID_VOID;
    }
}

static bool kind_is_signed(ArgKind k) {
    return k == AK_I32 || k == AK_I64;
}

static int64_t kind_smin(ArgKind k) {
    return k == AK_I32 ? (int64_t)INT32_MIN : (int64_t)INT64_MIN;
}

static int64_t kind_smax(ArgKind k) {
    return k == AK_I32 ? (int64_t)INT32_MAX : (int64_t)INT64_MAX;
}

static uint64_t kind_umax(ArgKind k) {
    return k == AK_U32 ? (uint64_t)UINT32_MAX : UINT64_MAX;
}

static Interval iv_full(ArgKind k) {
    Interval r;
    if (kind_is_signed(k)) {
        r.lo = u_of(kind_smin(k));
        r.hi = u_of(kind_smax(k));
    } else {
        r.lo = 0u;
        r.hi = kind_umax(k);
    }
    return r;
}

static Interval iv_const_i(int64_t v) {
    Interval r;
    r.lo = u_of(v);
    r.hi = u_of(v);
    return r;
}

static Interval iv_const_u(uint64_t v) {
    Interval r;
    r.lo = v;
    r.hi = v;
    return r;
}

static bool iv_empty(Interval iv, ArgKind k) {
    if (kind_is_signed(k)) {
        return s_of(iv.lo) > s_of(iv.hi);
    }
    return iv.lo > iv.hi;
}

static int64_t iv_slo(Interval iv) {
    return s_of(iv.lo);
}

static int64_t iv_shi(Interval iv) {
    return s_of(iv.hi);
}

static Interval iv_join(Interval a, Interval b, ArgKind k) {
    Interval r;
    if (kind_is_signed(k)) {
        int64_t alo = iv_slo(a);
        int64_t blo = iv_slo(b);
        int64_t ahi = iv_shi(a);
        int64_t bhi = iv_shi(b);
        r.lo = u_of(alo < blo ? alo : blo);
        r.hi = u_of(ahi > bhi ? ahi : bhi);
    } else {
        r.lo = a.lo < b.lo ? a.lo : b.lo;
        r.hi = a.hi > b.hi ? a.hi : b.hi;
    }
    return r;
}

static Interval iv_clamp(Interval iv, ArgKind k) {
    Interval f = iv_full(k);
    Interval r = iv;
    if (kind_is_signed(k)) {
        if (iv_slo(r) < iv_slo(f)) r.lo = f.lo;
        if (iv_shi(r) > iv_shi(f)) r.hi = f.hi;
    } else {
        if (r.hi > f.hi) r.hi = f.hi;
    }
    return r;
}

static bool iv_equal(Interval a, Interval b) {
    return a.lo == b.lo && a.hi == b.hi;
}

static void val_clear(Val *v, TypeId type) {
    memset(v, 0, sizeof(*v));
    v->type = type;
    v->iv = iv_full(kind_of_int_type(type));
}

static Val val_top(TypeId type) {
    Val v;
    val_clear(&v, type);
    return v;
}

static Val val_int(TypeId type, Interval iv) {
    Val v;
    val_clear(&v, type);
    v.iv = iv;
    return v;
}

static void work_init(Analyzer *a, Work *w, uint32_t pc) {
    w->locs = &a->locs[(size_t)pc * a->nloc];
    w->vers = &a->vers[(size_t)pc * a->nloc];
    w->stack = &a->stack[(size_t)pc * a->maxd];
    w->sp = a->sp[pc];
}

static void work_copy(Work *dst, const Work *src, uint32_t nloc,
                      uint32_t maxd) {
    if (nloc > 0) {
        memcpy(dst->locs, src->locs, (size_t)nloc * sizeof(Interval));
        memcpy(dst->vers, src->vers, (size_t)nloc * sizeof(uint32_t));
    }
    if (maxd > 0) {
        memcpy(dst->stack, src->stack, (size_t)maxd * sizeof(Val));
    }
    dst->sp = src->sp;
}

static bool push_val(Work *w, Val v, uint32_t maxd) {
    if (w->sp >= maxd) {
        return false;
    }
    w->stack[w->sp++] = v;
    return true;
}

static bool pop_val(Work *w, Val *out) {
    if (w->sp == 0) {
        return false;
    }
    *out = w->stack[--w->sp];
    return true;
}

static bool pop_any(Work *w) {
    if (w->sp == 0) {
        return false;
    }
    w->sp--;
    return true;
}

static TypeId bitwise_result_type(BcOp op, bool *is_unary) {
    *is_unary = false;
    switch (op) {
    case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
    case BC_SHL_I32: case BC_SHR_I32:
        return (TypeId)TID_I32;
    case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
    case BC_SHL_I64: case BC_SHR_I64:
        return (TypeId)TID_I64;
    case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
    case BC_SHL_U32: case BC_SHR_U32:
        return (TypeId)TID_U32;
    case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64:
    case BC_SHL_U64: case BC_SHR_U64:
        return (TypeId)TID_U64;
    case BC_BITNOT_I32: *is_unary = true; return (TypeId)TID_I32;
    case BC_BITNOT_I64: *is_unary = true; return (TypeId)TID_I64;
    case BC_BITNOT_U32: *is_unary = true; return (TypeId)TID_U32;
    case BC_BITNOT_U64: *is_unary = true; return (TypeId)TID_U64;
    default:
        return TID_INVALID;
    }
}

static bool op_effect(const BcModule *mod, const BcFunction *fn,
                      const BcInstr *ins, uint32_t *pops, uint32_t *pushes) {
    const BcTypeDef *td;
    bool bit_unary = false;
    if (bitwise_result_type((BcOp)ins->op, &bit_unary) != TID_INVALID) {
        *pops = bit_unary ? 1u : 2u;
        *pushes = 1u;
        return true;
    }
    switch ((BcOp)ins->op) {
    case BC_NOP:
        *pops = 0; *pushes = 0; return true;
    case BC_PUSH_I32: case BC_PUSH_I64: case BC_PUSH_U32: case BC_PUSH_U64:
    case BC_PUSH_F32: case BC_PUSH_F64:
    case BC_PUSH_BOOL: case BC_PUSH_STR: case BC_LOAD: case BC_MAKE_REF:
    case BC_MAKE_GLOBAL_REF:
    case BC_MAKE_SLICE: case BC_PTR_NULL:
        *pops = 0; *pushes = 1; return true;
    case BC_STORE: case BC_POP: case BC_RETURN_VALUE:
    case BC_CONTRACT_CHECK: case BC_FIELD_SET_LOCAL:
        *pops = 1; *pushes = 0; return true;
    case BC_NEG_I32: case BC_NEG_I64: case BC_NEG_F32: case BC_NEG_F64:
    case BC_NOT_BOOL: case BC_STR_FROM:
    case BC_FIELD_GET: case BC_ENUM_TAG: case BC_ENUM_PAYLOAD:
    case BC_DEREF_LOAD: case BC_CAST: case BC_FIELD_REF: case BC_BOX_NONNULL:
    case BC_STR_RETAIN:
        *pops = 1; *pushes = 1; return true;
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
    case BC_DIV_U64: case BC_MOD_U64:
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32:
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64:
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32:
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64:
    case BC_EQ_BOOL: case BC_NE_BOOL: case BC_EQ_STR: case BC_NE_STR:
    case BC_LT_STR: case BC_LE_STR: case BC_GT_STR: case BC_GE_STR:
    case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
    case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
    case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
    case BC_GT_F32: case BC_GE_F32:
    case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
    case BC_GT_F64: case BC_GE_F64:
        *pops = 2; *pushes = 1; return true;
    case BC_JMP: case BC_RETURN_VOID: case BC_TRAP_INTERNAL:
        *pops = 0; *pushes = 0; return true;
    case BC_JMP_IF_FALSE: case BC_JMP_IF_TRUE:
        *pops = 1; *pushes = 0; return true;
    case BC_CALL: {
        if (ins->operand >= mod->nfuncs) return false;
        *pops = mod->funcs[ins->operand].nparams;
        *pushes = mod->funcs[ins->operand].ret_type != (TypeId)TID_VOID ? 1u : 0u;
        return true;
    }
    case BC_CALL_BUILTIN: {
        uint32_t np = 0;
        TypeId rty = TID_VOID;
        if (ins->operand >= (uint32_t)BI_COUNT) return false;
        if (!bc_builtin_shape(mod, ins->operand, ins->imm, &np, &rty)) {
            return false;
        }
        *pops = np;
        *pushes = rty != (TypeId)TID_VOID ? 1u : 0u;
        return true;
    }
    case BC_STRUCT_NEW:
        if (ins->operand >= mod->ntypes) return false;
        *pops = mod->types[ins->operand].nfields;
        *pushes = 1;
        return true;
    case BC_ENUM_NEW: {
        uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        if (variant >= td->nvariants) return false;
        *pops = td->variants[variant].nfields;
        *pushes = 1;
        return true;
    }
    case BC_FIELD_SET: case BC_DEREF_STORE: case BC_FIELD_SET_REF:
        *pops = 2; *pushes = 0; return true;
    case BC_SPAWN:
        *pops = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
        *pushes = 1;
        return true;
    case BC_SCOPE_ENTER:
    case BC_SCOPE_EXIT:
    case BC_SCOPE_TRACK:
    case BC_SELECT_BEGIN:
        *pops = 0; *pushes = 0; return true;
    case BC_SELECT_ARM:
        if (ins->operand <= 1u) {
            *pops = 2; *pushes = 0; return true;
        }
        if (ins->operand == 2u) {
            *pops = 1; *pushes = 0; return true;
        }
        if (ins->operand == 3u) {
            *pops = 0; *pushes = 0; return true;
        }
        return false;
    case BC_SELECT_RUN:
        *pops = 0; *pushes = 1; return true;
    case BC_PUSH_FN:
        *pops = 0; *pushes = 1; return true;
    case BC_CALL_INDIRECT: {
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        *pops = td->nfields + 1u;
        *pushes = td->base != (TypeId)TID_VOID ? 1u : 0u;
        return true;
    }
    case BC_MAKE_CLOSURE:
        if (ins->operand >= mod->nfuncs) return false;
        *pops = BC_CLOSURE_IMM_NCAP(ins->imm);
        *pushes = 1;
        return true;
    case BC_CALL_FN: {
        TypeId ft = (TypeId)ins->operand;
        if (ft >= mod->ntypes || mod->types[ft].kind != (uint32_t)TY_FN) {
            return false;
        }
        *pops = mod->types[ft].nfields + 1u;
        *pushes = mod->types[ft].base != (TypeId)TID_VOID ? 1u : 0u;
        return true;
    }
    case BC_ARRAY_NEW:
        if (ins->operand >= mod->ntypes) return false;
        *pops = mod->types[ins->operand].array_len;
        *pushes = 1;
        return true;
    case BC_SLICE_NEW:
        if (ins->operand >= mod->ntypes) return false;
        *pops = (uint32_t)ins->imm;
        *pushes = 1;
        return true;
    case BC_SLICE_GET:
    case BC_PTR_ADD:
    case BC_PTR_SUB:
        *pops = 2; *pushes = 1; return true;
    case BC_SLICE_SET:
        *pops = 3; *pushes = 0; return true;
    case BC_SLICE_RANGE:
        *pops = 3; *pushes = 1; return true;
    case BC_SLICE_LEN:
        *pops = 1; *pushes = 1; return true;
    case BC_ARRAY_GET:
    case BC_ARRAY_GET_NC:
        *pops = 2; *pushes = 1; return true;
    case BC_STR_GET:
        *pops = 2; *pushes = 1; return true;
    case BC_ARRAY_SET_LOCAL:
    case BC_ARRAY_SET_LOCAL_NC:
        *pops = 2; *pushes = 0; return true;
    case BC_SLOT_LOAD: case BC_SLOT_REF:
        *pops = 2; *pushes = 1; return true;
    case BC_SLOT_RESERVE:
        *pops = 2; *pushes = 0; return true;
    case BC_BOX_FREE:
    case BC_STR_RELEASE:
        *pops = 1; *pushes = 0; return true;
    case BC_SLOT_STORE:
        *pops = 3; *pushes = 0; return true;
    case BC_SLOT_GET_OPT:
        *pops = 3; *pushes = 1; return true;
    case BC_SLOT_TRY_PUSH:
        *pops = 4; *pushes = 1; return true;
    case BC_GLOBAL_LOAD:
        if (ins->operand >= mod->nglobals) return false;
        *pops = 0; *pushes = 1; return true;
    case BC_GLOBAL_STORE:
        if (ins->operand >= mod->nglobals) return false;
        *pops = 1; *pushes = 0; return true;
    default:
        (void)fn;
        return false;
    }
}

static bool is_terminal_op(BcOp op) {
    return op == BC_RETURN_VALUE || op == BC_RETURN_VOID ||
           op == BC_TRAP_INTERNAL;
}

/* Compute maximum stack depth by propagating depth along CFG edges. The
 * verifier guarantees a consistent depth at joins; this pass is defensive. */
static bool compute_max_depth(const BcModule *mod, const BcFunction *fn,
                              uint32_t *out_max, const char **err) {
    uint32_t n = fn->code_len;
    int32_t *depth = (int32_t *)malloc((size_t)n * sizeof(int32_t));
    uint32_t *queue = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    uint32_t qh = 0;
    uint32_t qt = 0;
    uint32_t maxd = 0;
    uint32_t i;
    if (depth == NULL || queue == NULL) {
        free(depth); free(queue);
        *err = "out of memory in range analysis";
        return false;
    }
    for (i = 0; i < n; i++) {
        depth[i] = -1;
    }
    depth[0] = 0;
    queue[qt++] = 0;
    while (qh < qt) {
        uint32_t pc = queue[qh++];
        uint32_t pops = 0, pushes = 0;
        const BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        int32_t d = depth[pc];
        if (!op_effect(mod, fn, ins, &pops, &pushes)) {
            free(depth); free(queue);
            *err = "unsupported opcode in range analysis";
            return false;
        }
        if (d < (int32_t)pops) {
            free(depth); free(queue);
            *err = "invalid stack depth in range analysis";
            return false;
        }
        d = d - (int32_t)pops + (int32_t)pushes;
        if ((uint32_t)d > maxd) maxd = (uint32_t)d;
        if (op == BC_JMP || op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
            uint32_t target = ins->operand;
            if (target >= n) {
                free(depth); free(queue);
                *err = "invalid jump target in range analysis";
                return false;
            }
            if (depth[target] < 0) {
                if (qt >= n) {
                    free(depth); free(queue);
                    *err = "range analysis queue overflow";
                    return false;
                }
                depth[target] = d;
                queue[qt++] = target;
            } else if (depth[target] != d) {
                free(depth); free(queue);
                *err = "inconsistent stack depth in range analysis";
                return false;
            }
        }
        if (!is_terminal_op(op) && op != BC_JMP && pc + 1u < n) {
            uint32_t ft = pc + 1u;
            if (depth[ft] < 0) {
                if (qt >= n) {
                    free(depth); free(queue);
                    *err = "range analysis queue overflow";
                    return false;
                }
                depth[ft] = d;
                queue[qt++] = ft;
            } else if (depth[ft] != d) {
                free(depth); free(queue);
                *err = "inconsistent stack depth in range analysis";
                return false;
            }
        }
    }
    *out_max = maxd;
    free(depth);
    free(queue);
    return true;
}

static bool safe_signed_add(ArgKind k, int64_t alo, int64_t ahi,
                            int64_t blo, int64_t bhi, int64_t *rlo,
                            int64_t *rhi) {
    int64_t lo;
    int64_t hi;
    if (__builtin_add_overflow(alo, blo, &lo)) return false;
    if (__builtin_add_overflow(ahi, bhi, &hi)) return false;
    if (lo < kind_smin(k) || hi > kind_smax(k)) return false;
    *rlo = lo;
    *rhi = hi;
    return true;
}

static bool safe_signed_sub(ArgKind k, int64_t alo, int64_t ahi,
                            int64_t blo, int64_t bhi, int64_t *rlo,
                            int64_t *rhi) {
    int64_t lo;
    int64_t hi;
    if (__builtin_sub_overflow(alo, bhi, &lo)) return false;
    if (__builtin_sub_overflow(ahi, blo, &hi)) return false;
    if (lo < kind_smin(k) || hi > kind_smax(k)) return false;
    *rlo = lo;
    *rhi = hi;
    return true;
}

static bool safe_product(ArgKind k, int64_t a, int64_t b, int64_t *out) {
    int64_t r;
    if (__builtin_mul_overflow(a, b, &r)) return false;
    if (r < kind_smin(k) || r > kind_smax(k)) return false;
    *out = r;
    return true;
}

static bool safe_signed_mul(ArgKind k, int64_t alo, int64_t ahi,
                            int64_t blo, int64_t bhi, int64_t *rlo,
                            int64_t *rhi) {
    int64_t p[4];
    int64_t lo;
    int64_t hi;
    uint32_t i;
    if (!safe_product(k, alo, blo, &p[0]) ||
        !safe_product(k, alo, bhi, &p[1]) ||
        !safe_product(k, ahi, blo, &p[2]) ||
        !safe_product(k, ahi, bhi, &p[3])) {
        return false;
    }
    lo = p[0];
    hi = p[0];
    for (i = 1; i < 4; i++) {
        if (p[i] < lo) lo = p[i];
        if (p[i] > hi) hi = p[i];
    }
    *rlo = lo;
    *rhi = hi;
    return true;
}

static Interval signed_arith_fallback(ArgKind k, BcOp op, Interval a,
                                      Interval b) {
    Interval full = iv_full(k);
    int64_t alo = iv_slo(a);
    int64_t ahi = iv_shi(a);
    int64_t blo = iv_slo(b);
    int64_t bhi = iv_shi(b);
    if (op == BC_ADD_I32 || op == BC_ADD_I64) {
        if (alo >= 0 && blo >= 0) {
            return (Interval){ u_of(0), u_of(kind_smax(k)) };
        }
        if (ahi <= 0 && bhi <= 0) {
            return (Interval){ u_of(kind_smin(k)), u_of(0) };
        }
        return full;
    }
    if (op == BC_MUL_I32 || op == BC_MUL_I64) {
        if ((alo >= 0 && blo >= 0) || (ahi <= 0 && bhi <= 0)) {
            return (Interval){ u_of(0), u_of(kind_smax(k)) };
        }
        if ((alo >= 0 && bhi <= 0) || (ahi <= 0 && blo >= 0)) {
            return (Interval){ u_of(kind_smin(k)), u_of(0) };
        }
        return full;
    }
    if (op == BC_SUB_I32 || op == BC_SUB_I64) {
        if (alo >= 0 && bhi <= 0) {
            return (Interval){ u_of(0), u_of(kind_smax(k)) };
        }
        if (ahi <= 0 && blo >= 0) {
            return (Interval){ u_of(kind_smin(k)), u_of(0) };
        }
        return full;
    }
    return full;
}

static Interval unsigned_arith_interval(ArgKind k, BcOp op, Interval a,
                                        Interval b) {
    uint64_t maxv = kind_umax(k);
    Interval full = iv_full(k);
    if (op == BC_ADD_U32 || op == BC_ADD_U64) {
        if (a.hi <= maxv && b.hi <= maxv && a.hi <= maxv - b.hi) {
            Interval r;
            r.lo = a.lo + b.lo;
            r.hi = a.hi + b.hi;
            return r;
        }
        return full;
    }
    if (op == BC_SUB_U32 || op == BC_SUB_U64) {
        if (a.lo >= b.hi) {
            Interval r;
            r.lo = a.lo - b.hi;
            r.hi = a.hi - b.lo;
            return r;
        }
        return full;
    }
    if (op == BC_MUL_U32 || op == BC_MUL_U64) {
        if (a.hi == 0 || b.hi == 0 ||
            (a.hi <= maxv / b.hi && a.hi * b.hi <= maxv)) {
            Interval r;
            r.lo = a.lo * b.lo;
            r.hi = a.hi * b.hi;
            return r;
        }
        return full;
    }
    return full;
}

static bool div_interval_safe(ArgKind k, Interval a, Interval b) {
    if (kind_is_signed(k)) {
        int64_t blo = iv_slo(b);
        int64_t bhi = iv_shi(b);
        int64_t alo = iv_slo(a);
        if (iv_empty(a, k) || iv_empty(b, k)) return false;
        if (blo <= 0 && bhi >= 0) return false; /* may divide by zero */
        if (blo <= -1 && bhi >= -1 && alo <= kind_smin(k)) {
            return false; /* may be min / -1 */
        }
        return true;
    }
    return b.lo > 0u;
}

/* Result interval for division/remainder with a positive divisor. Prove
 * nonnegative operands for signed types first (negative signed division and
 * remainder truncation toward zero/remainder sign stay conservative). */
static bool divmod_interval(ArgKind k, BcOp op, Interval a, Interval b,
                            Interval *out) {
    uint64_t maxv = kind_umax(k);
    uint64_t hi;
    if (iv_empty(a, k) || iv_empty(b, k)) return false;
    if (kind_is_signed(k)) {
        if (iv_slo(a) < 0 || iv_slo(b) <= 0) return false;
    } else if (b.lo == 0u) {
        return false;
    }
    if (a.hi > maxv || b.hi > maxv) return false;
    if (op == BC_DIV_I32 || op == BC_DIV_I64 ||
        op == BC_DIV_U32 || op == BC_DIV_U64) {
        out->lo = a.lo / b.hi;
        out->hi = a.hi / b.lo;
        return true;
    }
    if (op == BC_MOD_I32 || op == BC_MOD_I64 ||
        op == BC_MOD_U32 || op == BC_MOD_U64) {
        hi = b.hi - 1u;
        if (a.hi < hi) hi = a.hi;
        out->lo = 0u;
        out->hi = hi;
        return true;
    }
    return false;
}

static void set_flag(Analyzer *a, uint32_t pc, uint8_t bit) {
    a->flags[pc] |= bit;
}

static Interval iv_intersect(Interval a, Interval b, ArgKind k) {
    Interval r;
    if (kind_is_signed(k)) {
        int64_t alo = iv_slo(a);
        int64_t blo = iv_slo(b);
        int64_t ahi = iv_shi(a);
        int64_t bhi = iv_shi(b);
        r.lo = u_of(alo > blo ? alo : blo);
        r.hi = u_of(ahi < bhi ? ahi : bhi);
    } else {
        r.lo = a.lo > b.lo ? a.lo : b.lo;
        r.hi = a.hi < b.hi ? a.hi : b.hi;
    }
    return r;
}

static ArgKind cmp_arg_kind(BcOp op) {
    switch (op) {
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32: return AK_I32;
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64: return AK_I64;
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32: return AK_U32;
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64: return AK_U64;
    default: return AK_NONE;
    }
}

static BcOp cmp_rel_negate(BcOp op) {
    switch (op) {
    case BC_LT_I32: case BC_LT_I64: return BC_GE_I64;
    case BC_LE_I32: case BC_LE_I64: return BC_GT_I64;
    case BC_GT_I32: case BC_GT_I64: return BC_LE_I64;
    case BC_GE_I32: case BC_GE_I64: return BC_LT_I64;
    case BC_EQ_I32: case BC_EQ_I64: return BC_NE_I64;
    case BC_NE_I32: case BC_NE_I64: return BC_EQ_I64;
    case BC_LT_U32: case BC_LT_U64: return BC_GE_U64;
    case BC_LE_U32: case BC_LE_U64: return BC_GT_U64;
    case BC_GT_U32: case BC_GT_U64: return BC_LE_U64;
    case BC_GE_U32: case BC_GE_U64: return BC_LT_U64;
    case BC_EQ_U32: case BC_EQ_U64: return BC_NE_U64;
    case BC_NE_U32: case BC_NE_U64: return BC_EQ_U64;
    default: return op;
    }
}

static void cond_bounds_strip_slot(CondBound *bounds, uint8_t *count,
                                   uint32_t slot) {
    uint8_t rd;
    uint8_t wr = 0;
    for (rd = 0; rd < *count; rd++) {
        if (bounds[rd].slot != slot) {
            bounds[wr++] = bounds[rd];
        }
    }
    *count = wr;
}

static bool cond_bounds_add_or_intersect(CondBound *bounds, uint8_t *count,
                                         uint32_t slot, uint32_t ver,
                                         Interval iv, ArgKind k) {
    uint8_t idx;
    Interval clamped = iv_clamp(iv, k);
    if (iv_empty(clamped, k)) {
        return false;
    }
    for (idx = 0; idx < *count; idx++) {
        if (bounds[idx].slot == slot) {
            Interval next = iv_intersect(bounds[idx].iv, clamped, k);
            if (iv_empty(next, k)) {
                return false;
            }
            bounds[idx].iv = next;
            return true;
        }
    }
    if (*count < ANALYZE_MAX_COND_BOUNDS) {
        bounds[*count].slot = slot;
        bounds[*count].ver = ver;
        bounds[*count].iv = clamped;
        (*count)++;
    }
    return true;
}

static bool cond_bounds_equal(const CondBound *a, uint8_t na,
                              const CondBound *b, uint8_t nb) {
    uint8_t idx;
    if (na != nb) {
        return false;
    }
    for (idx = 0; idx < na; idx++) {
        if (a[idx].slot != b[idx].slot || a[idx].ver != b[idx].ver ||
            !iv_equal(a[idx].iv, b[idx].iv)) {
            return false;
        }
    }
    return true;
}

/* Refine a single interval under relation (cur rel other) or (other rel cur).
 * Returns false when the intersection is empty (infeasible edge). */
static bool refine_interval(Interval cur, Interval other, ArgKind k,
                            BcOp rel, bool lhs_is_x, Interval *out) {
    if (iv_empty(cur, k)) return false;
    if (kind_is_signed(k)) {
        int64_t lo = iv_slo(cur);
        int64_t hi = iv_shi(cur);
        int64_t olo = iv_slo(other);
        int64_t ohi = iv_shi(other);
        int64_t mn = kind_smin(k);
        int64_t mx = kind_smax(k);
        if (!lhs_is_x) {
            /* Convert y rel x into x rel' y. */
            if (rel == BC_LT_I32 || rel == BC_LT_I64) rel = BC_GT_I32;
            else if (rel == BC_LE_I32 || rel == BC_LE_I64) rel = BC_GE_I32;
            else if (rel == BC_GT_I32 || rel == BC_GT_I64) rel = BC_LT_I32;
            else if (rel == BC_GE_I32 || rel == BC_GE_I64) rel = BC_LE_I32;
        }
        switch (rel) {
        case BC_EQ_I32: case BC_EQ_I64:
            if (olo > lo) lo = olo;
            if (ohi < hi) hi = ohi;
            break;
        case BC_LT_I32: case BC_LT_I64:
            if (ohi > mx) ohi = mx;
            if (ohi <= mn) return false;
            if (hi > ohi - 1) hi = ohi - 1;
            if (hi >= mx && ohi == mx) hi = mx - 1;
            break;
        case BC_LE_I32: case BC_LE_I64:
            if (ohi > mx) ohi = mx;
            if (hi > ohi) hi = ohi;
            break;
        case BC_GT_I32: case BC_GT_I64:
            if (olo < mn) olo = mn;
            if (olo >= mx) return false;
            if (lo < olo + 1) lo = olo + 1;
            if (lo <= mn && olo == mn) lo = mn + 1;
            break;
        case BC_GE_I32: case BC_GE_I64:
            if (olo < mn) olo = mn;
            if (lo < olo) lo = olo;
            break;
        case BC_NE_I32: case BC_NE_I64:
            if (olo == ohi && lo == olo && hi == ohi) return false;
            break;
        default:
            break;
        }
        if (lo < mn) lo = mn;
        if (hi > mx) hi = mx;
        if (lo > hi) return false;
        out->lo = u_of(lo);
        out->hi = u_of(hi);
    } else {
        uint64_t ulo = cur.lo;
        uint64_t uhi = cur.hi;
        uint64_t olo = other.lo;
        uint64_t ohi = other.hi;
        uint64_t mx = kind_umax(k);
        if (!lhs_is_x) {
            if (rel == BC_LT_U32 || rel == BC_LT_U64) rel = BC_GT_U32;
            else if (rel == BC_LE_U32 || rel == BC_LE_U64) rel = BC_GE_U32;
            else if (rel == BC_GT_U32 || rel == BC_GT_U64) rel = BC_LT_U32;
            else if (rel == BC_GE_U32 || rel == BC_GE_U64) rel = BC_LE_U32;
        }
        switch (rel) {
        case BC_EQ_U32: case BC_EQ_U64:
            if (olo > ulo) ulo = olo;
            if (ohi < uhi) uhi = ohi;
            break;
        case BC_LT_U32: case BC_LT_U64:
            if (ohi > mx) ohi = mx;
            if (ohi == 0u) return false;
            if (uhi > ohi - 1u) uhi = ohi - 1u;
            break;
        case BC_LE_U32: case BC_LE_U64:
            if (ohi > mx) ohi = mx;
            if (uhi > ohi) uhi = ohi;
            break;
        case BC_GT_U32: case BC_GT_U64:
            if (olo < mx) {
                if (ulo < olo + 1u) ulo = olo + 1u;
            } else {
                return false;
            }
            break;
        case BC_GE_U32: case BC_GE_U64:
            if (ulo < olo) ulo = olo;
            break;
        case BC_NE_U32: case BC_NE_U64:
            if (olo == ohi && ulo == olo && uhi == ohi) return false;
            break;
        default:
            break;
        }
        if (ulo > uhi) return false;
        out->lo = ulo;
        out->hi = uhi;
    }
    return true;
}

/* Apply comparison truth to local intervals. Returns false when the branch
 * is provably infeasible under the current constraints. */
static bool refine_one(Analyzer *a, Work *w, uint32_t slot, uint32_t ver,
                       Interval other, ArgKind k, BcOp rel, bool lhs_is_x) {
    Interval next;
    if (slot >= a->nloc || a->escaped[slot] ||
        kind_of_int_type(a->fn->local_types[slot]) != k ||
        w->vers[slot] != ver) {
        return true;
    }
    if (!refine_interval(w->locs[slot], other, k, rel, lhs_is_x, &next)) {
        return false;
    }
    w->locs[slot] = next;
    return true;
}

/* Extract sound local interval bounds implied when `val` evaluates to
 * `truth` under state `w`. Returns false if that truth value is provably
 * infeasible under `w` and `val`. */
static bool extract_cond_bounds(const Analyzer *a, const Work *w,
                                const Val *val, bool truth,
                                CondBound *out_bounds, uint8_t *out_n) {
    const CondBound *existing = truth ? val->true_bounds : val->false_bounds;
    uint8_t nexist = truth ? val->ntrue : val->nfalse;
    uint8_t ei;
    uint32_t s;
    *out_n = 0;
    if (val->has_bool_const && val->bool_const != truth) {
        return false;
    }
    /* Apply val->has_cmp first so comparison operand slots get priority. */
    if (val->has_cmp) {
        ArgKind ck = cmp_arg_kind(val->cmp_op);
        if (ck != AK_NONE) {
            BcOp rel = truth ? val->cmp_op : cmp_rel_negate(val->cmp_op);
            Interval l = iv_clamp(val->cmp_lhs_iv, ck);
            Interval r = iv_clamp(val->cmp_rhs_iv, ck);
            if (val->cmp_lhs_origin &&
                val->cmp_lhs_slot < a->nloc &&
                !a->escaped[val->cmp_lhs_slot] &&
                kind_of_int_type(a->fn->local_types[val->cmp_lhs_slot]) == ck &&
                w->vers[val->cmp_lhs_slot] == val->cmp_lhs_ver) {
                Interval next;
                if (!refine_interval(w->locs[val->cmp_lhs_slot], r, ck, rel,
                                     true, &next)) {
                    return false;
                }
                if (!cond_bounds_add_or_intersect(out_bounds, out_n,
                                                  val->cmp_lhs_slot,
                                                  val->cmp_lhs_ver,
                                                  next, ck)) {
                    return false;
                }
            }
            if (val->cmp_rhs_origin &&
                val->cmp_rhs_slot < a->nloc &&
                !a->escaped[val->cmp_rhs_slot] &&
                kind_of_int_type(a->fn->local_types[val->cmp_rhs_slot]) == ck &&
                w->vers[val->cmp_rhs_slot] == val->cmp_rhs_ver) {
                Interval next;
                if (!refine_interval(w->locs[val->cmp_rhs_slot], l, ck, rel,
                                     false, &next)) {
                    return false;
                }
                if (!cond_bounds_add_or_intersect(out_bounds, out_n,
                                                  val->cmp_rhs_slot,
                                                  val->cmp_rhs_ver,
                                                  next, ck)) {
                    return false;
                }
            }
        }
    }
    /* Keep existing conditional bounds matching current versions. */
    for (ei = 0; ei < nexist; ei++) {
        const CondBound *cb = &existing[ei];
        ArgKind bk;
        if (cb->slot >= a->nloc || a->escaped[cb->slot] ||
            w->vers[cb->slot] != cb->ver) {
            continue;
        }
        bk = kind_of_int_type(a->fn->local_types[cb->slot]);
        if (bk == AK_NONE) {
            continue;
        }
        if (!cond_bounds_add_or_intersect(out_bounds, out_n, cb->slot,
                                          cb->ver, cb->iv, bk)) {
            return false;
        }
    }
    /* Capture any non-escaped integer local strictly tighter than full. */
    for (s = 0; s < a->nloc; s++) {
        ArgKind sk;
        if (a->escaped[s]) {
            continue;
        }
        sk = kind_of_int_type(a->fn->local_types[s]);
        if (sk == AK_NONE) {
            continue;
        }
        if (iv_empty(w->locs[s], sk)) {
            return false;
        }
        if (!iv_equal(w->locs[s], iv_full(sk))) {
            if (!cond_bounds_add_or_intersect(out_bounds, out_n, s,
                                              w->vers[s], w->locs[s], sk)) {
                return false;
            }
        }
    }
    /* Drop any entries that ended up at the full type interval. */
    {
        uint8_t wr = 0;
        for (ei = 0; ei < *out_n; ei++) {
            ArgKind bk = kind_of_int_type(
                a->fn->local_types[out_bounds[ei].slot]);
            if (bk != AK_NONE && !iv_equal(out_bounds[ei].iv, iv_full(bk))) {
                out_bounds[wr++] = out_bounds[ei];
            }
        }
        *out_n = wr;
    }
    return true;
}

static bool refine_state(Analyzer *a, Work *w, const Val *cond, bool truth) {
    const CondBound *bounds = truth ? cond->true_bounds : cond->false_bounds;
    uint8_t nbounds = truth ? cond->ntrue : cond->nfalse;
    uint8_t bi;
    BcOp op;
    ArgKind k;
    Interval l;
    Interval r;
    bool ok = true;
    if (cond->has_bool_const) {
        if (cond->bool_const != truth) {
            return false;
        }
    }
    for (bi = 0; bi < nbounds; bi++) {
        const CondBound *cb = &bounds[bi];
        if (cb->slot < a->nloc && !a->escaped[cb->slot] &&
            w->vers[cb->slot] == cb->ver) {
            ArgKind bk = kind_of_int_type(a->fn->local_types[cb->slot]);
            if (bk != AK_NONE) {
                Interval next = iv_intersect(w->locs[cb->slot], cb->iv, bk);
                if (iv_empty(next, bk)) {
                    return false;
                }
                w->locs[cb->slot] = next;
            }
        }
    }
    if (!cond->has_cmp) return true;
    op = cond->cmp_op;
    k = cmp_arg_kind(op);
    if (k == AK_NONE) {
        return true;
    }
    if (!truth) {
        op = cmp_rel_negate(op);
    }
    l = iv_clamp(cond->cmp_lhs_iv, k);
    r = iv_clamp(cond->cmp_rhs_iv, k);
    if (cond->cmp_lhs_origin) {
        ok = refine_one(a, w, cond->cmp_lhs_slot, cond->cmp_lhs_ver, r, k,
                        op, true);
        if (!ok) return false;
    }
    if (cond->cmp_rhs_origin) {
        l = cond->cmp_lhs_iv;
        r = cond->cmp_rhs_iv;
        ok = refine_one(a, w, cond->cmp_rhs_slot, cond->cmp_rhs_ver,
                        iv_clamp(l, k), k, op, false);
        if (!ok) return false;
    }
    return true;
}

/* Widen an interval whose bound moved on a delayed loop back edge. This
 * bounds fixpoint iterations for large loops; branch refinement can recover
 * the tighter bound inside the loop body after widening. */
static Interval iv_widen(Interval old_iv, Interval joined, ArgKind k) {
    Interval full = iv_full(k);
    Interval r = old_iv;
    if (iv_equal(old_iv, joined)) {
        return r;
    }
    if (kind_is_signed(k)) {
        int64_t jlo = s_of(joined.lo);
        int64_t jhi = s_of(joined.hi);
        int64_t olo = s_of(old_iv.lo);
        int64_t ohi = s_of(old_iv.hi);
        if (jlo != olo) {
            r.lo = (jlo >= 0 && olo >= 0) ? u_of(0) : full.lo;
        }
        if (jhi != ohi) {
            r.hi = (jhi <= 0 && ohi <= 0) ? u_of(0) : full.hi;
        }
    } else {
        if (joined.lo != old_iv.lo) r.lo = full.lo;
        if (joined.hi != old_iv.hi) r.hi = full.hi;
    }
    return r;
}

#define ANALYZE_WIDEN_AFTER 12u

static bool merge_state(Analyzer *a, uint32_t pc, const Work *src,
                        bool widen, bool *changed) {
    uint32_t i;
    uint32_t sp;
    if (!a->visited[pc]) {
        Work dst;
        a->visited[pc] = 1;
        a->sp[pc] = src->sp;
        work_init(a, &dst, pc);
        work_copy(&dst, src, a->nloc, a->maxd);
        *changed = true;
        return true;
    }
    sp = a->sp[pc];
    if (sp != src->sp) {
        return false;
    }
    {
        Work dst;
        work_init(a, &dst, pc);
        for (i = 0; i < sp; i++) {
            Val *dv = &dst.stack[i];
            const Val *sv = &src->stack[i];
            ArgKind k = kind_of_int_type(dv->type);
            bool d_origin_fresh;
            bool s_origin_fresh;
            bool d_cmp_fresh;
            bool s_cmp_fresh;
            if (dv->type != sv->type) {
                return false;
            }
            if (k != AK_NONE) {
                Interval joined = iv_join(dv->iv, sv->iv, k);
                if (widen) {
                    joined = iv_widen(dv->iv, joined, k);
                }
                if (!iv_equal(joined, dv->iv)) {
                    dv->iv = joined;
                    *changed = true;
                }
            }
            d_origin_fresh =
                !dv->has_origin ||
                (dv->origin_slot < a->nloc &&
                 dst.vers[dv->origin_slot] == dv->origin_ver);
            s_origin_fresh =
                !sv->has_origin ||
                (sv->origin_slot < a->nloc &&
                 src->vers[sv->origin_slot] == sv->origin_ver);
            if (dv->has_origin && sv->has_origin &&
                dv->origin_slot == sv->origin_slot &&
                dv->origin_slot < a->nloc &&
                d_origin_fresh && s_origin_fresh) {
                uint32_t old_v = dst.vers[dv->origin_slot];
                uint32_t new_v = src->vers[dv->origin_slot];
                dv->origin_ver = old_v == new_v ? old_v : UINT32_MAX;
            } else if (dv->has_origin &&
                       (!sv->has_origin || dv->origin_slot != sv->origin_slot ||
                        !d_origin_fresh || !s_origin_fresh)) {
                dv->has_origin = false;
                *changed = true;
            }
            if (dv->type == (TypeId)TID_BOOL) {
                /* Merge asymmetric when_true/when_false conditional bounds
                 * BEFORE dst.locs/dst.vers are mutated by the locals loop. */
                bool d_can_t = !dv->has_bool_const || dv->bool_const;
                bool s_can_t = !sv->has_bool_const || sv->bool_const;
                bool d_can_f = !dv->has_bool_const || !dv->bool_const;
                bool s_can_f = !sv->has_bool_const || !sv->bool_const;
                bool either_const = dv->has_bool_const || sv->has_bool_const;
                uint32_t side;
                for (side = 0; side < 2u; side++) {
                    bool truth = (side == 0u);
                    bool d_can = truth ? d_can_t : d_can_f;
                    bool s_can = truth ? s_can_t : s_can_f;
                    CondBound db[ANALYZE_MAX_COND_BOUNDS];
                    CondBound sb[ANALYZE_MAX_COND_BOUNDS];
                    CondBound merged[ANALYZE_MAX_COND_BOUNDS];
                    uint8_t ndb = 0;
                    uint8_t nsb = 0;
                    uint8_t nm = 0;
                    bool df = d_can &&
                              extract_cond_bounds(a, &dst, dv, truth, db,
                                                  &ndb);
                    bool sf = s_can &&
                              extract_cond_bounds(a, src, sv, truth, sb,
                                                  &nsb);
                    CondBound *target = truth ? dv->true_bounds
                                              : dv->false_bounds;
                    uint8_t *ntarget = truth ? &dv->ntrue : &dv->nfalse;
                    if (df && !sf) {
                        if (ndb > 0u) {
                            memcpy(merged, db,
                                   (size_t)ndb * sizeof(CondBound));
                        }
                        nm = ndb;
                    } else if (sf && !df) {
                        if (nsb > 0u) {
                            memcpy(merged, sb,
                                   (size_t)nsb * sizeof(CondBound));
                        }
                        nm = nsb;
                    } else if (df && sf) {
                        uint8_t j;
                        uint8_t m;
                        for (j = 0; j < ndb; j++) {
                            uint32_t slot = db[j].slot;
                            ArgKind bk = kind_of_int_type(
                                a->fn->local_types[slot]);
                            if (bk == AK_NONE ||
                                dst.vers[slot] != src->vers[slot]) {
                                continue;
                            }
                            for (m = 0; m < nsb; m++) {
                                if (sb[m].slot == slot &&
                                    sb[m].ver == db[j].ver) {
                                    Interval ji = iv_join(db[j].iv, sb[m].iv,
                                                          bk);
                                    if (widen) {
                                        ji = iv_widen(db[j].iv, ji, bk);
                                    }
                                    if (!iv_equal(ji, iv_full(bk)) &&
                                        nm < ANALYZE_MAX_COND_BOUNDS) {
                                        merged[nm].slot = slot;
                                        merged[nm].ver = db[j].ver;
                                        merged[nm].iv = ji;
                                        nm++;
                                    }
                                    break;
                                }
                            }
                        }
                    }
                    if (!cond_bounds_equal(target, *ntarget, merged, nm)) {
                        if (nm > 0u) {
                            memcpy(target, merged,
                                   (size_t)nm * sizeof(CondBound));
                        }
                        *ntarget = nm;
                        *changed = true;
                    }
                }
                if (either_const && dv->has_cmp) {
                    /* Short-circuit &&/|| merges must rely on asymmetric
                     * true_bounds/false_bounds, never symmetric has_cmp. */
                    dv->has_cmp = false;
                    *changed = true;
                }
            }
            if (dv->has_bool_const != sv->has_bool_const ||
                (dv->has_bool_const && dv->bool_const != sv->bool_const)) {
                if (dv->has_bool_const) {
                    dv->has_bool_const = false;
                    dv->bool_const = false;
                    *changed = true;
                }
            }
            d_cmp_fresh = !dv->has_cmp ||
                ((!dv->cmp_lhs_origin ||
                  (dv->cmp_lhs_slot < a->nloc &&
                   dst.vers[dv->cmp_lhs_slot] == dv->cmp_lhs_ver)) &&
                 (!dv->cmp_rhs_origin ||
                  (dv->cmp_rhs_slot < a->nloc &&
                   dst.vers[dv->cmp_rhs_slot] == dv->cmp_rhs_ver)));
            s_cmp_fresh = !sv->has_cmp ||
                ((!sv->cmp_lhs_origin ||
                  (sv->cmp_lhs_slot < a->nloc &&
                   src->vers[sv->cmp_lhs_slot] == sv->cmp_lhs_ver)) &&
                 (!sv->cmp_rhs_origin ||
                  (sv->cmp_rhs_slot < a->nloc &&
                   src->vers[sv->cmp_rhs_slot] == sv->cmp_rhs_ver)));
            if (dv->has_cmp != sv->has_cmp) {
                if (dv->has_cmp) {
                    dv->has_cmp = false;
                    *changed = true;
                }
            } else if (dv->has_cmp) {
                ArgKind ck = cmp_arg_kind(dv->cmp_op);
                bool same = d_cmp_fresh && s_cmp_fresh &&
                            ck != AK_NONE && dv->cmp_op == sv->cmp_op &&
                            dv->cmp_lhs_origin == sv->cmp_lhs_origin &&
                            dv->cmp_rhs_origin == sv->cmp_rhs_origin &&
                            (!dv->cmp_lhs_origin ||
                             dv->cmp_lhs_slot == sv->cmp_lhs_slot) &&
                            (!dv->cmp_rhs_origin ||
                             dv->cmp_rhs_slot == sv->cmp_rhs_slot);
                if (!same) {
                    dv->has_cmp = false;
                    *changed = true;
                } else {
                    Interval li = iv_join(dv->cmp_lhs_iv, sv->cmp_lhs_iv, ck);
                    Interval ri = iv_join(dv->cmp_rhs_iv, sv->cmp_rhs_iv, ck);
                    if (widen) {
                        li = iv_widen(dv->cmp_lhs_iv, li, ck);
                        ri = iv_widen(dv->cmp_rhs_iv, ri, ck);
                    }
                    if (!iv_equal(li, dv->cmp_lhs_iv) ||
                        !iv_equal(ri, dv->cmp_rhs_iv)) {
                        dv->cmp_lhs_iv = li;
                        dv->cmp_rhs_iv = ri;
                        *changed = true;
                    }
                    if (dv->cmp_lhs_origin &&
                        dv->cmp_lhs_slot < a->nloc) {
                        uint32_t old_v = dst.vers[dv->cmp_lhs_slot];
                        uint32_t new_v = src->vers[dv->cmp_lhs_slot];
                        dv->cmp_lhs_ver = old_v == new_v ? old_v : UINT32_MAX;
                    }
                    if (dv->cmp_rhs_origin &&
                        dv->cmp_rhs_slot < a->nloc) {
                        uint32_t old_v = dst.vers[dv->cmp_rhs_slot];
                        uint32_t new_v = src->vers[dv->cmp_rhs_slot];
                        dv->cmp_rhs_ver = old_v == new_v ? old_v : UINT32_MAX;
                    }
                }
            }
        }
        for (i = 0; i < a->nloc; i++) {
            TypeId lt = a->fn->local_types[i];
            ArgKind k = kind_of_int_type(lt);
            Interval joined;
            if (k == AK_NONE) {
                continue;
            }
            joined = iv_join(dst.locs[i], src->locs[i], k);
            if (widen) {
                joined = iv_widen(dst.locs[i], joined, k);
            }
            if (!iv_equal(joined, dst.locs[i])) {
                dst.locs[i] = joined;
                *changed = true;
            }
            if (dst.vers[i] != src->vers[i] &&
                dst.vers[i] != UINT32_MAX) {
                dst.vers[i] = UINT32_MAX;
                *changed = true;
            }
        }
        /* Prune any conditional bounds whose version no longer matches
         * dst.vers[slot] after the locals merge. */
        for (i = 0; i < sp; i++) {
            Val *dv = &dst.stack[i];
            uint32_t side;
            if (dv->type != (TypeId)TID_BOOL) {
                continue;
            }
            for (side = 0; side < 2u; side++) {
                CondBound *bounds = (side == 0u) ? dv->true_bounds
                                                 : dv->false_bounds;
                uint8_t *cnt = (side == 0u) ? &dv->ntrue : &dv->nfalse;
                uint8_t rd;
                uint8_t wr = 0;
                for (rd = 0; rd < *cnt; rd++) {
                    uint32_t slot = bounds[rd].slot;
                    if (slot < a->nloc && !a->escaped[slot] &&
                        dst.vers[slot] == bounds[rd].ver) {
                        bounds[wr++] = bounds[rd];
                    }
                }
                if (wr != *cnt) {
                    *cnt = wr;
                    *changed = true;
                }
            }
        }
    }
    return true;
}

static bool enqueue(Analyzer *a, uint32_t pc) {
    if (a->in_queue[pc]) return true;
    if (a->qcount >= a->npc) {
        return false;
    }
    a->queue[a->qtail] = pc;
    a->qtail = (a->qtail + 1u) % a->npc;
    a->qcount++;
    a->in_queue[pc] = 1;
    return true;
}

static bool propagate(Analyzer *a, uint32_t from, uint32_t to, const Work *w) {
    bool changed = false;
    bool widen;
    if (to >= a->npc) return false;
    widen = to <= from && a->visits[to] >= ANALYZE_WIDEN_AFTER;
    if (!merge_state(a, to, w, widen, &changed)) {
        (void)from;
        return false;
    }
    if (changed) {
        if (!enqueue(a, to)) return false;
    }
    return true;
}

static void val_set_binary_cmp(Val *out, BcOp op, const Val *lhs,
                               const Val *rhs) {
    val_clear(out, (TypeId)TID_BOOL);
    out->has_cmp = true;
    out->cmp_op = op;
    out->cmp_lhs_iv = lhs->iv;
    out->cmp_rhs_iv = rhs->iv;
    out->cmp_lhs_origin = lhs->has_origin;
    out->cmp_lhs_slot = lhs->origin_slot;
    out->cmp_lhs_ver = lhs->origin_ver;
    out->cmp_rhs_origin = rhs->has_origin;
    out->cmp_rhs_slot = rhs->origin_slot;
    out->cmp_rhs_ver = rhs->origin_ver;
}

static bool exec_step(Analyzer *a, uint32_t pc, Work *w) {
    const BcModule *mod = a->mod;
    const BcFunction *fn = a->fn;
    const BcInstr *ins = &fn->code[pc];
    BcOp op = (BcOp)ins->op;
    Val lhs;
    Val rhs;
    Val out;
    uint32_t slot;

    switch (op) {
    case BC_NOP:
        return true;
    case BC_PUSH_I32: {
        int32_t v = (int32_t)(uint32_t)ins->imm;
        return push_val(w, val_int((TypeId)TID_I32, iv_const_i((int64_t)v)),
                        a->maxd);
    }
    case BC_PUSH_I64:
        return push_val(w, val_int((TypeId)TID_I64,
                                   iv_const_i(s_of(ins->imm))), a->maxd);
    case BC_PUSH_U32:
        return push_val(w, val_int((TypeId)TID_U32,
                                   iv_const_u((uint64_t)(uint32_t)ins->imm)),
                        a->maxd);
    case BC_PUSH_U64:
        return push_val(w, val_int((TypeId)TID_U64, iv_const_u(ins->imm)),
                        a->maxd);
    case BC_PUSH_F32:
        return push_val(w, val_top((TypeId)TID_F32), a->maxd);
    case BC_PUSH_F64:
        return push_val(w, val_top((TypeId)TID_F64), a->maxd);
    case BC_PUSH_BOOL: {
        Val v = val_top((TypeId)TID_BOOL);
        v.has_bool_const = true;
        v.bool_const = (ins->imm != 0u);
        return push_val(w, v, a->maxd);
    }
    case BC_PUSH_STR:
        return push_val(w, val_top((TypeId)TID_STR), a->maxd);
    case BC_LOAD: {
        TypeId t;
        Val v;
        slot = ins->operand;
        if (slot >= a->nloc) return false;
        t = fn->local_types[slot];
        v = val_top(t);
        if (kind_of_int_type(t) != AK_NONE && !a->escaped[slot]) {
            v.iv = w->locs[slot];
            v.has_origin = true;
            v.origin_slot = slot;
            v.origin_ver = w->vers[slot];
        }
        return push_val(w, v, a->maxd);
    }
    case BC_STORE: {
        TypeId t;
        ArgKind k;
        uint32_t si;
        slot = ins->operand;
        if (slot >= a->nloc || !pop_val(w, &lhs)) return false;
        t = fn->local_types[slot];
        k = kind_of_int_type(t);
        if (k != AK_NONE) {
            if (a->escaped[slot]) {
                w->locs[slot] = iv_full(k);
            } else if (kind_of_int_type(lhs.type) == k) {
                w->locs[slot] = iv_clamp(lhs.iv, k);
            } else {
                w->locs[slot] = iv_full(k);
            }
        }
        if (w->vers[slot] == UINT32_MAX) {
            /* Saturated merged version: keep it distinct from concrete
             * versions and rely on origin clearing below. */
        } else if (w->vers[slot] >= UINT32_MAX - 1u) {
            w->vers[slot] = UINT32_MAX;
        } else {
            w->vers[slot]++;
        }
        /* Storing invalidates any stack value still claiming to be the
         * local's current value or a comparison of it, regardless of
         * generation wrap/saturation. */
        for (si = 0; si < w->sp; si++) {
            Val *v = &w->stack[si];
            if (v->has_origin && v->origin_slot == slot) {
                v->has_origin = false;
            }
            if (v->has_cmp) {
                if (v->cmp_lhs_origin && v->cmp_lhs_slot == slot) {
                    v->cmp_lhs_origin = false;
                }
                if (v->cmp_rhs_origin && v->cmp_rhs_slot == slot) {
                    v->cmp_rhs_origin = false;
                }
            }
            cond_bounds_strip_slot(v->true_bounds, &v->ntrue, slot);
            cond_bounds_strip_slot(v->false_bounds, &v->nfalse, slot);
        }
        return true;
    }
    case BC_POP:
        return pop_any(w);
    case BC_GLOBAL_LOAD: {
        uint32_t gi = ins->operand;
        if (gi >= mod->nglobals) return false;
        return push_val(w, val_top(mod->globals[gi].type), a->maxd);
    }
    case BC_GLOBAL_STORE: {
        if (ins->operand >= mod->nglobals) return false;
        if (!pop_val(w, &lhs)) return false;
        return true;
    }
    case BC_NEG_I32:
    case BC_NEG_I64: {
        ArgKind k = op == BC_NEG_I32 ? AK_I32 : AK_I64;
        Interval iv;
        bool safe;
        if (!pop_val(w, &lhs)) return false;
        iv = lhs.type == type_of_kind(k) ? lhs.iv : iv_full(k);
        iv = iv_clamp(iv, k);
        safe = !iv_empty(iv, k) && iv_slo(iv) > kind_smin(k);
        if (safe) {
            int64_t nlo = -iv_shi(iv);
            int64_t nhi = -iv_slo(iv);
            out = val_int(type_of_kind(k),
                          (Interval){ u_of(nlo), u_of(nhi) });
            set_flag(a, pc, BC_PROOF_OVERFLOW);
        } else {
            out = val_top(type_of_kind(k));
        }
        return push_val(w, out, a->maxd);
    }
    case BC_NEG_F32:
        if (!pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_F32), a->maxd);
    case BC_NEG_F64:
        if (!pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_F64), a->maxd);
    case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_F32), a->maxd);
    case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_F64), a->maxd);
    case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
    case BC_GT_F32: case BC_GE_F32:
    case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
    case BC_GT_F64: case BC_GE_F64:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_BOOL), a->maxd);
    case BC_NOT_BOOL: {
        Val v = val_top((TypeId)TID_BOOL);
        if (!pop_val(w, &lhs)) return false;
        if (lhs.has_bool_const) {
            v.has_bool_const = true;
            v.bool_const = !lhs.bool_const;
        }
        if (!extract_cond_bounds(a, w, &lhs, false, v.true_bounds,
                                 &v.ntrue)) {
            v.ntrue = 0;
        }
        if (!extract_cond_bounds(a, w, &lhs, true, v.false_bounds,
                                 &v.nfalse)) {
            v.nfalse = 0;
        }
        v.has_cmp = false;
        return push_val(w, v, a->maxd);
    }
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
    case BC_DIV_U64: case BC_MOD_U64: {
        ArgKind k = AK_U64;
        TypeId rt = (TypeId)TID_U64;
        Interval aiv;
        Interval biv;
        switch (op) {
        case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
        case BC_DIV_I32: case BC_MOD_I32:
            k = AK_I32; rt = (TypeId)TID_I32; break;
        case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
        case BC_DIV_I64: case BC_MOD_I64:
            k = AK_I64; rt = (TypeId)TID_I64; break;
        case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
        case BC_DIV_U32: case BC_MOD_U32:
            k = AK_U32; rt = (TypeId)TID_U32; break;
        default:
            k = AK_U64; rt = (TypeId)TID_U64; break;
        }
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        aiv = lhs.type == type_of_kind(k) ? lhs.iv : iv_full(k);
        biv = rhs.type == type_of_kind(k) ? rhs.iv : iv_full(k);
        aiv = iv_clamp(aiv, k);
        biv = iv_clamp(biv, k);
        out = val_top(rt);
        if (op == BC_ADD_I32 || op == BC_SUB_I32 || op == BC_MUL_I32 ||
            op == BC_ADD_I64 || op == BC_SUB_I64 || op == BC_MUL_I64) {
            int64_t rlo = 0;
            int64_t rhi = 0;
            bool safe;
            if (op == BC_ADD_I32 || op == BC_ADD_I64) {
                safe = safe_signed_add(k, iv_slo(aiv), iv_shi(aiv),
                                       iv_slo(biv), iv_shi(biv), &rlo, &rhi);
            } else if (op == BC_SUB_I32 || op == BC_SUB_I64) {
                safe = safe_signed_sub(k, iv_slo(aiv), iv_shi(aiv),
                                       iv_slo(biv), iv_shi(biv), &rlo, &rhi);
            } else {
                safe = safe_signed_mul(k, iv_slo(aiv), iv_shi(aiv),
                                       iv_slo(biv), iv_shi(biv), &rlo, &rhi);
            }
            if (safe) {
                out.iv = (Interval){ u_of(rlo), u_of(rhi) };
                set_flag(a, pc, BC_PROOF_OVERFLOW);
            } else {
                out.iv = signed_arith_fallback(k, op, aiv, biv);
            }
        } else if (op == BC_DIV_I32 || op == BC_MOD_I32 ||
                   op == BC_DIV_I64 || op == BC_MOD_I64 ||
                   op == BC_DIV_U32 || op == BC_MOD_U32 ||
                   op == BC_DIV_U64 || op == BC_MOD_U64) {
            if (div_interval_safe(k, aiv, biv)) {
                set_flag(a, pc, BC_PROOF_DIV);
                {
                    Interval diviv;
                    if (divmod_interval(k, op, aiv, biv, &diviv)) {
                        out.iv = diviv;
                    }
                }
            }
        } else {
            out.iv = unsigned_arith_interval(k, op, aiv, biv);
        }
        return push_val(w, out, a->maxd);
    }
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32:
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64:
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32:
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        val_set_binary_cmp(&out, op, &lhs, &rhs);
        return push_val(w, out, a->maxd);
    case BC_EQ_BOOL: case BC_NE_BOOL:
    case BC_EQ_STR: case BC_NE_STR:
    case BC_LT_STR: case BC_LE_STR: case BC_GT_STR: case BC_GE_STR:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_BOOL), a->maxd);
    case BC_STR_GET:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_I32), a->maxd);
    case BC_STR_FROM:
        if (!pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_STR), a->maxd);
    case BC_AND_I32: case BC_AND_I64:
    case BC_AND_U32: case BC_AND_U64:
    case BC_OR_I32: case BC_OR_I64:
    case BC_OR_U32: case BC_OR_U64:
    case BC_XOR_I32: case BC_XOR_I64:
    case BC_XOR_U32: case BC_XOR_U64:
    case BC_SHL_I32: case BC_SHL_I64:
    case BC_SHL_U32: case BC_SHL_U64:
    case BC_SHR_I32: case BC_SHR_I64:
    case BC_SHR_U32: case BC_SHR_U64:
    case BC_BITNOT_I32: case BC_BITNOT_I64:
    case BC_BITNOT_U32: case BC_BITNOT_U64: {
        bool is_unary = false;
        TypeId bt = bitwise_result_type(op, &is_unary);
        if (is_unary) {
            if (!pop_val(w, &lhs)) return false;
        } else if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) {
            return false;
        }
        return push_val(w, val_top(bt), a->maxd);
    }
    case BC_CAST: {
        TypeId dst = (TypeId)ins->operand;
        ArgKind dk = kind_of_int_type(dst);
        ArgKind sk;
        Interval iv;
        if (!pop_val(w, &lhs)) return false;
        out = val_top(dst);
        sk = kind_of_int_type(lhs.type);
        if (dk != AK_NONE && sk != AK_NONE) {
            iv = iv_clamp(lhs.iv, sk);
            if (!iv_empty(iv, sk)) {
                if (kind_is_signed(sk) && !kind_is_signed(dk)) {
                    if (iv_slo(iv) >= 0) {
                        uint64_t ulo = (uint64_t)iv_slo(iv);
                        uint64_t uhi = (uint64_t)iv_shi(iv);
                        if (uhi <= kind_umax(dk)) {
                            out.iv = (Interval){ ulo, uhi };
                        }
                    }
                } else if (!kind_is_signed(sk) && kind_is_signed(dk)) {
                    if (iv.hi <= (uint64_t)kind_smax(dk)) {
                        out.iv = (Interval){ u_of((int64_t)iv.lo),
                                             u_of((int64_t)iv.hi) };
                    }
                } else if (kind_is_signed(sk)) {
                    int64_t lo = iv_slo(iv);
                    int64_t hi = iv_shi(iv);
                    if (lo < kind_smin(dk)) lo = kind_smin(dk);
                    if (hi > kind_smax(dk)) hi = kind_smax(dk);
                    if (lo <= hi) {
                        out.iv = (Interval){ u_of(lo), u_of(hi) };
                    }
                } else if (iv.hi <= kind_umax(dk)) {
                    out.iv = iv;
                }
            }
        }
        return push_val(w, out, a->maxd);
    }
    case BC_ARRAY_NEW: {
        const BcTypeDef *td;
        uint32_t i;
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        for (i = 0; i < td->array_len; i++) {
            if (!pop_any(w)) return false;
        }
        return push_val(w, val_top((TypeId)ins->operand), a->maxd);
    }
    case BC_ARRAY_GET:
    case BC_ARRAY_GET_NC: {
        const BcTypeDef *td;
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        if (rhs.type == (TypeId)TID_I64) {
            Interval idx = iv_clamp(rhs.iv, AK_I64);
            if (!iv_empty(idx, AK_I64) && iv_slo(idx) >= 0 &&
                (uint64_t)iv_shi(idx) < (uint64_t)td->array_len) {
                set_flag(a, pc, BC_PROOF_BOUNDS);
            }
        }
        return push_val(w, val_top(td->base), a->maxd);
    }
    case BC_ARRAY_SET_LOCAL:
    case BC_ARRAY_SET_LOCAL_NC: {
        const BcTypeDef *td;
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        if (!pop_val(w, &lhs) || !pop_val(w, &rhs)) return false;
        if (rhs.type == (TypeId)TID_I64) {
            Interval idx = iv_clamp(rhs.iv, AK_I64);
            if (!iv_empty(idx, AK_I64) && iv_slo(idx) >= 0 &&
                (uint64_t)iv_shi(idx) < (uint64_t)td->array_len) {
                set_flag(a, pc, BC_PROOF_BOUNDS);
            }
        }
        (void)td;
        return true;
    }
    case BC_FIELD_GET:
    case BC_ENUM_PAYLOAD:
    case BC_ENUM_TAG:
    case BC_DEREF_LOAD: {
        TypeId t = (TypeId)TID_VOID;
        if (!pop_val(w, &lhs)) return false;
        if (op == BC_FIELD_GET) {
            if (ins->operand >= mod->ntypes ||
                ins->imm >= mod->types[ins->operand].nfields) return false;
            t = mod->types[ins->operand].field_types[ins->imm];
        } else if (op == BC_ENUM_PAYLOAD) {
            uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
            uint32_t field = (uint32_t)(ins->imm >> 32);
            if (ins->operand >= mod->ntypes ||
                variant >= mod->types[ins->operand].nvariants ||
                field >= mod->types[ins->operand].variants[variant].nfields)
                return false;
            t = mod->types[ins->operand].variants[variant].field_types[field];
        } else if (op == BC_ENUM_TAG) {
            t = (TypeId)TID_U32;
        } else {
            if (lhs.type >= mod->ntypes) return false;
            t = mod->types[lhs.type].base;
        }
        return push_val(w, val_top(t), a->maxd);
    }
    case BC_FIELD_SET:
    case BC_DEREF_STORE:
    case BC_FIELD_SET_REF:
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return true;
    case BC_FIELD_SET_LOCAL:
        if (!pop_val(w, &lhs)) return false;
        return true;
    case BC_ENUM_NEW:
    case BC_STRUCT_NEW: {
        const BcTypeDef *td;
        uint32_t count;
        uint32_t i;
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        if (op == BC_STRUCT_NEW) {
            count = td->nfields;
        } else {
            uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
            if (variant >= td->nvariants) return false;
            count = td->variants[variant].nfields;
        }
        for (i = 0; i < count; i++) {
            if (!pop_any(w)) return false;
        }
        return push_val(w, val_top((TypeId)ins->operand), a->maxd);
    }
    case BC_MAKE_REF: {
        TypeId found;
        if (ins->operand >= a->nloc) return false;
        found = bc_ref_type(mod, fn->local_types[ins->operand],
                            (ins->imm & 1u) != 0u);
        if (found == (TypeId)TID_INVALID) return false;
        return push_val(w, val_top(found), a->maxd);
    }
    case BC_MAKE_GLOBAL_REF: {
        TypeId found;
        if (ins->operand >= mod->nglobals) return false;
        found = bc_ref_type(mod, mod->globals[ins->operand].type,
                            (ins->imm & 1u) != 0u);
        if (found == (TypeId)TID_INVALID) return false;
        return push_val(w, val_top(found), a->maxd);
    }
    case BC_MAKE_SLICE:
        return push_val(w, val_top((TypeId)ins->operand), a->maxd);
    case BC_SLICE_NEW: {
        uint32_t ai;
        for (ai = 0; ai < (uint32_t)ins->imm; ai++) {
            if (!pop_any(w)) return false;
        }
        return push_val(w, val_top((TypeId)ins->operand), a->maxd);
    }
    case BC_SLICE_GET: {
        TypeId elem;
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        if (lhs.type >= mod->ntypes) return false;
        elem = mod->types[lhs.type].base;
        return push_val(w, val_top(elem), a->maxd);
    }
    case BC_SLICE_SET:
        if (!pop_val(w, &out) || !pop_val(w, &rhs) ||
            !pop_val(w, &lhs)) {
            return false;
        }
        return true;
    case BC_SLICE_RANGE: {
        TypeId st;
        if (!pop_val(w, &out) || !pop_val(w, &rhs) ||
            !pop_val(w, &lhs)) {
            return false;
        }
        st = lhs.type;
        if (st >= mod->ntypes) return false;
        return push_val(w, val_top(st), a->maxd);
    }
    case BC_SLICE_LEN:
        if (!pop_val(w, &lhs)) return false;
        return push_val(w, val_top((TypeId)TID_I64), a->maxd);
    case BC_PTR_NULL:
        return push_val(w, val_top((TypeId)ins->operand), a->maxd);
    case BC_PTR_ADD:
    case BC_PTR_SUB: {
        TypeId pt = (TypeId)ins->operand;
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        if (pt >= mod->ntypes) return false;
        return push_val(w, val_top(pt), a->maxd);
    }
    case BC_JMP:
        return true;
    case BC_JMP_IF_FALSE:
    case BC_JMP_IF_TRUE:
        return true; /* handled by caller */
    case BC_CALL: {
        const BcFunction *callee;
        uint32_t i;
        if (ins->operand >= mod->nfuncs) return false;
        callee = &mod->funcs[ins->operand];
        for (i = 0; i < callee->nparams; i++) {
            if (!pop_any(w)) return false;
        }
        if (callee->ret_type != (TypeId)TID_VOID) {
            if (!push_val(w, val_top(callee->ret_type), a->maxd)) return false;
        }
        return true;
    }
    case BC_CALL_BUILTIN: {
        uint32_t np = 0;
        TypeId rty = TID_VOID;
        uint32_t i;
        if (ins->operand >= (uint32_t)BI_COUNT) return false;
        if (!bc_builtin_shape(mod, ins->operand, ins->imm, &np, &rty)) {
            return false;
        }
        for (i = 0; i < np; i++) {
            if (!pop_any(w)) return false;
        }
        if (rty != (TypeId)TID_VOID) {
            if (!push_val(w, val_top(rty), a->maxd)) return false;
        }
        /* Builtins may write through escaped reference locals, which are
         * kept at full range throughout the analysis. */
        return true;
    }
    case BC_PUSH_FN:
        return push_val(w, val_top((TypeId)ins->imm), a->maxd);
    case BC_CALL_INDIRECT: {
        const BcTypeDef *td;
        uint32_t i;
        if (ins->operand >= mod->ntypes) return false;
        td = &mod->types[ins->operand];
        for (i = 0; i < td->nfields; i++) {
            if (!pop_any(w)) return false;
        }
        if (!pop_any(w)) return false;
        if (td->base != (TypeId)TID_VOID) {
            return push_val(w, val_top(td->base), a->maxd);
        }
        return true;
    }
    case BC_SPAWN: {
        uint32_t n = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
        uint32_t i;
        for (i = 0; i < n; i++) {
            if (!pop_any(w)) return false;
        }
        return push_val(w, val_top((TypeId)TID_THREAD), a->maxd);
    }
    case BC_SCOPE_ENTER:
    case BC_SCOPE_EXIT:
    case BC_SCOPE_TRACK:
    case BC_SELECT_BEGIN:
        return true;
    case BC_SELECT_ARM: {
        uint32_t n = ins->operand <= 1u ? 2u : (ins->operand == 2u ? 1u : 0u);
        uint32_t i;
        if (ins->operand > 3u) return false;
        for (i = 0; i < n; i++) {
            if (!pop_any(w)) return false;
        }
        return true;
    }
    case BC_SELECT_RUN:
        return push_val(w, val_top((TypeId)TID_I64), a->maxd);
    case BC_MAKE_CLOSURE: {
        uint32_t i;
        uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
        TypeId ft = BC_CLOSURE_IMM_TYPE(ins->imm);
        if (ft >= mod->ntypes || mod->types[ft].kind != (uint32_t)TY_FN) {
            return false;
        }
        for (i = 0; i < ncap; i++) {
            if (!pop_any(w)) return false;
        }
        return push_val(w, val_top(ft), a->maxd);
    }
    case BC_CALL_FN: {
        TypeId ft = (TypeId)ins->operand;
        uint32_t i;
        if (ft >= mod->ntypes || mod->types[ft].kind != (uint32_t)TY_FN) {
            return false;
        }
        if (!pop_any(w)) return false;
        for (i = 0; i < mod->types[ft].nfields; i++) {
            if (!pop_any(w)) return false;
        }
        if (mod->types[ft].base != (TypeId)TID_VOID) {
            if (!push_val(w, val_top(mod->types[ft].base), a->maxd)) {
                return false;
            }
        }
        return true;
    }
    case BC_CONTRACT_CHECK: {
        if (!pop_any(w)) return false;
        return true;
    }
    case BC_SLOT_LOAD: {
        TypeId t = (TypeId)ins->operand;
        if (!pop_val(w, &rhs) || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top(t), a->maxd);
    }
    case BC_SLOT_RESERVE:
        return pop_val(w, &rhs) && pop_val(w, &lhs);
    case BC_BOX_FREE:
    case BC_STR_RELEASE:
        return pop_val(w, &lhs);
    case BC_BOX_NONNULL:
        return pop_val(w, &lhs) && push_val(w, val_top(TID_BOOL), a->maxd);
    case BC_STR_RETAIN:
        return pop_val(w, &lhs) && push_val(w, val_top(TID_STR), a->maxd);
    case BC_SLOT_REF: {
        TypeId ref_ty = bc_ref_type(mod, (TypeId)ins->operand,
                                    (ins->imm & 1u) != 0u);
        if (ref_ty == (TypeId)TID_INVALID || !pop_val(w, &rhs) ||
            !pop_val(w, &lhs)) {
            return false;
        }
        return push_val(w, val_top(ref_ty), a->maxd);
    }
    case BC_FIELD_REF: {
        TypeId ref_ty = bc_ref_type(
            mod,
            mod->types[ins->operand].field_types[(uint32_t)(ins->imm >> 32)],
            (ins->imm & 1u) != 0u);
        if (ref_ty == (TypeId)TID_INVALID || !pop_val(w, &lhs)) return false;
        return push_val(w, val_top(ref_ty), a->maxd);
    }
    case BC_SLOT_STORE:
        if (!pop_val(w, &out) || !pop_val(w, &rhs) ||
            !pop_val(w, &lhs)) {
            return false;
        }
        return true;
    case BC_SLOT_GET_OPT:
        if (!pop_val(w, &out) || !pop_val(w, &rhs) ||
            !pop_val(w, &lhs)) {
            return false;
        }
        return push_val(w, val_top((TypeId)ins->imm), a->maxd);
    case BC_SLOT_TRY_PUSH:
        if (!pop_val(w, &out) || !pop_val(w, &rhs) ||
            !pop_val(w, &lhs) || !pop_val(w, &rhs)) {
            return false;
        }
        return push_val(w, val_top((TypeId)TID_I64), a->maxd);
    case BC_RETURN_VALUE:
        if (!pop_any(w)) return false;
        return true;
    case BC_RETURN_VOID:
    case BC_TRAP_INTERNAL:
        return true;
    default:
        return false;
    }
}

static bool analyze_function(const BcModule *mod, const BcFunction *fn,
                             uint8_t **out_flags, const char **err) {
    Analyzer a;
    uint32_t maxd = 0;
    uint32_t i;
    uint64_t state_values;
    uint64_t stack_values;
    bool ok = false;
    Work cur;
    Interval *cur_locs = NULL;
    uint32_t *cur_vers = NULL;
    Val *cur_stack = NULL;
    uint8_t *flags = NULL;

    *out_flags = NULL;
    memset(&a, 0, sizeof(a));
    if (fn->code_len == 0) {
        return true;
    }
    if (fn->local_count > ANALYZE_MAX_LOCALS) {
        return true;
    }
    for (i = 0; i < fn->code_len; i++) {
        if ((BcOp)fn->code[i].op >= BC_THROW) {
            flags = (uint8_t *)calloc((size_t)fn->code_len, 1u);
            if (flags == NULL) {
                *err = "out of memory in range analysis";
                return false;
            }
            *out_flags = flags;
            return true;
        }
    }
    if (!compute_max_depth(mod, fn, &maxd, err)) {
        return false;
    }
    if (maxd > ANALYZE_MAX_STACK) {
        return true;
    }
    state_values = (uint64_t)fn->code_len * (uint64_t)fn->local_count;
    stack_values = (uint64_t)fn->code_len * (uint64_t)(maxd == 0 ? 1u : maxd);
    if (state_values > ANALYZE_MAX_STATE_VALUES ||
        stack_values > ANALYZE_MAX_STATE_VALUES) {
        return true;
    }
    flags = (uint8_t *)calloc((size_t)fn->code_len, 1u);
    if (flags == NULL) {
        *err = "out of memory in range analysis";
        return false;
    }
    a.mod = mod;
    a.fn = fn;
    a.nloc = fn->local_count;
    a.maxd = maxd == 0 ? 1u : maxd;
    a.npc = fn->code_len;
    a.flags = flags;
    a.escaped = (bool *)calloc((size_t)(a.nloc == 0 ? 1u : a.nloc),
                               sizeof(bool));
    a.locs = (Interval *)calloc((size_t)a.npc *
                                    (size_t)(a.nloc == 0 ? 1u : a.nloc),
                                sizeof(Interval));
    a.vers = (uint32_t *)calloc((size_t)a.npc *
                                    (size_t)(a.nloc == 0 ? 1u : a.nloc),
                                sizeof(uint32_t));
    a.stack = (Val *)calloc((size_t)a.npc * (size_t)a.maxd, sizeof(Val));
    a.sp = (uint32_t *)calloc((size_t)a.npc, sizeof(uint32_t));
    a.visited = (uint8_t *)calloc((size_t)a.npc, 1u);
    a.in_queue = (uint8_t *)calloc((size_t)a.npc, 1u);
    a.queue = (uint32_t *)malloc((size_t)a.npc * sizeof(uint32_t));
    a.visits = (uint32_t *)calloc((size_t)a.npc, sizeof(uint32_t));
    cur_locs = (Interval *)calloc((size_t)(a.nloc == 0 ? 1u : a.nloc),
                                  sizeof(Interval));
    cur_vers = (uint32_t *)calloc((size_t)(a.nloc == 0 ? 1u : a.nloc),
                                  sizeof(uint32_t));
    cur_stack = (Val *)calloc((size_t)a.maxd, sizeof(Val));
    if (a.escaped == NULL || a.locs == NULL || a.vers == NULL ||
        a.stack == NULL || a.sp == NULL || a.visited == NULL ||
        a.in_queue == NULL || a.queue == NULL || a.visits == NULL ||
        cur_locs == NULL ||
        cur_vers == NULL || cur_stack == NULL) {
        *err = "out of memory in range analysis";
        goto done;
    }
    for (i = 0; i < a.npc; i++) {
        if ((BcOp)fn->code[i].op == BC_MAKE_REF &&
            fn->code[i].operand < a.nloc) {
            a.escaped[fn->code[i].operand] = true;
        }
    }
    /* Initialize entry state locals to full type ranges. */
    for (i = 0; i < a.nloc; i++) {
        ArgKind k = kind_of_int_type(fn->local_types[i]);
        a.locs[i] = k == AK_NONE ? iv_full(AK_I64) : iv_full(k);
    }
    /* Set initial local state from callee types. */
    for (i = 0; i < a.nloc; i++) {
        TypeKind lk = TY_VOID;
        ArgKind k = kind_of_int_type(fn->local_types[i]);
        if ((size_t)fn->local_types[i] < (size_t)mod->ntypes) {
            lk = (TypeKind)mod->types[fn->local_types[i]].kind;
        }
        if (k != AK_NONE) {
            cur_locs[i] = iv_full(k);
            if (a.escaped[i] || lk == TY_REF_SHARED || lk == TY_REF_MUT) {
                cur_locs[i] = iv_full(k);
            }
        } else {
            cur_locs[i] = iv_full(AK_I64);
        }
        cur_vers[i] = 0;
    }
    {
        Work init;
        init.locs = cur_locs;
        init.vers = cur_vers;
        init.stack = cur_stack;
        init.sp = 0;
        if (!merge_state(&a, 0, &init, false, &ok) || !ok) {
            *err = "range analysis initialization failed";
            goto done;
        }
        if (!enqueue(&a, 0)) {
            *err = "range analysis queue failed";
            goto done;
        }
    }
    ok = true;
    while (a.qcount > 0) {
        uint32_t pc;
        const BcInstr *ins;
        BcOp op;
        bool okstep;
        if (++a.iters > (uint32_t)(a.npc * 32u + 128u)) {
            /* Bound compile time; drop proofs for this function. */
            memset(flags, 0, (size_t)a.npc);
            ok = true;
            goto done;
        }
        pc = a.queue[a.qhead];
        a.qhead = (a.qhead + 1u) % a.npc;
        a.qcount--;
        a.in_queue[pc] = 0;
        flags[pc] = 0;
        if (a.visits[pc] != UINT32_MAX) {
            a.visits[pc]++;
        }
        cur.locs = cur_locs;
        cur.vers = cur_vers;
        cur.stack = cur_stack;
        cur.sp = a.sp[pc];
        if (a.nloc > 0) {
            memcpy(cur_locs, &a.locs[(size_t)pc * a.nloc],
                   (size_t)a.nloc * sizeof(Interval));
            memcpy(cur_vers, &a.vers[(size_t)pc * a.nloc],
                   (size_t)a.nloc * sizeof(uint32_t));
        }
        if (a.maxd > 0) {
            memcpy(cur_stack, &a.stack[(size_t)pc * a.maxd],
                   (size_t)a.maxd * sizeof(Val));
        }
        ins = &fn->code[pc];
        op = (BcOp)ins->op;
        if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
            Val cond;
            Work tw;
            Work fw;
            Interval *t_locs = (Interval *)calloc(
                (size_t)(a.nloc == 0 ? 1u : a.nloc), sizeof(Interval));
            uint32_t *t_vers = (uint32_t *)calloc(
                (size_t)(a.nloc == 0 ? 1u : a.nloc), sizeof(uint32_t));
            Val *t_stack = (Val *)calloc((size_t)a.maxd, sizeof(Val));
            Interval *f_locs = (Interval *)calloc(
                (size_t)(a.nloc == 0 ? 1u : a.nloc), sizeof(Interval));
            uint32_t *f_vers = (uint32_t *)calloc(
                (size_t)(a.nloc == 0 ? 1u : a.nloc), sizeof(uint32_t));
            Val *f_stack = (Val *)calloc((size_t)a.maxd, sizeof(Val));
            if (t_locs == NULL || t_vers == NULL || t_stack == NULL ||
                f_locs == NULL || f_vers == NULL || f_stack == NULL) {
                free(t_locs); free(t_vers); free(t_stack);
                free(f_locs); free(f_vers); free(f_stack);
                *err = "out of memory in range analysis";
                ok = false;
                goto done;
            }
            if (!pop_val(&cur, &cond)) {
                free(t_locs); free(t_vers); free(t_stack);
                free(f_locs); free(f_vers); free(f_stack);
                *err = "range analysis stack underflow";
                ok = false;
                goto done;
            }
            tw.locs = t_locs; tw.vers = t_vers; tw.stack = t_stack;
            tw.sp = cur.sp;
            if (a.nloc > 0) {
                memcpy(t_locs, cur.locs, (size_t)a.nloc * sizeof(Interval));
                memcpy(t_vers, cur.vers, (size_t)a.nloc * sizeof(uint32_t));
            }
            memcpy(t_stack, cur.stack, (size_t)a.maxd * sizeof(Val));
            fw.locs = f_locs; fw.vers = f_vers; fw.stack = f_stack;
            fw.sp = cur.sp;
            if (a.nloc > 0) {
                memcpy(f_locs, cur.locs, (size_t)a.nloc * sizeof(Interval));
                memcpy(f_vers, cur.vers, (size_t)a.nloc * sizeof(uint32_t));
            }
            memcpy(f_stack, cur.stack, (size_t)a.maxd * sizeof(Val));
            if (refine_state(&a, &tw, &cond, true)) {
                uint32_t to = op == BC_JMP_IF_TRUE ? ins->operand : pc + 1u;
                if (!propagate(&a, pc, to, &tw)) {
                    free(t_locs); free(t_vers); free(t_stack);
                    free(f_locs); free(f_vers); free(f_stack);
                    *err = "range analysis merge failed";
                    ok = false;
                    goto done;
                }
            }
            if (refine_state(&a, &fw, &cond, false)) {
                uint32_t to = op == BC_JMP_IF_FALSE ? ins->operand : pc + 1u;
                if (!propagate(&a, pc, to, &fw)) {
                    free(t_locs); free(t_vers); free(t_stack);
                    free(f_locs); free(f_vers); free(f_stack);
                    *err = "range analysis merge failed";
                    ok = false;
                    goto done;
                }
            }
            free(t_locs); free(t_vers); free(t_stack);
            free(f_locs); free(f_vers); free(f_stack);
            continue;
        }
        if (op == BC_CONTRACT_CHECK ||
            (op == BC_CALL_BUILTIN && ins->operand == (uint32_t)BI_ASSERT)) {
            Val cond;
            Interval *saved_locs = NULL;
            if (!pop_val(&cur, &cond)) {
                *err = "range analysis stack underflow";
                ok = false;
                goto done;
            }
            if (a.nloc > 0) {
                saved_locs = (Interval *)malloc((size_t)a.nloc * sizeof(Interval));
                if (saved_locs == NULL) {
                    *err = "out of memory in range analysis";
                    ok = false;
                    goto done;
                }
                memcpy(saved_locs, cur.locs, (size_t)a.nloc * sizeof(Interval));
            }
            if (!refine_state(&a, &cur, &cond, true) && saved_locs != NULL) {
                memcpy(cur.locs, saved_locs, (size_t)a.nloc * sizeof(Interval));
            }
            free(saved_locs);
            if (pc + 1u < a.npc) {
                if (!propagate(&a, pc, pc + 1u, &cur)) {
                    *err = "range analysis merge failed";
                    ok = false;
                    goto done;
                }
            }
            continue;
        }
        okstep = exec_step(&a, pc, &cur);
        if (!okstep) {
            *err = "range analysis transfer failed";
            ok = false;
            goto done;
        }
        if (is_terminal_op(op)) {
            continue;
        }
        if (op == BC_JMP) {
            if (!propagate(&a, pc, ins->operand, &cur)) {
                *err = "range analysis merge failed";
                ok = false;
                goto done;
            }
            continue;
        }
        if (pc + 1u < a.npc) {
            if (!propagate(&a, pc, pc + 1u, &cur)) {
                *err = "range analysis merge failed";
                ok = false;
                goto done;
            }
        }
    }
    ok = true;
done:
    free(a.escaped);
    free(a.locs);
    free(a.vers);
    free(a.stack);
    free(a.sp);
    free(a.visited);
    free(a.in_queue);
    free(a.queue);
    free(a.visits);
    free(cur_locs);
    free(cur_vers);
    free(cur_stack);
    if (!ok) {
        free(flags);
        return false;
    }
    *out_flags = flags;
    return true;
}

bool bc_analyze_checks(const BcModule *mod, const BcFunction *fn,
                       uint8_t **out_flags, const char **err) {
    const char *dummy = NULL;
    if (err == NULL) err = &dummy;
    *err = NULL;
    if (out_flags == NULL) {
        *err = "null analyzer output";
        return false;
    }
    *out_flags = NULL;
    if (mod == NULL || fn == NULL) {
        *err = "null module in range analysis";
        return false;
    }
    return analyze_function(mod, fn, out_flags, err);
}
