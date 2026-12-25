#include "verify/verify.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/util.h"
#include "sema/sema.h"

__extension__ typedef __int128 i128;
__extension__ typedef unsigned __int128 u128;

#ifndef AEGIR_VERSION
#define AEGIR_VERSION "0.6.0-m5"
#endif

#define V_MAX_VARS 32u
#define V_MAX_ATOMS 24u
#define V_MAX_DISJUNCTS 96u
#define V_MAX_CONSTRAINTS 256u
#define V_MAX_STATES 64u
#define V_AXIOMS_VERSION "aegir-m3-axioms-1"
#define V_SOLVER_BUILTIN "aegir-builtin-solver-1"
#define V_CACHE_SCHEMA "1"

/* ------------------------------------------------------------------ */
/* Small utilities                                                     */
/* ------------------------------------------------------------------ */

static char *vstrdup(const char *s) {
    size_t n;
    char *p;
    if (s == NULL) {
        return NULL;
    }
    n = strlen(s) + 1u;
    p = (char *)malloc(n);
    if (p == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    memcpy(p, s, n);
    return p;
}

static char *vstrndup(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1u);
    if (p == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    if (n > 0) {
        memcpy(p, s, n);
    }
    p[n] = '\0';
    return p;
}

static void i128_to_str(i128 x, char *buf, size_t cap) {
    char tmp[64];
    size_t n = 0;
    u128 mag;
    bool neg = x < 0;
    size_t i;
    if (cap == 0) {
        return;
    }
    if (neg) {
        mag = (u128)(-(x + 1)) + 1u;
    } else {
        mag = (u128)x;
    }
    if (mag == 0) {
        tmp[n++] = '0';
    }
    while (mag > 0) {
        tmp[n++] = (char)('0' + (int)(mag % 10u));
        mag /= 10u;
    }
    i = 0;
    if (neg && i + 1u < cap) {
        buf[i++] = '-';
    }
    while (n > 0 && i + 1u < cap) {
        buf[i++] = tmp[--n];
    }
    buf[i] = '\0';
}

static uint64_t fnv1a_bytes(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    if (p == NULL) {
        return h;
    }
    while (len > 0) {
        h ^= (uint64_t)*p++;
        h *= UINT64_C(1099511628211);
        len--;
    }
    return h;
}

static uint64_t fnv1a_str(uint64_t h, const char *s) {
    if (s == NULL) {
        return h;
    }
    while (*s != '\0') {
        h ^= (uint64_t)(unsigned char)*s++;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

/* ------------------------------------------------------------------ */
/* Types, variables, linear expressions, formulas                      */
/* ------------------------------------------------------------------ */

typedef struct VVar {
    char *name;
    TypeId type;
    bool is_bool;
    i128 lo;
    i128 hi;
} VVar;

typedef struct LinTerm {
    uint32_t var;
    i128 coef;
} LinTerm;

typedef struct LinExpr {
    i128 c;
    LinTerm *terms;
    size_t n;
} LinExpr;

typedef enum FKind {
    F_TRUE = 0,
    F_FALSE,
    F_NOT,
    F_AND,
    F_OR,
    F_CMP
} FKind;

typedef enum FCmpOp {
    FCMP_EQ = 0,
    FCMP_NE,
    FCMP_LT,
    FCMP_LE,
    FCMP_GT,
    FCMP_GE
} FCmpOp;

typedef struct FNode {
    FKind kind;
    FCmpOp op;
    struct FNode *a;
    struct FNode *b;
    LinExpr *lhs;
    LinExpr *rhs;
} FNode;

typedef struct SymVal {
    bool valid;
    bool is_bool;
    LinExpr *lin;
    FNode *bf;
} SymVal;

typedef struct Verifier {
    const Program *prog;
    const SourceFile *src;
    const char *path;
    Arena arena;
    VVar vars[V_MAX_VARS];
    size_t nvars;
    const char *unsup;
    bool overflow;
} Verifier;

static void vunsup(Verifier *v, const char *reason) {
    if (v->unsup == NULL) {
        v->unsup = reason;
    }
}

static TypeKind vtype_kind(const Verifier *v, TypeId t) {
    if ((size_t)t >= v->prog->ntypes) {
        return TY_VOID;
    }
    return v->prog->types[t].kind;
}

static bool vtype_is_bool(const Verifier *v, TypeId t) {
    return vtype_kind(v, t) == TY_BOOL;
}

static bool vtype_is_signed_int(const Verifier *v, TypeId t) {
    TypeKind k = vtype_kind(v, t);
    return k == TY_I32 || k == TY_I64;
}

static bool vtype_is_contract_scalar(const Verifier *v, TypeId t) {
    TypeKind k = vtype_kind(v, t);
    return k == TY_BOOL || k == TY_I32 || k == TY_I64 || k == TY_U32 ||
           k == TY_U64;
}

static bool vtype_range(const Verifier *v, TypeId t, i128 *lo, i128 *hi) {
    TypeKind k = vtype_kind(v, t);
    switch (k) {
    case TY_BOOL:
        *lo = 0;
        *hi = 1;
        return true;
    case TY_I32:
        *lo = -((i128)1 << 31);
        *hi = ((i128)1 << 31) - 1;
        return true;
    case TY_I64:
        *lo = -((i128)1 << 63);
        *hi = ((i128)1 << 63) - 1;
        return true;
    case TY_U32:
        *lo = 0;
        *hi = ((i128)1 << 32) - 1;
        return true;
    case TY_U64:
        *lo = 0;
        *hi = ((i128)1 << 64) - 1;
        return true;
    default:
        return false;
    }
}

static LinExpr *lin_new(Verifier *v, i128 c, LinTerm *terms, size_t n) {
    LinExpr *e = (LinExpr *)arena_alloc(&v->arena, sizeof(LinExpr));
    e->c = c;
    e->terms = NULL;
    e->n = 0;
    if (n > 0) {
        LinTerm *copy =
            (LinTerm *)arena_alloc(&v->arena, n * sizeof(LinTerm));
        size_t i;
        size_t out = 0;
        for (i = 0; i < n; i++) {
            if (terms[i].coef != 0) {
                size_t j;
                bool merged = false;
                for (j = 0; j < out; j++) {
                    if (copy[j].var == terms[i].var) {
                        copy[j].coef += terms[i].coef;
                        merged = true;
                        break;
                    }
                }
                if (!merged) {
                    copy[out].var = terms[i].var;
                    copy[out].coef = terms[i].coef;
                    out++;
                }
            }
        }
        {
            size_t w = 0;
            for (i = 0; i < out; i++) {
                if (copy[i].coef != 0) {
                    if (w != i) {
                        copy[w] = copy[i];
                    }
                    w++;
                }
            }
            out = w;
        }
        e->terms = copy;
        e->n = out;
    }
    return e;
}

static LinExpr *lin_const(Verifier *v, i128 c) {
    return lin_new(v, c, NULL, 0);
}

static LinExpr *lin_var(Verifier *v, uint32_t var) {
    LinTerm term;
    term.var = var;
    term.coef = 1;
    return lin_new(v, 0, &term, 1);
}

static LinExpr *lin_neg(Verifier *v, const LinExpr *a) {
    LinTerm *terms = NULL;
    size_t i;
    if (a->n > 0) {
        terms = (LinTerm *)arena_alloc(&v->arena,
                                       a->n * sizeof(LinTerm));
        for (i = 0; i < a->n; i++) {
            terms[i].var = a->terms[i].var;
            terms[i].coef = -a->terms[i].coef;
        }
    }
    return lin_new(v, -a->c, terms, a->n);
}

static LinExpr *lin_add2(Verifier *v, const LinExpr *a, const LinExpr *b,
                         bool subtract) {
    size_t n = a->n + b->n;
    LinTerm *terms = NULL;
    size_t i;
    if (n > 0) {
        terms = (LinTerm *)arena_alloc(&v->arena, n * sizeof(LinTerm));
        for (i = 0; i < a->n; i++) {
            terms[i] = a->terms[i];
        }
        for (i = 0; i < b->n; i++) {
            terms[a->n + i].var = b->terms[i].var;
            terms[a->n + i].coef =
                subtract ? -b->terms[i].coef : b->terms[i].coef;
        }
    }
    return lin_new(v, subtract ? a->c - b->c : a->c + b->c, terms, n);
}

static LinExpr *lin_scale(Verifier *v, const LinExpr *a, i128 k) {
    LinTerm *terms = NULL;
    size_t i;
    if (k == 0) {
        return lin_const(v, 0);
    }
    if (a->n > 0) {
        terms = (LinTerm *)arena_alloc(&v->arena,
                                       a->n * sizeof(LinTerm));
        for (i = 0; i < a->n; i++) {
            terms[i].var = a->terms[i].var;
            terms[i].coef = a->terms[i].coef * k;
        }
    }
    return lin_new(v, a->c * k, terms, a->n);
}

static bool lin_is_const(const LinExpr *a) {
    return a->n == 0;
}

static i128 lin_const_value(const LinExpr *a) {
    return a->c;
}

static bool vnew_var(Verifier *v, const char *name, TypeId type,
                     bool is_bool, uint32_t *out_idx) {
    i128 lo;
    i128 hi;
    size_t i;
    char unique[96];
    const char *use_name = name;
    if (v->nvars >= V_MAX_VARS) {
        vunsup(v, "variable budget exceeded");
        return false;
    }
    if (!vtype_range(v, type, &lo, &hi)) {
        vunsup(v, "contract variable type is not bool or integer");
        return false;
    }
    for (i = 0; i < v->nvars; i++) {
        if (strcmp(v->vars[i].name, use_name) == 0) {
            (void)snprintf(unique, sizeof(unique), "%s_%zu", use_name,
                           v->nvars);
            use_name = unique;
            break;
        }
    }
    *out_idx = (uint32_t)v->nvars;
    v->vars[v->nvars].name = vstrdup(use_name);
    v->vars[v->nvars].type = type;
    v->vars[v->nvars].is_bool = is_bool;
    v->vars[v->nvars].lo = lo;
    v->vars[v->nvars].hi = hi;
    v->nvars++;
    return true;
}

static FNode *fnode_new(Verifier *v, FKind kind) {
    FNode *f = (FNode *)arena_alloc(&v->arena, sizeof(FNode));
    f->kind = kind;
    return f;
}

static FNode *f_true(Verifier *v) {
    return fnode_new(v, F_TRUE);
}

static FNode *f_false(Verifier *v) {
    return fnode_new(v, F_FALSE);
}

static FNode *f_bool_const(Verifier *v, bool b) {
    return b ? f_true(v) : f_false(v);
}

static FNode *f_not(Verifier *v, FNode *a) {
    if (a->kind == F_TRUE) {
        return f_false(v);
    }
    if (a->kind == F_FALSE) {
        return f_true(v);
    }
    if (a->kind == F_NOT) {
        return a->a;
    }
    {
        FNode *n = fnode_new(v, F_NOT);
        n->a = a;
        return n;
    }
}

static FNode *f_and(Verifier *v, FNode *a, FNode *b) {
    if (a->kind == F_FALSE || b->kind == F_FALSE) {
        return f_false(v);
    }
    if (a->kind == F_TRUE) {
        return b;
    }
    if (b->kind == F_TRUE) {
        return a;
    }
    if (a == b) {
        return a;
    }
    {
        FNode *n = fnode_new(v, F_AND);
        n->a = a;
        n->b = b;
        return n;
    }
}

static FNode *f_or(Verifier *v, FNode *a, FNode *b) {
    if (a->kind == F_TRUE || b->kind == F_TRUE) {
        return f_true(v);
    }
    if (a->kind == F_FALSE) {
        return b;
    }
    if (b->kind == F_FALSE) {
        return a;
    }
    if (a == b) {
        return a;
    }
    {
        FNode *n = fnode_new(v, F_OR);
        n->a = a;
        n->b = b;
        return n;
    }
}

static FNode *f_cmp(Verifier *v, FCmpOp op, LinExpr *lhs, LinExpr *rhs) {
    FNode *n = fnode_new(v, F_CMP);
    n->op = op;
    n->lhs = lhs;
    n->rhs = rhs;
    return n;
}

static FNode *f_int_cmp(Verifier *v, BinOp op, LinExpr *lhs, LinExpr *rhs) {
    FCmpOp cop;
    switch (op) {
    case BIN_EQ: cop = FCMP_EQ; break;
    case BIN_NE: cop = FCMP_NE; break;
    case BIN_LT: cop = FCMP_LT; break;
    case BIN_LE: cop = FCMP_LE; break;
    case BIN_GT: cop = FCMP_GT; break;
    default: cop = FCMP_GE; break;
    }
    return f_cmp(v, cop, lhs, rhs);
}

static FNode *f_bool_eq2(Verifier *v, FNode *a, FNode *b, bool is_eq) {
    FNode *both = f_and(v, a, b);
    FNode *neither = f_and(v, f_not(v, a), f_not(v, b));
    FNode *eq = f_or(v, both, neither);
    return is_eq ? eq : f_not(v, eq);
}

/* ------------------------------------------------------------------ */
/* Contract expression conversion                                      */
/* ------------------------------------------------------------------ */

static bool eval_sym_expr(Verifier *v, Expr *e, SymVal *env, size_t env_n,
                          SymVal *out);

static SymVal sym_invalid(void) {
    SymVal s;
    memset(&s, 0, sizeof(s));
    return s;
}

static bool eval_sym_chain(Verifier *v, Expr *e, SymVal *env, size_t env_n,
                           SymVal *out) {
    Expr *first = e->u.chain.first;
    SymVal cur;
    size_t i;
    if (!eval_sym_expr(v, first, env, env_n, &cur)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        Expr *rhs_e = e->u.chain.rest[i];
        BinOp op = e->u.chain.ops[i].op;
        SymVal rhs;
        if (!eval_sym_expr(v, rhs_e, env, env_n, &rhs)) {
            return false;
        }
        if (op == BIN_AND || op == BIN_OR) {
            if (!cur.is_bool || !rhs.is_bool) {
                vunsup(v, "non-boolean logical operand in contract");
                return false;
            }
            cur.bf = (op == BIN_AND) ? f_and(v, cur.bf, rhs.bf)
                                     : f_or(v, cur.bf, rhs.bf);
            cur.lin = NULL;
            continue;
        }
        if (op == BIN_BITAND || op == BIN_BITOR || op == BIN_BITXOR ||
            op == BIN_SHL || op == BIN_SHR) {
            vunsup(v, "bitwise and shift operators are not supported in the verified fragment");
            return false;
        }
        if (op == BIN_ADD || op == BIN_SUB || op == BIN_MUL ||
            op == BIN_DIV || op == BIN_MOD) {
            TypeId ty = first->resolved_type;
            if (cur.is_bool || rhs.is_bool ||
                !vtype_is_signed_int(v, ty)) {
                vunsup(v, "unsigned or non-integer arithmetic in contract");
                return false;
            }
            if (op == BIN_ADD) {
                cur.lin = lin_add2(v, cur.lin, rhs.lin, false);
            } else if (op == BIN_SUB) {
                cur.lin = lin_add2(v, cur.lin, rhs.lin, true);
            } else if (op == BIN_MUL) {
                if (lin_is_const(cur.lin)) {
                    cur.lin = lin_scale(v, rhs.lin,
                                        lin_const_value(cur.lin));
                } else if (lin_is_const(rhs.lin)) {
                    cur.lin = lin_scale(v, cur.lin,
                                        lin_const_value(rhs.lin));
                } else {
                    vunsup(v, "nonlinear multiplication in contract");
                    return false;
                }
            } else {
                i128 a;
                i128 b;
                i128 r;
                if (!lin_is_const(cur.lin) || !lin_is_const(rhs.lin)) {
                    vunsup(v, "symbolic division or modulo in contract");
                    return false;
                }
                a = lin_const_value(cur.lin);
                b = lin_const_value(rhs.lin);
                if (b == 0) {
                    vunsup(v, "contract division by zero");
                    return false;
                }
                if (op == BIN_DIV) {
                    if ((a == -((i128)1 << 63) && b == -1)) {
                        vunsup(v, "contract division overflow");
                        return false;
                    }
                    r = a / b;
                } else {
                    if ((a == -((i128)1 << 63) && b == -1)) {
                        vunsup(v, "contract modulo overflow");
                        return false;
                    }
                    r = a % b;
                }
                cur.lin = lin_const(v, r);
            }
            cur.is_bool = false;
            continue;
        }
        /* Comparison or equality. */
        if (op == BIN_EQ || op == BIN_NE) {
            bool is_eq = (op == BIN_EQ);
            if (cur.is_bool && rhs.is_bool) {
                cur.bf = f_bool_eq2(v, cur.bf, rhs.bf, is_eq);
                cur.lin = NULL;
                continue;
            }
            if (cur.is_bool != rhs.is_bool) {
                vunsup(v, "contract comparison between bool and integer");
                return false;
            }
            cur.bf = f_int_cmp(v, op, cur.lin, rhs.lin);
            cur.is_bool = true;
            cur.lin = NULL;
            continue;
        }
        if (cur.is_bool || rhs.is_bool) {
            vunsup(v, "relational comparison on bool in contract");
            return false;
        }
        cur.bf = f_int_cmp(v, op, cur.lin, rhs.lin);
        cur.is_bool = true;
        cur.lin = NULL;
    }
    *out = cur;
    return true;
}

static bool eval_sym_expr(Verifier *v, Expr *e, SymVal *env, size_t env_n,
                          SymVal *out) {
    *out = sym_invalid();
    if (e == NULL) {
        return false;
    }
    if (e->has_int_const) {
        i128 mag = (i128)e->int_const_mag;
        LinExpr *lin = lin_const(v, e->int_const_neg ? -mag : mag);
        out->valid = true;
        out->is_bool = false;
        out->lin = lin;
        return true;
    }
    if (e->is_const && e->const_kind == CONST_BOOL) {
        out->valid = true;
        out->is_bool = true;
        out->bf = f_bool_const(v, e->const_bool);
        return true;
    }
    switch (e->kind) {
    case EX_INT: {
        LinExpr *lin = lin_const(v, (i128)e->u.int_lit.value);
        out->valid = true;
        out->is_bool = false;
        out->lin = lin;
        return true;
    }
    case EX_BOOL:
        out->valid = true;
        out->is_bool = true;
        out->bf = f_bool_const(v, e->u.bool_lit.value);
        return true;
    case EX_VAR: {
        uint32_t slot = e->local_slot;
        if (e->is_const) {
            vunsup(v, "contract constant is outside the verified fragment");
            return false;
        }
        if ((size_t)slot >= env_n || !env[slot].valid) {
            vunsup(v, "contract references a value outside the verified fragment");
            return false;
        }
        *out = env[slot];
        if (vtype_is_bool(v, e->resolved_type) != out->is_bool) {
            vunsup(v, "contract variable type mismatch");
            return false;
        }
        return true;
    }
    case EX_GROUP:
        if (!eval_sym_expr(v, e->u.group.inner, env, env_n, out)) {
            return false;
        }
        return true;
    case EX_UNARY: {
        SymVal in;
        if (!eval_sym_expr(v, e->u.unary.operand, env, env_n, &in)) {
            return false;
        }
        if (e->u.unary.op == UNARY_NEG) {
            if (in.is_bool) {
                vunsup(v, "arithmetic negation on bool in contract");
                return false;
            }
            out->valid = true;
            out->is_bool = false;
            out->lin = lin_neg(v, in.lin);
            return true;
        }
        if (e->u.unary.op == UNARY_NOT) {
            if (!in.is_bool) {
                vunsup(v, "logical negation on integer in contract");
                return false;
            }
            out->valid = true;
            out->is_bool = true;
            out->bf = f_not(v, in.bf);
            return true;
        }
        if (e->u.unary.op == UNARY_BITNOT) {
            vunsup(v, "bitwise not is not supported in the verified fragment");
            return false;
        }
        vunsup(v, "dereference is not supported in the verified fragment");
        return false;
    }
    case EX_CHAIN:
        return eval_sym_chain(v, e, env, env_n, out);
    case EX_CALL:
        vunsup(v, "function calls are not supported in the verified fragment");
        return false;
    case EX_METHOD_CALL:
        vunsup(v, "method calls are not supported in the verified fragment");
        return false;
    case EX_STR:
        vunsup(v, "string expressions are not supported in the verified fragment");
        return false;
    default:
        vunsup(v, "unsupported contract expression in the verified fragment");
        return false;
    }
}

/* ------------------------------------------------------------------ */
/* NNF, DNF, Fourier-Motzkin feasibility and model extraction          */
/* ------------------------------------------------------------------ */

static FNode *nnf(Verifier *v, FNode *f, bool neg) {
    switch (f->kind) {
    case F_TRUE:
        return f_bool_const(v, !neg);
    case F_FALSE:
        return f_bool_const(v, neg);
    case F_NOT:
        return nnf(v, f->a, !neg);
    case F_AND: {
        FNode *a = nnf(v, f->a, neg);
        FNode *b = nnf(v, f->b, neg);
        return neg ? f_or(v, a, b) : f_and(v, a, b);
    }
    case F_OR: {
        FNode *a = nnf(v, f->a, neg);
        FNode *b = nnf(v, f->b, neg);
        return neg ? f_and(v, a, b) : f_or(v, a, b);
    }
    case F_CMP: {
        FCmpOp op = f->op;
        if (!neg) {
            if (op == FCMP_NE) {
                return f_or(v, f_cmp(v, FCMP_LT, f->lhs, f->rhs),
                            f_cmp(v, FCMP_GT, f->lhs, f->rhs));
            }
            return f;
        }
        switch (op) {
        case FCMP_EQ:
            return f_or(v, f_cmp(v, FCMP_LT, f->lhs, f->rhs),
                        f_cmp(v, FCMP_GT, f->lhs, f->rhs));
        case FCMP_NE:
            return f_cmp(v, FCMP_EQ, f->lhs, f->rhs);
        case FCMP_LT:
            return f_cmp(v, FCMP_GE, f->lhs, f->rhs);
        case FCMP_LE:
            return f_cmp(v, FCMP_GT, f->lhs, f->rhs);
        case FCMP_GT:
            return f_cmp(v, FCMP_LE, f->lhs, f->rhs);
        case FCMP_GE:
            return f_cmp(v, FCMP_LT, f->lhs, f->rhs);
        }
        return f_false(v);
    }
    }
    return f_false(v);
}

typedef struct AtomList {
    FNode *atoms[V_MAX_ATOMS];
    size_t n;
} AtomList;

typedef struct Dnf {
    AtomList *items;
    size_t n;
    size_t cap;
} Dnf;

static void dnf_init(Dnf *d) {
    memset(d, 0, sizeof(*d));
}

static void dnf_free(Dnf *d) {
    free(d->items);
    memset(d, 0, sizeof(*d));
}

static bool dnf_push(Dnf *d, const AtomList *list) {
    if (d->n >= V_MAX_DISJUNCTS) {
        return false;
    }
    if (d->n == d->cap) {
        size_t new_cap = d->cap == 0 ? 8u : d->cap * 2u;
        AtomList *tmp;
        if (new_cap > V_MAX_DISJUNCTS) {
            new_cap = V_MAX_DISJUNCTS;
        }
        tmp = (AtomList *)realloc(d->items, new_cap * sizeof(AtomList));
        if (tmp == NULL) {
            internal_error_fatal("out of memory in verifier DNF");
        }
        d->items = tmp;
        d->cap = new_cap;
    }
    d->items[d->n++] = *list;
    return true;
}

static bool dnf_expand(Verifier *v, FNode *f, const Dnf *in, Dnf *out) {
    switch (f->kind) {
    case F_TRUE: {
        size_t i;
        for (i = 0; i < in->n; i++) {
            if (!dnf_push(out, &in->items[i])) {
                vunsup(v, "boolean disjunction budget exceeded");
                return false;
            }
        }
        return true;
    }
    case F_FALSE:
        return true;
    case F_AND: {
        Dnf tmp;
        bool ok;
        dnf_init(&tmp);
        if (!dnf_expand(v, f->a, in, &tmp)) {
            dnf_free(&tmp);
            return false;
        }
        ok = dnf_expand(v, f->b, &tmp, out);
        dnf_free(&tmp);
        return ok;
    }
    case F_OR:
        if (!dnf_expand(v, f->a, in, out)) {
            return false;
        }
        return dnf_expand(v, f->b, in, out);
    case F_CMP: {
        size_t i;
        for (i = 0; i < in->n; i++) {
            AtomList copy = in->items[i];
            if (copy.n >= V_MAX_ATOMS) {
                vunsup(v, "boolean atom budget exceeded");
                return false;
            }
            copy.atoms[copy.n++] = f;
            if (!dnf_push(out, &copy)) {
                vunsup(v, "boolean disjunction budget exceeded");
                return false;
            }
        }
        return true;
    }
    case F_NOT:
        return dnf_expand(v, nnf(v, f, false), in, out);
    }
    return false;
}

typedef struct FmC {
    i128 a[V_MAX_VARS];
    i128 b;
} FmC;

typedef struct FmSys {
    FmC *cs;
    size_t n;
    size_t cap;
} FmSys;

static void fm_free(FmSys *s) {
    free(s->cs);
    memset(s, 0, sizeof(*s));
}

static bool fm_add(FmSys *s, const FmC *c, bool *contradiction) {
    bool all_zero = true;
    size_t i;
    for (i = 0; i < V_MAX_VARS; i++) {
        if (c->a[i] != 0) {
            all_zero = false;
            break;
        }
    }
    if (all_zero) {
        if (c->b < 0) {
            *contradiction = true;
        }
        return true;
    }
    if (s->n >= V_MAX_CONSTRAINTS) {
        return false;
    }
    if (s->n == s->cap) {
        size_t new_cap = s->cap == 0 ? 16u : s->cap * 2u;
        FmC *tmp;
        if (new_cap > V_MAX_CONSTRAINTS) {
            new_cap = V_MAX_CONSTRAINTS;
        }
        tmp = (FmC *)realloc(s->cs, new_cap * sizeof(FmC));
        if (tmp == NULL) {
            internal_error_fatal("out of memory in verifier solver");
        }
        s->cs = tmp;
        s->cap = new_cap;
    }
    s->cs[s->n++] = *c;
    return true;
}

#define I128_LIMIT (((i128)1) << 120)

static bool i128_abs_safe(i128 x, i128 *out) {
    if (x == -I128_LIMIT) {
        return false;
    }
    *out = x < 0 ? -x : x;
    return true;
}

static bool safe_mul(i128 a, i128 b, i128 *out) {
    i128 aa;
    i128 bb;
    if (a == 0 || b == 0) {
        *out = 0;
        return true;
    }
    if (!i128_abs_safe(a, &aa) || !i128_abs_safe(b, &bb)) {
        return false;
    }
    if (aa > I128_LIMIT / bb) {
        return false;
    }
    *out = a * b;
    if (*out > I128_LIMIT || *out < -I128_LIMIT) {
        return false;
    }
    return true;
}

static bool safe_add(i128 a, i128 b, i128 *out) {
    i128 r;
    if ((b > 0 && a > I128_LIMIT - b) ||
        (b < 0 && a < -I128_LIMIT - b)) {
        return false;
    }
    r = a + b;
    *out = r;
    return true;
}

static bool atom_to_conj(Verifier *v, FNode *atom, FmSys *sys,
                         bool *contradiction) {
    LinExpr *diff;
    LinExpr *neg = NULL;
    FmC c;
    memset(&c, 0, sizeof(c));
    if (atom->kind != F_CMP) {
        vunsup(v, "internal verifier formula error");
        return false;
    }
    diff = lin_add2(v, atom->lhs, atom->rhs, true);
    switch (atom->op) {
    case FCMP_EQ:
        neg = lin_neg(v, diff);
        if (!atom_to_conj(v, f_cmp(v, FCMP_LE, diff, lin_const(v, 0)),
                          sys, contradiction)) {
            return false;
        }
        if (*contradiction) {
            return true;
        }
        return atom_to_conj(v, f_cmp(v, FCMP_LE, neg, lin_const(v, 0)),
                            sys, contradiction);
    case FCMP_LE:
    case FCMP_LT: {
        size_t i;
        LinExpr *zero;
        if (diff->n > V_MAX_VARS) {
            vunsup(v, "contract expression too large");
            return false;
        }
        for (i = 0; i < diff->n; i++) {
            if (diff->terms[i].var >= v->nvars) {
                vunsup(v, "internal verifier variable error");
                return false;
            }
            c.a[diff->terms[i].var] = diff->terms[i].coef;
        }
        zero = lin_const(v, 0);
        c.b = (atom->op == FCMP_LT ? (i128)-1 : (i128)0) - diff->c;
        (void)zero;
        return fm_add(sys, &c, contradiction);
    }
    case FCMP_GE:
    case FCMP_GT:
        neg = lin_neg(v, diff);
        return atom_to_conj(
            v, f_cmp(v, atom->op == FCMP_GT ? FCMP_LT : FCMP_LE, neg,
                     lin_const(v, 0)),
            sys, contradiction);
    case FCMP_NE:
        vunsup(v, "internal verifier NE atom");
        return false;
    }
    return false;
}

static bool fm_build_initial(Verifier *v, const AtomList *atoms, FmSys *sys,
                             bool *contradiction) {
    size_t i;
    for (i = 0; i < v->nvars; i++) {
        FmC c;
        memset(&c, 0, sizeof(c));
        c.a[i] = 1;
        c.b = v->vars[i].hi;
        if (!fm_add(sys, &c, contradiction) || *contradiction) {
            return !*contradiction;
        }
        memset(&c, 0, sizeof(c));
        c.a[i] = -1;
        c.b = -v->vars[i].lo;
        if (!fm_add(sys, &c, contradiction) || *contradiction) {
            return !*contradiction;
        }
    }
    for (i = 0; i < atoms->n; i++) {
        if (!atom_to_conj(v, atoms->atoms[i], sys, contradiction)) {
            return false;
        }
        if (*contradiction) {
            return false;
        }
    }
    return true;
}

/* Returns false on solver budget/overflow error; *contradiction is set on
 * exact unsatisfiability. */
static bool fm_eliminate(Verifier *v, const FmSys *cur, size_t k,
                         FmSys *next, bool *contradiction) {
    size_t i;
    size_t j;
    size_t *pos;
    size_t *neg;
    size_t npos = 0;
    size_t nneg = 0;
    if (cur->n > 0) {
        pos = (size_t *)malloc(cur->n * sizeof(size_t));
        neg = (size_t *)malloc(cur->n * sizeof(size_t));
        if (pos == NULL || neg == NULL) {
            free(pos);
            free(neg);
            internal_error_fatal("out of memory in verifier solver");
        }
    } else {
        pos = NULL;
        neg = NULL;
    }
    for (i = 0; i < cur->n; i++) {
        i128 a = cur->cs[i].a[k];
        if (a > 0) {
            pos[npos++] = i;
        } else if (a < 0) {
            neg[nneg++] = i;
        } else {
            if (!fm_add(next, &cur->cs[i], contradiction)) {
                free(pos);
                free(neg);
                vunsup(v, "solver constraint budget exceeded");
                return false;
            }
            if (*contradiction) {
                free(pos);
                free(neg);
                return true;
            }
        }
    }
    for (i = 0; i < nneg; i++) {
        const FmC *L = &cur->cs[neg[i]];
        for (j = 0; j < npos; j++) {
            const FmC *U = &cur->cs[pos[j]];
            FmC nc;
            i128 mult_l = U->a[k];
            i128 mult_u = -L->a[k];
            size_t t;
            bool ok = true;
            memset(&nc, 0, sizeof(nc));
            for (t = 0; t < V_MAX_VARS; t++) {
                i128 p1;
                i128 p2;
                i128 sum;
                if (!safe_mul(mult_l, L->a[t], &p1) ||
                    !safe_mul(mult_u, U->a[t], &p2) ||
                    !safe_add(p1, p2, &sum)) {
                    ok = false;
                    break;
                }
                nc.a[t] = (t == k) ? 0 : sum;
            }
            if (ok) {
                i128 b1;
                i128 b2;
                i128 bsum;
                if (!safe_mul(mult_l, L->b, &b1) ||
                    !safe_mul(mult_u, U->b, &b2) ||
                    !safe_add(b1, b2, &bsum)) {
                    ok = false;
                } else {
                    nc.b = bsum;
                }
            }
            if (!ok) {
                free(pos);
                free(neg);
                vunsup(v, "solver arithmetic budget exceeded");
                return false;
            }
            if (!fm_add(next, &nc, contradiction)) {
                free(pos);
                free(neg);
                vunsup(v, "solver constraint budget exceeded");
                return false;
            }
            if (*contradiction) {
                free(pos);
                free(neg);
                return true;
            }
        }
    }
    free(pos);
    free(neg);
    return true;
}

static i128 floor_div(i128 n, i128 d) {
    i128 q = n / d;
    i128 r = n % d;
    if (r != 0 && ((r < 0) != (d < 0))) {
        q--;
    }
    return q;
}

static i128 ceil_div(i128 n, i128 d) {
    i128 q = n / d;
    i128 r = n % d;
    if (r != 0 && ((r > 0) == (d > 0))) {
        q++;
    }
    return q;
}

static bool f_eval(const FNode *f, const i128 *vals);

static i128 lin_eval(const LinExpr *e, const i128 *vals) {
    i128 r = e->c;
    size_t i;
    for (i = 0; i < e->n; i++) {
        r += e->terms[i].coef * vals[e->terms[i].var];
    }
    return r;
}

static bool f_eval(const FNode *f, const i128 *vals) {
    switch (f->kind) {
    case F_TRUE:
        return true;
    case F_FALSE:
        return false;
    case F_NOT:
        return !f_eval(f->a, vals);
    case F_AND:
        return f_eval(f->a, vals) && f_eval(f->b, vals);
    case F_OR:
        return f_eval(f->a, vals) || f_eval(f->b, vals);
    case F_CMP: {
        i128 l = lin_eval(f->lhs, vals);
        i128 r = lin_eval(f->rhs, vals);
        switch (f->op) {
        case FCMP_EQ: return l == r;
        case FCMP_NE: return l != r;
        case FCMP_LT: return l < r;
        case FCMP_LE: return l <= r;
        case FCMP_GT: return l > r;
        case FCMP_GE: return l >= r;
        }
        return false;
    }
    }
    return false;
}

typedef enum SolveStatus {
    SOLVE_UNSAT = 0,
    SOLVE_SAT,
    SOLVE_UNKNOWN
} SolveStatus;

typedef struct SolveModel {
    bool has;
    i128 vals[V_MAX_VARS];
} SolveModel;

static SolveStatus fm_solve_conj(Verifier *v, const AtomList *atoms,
                                 SolveModel *out_model, const char **note) {
    FmSys *levels;
    size_t k;
    FmC initial;
    FmSys start;
    bool contradiction = false;
    bool ok = true;
    SolveStatus status = SOLVE_UNKNOWN;
    memset(&initial, 0, sizeof(initial));
    (void)initial;
    memset(&start, 0, sizeof(start));
    if (v->nvars == 0) {
        if (!fm_build_initial(v, atoms, &start, &contradiction)) {
            fm_free(&start);
            return SOLVE_UNSAT;
        }
        fm_free(&start);
        out_model->has = true;
        memset(out_model->vals, 0, sizeof(out_model->vals));
        return SOLVE_SAT;
    }
    levels = (FmSys *)calloc(v->nvars + 1u, sizeof(FmSys));
    if (levels == NULL) {
        internal_error_fatal("out of memory in verifier solver");
    }
    if (!fm_build_initial(v, atoms, &levels[0], &contradiction)) {
        fm_free(&levels[0]);
        free(levels);
        *note = contradiction ? NULL : v->unsup;
        return SOLVE_UNSAT;
    }
    if (contradiction) {
        fm_free(&levels[0]);
        free(levels);
        return SOLVE_UNSAT;
    }
    for (k = 0; k < v->nvars; k++) {
        contradiction = false;
        if (!fm_eliminate(v, &levels[k], k, &levels[k + 1],
                          &contradiction)) {
            ok = false;
            break;
        }
        if (contradiction) {
            status = SOLVE_UNSAT;
            ok = false;
            break;
        }
    }
    if (ok) {
        for (k = 0; k < levels[v->nvars].n; k++) {
            if (levels[v->nvars].cs[k].b < 0) {
                status = SOLVE_UNSAT;
                ok = false;
                break;
            }
        }
        if (ok) {
            i128 vals[V_MAX_VARS];
            bool has_val[V_MAX_VARS];
            bool model_ok = true;
            memset(vals, 0, sizeof(vals));
            memset(has_val, 0, sizeof(has_val));
            for (k = v->nvars; k > 0; k--) {
                size_t idx = k - 1u;
                bool has_lo = false;
                bool has_hi = false;
                i128 lo = 0;
                i128 hi = 0;
                size_t ci;
                for (ci = 0; ci < levels[idx].n; ci++) {
                    const FmC *c = &levels[idx].cs[ci];
                    i128 rhs = c->b;
                    i128 a = c->a[idx];
                    size_t j;
                    bool sub_ok = true;
                    for (j = idx + 1u; j < v->nvars; j++) {
                        i128 prod;
                        if (c->a[j] == 0) {
                            continue;
                        }
                        if (!has_val[j] ||
                            !safe_mul(c->a[j], vals[j], &prod) ||
                            !safe_add(rhs, -prod, &rhs)) {
                            sub_ok = false;
                            break;
                        }
                    }
                    if (!sub_ok) {
                        model_ok = false;
                        break;
                    }
                    if (a > 0) {
                        i128 ub = floor_div(rhs, a);
                        if (!has_hi || ub < hi) {
                            hi = ub;
                            has_hi = true;
                        }
                    } else if (a < 0) {
                        i128 lb = ceil_div(-rhs, -a);
                        if (!has_lo || lb > lo) {
                            lo = lb;
                            has_lo = true;
                        }
                    } else if (rhs < 0) {
                        model_ok = false;
                        break;
                    }
                }
                if (!model_ok) {
                    break;
                }
                if (has_lo && has_hi && lo > hi) {
                    model_ok = false;
                    break;
                }
                {
                    i128 vchosen = 0;
                    if (has_lo && vchosen < lo) {
                        vchosen = lo;
                    }
                    if (has_hi && vchosen > hi) {
                        vchosen = hi;
                    }
                    vals[idx] = vchosen;
                    has_val[idx] = true;
                }
            }
            if (model_ok) {
                size_t ci;
                for (ci = 0; ci < levels[0].n; ci++) {
                    const FmC *c = &levels[0].cs[ci];
                    i128 sum = c->b;
                    size_t j;
                    for (j = 0; j < v->nvars; j++) {
                        sum -= c->a[j] * vals[j];
                    }
                    if (sum < 0) {
                        model_ok = false;
                        break;
                    }
                }
            }
            if (model_ok) {
                out_model->has = true;
                memcpy(out_model->vals, vals, sizeof(vals));
                status = SOLVE_SAT;
            } else {
                vunsup(v, "integer model reconstruction failed");
                status = SOLVE_UNKNOWN;
            }
        }
    }
    for (k = 0; k <= v->nvars; k++) {
        fm_free(&levels[k]);
    }
    free(levels);
    return status;
}

static SolveStatus solve_formula(Verifier *v, FNode *f, SolveModel *out_model,
                                 const char **note) {
    FNode *nn;
    Dnf input;
    Dnf disj;
    size_t i;
    bool ok;
    bool any_unknown = false;
    const char *why = NULL;
    memset(out_model, 0, sizeof(*out_model));
    *note = NULL;
    nn = nnf(v, f, false);
    dnf_init(&input);
    dnf_init(&disj);
    {
        AtomList empty;
        memset(&empty, 0, sizeof(empty));
        if (!dnf_push(&input, &empty)) {
            dnf_free(&input);
            return SOLVE_UNKNOWN;
        }
    }
    ok = dnf_expand(v, nn, &input, &disj);
    dnf_free(&input);
    if (!ok) {
        dnf_free(&disj);
        *note = v->unsup != NULL ? v->unsup : "formula budget exceeded";
        return SOLVE_UNKNOWN;
    }
    if (disj.n == 0) {
        dnf_free(&disj);
        return SOLVE_UNSAT;
    }
    for (i = 0; i < disj.n; i++) {
        SolveModel model;
        const char *cn = NULL;
        SolveStatus st = fm_solve_conj(v, &disj.items[i], &model, &cn);
        if (st == SOLVE_SAT) {
            if (f_eval(f, model.vals)) {
                *out_model = model;
                dnf_free(&disj);
                return SOLVE_SAT;
            }
            any_unknown = true;
            why = "solver model failed validation";
        } else if (st == SOLVE_UNKNOWN) {
            any_unknown = true;
            why = cn != NULL ? cn : v->unsup;
        }
    }
    dnf_free(&disj);
    if (any_unknown) {
        *note = why != NULL ? why : "verifier solver budget exceeded";
        return SOLVE_UNKNOWN;
    }
    return SOLVE_UNSAT;
}

/* ------------------------------------------------------------------ */
/* SMT-LIB2 rendering for hashes and external solvers                  */
/* ------------------------------------------------------------------ */

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} StrBuf;

static void sb_init(StrBuf *b) {
    memset(b, 0, sizeof(*b));
}

static void sb_free(StrBuf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static void sb_reserve(StrBuf *b, size_t extra) {
    size_t need;
    size_t new_cap;
    char *tmp;
    if (b->failed) {
        return;
    }
    if (util_add_overflow(b->len, extra, &need) ||
        util_add_overflow(need, 1u, &need)) {
        b->failed = true;
        return;
    }
    if (need <= b->cap) {
        return;
    }
    new_cap = b->cap == 0 ? 512u : b->cap;
    while (new_cap < need) {
        new_cap *= 2u;
    }
    tmp = (char *)realloc(b->data, new_cap);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = new_cap;
}

static void sb_bytes(StrBuf *b, const char *s, size_t n) {
    if (b->failed || n == 0) {
        return;
    }
    sb_reserve(b, n);
    if (b->failed) {
        return;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_str(StrBuf *b, const char *s) {
    sb_bytes(b, s, strlen(s));
}

static void sb_i128(StrBuf *b, i128 x) {
    char buf[80];
    i128_to_str(x, buf, sizeof(buf));
    sb_str(b, buf);
}

static void sb_smt_lin(StrBuf *b, const LinExpr *e, const Verifier *v) {
    size_t i;
    bool any = false;
    if (e->n == 0) {
        sb_i128(b, e->c);
        return;
    }
    sb_str(b, "(+");
    if (e->c != 0) {
        sb_str(b, " ");
        sb_i128(b, e->c);
    }
    for (i = 0; i < e->n; i++) {
        const LinTerm *t = &e->terms[i];
        i128 coef = t->coef;
        sb_str(b, " ");
        if (coef == 1) {
            sb_str(b, v->vars[t->var].name);
        } else if (coef == -1) {
            sb_str(b, "(- ");
            sb_str(b, v->vars[t->var].name);
            sb_str(b, ")");
        } else {
            sb_str(b, "(* ");
            sb_i128(b, coef);
            sb_str(b, " ");
            sb_str(b, v->vars[t->var].name);
            sb_str(b, ")");
        }
        any = true;
    }
    (void)any;
    sb_str(b, ")");
}

static void sb_smt_formula(StrBuf *b, const FNode *f, const Verifier *v) {
    switch (f->kind) {
    case F_TRUE:
        sb_str(b, "true");
        break;
    case F_FALSE:
        sb_str(b, "false");
        break;
    case F_NOT:
        sb_str(b, "(not ");
        sb_smt_formula(b, f->a, v);
        sb_str(b, ")");
        break;
    case F_AND:
        sb_str(b, "(and ");
        sb_smt_formula(b, f->a, v);
        sb_str(b, " ");
        sb_smt_formula(b, f->b, v);
        sb_str(b, ")");
        break;
    case F_OR:
        sb_str(b, "(or ");
        sb_smt_formula(b, f->a, v);
        sb_str(b, " ");
        sb_smt_formula(b, f->b, v);
        sb_str(b, ")");
        break;
    case F_CMP: {
        const char *op;
        bool neg = false;
        switch (f->op) {
        case FCMP_EQ: op = "="; break;
        case FCMP_NE: op = "="; neg = true; break;
        case FCMP_LT: op = "<"; break;
        case FCMP_LE: op = "<="; break;
        case FCMP_GT: op = ">"; break;
        case FCMP_GE: op = ">="; break;
        default: op = "="; break;
        }
        if (neg) {
            sb_str(b, "(not ");
        }
        sb_str(b, "(");
        sb_str(b, op);
        sb_str(b, " ");
        sb_smt_lin(b, f->lhs, v);
        sb_str(b, " ");
        sb_smt_lin(b, f->rhs, v);
        sb_str(b, ")");
        if (neg) {
            sb_str(b, ")");
        }
        break;
    }
    }
}

static char *smt_problem(Verifier *v, FNode *f, size_t *out_len) {
    StrBuf b;
    size_t i;
    sb_init(&b);
    sb_str(&b, "(set-logic QF_LIA)\n");
    for (i = 0; i < v->nvars; i++) {
        sb_str(&b, "(declare-const ");
        sb_str(&b, v->vars[i].name);
        sb_str(&b, " Int)\n");
    }
    for (i = 0; i < v->nvars; i++) {
        sb_str(&b, "(assert (and (<= ");
        sb_i128(&b, v->vars[i].lo);
        sb_str(&b, " ");
        sb_str(&b, v->vars[i].name);
        sb_str(&b, ") (<= ");
        sb_str(&b, v->vars[i].name);
        sb_str(&b, " ");
        sb_i128(&b, v->vars[i].hi);
        sb_str(&b, ")))\n");
    }
    sb_str(&b, "(assert ");
    sb_smt_formula(&b, f, v);
    sb_str(&b, ")\n(check-sat)\n");
    if (b.failed) {
        sb_free(&b);
        return NULL;
    }
    if (out_len != NULL) {
        *out_len = b.len;
    }
    return b.data;
}

/* ------------------------------------------------------------------ */
/* Filesystem helpers, cache, and external solver invocation           */
/* ------------------------------------------------------------------ */

static long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (long)ts.tv_sec * 1000L + (long)(ts.tv_nsec / 1000000L);
}

static bool ensure_dir(const char *path) {
    char *tmp = vstrdup(path);
    size_t len = strlen(tmp);
    size_t i;
    bool ok = true;
    for (i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (tmp[0] != '\0' &&
                mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                ok = false;
                break;
            }
            tmp[i] = '/';
        }
    }
    if (ok && mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        ok = false;
    }
    free(tmp);
    return ok;
}

static char *path_join2(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    bool slash = la > 0 && a[la - 1u] != '/';
    size_t need = la + lb + (slash ? 2u : 1u);
    char *out = (char *)malloc(need);
    if (out == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    memcpy(out, a, la);
    if (slash) {
        out[la] = '/';
        memcpy(out + la + 1u, b, lb);
    } else {
        memcpy(out + la, b, lb);
    }
    out[need - 1u] = '\0';
    return out;
}

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

static bool write_text_file(const char *path, const char *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    size_t off = 0;
    if (fd < 0) {
        return false;
    }
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            (void)close(fd);
            return false;
        }
        off += (size_t)n;
    }
    return close(fd) == 0;
}

static char *read_text_file(const char *path, size_t *out_len) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    char *buf;
    size_t off = 0;
    if (fd < 0) {
        return NULL;
    }
    if (fstat(fd, &st) != 0 || st.st_size < 0 ||
        (uint64_t)st.st_size > (uint64_t)1024u * 1024u) {
        (void)close(fd);
        return NULL;
    }
    buf = (char *)malloc((size_t)st.st_size + 1u);
    if (buf == NULL) {
        (void)close(fd);
        internal_error_fatal("out of memory in verifier");
    }
    while (off < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + off, (size_t)st.st_size - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            (void)close(fd);
            return NULL;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    (void)close(fd);
    buf[off] = '\0';
    if (out_len != NULL) {
        *out_len = off;
    }
    return buf;
}

static const char *solver_identity(const VerifyOptions *opts) {
    if (opts->solver != NULL && opts->solver[0] != '\0' &&
        strcmp(opts->solver, "builtin") != 0) {
        return opts->solver;
    }
    return V_SOLVER_BUILTIN;
}

static bool solver_is_external(const VerifyOptions *opts) {
    return opts->solver != NULL && opts->solver[0] != '\0' &&
           strcmp(opts->solver, "builtin") != 0;
}

static char *cache_key_for(const char *ob_hash, const VerifyOptions *opts) {
    char keybuf[1024];
    char hex[17];
    uint64_t h = UINT64_C(1469598103934665603);
    int n;
    n = snprintf(keybuf, sizeof(keybuf), "%s|%s|%s|%s|%s", ob_hash,
                 solver_identity(opts), AEGIR_VERSION, V_AXIOMS_VERSION,
                 V_CACHE_SCHEMA);
    if (n < 0 || (size_t)n >= sizeof(keybuf)) {
        return vstrdup("permanent");
    }
    h = fnv1a_bytes(h, keybuf, (size_t)n);
    snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)h);
    return vstrdup(hex);
}

static void sanitize_note(char *s) {
    size_t i;
    if (s == NULL) {
        return;
    }
    for (i = 0; s[i] != '\0'; i++) {
        if (s[i] == '\n' || s[i] == '\r') {
            s[i] = ' ';
        }
    }
}

static bool cache_load(const char *path, const char *key,
                       VerifyObligation *ob) {
    char *data = read_text_file(path, NULL);
    char *line;
    char *save = NULL;
    bool header = false;
    bool key_ok = false;
    bool status_ok = false;
    VerifyStatus status = VERIFY_UNKNOWN;
    long time_ms = 0;
    char *note = NULL;
    VerifyModelEntry *model = NULL;
    size_t nmodel = 0;
    size_t mcap = 0;
    if (data == NULL) {
        return false;
    }
    line = strtok_r(data, "\n", &save);
    if (line != NULL && strcmp(line, "aegir-verify-cache-1") == 0) {
        header = true;
        line = strtok_r(NULL, "\n", &save);
    }
    while (header && line != NULL) {
        if (strncmp(line, "key=", 4) == 0) {
            key_ok = (strcmp(line + 4, key) == 0);
        } else if (strncmp(line, "status=", 7) == 0) {
            const char *s = line + 7;
            if (strcmp(s, "proved") == 0) {
                status = VERIFY_PROVED;
                status_ok = true;
            } else if (strcmp(s, "failed") == 0) {
                status = VERIFY_FAILED;
                status_ok = true;
            } else if (strcmp(s, "unknown") == 0) {
                status = VERIFY_UNKNOWN;
                status_ok = true;
            } else if (strcmp(s, "runtime") == 0) {
                status = VERIFY_RUNTIME;
                status_ok = true;
            }
        } else if (strncmp(line, "time_ms=", 8) == 0) {
            time_ms = strtol(line + 8, NULL, 10);
        } else if (strncmp(line, "note=", 5) == 0) {
            free(note);
            note = vstrdup(line + 5);
        } else if (strncmp(line, "model=", 6) == 0) {
            char *eq = strchr(line + 6, '=');
            if (eq != NULL && eq > line + 6) {
                if (nmodel == mcap) {
                    size_t new_cap = mcap == 0 ? 4u : mcap * 2u;
                    VerifyModelEntry *tmp = (VerifyModelEntry *)realloc(
                        model, new_cap * sizeof(VerifyModelEntry));
                    if (tmp == NULL) {
                        internal_error_fatal("out of memory in verifier cache");
                    }
                    model = tmp;
                    mcap = new_cap;
                }
                *eq = '\0';
                model[nmodel].name = vstrdup(line + 6);
                model[nmodel].value = vstrdup(eq + 1);
                nmodel++;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
    if (!header || !key_ok || !status_ok) {
        free(note);
        {
            size_t i;
            for (i = 0; i < nmodel; i++) {
                free(model[i].name);
                free(model[i].value);
            }
        }
        free(model);
        return false;
    }
    ob->status = status;
    ob->solver_time_ms = time_ms;
    ob->note = note;
    ob->model = model;
    ob->nmodel = nmodel;
    return true;
}

static bool cache_store(const char *path, const char *key,
                        const VerifyObligation *ob) {
    StrBuf b;
    size_t i;
    char num[64];
    bool ok;
    sb_init(&b);
    sb_str(&b, "aegir-verify-cache-1\nkey=");
    sb_str(&b, key);
    sb_str(&b, "\nstatus=");
    sb_str(&b, ob->status == VERIFY_PROVED ? "proved" :
                ob->status == VERIFY_FAILED ? "failed" :
                ob->status == VERIFY_RUNTIME ? "runtime" : "unknown");
    sb_str(&b, "\ntime_ms=");
    snprintf(num, sizeof(num), "%ld", ob->solver_time_ms);
    sb_str(&b, num);
    sb_str(&b, "\nnote=");
    if (ob->note != NULL) {
        char *n = vstrdup(ob->note);
        sanitize_note(n);
        sb_str(&b, n);
        free(n);
    }
    sb_str(&b, "\n");
    for (i = 0; i < ob->nmodel; i++) {
        char *n = vstrdup(ob->model[i].name);
        sanitize_note(n);
        sb_str(&b, "model=");
        sb_str(&b, n);
        sb_str(&b, "=");
        sb_str(&b, ob->model[i].value);
        sb_str(&b, "\n");
        free(n);
    }
    ok = !b.failed && write_text_file(path, b.data, b.len);
    sb_free(&b);
    return ok;
}

static int parse_solver_verdict(const char *out, size_t len) {
    size_t i = 0;
    while (i < len && (out[i] == ' ' || out[i] == '\t' ||
                       out[i] == '\r' || out[i] == '\n')) {
        i++;
    }
    if (i + 5u <= len && memcmp(out + i, "unsat", 5) == 0 &&
        (i + 5u == len || !((out[i + 5u] >= 'a' && out[i + 5u] <= 'z') ||
                            (out[i + 5u] >= 'A' && out[i + 5u] <= 'Z') ||
                            (out[i + 5u] >= '0' && out[i + 5u] <= '9')))) {
        return 0;
    }
    if (i + 3u <= len && memcmp(out + i, "sat", 3) == 0 &&
        (i + 3u == len || !((out[i + 3u] >= 'a' && out[i + 3u] <= 'z') ||
                            (out[i + 3u] >= 'A' && out[i + 3u] <= 'Z') ||
                            (out[i + 3u] >= '0' && out[i + 3u] <= '9')))) {
        return 1;
    }
    if (i + 7u <= len && memcmp(out + i, "unknown", 7) == 0) {
        return 2;
    }
    return 3;
}

static void parse_z3_model(Verifier *v, const char *out, size_t len,
                           VerifyObligation *ob) {
    size_t pos = 0;
    while (pos + 12u < len) {
        const char *found = NULL;
        size_t i;
        for (i = pos; i + 12u <= len; i++) {
            if (memcmp(out + i, "(define-fun ", 12) == 0) {
                found = out + i;
                break;
            }
        }
        if (found == NULL) {
            break;
        }
        i = (size_t)(found - out) + 12u;
        {
            size_t name_start = i;
            size_t name_end;
            size_t p;
            char *name;
            while (i < len && out[i] != ' ' && out[i] != '\t' &&
                   out[i] != '\n' && out[i] != '\r' && out[i] != ')') {
                i++;
            }
            name_end = i;
            name = vstrndup(out + name_start, name_end - name_start);
            p = i;
            while (p + 7u <= len && memcmp(out + p, "() Int ", 7) != 0 &&
                   memcmp(out + p, "() Bool ", 8) != 0) {
                p++;
            }
            if (p + 7u <= len) {
                bool is_bool = (memcmp(out + p, "() Bool", 7) == 0);
                size_t val_start;
                size_t val_end;
                char *val;
                uint32_t vi;
                p += is_bool ? 8u : 7u;
                while (p < len && (out[p] == ' ' || out[p] == '\t')) {
                    p++;
                }
                val_start = p;
                while (p < len && out[p] != ')' && out[p] != '\n' &&
                       out[p] != '\r' && out[p] != ' ') {
                    p++;
                }
                val_end = p;
                val = vstrndup(out + val_start, val_end - val_start);
                for (vi = 0; vi < v->nvars; vi++) {
                    if (strcmp(v->vars[vi].name, name) == 0) {
                        VerifyModelEntry *tmp = (VerifyModelEntry *)realloc(
                            ob->model,
                            (ob->nmodel + 1u) * sizeof(VerifyModelEntry));
                        if (tmp == NULL) {
                            internal_error_fatal("out of memory in verifier");
                        }
                        ob->model = tmp;
                        ob->model[ob->nmodel].name = vstrdup(name);
                        if (is_bool) {
                            ob->model[ob->nmodel].value =
                                vstrdup(strcmp(val, "true") == 0 ? "1" : "0");
                        } else {
                            ob->model[ob->nmodel].value = vstrdup(val);
                        }
                        ob->nmodel++;
                        break;
                    }
                }
                free(val);
            }
            free(name);
        }
        pos = i + 1u;
    }
}

static int run_external_solver(const char *solver, const char *smt,
                               long timeout_ms, char **out_stdout,
                               size_t *out_len, long *elapsed_ms) {
    int in_pipe[2];
    int out_pipe[2];
    int devnull;
    pid_t pid;
    char *solver_arg = vstrdup(solver);
    size_t total = strlen(smt);
    size_t written = 0;
    StrBuf out;
    long start = now_ms();
    bool timed_out = false;
    bool write_failed = false;
    int status = 0;
    sb_init(&out);
    *out_stdout = NULL;
    *out_len = 0;
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
        if (in_pipe[0] >= 0) {
            (void)close(in_pipe[0]);
            (void)close(in_pipe[1]);
        }
        free(solver_arg);
        return -1;
    }
    devnull = open("/dev/null", O_WRONLY);
    pid = fork();
    if (pid < 0) {
        (void)close(in_pipe[0]);
        (void)close(in_pipe[1]);
        (void)close(out_pipe[0]);
        (void)close(out_pipe[1]);
        if (devnull >= 0) {
            (void)close(devnull);
        }
        free(solver_arg);
        return -1;
    }
    if (pid == 0) {
        char *argv[4];
        (void)close(in_pipe[1]);
        (void)close(out_pipe[0]);
        if (dup2(in_pipe[0], 0) < 0 || dup2(out_pipe[1], 1) < 0) {
            _exit(127);
        }
        if (devnull >= 0 && dup2(devnull, 2) < 0) {
            _exit(127);
        }
        if (devnull >= 0) {
            (void)close(devnull);
        }
        (void)close(in_pipe[0]);
        (void)close(out_pipe[1]);
        argv[0] = solver_arg;
        argv[1] = (char *)"-smt2";
        argv[2] = (char *)"-in";
        argv[3] = NULL;
        execvp(argv[0], argv);
        _exit(127);
    }
    free(solver_arg);
    if (devnull >= 0) {
        (void)close(devnull);
    }
    (void)close(in_pipe[0]);
    (void)close(out_pipe[1]);
    while (written < total) {
        ssize_t n = write(in_pipe[1], smt + written, total - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            write_failed = true;
            break;
        }
        written += (size_t)n;
    }
    (void)close(in_pipe[1]);
    (void)write_failed;
    for (;;) {
        long now = now_ms();
        long remain = timeout_ms - (now - start);
        struct pollfd pfd;
        int pr;
        char buf[4096];
        ssize_t n;
        if (remain <= 0) {
            timed_out = true;
            break;
        }
        pfd.fd = out_pipe[0];
        pfd.events = POLLIN;
        pfd.revents = 0;
        pr = poll(&pfd, 1, remain > 1000000 ? 1000000 : (int)remain);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (pr == 0) {
            continue;
        }
        n = read(out_pipe[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        sb_bytes(&out, buf, (size_t)n);
        if (out.failed) {
            break;
        }
    }
    (void)close(out_pipe[0]);
    if (timed_out) {
        (void)kill(pid, SIGKILL);
    }
    for (;;) {
        pid_t r = waitpid(pid, &status, 0);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            status = -1;
            break;
        }
        break;
    }
    *elapsed_ms = now_ms() - start;
    if (timed_out || (WIFEXITED(status) && WEXITSTATUS(status) != 0) ||
        WIFSIGNALED(status)) {
        sb_free(&out);
        return -1;
    }
    *out_stdout = out.data;
    *out_len = out.len;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Obligation context and construction                                 */
/* ------------------------------------------------------------------ */

typedef struct ExtractCtx {
    Verifier *v;
    const VerifyOptions *opts;
    VerifyReport *rep;
    char *module;
    const char *file;
    char *build_dir;
    uint32_t call_req_count;
    uint32_t loop_inv_count;
    uint32_t loop_dec_count;
    bool had_error;
} ExtractCtx;

static void report_push_obligation(VerifyReport *rep, VerifyObligation *ob) {
    VerifyObligation *tmp = (VerifyObligation *)realloc(
        rep->obligations, (rep->nobligations + 1u) * sizeof(VerifyObligation));
    if (tmp == NULL) {
        internal_error_fatal("out of memory in verifier report");
    }
    rep->obligations = tmp;
    rep->obligations[rep->nobligations++] = *ob;
}

static char *span_text_copy(const Verifier *v, Span sp) {
    if (v->src == NULL || sp.offset > v->src->len ||
        sp.len > v->src->len - sp.offset) {
        return vstrdup("");
    }
    return vstrndup((const char *)(v->src->data + sp.offset), sp.len);
}

static bool resolve_solver_status(Verifier *v, const VerifyOptions *opts,
                                  FNode *formula, const char *smt, size_t smt_len,
                                  ExtractCtx *x, const char *solver_name,
                                  VerifyStatus *out_status, char **out_note,
                                  long *out_ms, VerifyModelEntry **out_model,
                                  size_t *out_nmodel, bool downgrade_sat) {
    long start = now_ms();
    (void)x;
    *out_note = NULL;
    *out_ms = 0;
    *out_model = NULL;
    *out_nmodel = 0;
    if (!solver_is_external(opts)) {
        SolveModel model;
        const char *note = NULL;
        SolveStatus st = solve_formula(v, formula, &model, &note);
        *out_ms = now_ms() - start;
        if (st == SOLVE_UNSAT) {
            *out_status = VERIFY_PROVED;
            return true;
        }
        if (st == SOLVE_UNKNOWN) {
            *out_status = VERIFY_UNKNOWN;
            *out_note = vstrdup(note != NULL ? note : "solver could not decide");
            return true;
        }
        if (downgrade_sat) {
            *out_status = VERIFY_UNKNOWN;
            *out_note = vstrdup("caller contract supports only part of the verified fragment");
            return true;
        }
        *out_status = VERIFY_FAILED;
        if (model.has) {
            size_t i;
            for (i = 0; i < v->nvars; i++) {
                VerifyModelEntry *tmp;
                char buf[80];
                i128_to_str(model.vals[i], buf, sizeof(buf));
                tmp = (VerifyModelEntry *)realloc(
                    *out_model, (*out_nmodel + 1u) * sizeof(VerifyModelEntry));
                if (tmp == NULL) {
                    internal_error_fatal("out of memory in verifier");
                }
                *out_model = tmp;
                (*out_model)[*out_nmodel].name = vstrdup(v->vars[i].name);
                (*out_model)[*out_nmodel].value = vstrdup(buf);
                (*out_nmodel)++;
            }
        }
        return true;
    }
    {
        char *sout = NULL;
        size_t sout_len = 0;
        long elapsed = 0;
        int rc;
        if (smt == NULL || smt_len == 0) {
            *out_status = VERIFY_UNKNOWN;
            *out_note = vstrdup("external solver has no SMT problem");
            return true;
        }
        rc = run_external_solver(solver_name, smt, opts->timeout_ms, &sout,
                                 &sout_len, &elapsed);
        *out_ms = elapsed;
        if (rc != 0) {
            free(sout);
            *out_status = VERIFY_UNKNOWN;
            *out_note = vstrdup("external solver failed or timed out");
            return true;
        }
        {
            int verdict = parse_solver_verdict(sout, sout_len);
            if (verdict == 0) {
                *out_status = VERIFY_PROVED;
            } else if (verdict == 1) {
                if (downgrade_sat) {
                    *out_status = VERIFY_UNKNOWN;
                    *out_note = vstrdup("caller contract supports only part of the verified fragment");
                } else {
                    *out_status = VERIFY_FAILED;
                }
            } else {
                *out_status = VERIFY_UNKNOWN;
                *out_note = vstrdup(verdict == 2 ? "solver returned unknown"
                                                 : "unrecognized solver output");
            }
            if (verdict == 1 && *out_status == VERIFY_FAILED) {
                VerifyObligation tmp_ob;
                memset(&tmp_ob, 0, sizeof(tmp_ob));
                parse_z3_model(v, sout, sout_len, &tmp_ob);
                *out_model = tmp_ob.model;
                *out_nmodel = tmp_ob.nmodel;
            }
        }
        free(sout);
        return true;
    }
}

static void add_obligation(ExtractCtx *x, const char *kind, const char *func,
                           const char *callee, const char *id,
                           size_t offset, FNode *formula, bool formula_ok,
                           const char *unsup_reason, const char *desc,
                           bool downgrade_sat) {
    VerifyObligation ob;
    Verifier *v = x->v;
    size_t line = 1;
    size_t col = 1;
    char *smt = NULL;
    size_t smt_len = 0;
    char *key = NULL;
    char *note = NULL;
    long time_ms = 0;
    VerifyModelEntry *model = NULL;
    size_t nmodel = 0;
    bool cache_ok = false;
    memset(&ob, 0, sizeof(ob));
    if (v->prog != NULL && v->prog->srcmap != NULL &&
        source_map_lookup(v->prog->srcmap, offset, &line, &col, NULL)) {
        /* mapped */
    } else {
        source_position(v->src, offset, &line, &col);
    }
    ob.id = vstrdup(id);
    ob.kind = vstrdup(kind);
    ob.func = vstrdup(func);
    ob.callee = callee != NULL ? vstrdup(callee) : NULL;
    ob.file = vstrdup(x->file);
    ob.line = line;
    ob.col = col;
    ob.solver = solver_is_external(x->opts) ? x->opts->solver : "builtin";
    if (formula_ok && formula != NULL) {
        uint64_t h = UINT64_C(1469598103934665603);
        smt = smt_problem(v, formula, &smt_len);
        if (smt == NULL) {
            formula_ok = false;
            vunsup(v, "SMT problem emission failed");
        } else {
            h = fnv1a_str(h, V_AXIOMS_VERSION);
            h = fnv1a_bytes(h, smt, smt_len);
            {
                char hex[17];
                snprintf(hex, sizeof(hex), "%016llx",
                         (unsigned long long)h);
                ob.hash = vstrdup(hex);
            }
        }
    }
    if (!formula_ok) {
        uint64_t h = UINT64_C(1469598103934665603);
        const char *reason = unsup_reason != NULL ? unsup_reason
                                                  : (v->unsup != NULL
                                                         ? v->unsup
                                                         : "outside verified fragment");
        const char *d = desc != NULL ? desc : "";
        h = fnv1a_str(h, V_AXIOMS_VERSION);
        h = fnv1a_str(h, kind);
        h = fnv1a_str(h, func);
        h = fnv1a_str(h, callee != NULL ? callee : "");
        h = fnv1a_bytes(h, d, strlen(d));
        {
            char hex[17];
            snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)h);
            ob.hash = vstrdup(hex);
        }
        ob.status = VERIFY_UNKNOWN;
        note = vstrdup(reason);
    } else {
        key = cache_key_for(ob.hash, x->opts);
        if (!x->opts->no_cache && x->build_dir != NULL) {
            char *cache_dir = path_join2(x->build_dir, "cache");
            char *fname = (char *)malloc(strlen(key) + 5u);
            char *cpath;
            if (fname == NULL) {
                internal_error_fatal("out of memory in verifier");
            }
            sprintf(fname, "%s.txt", key);
            cpath = path_join2(cache_dir, fname);
            if (cache_load(cpath, key, &ob)) {
                ob.solver = solver_is_external(x->opts) ? x->opts->solver
                                                         : "builtin";
                cache_ok = true;
            }
            free(cpath);
            free(fname);
            free(cache_dir);
        }
        if (!cache_ok) {
            (void)resolve_solver_status(v, x->opts, formula, smt, smt_len, x,
                                        solver_identity(x->opts), &ob.status,
                                        &note, &time_ms, &model, &nmodel,
                                        downgrade_sat);
            ob.solver_time_ms = time_ms;
            ob.note = note;
            note = NULL;
            ob.model = model;
            ob.nmodel = nmodel;
            if (!x->opts->no_cache && x->build_dir != NULL) {
                char *cache_dir = path_join2(x->build_dir, "cache");
                char *fname = (char *)malloc(strlen(key) + 5u);
                char *cpath;
                if (fname == NULL) {
                    internal_error_fatal("out of memory in verifier");
                }
                sprintf(fname, "%s.txt", key);
                cpath = path_join2(cache_dir, fname);
                (void)cache_store(cpath, key, &ob);
                free(cpath);
                free(fname);
                free(cache_dir);
            }
        }
    }
    if (ob.status == VERIFY_UNKNOWN && x->opts->allow_runtime) {
        ob.status = VERIFY_RUNTIME;
    }
    if (ob.hash == NULL) {
        ob.hash = vstrdup("0");
    }
    if (note != NULL) {
        if (ob.note == NULL) {
            ob.note = note;
        } else {
            free(note);
        }
        note = NULL;
    }
    free(key);
    free(smt);
    report_push_obligation(x->rep, &ob);
}


/* ------------------------------------------------------------------ */
/* Symbolic environments and statement execution                       */
/* ------------------------------------------------------------------ */

typedef struct EntryEnv {
    SymVal *env;
    size_t nslots;
    FNode *pre;
    bool pre_ok;
} EntryEnv;

static char *fn_name_str(const FunctionDecl *fn);

typedef struct Outcome {
    SymVal *env;
    FNode *path;
    bool unsupported;
    bool returned;
    bool has_result;
    SymVal result;
} Outcome;

typedef struct OutcomeList {
    Outcome *items;
    size_t n;
    size_t cap;
} OutcomeList;

static void olist_init(OutcomeList *l) {
    memset(l, 0, sizeof(*l));
}

static void olist_free(OutcomeList *l) {
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static bool olist_push(OutcomeList *l, const Outcome *o) {
    if (l->n >= V_MAX_STATES) {
        return false;
    }
    if (l->n == l->cap) {
        size_t new_cap = l->cap == 0 ? 8u : l->cap * 2u;
        Outcome *tmp;
        if (new_cap > V_MAX_STATES) {
            new_cap = V_MAX_STATES;
        }
        tmp = (Outcome *)realloc(l->items, new_cap * sizeof(Outcome));
        if (tmp == NULL) {
            internal_error_fatal("out of memory in verifier state list");
        }
        l->items = tmp;
        l->cap = new_cap;
    }
    l->items[l->n++] = *o;
    return true;
}

static SymVal *env_copy(Verifier *v, const SymVal *src, size_t n) {
    SymVal *copy;
    if (n == 0) {
        return NULL;
    }
    copy = (SymVal *)arena_alloc(&v->arena, n * sizeof(SymVal));
    memcpy(copy, src, n * sizeof(SymVal));
    return copy;
}

static void env_invalidate_all(SymVal *env, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        env[i].valid = false;
        env[i].lin = NULL;
        env[i].bf = NULL;
    }
}

static bool make_slot_sym(Verifier *v, const char *display, TypeId ty,
                          SymVal *out) {
    bool is_bool;
    uint32_t idx;
    memset(out, 0, sizeof(*out));
    if (!vtype_is_contract_scalar(v, ty)) {
        return false;
    }
    is_bool = vtype_is_bool(v, ty);
    if (!vnew_var(v, display, ty, is_bool, &idx)) {
        return false;
    }
    out->valid = true;
    out->is_bool = is_bool;
    if (is_bool) {
        out->bf = f_cmp(v, FCMP_NE, lin_var(v, idx), lin_const(v, 0));
    } else {
        out->lin = lin_var(v, idx);
    }
    return true;
}

static bool build_entry_env(Verifier *v, FunctionDecl *fn, EntryEnv *out) {
    size_t i;
    size_t nslots = fn->local_count;
    memset(out, 0, sizeof(*out));
    out->nslots = nslots;
    out->env = nslots > 0 ? (SymVal *)arena_alloc(
                                &v->arena, nslots * sizeof(SymVal))
                          : NULL;
    for (i = 0; i < fn->nparams && i < nslots; i++) {
        char *nm = vstrndup(fn->params[i].name.data,
                            fn->params[i].name.len);
        TypeId ty = fn->local_types[i];
        (void)make_slot_sym(v, nm, ty, &out->env[i]);
        free(nm);
    }
    if (fn->old_slots != NULL) {
        for (i = 0; i < fn->nparams && i < nslots; i++) {
            uint32_t os = fn->old_slots[i];
            if (os != UINT32_MAX && (size_t)os < nslots &&
                out->env[i].valid) {
                out->env[os] = out->env[i];
            }
        }
    }
    out->pre = f_true(v);
    out->pre_ok = true;
    v->unsup = NULL;
    for (i = 0; i < fn->nclauses; i++) {
        ContractClause *cl = &fn->clauses[i];
        SymVal sv;
        if (cl->kind != CONTRACT_REQUIRES) {
            continue;
        }
        if (eval_sym_expr(v, cl->expr, out->env, nslots, &sv) &&
            sv.valid && sv.is_bool) {
            out->pre = f_and(v, out->pre, sv.bf);
        } else {
            out->pre_ok = false;
        }
        v->unsup = NULL;
    }
    return true;
}

static Outcome state_to_outcome(const Outcome *s, bool returned,
                                bool has_result, SymVal result) {
    Outcome o = *s;
    o.returned = returned;
    o.has_result = has_result;
    o.result = result;
    return o;
}

static bool fn_has_ref_param_forward(const Program *prog,
                                     const FunctionDecl *fn) {
    size_t i;
    for (i = 0; i < fn->nparams; i++) {
        TypeId t = fn->params[i].type.resolved;
        if ((size_t)t < prog->ntypes) {
            TypeKind k = prog->types[t].kind;
            if (k == TY_REF_SHARED || k == TY_REF_MUT) {
                return true;
            }
        }
    }
    return false;
}

static bool expr_mutating_call(Verifier *v, Expr *e) {
    size_t i;
    if (e == NULL) {
        return false;
    }
    switch (e->kind) {
    case EX_METHOD_CALL:
        if (e->call_target < v->prog->nfuncs &&
            fn_has_ref_param_forward(v->prog,
                                     v->prog->funcs[e->call_target])) {
            return true;
        }
        if (expr_mutating_call(v, e->u.method_call.receiver)) {
            return true;
        }
        for (i = 0; i < e->u.method_call.nargs; i++) {
            if (expr_mutating_call(v, e->u.method_call.args[i])) {
                return true;
            }
        }
        return false;
    case EX_CALL:
        if (e->call_is_builtin) {
            if (e->call_target < (uint32_t)BI_COUNT) {
                const BuiltinSig *sig = &SEMA_BUILTINS[e->call_target];
                size_t pi;
                for (pi = 0; pi < sig->nparams; pi++) {
                    if (sig->params[pi].is_ref) {
                        return true;
                    }
                }
            }
        } else if (e->call_target < v->prog->nfuncs) {
            if (fn_has_ref_param_forward(v->prog,
                                         v->prog->funcs[e->call_target])) {
                return true;
            }
        }
        for (i = 0; i < e->u.call.nargs; i++) {
            if (expr_mutating_call(v, e->u.call.args[i])) {
                return true;
            }
        }
        return false;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++) {
            if (expr_mutating_call(v, e->u.spawn.args[i])) {
                return true;
            }
        }
        return false;
    case EX_GROUP:
        return expr_mutating_call(v, e->u.group.inner);
    case EX_UNARY:
        return expr_mutating_call(v, e->u.unary.operand);
    case EX_CHAIN:
        if (expr_mutating_call(v, e->u.chain.first)) {
            return true;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (expr_mutating_call(v, e->u.chain.rest[i])) {
                return true;
            }
        }
        return false;
    case EX_FIELD:
        return expr_mutating_call(v, e->u.field.base);
    case EX_BORROW:
        return expr_mutating_call(v, e->u.borrow.operand);
    case EX_CAST:
        return expr_mutating_call(v, e->u.cast.operand);
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            if (expr_mutating_call(v, e->u.variant.args[i])) {
                return true;
            }
        }
        return false;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            if (expr_mutating_call(v, e->u.struct_lit.fields[i].value)) {
                return true;
            }
        }
        return false;
    case EX_INDEX:
        return expr_mutating_call(v, e->u.index.base) ||
               expr_mutating_call(v, e->u.index.index);
    case EX_SLICE:
        return expr_mutating_call(v, e->u.slice.base) ||
               expr_mutating_call(v, e->u.slice.lo) ||
               expr_mutating_call(v, e->u.slice.hi);
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            if (expr_mutating_call(v, e->u.array_lit.items[i])) {
                return true;
            }
        }
        return false;
    case EX_TRY:
        return true;
    case EX_MATCH:
        if (expr_mutating_call(v, e->u.match_e.scrutinee)) {
            return true;
        }
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            if (arm->guard != NULL &&
                expr_mutating_call(v, arm->guard)) {
                return true;
            }
            if (expr_mutating_call(v, arm->value)) {
                return true;
            }
        }
        return false;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr &&
                expr_mutating_call(v, e->u.interp.parts[i].expr)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

static bool bind_fresh_scalar(Verifier *v, FunctionDecl *fn, uint32_t slot,
                              SymVal *env, size_t nslots) {
    char name[64];
    if ((size_t)slot >= nslots || (size_t)slot >= fn->local_count) {
        return false;
    }
    if (!vtype_is_contract_scalar(v, fn->local_types[slot])) {
        return false;
    }
    snprintf(name, sizeof(name), "l%u", (unsigned)slot);
    return make_slot_sym(v, name, fn->local_types[slot], &env[slot]);
}

static SymVal apply_compound_op(Verifier *v, BinOp op, TypeId op_ty,
                                SymVal *lhs, SymVal *rhs) {
    SymVal out;
    memset(&out, 0, sizeof(out));
    if (!lhs->valid || !rhs->valid || lhs->is_bool || rhs->is_bool) {
        return out;
    }
    if (op == BIN_BITAND || op == BIN_BITOR || op == BIN_BITXOR ||
        op == BIN_SHL || op == BIN_SHR) {
        return out;
    }
    if (!vtype_is_signed_int(v, op_ty)) {
        return out;
    }
    if (op == BIN_ADD) {
        out.valid = true;
        out.lin = lin_add2(v, lhs->lin, rhs->lin, false);
    } else if (op == BIN_SUB) {
        out.valid = true;
        out.lin = lin_add2(v, lhs->lin, rhs->lin, true);
    } else if (op == BIN_MUL) {
        if (lin_is_const(lhs->lin)) {
            out.valid = true;
            out.lin = lin_scale(v, rhs->lin, lin_const_value(lhs->lin));
        } else if (lin_is_const(rhs->lin)) {
            out.valid = true;
            out.lin = lin_scale(v, lhs->lin, lin_const_value(rhs->lin));
        }
    } else if (lin_is_const(lhs->lin) && lin_is_const(rhs->lin) &&
               lin_const_value(rhs->lin) != 0) {
        i128 a = lin_const_value(lhs->lin);
        i128 b = lin_const_value(rhs->lin);
        out.valid = true;
        out.lin = lin_const(v, op == BIN_DIV ? a / b : a % b);
    }
    return out;
}

static bool assign_compound_env(Verifier *v, FunctionDecl *fn, Stmt *st,
                                SymVal *env, size_t nslots) {
    Expr *target = st->u.assign.target;
    if (target->kind != EX_VAR ||
        (size_t)target->local_slot >= nslots) {
        return false;
    }
    {
        uint32_t slot = target->local_slot;
        SymVal rhs;
        SymVal out;
        v->unsup = NULL;
        if (eval_sym_expr(v, st->u.assign.value, env, nslots, &rhs) &&
            rhs.valid && env[slot].valid &&
            !expr_mutating_call(v, st->u.assign.value)) {
            out = apply_compound_op(v, st->u.assign.op,
                                    target->resolved_type, &env[slot],
                                    &rhs);
            if (out.valid) {
                env[slot] = out;
                return true;
            }
        }
        memset(&env[slot], 0, sizeof(SymVal));
        if (!expr_mutating_call(v, st->u.assign.value)) {
            (void)bind_fresh_scalar(v, fn, slot, env, nslots);
            return false;
        }
        return false;
    }
}

/* Execute a statement for function ensures analysis. Active states flow
 * through; returns are appended to done. */
static void exec_ensures_stmt(Verifier *v, FunctionDecl *fn, Stmt *st,
                              size_t nslots, OutcomeList *active,
                              OutcomeList *done) {
    size_t i;
    if (st == NULL) {
        return;
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count && active->n > 0; i++) {
            exec_ensures_stmt(v, fn, st->u.block.items[i], nslots, active,
                              done);
        }
        return;
    case ST_UNCHECKED:
        exec_ensures_stmt(v, fn, st->u.unchecked_s.body, nslots, active,
                          done);
        return;
    case ST_LABEL:
        exec_ensures_stmt(v, fn, st->u.label_s.body, nslots, active, done);
        break;
    case ST_THROW:
    case ST_TRY:
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
        }
        return;
    case ST_EMPTY:
    case ST_CONST:
        return;
    case ST_LOCAL:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            uint32_t slot = st->u.local.slot;
            SymVal val;
            v->unsup = NULL;
            if (eval_sym_expr(v, st->u.local.init, s->env, nslots, &val) &&
                val.valid && (size_t)slot < nslots) {
                s->env[slot] = val;
            } else if ((size_t)slot < nslots &&
                       !expr_mutating_call(v, st->u.local.init) &&
                       bind_fresh_scalar(v, fn, slot, s->env, nslots)) {
                /* Pure call/unsupported value: represented by a fresh value. */
            } else if ((size_t)slot < nslots) {
                memset(&s->env[slot], 0, sizeof(SymVal));
                if (expr_mutating_call(v, st->u.local.init)) {
                    s->unsupported = true;
                }
            }
            v->unsup = NULL;
        }
        return;
    case ST_ASSIGN:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            v->unsup = NULL;
            if (st->u.assign.is_compound) {
                if (st->u.assign.target->kind == EX_VAR) {
                    (void)assign_compound_env(v, fn, st, s->env, nslots);
                    if (expr_mutating_call(v, st->u.assign.value)) {
                        s->unsupported = true;
                    }
                } else {
                    s->unsupported = true;
                }
                v->unsup = NULL;
                continue;
            }
            if (st->u.assign.target->kind == EX_VAR) {
                uint32_t slot = st->u.assign.target->local_slot;
                if (eval_sym_expr(v, st->u.assign.value, s->env, nslots,
                                  &val) &&
                    val.valid) {
                    if ((size_t)slot < nslots) {
                        s->env[slot] = val;
                    }
                } else if (!expr_mutating_call(v, st->u.assign.value) &&
                           bind_fresh_scalar(v, fn, slot, s->env, nslots)) {
                    /* Pure call/unknown value: fresh symbolic value. */
                } else if ((size_t)slot < nslots) {
                    memset(&s->env[slot], 0, sizeof(SymVal));
                    if (expr_mutating_call(v, st->u.assign.value)) {
                        s->unsupported = true;
                    }
                }
            } else if (expr_mutating_call(v, st->u.assign.value)) {
                s->unsupported = true;
            }
            v->unsup = NULL;
        }
        return;
    case ST_EXPR:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            if (expr_mutating_call(v, st->u.expr_s.expr)) {
                s->unsupported = true;
            }
        }
        return;
    case ST_IF: {
        OutcomeList then_a;
        OutcomeList else_a;
        OutcomeList next;
        bool overflow = false;
        olist_init(&then_a);
        olist_init(&else_a);
        olist_init(&next);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal cond;
            bool ok = eval_sym_expr(v, st->u.if_s.cond, s->env, nslots,
                                    &cond) &&
                      cond.valid && cond.is_bool;
            v->unsup = NULL;
            if (ok) {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                t.path = f_and(v, s->path, cond.bf);
                e.path = f_and(v, s->path, f_not(v, cond.bf));
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            } else {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                t.unsupported = true;
                e.unsupported = true;
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            }
        }
        if (overflow) {
            v->overflow = true;
            olist_free(&then_a);
            olist_free(&else_a);
            active->n = 0;
            return;
        }
        exec_ensures_stmt(v, fn, st->u.if_s.then_stmt, nslots, &then_a,
                          done);
        if (st->u.if_s.else_stmt != NULL) {
            exec_ensures_stmt(v, fn, st->u.if_s.else_stmt, nslots, &else_a,
                              done);
        }
        for (i = 0; i < then_a.n; i++) {
            if (!olist_push(&next, &then_a.items[i])) {
                v->overflow = true;
                break;
            }
        }
        if (!v->overflow) {
            for (i = 0; i < else_a.n; i++) {
                if (!olist_push(&next, &else_a.items[i])) {
                    v->overflow = true;
                    break;
                }
            }
        }
        olist_free(&then_a);
        olist_free(&else_a);
        olist_free(active);
        *active = next;
        return;
    }
    case ST_RETURN: {
        OutcomeList next;
        olist_init(&next);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            bool has_result = st->u.return_s.value != NULL;
            bool val_ok = true;
            SymVal retv;
            memset(&retv, 0, sizeof(retv));
            if (has_result) {
                val_ok = eval_sym_expr(v, st->u.return_s.value, s->env,
                                       nslots, &val) &&
                         val.valid;
                v->unsup = NULL;
                if (val_ok) {
                    retv = val;
                } else if (!expr_mutating_call(v, st->u.return_s.value) &&
                           vtype_is_contract_scalar(v,
                                                    fn->ret_type_id)) {
                    char rname[32];
                    snprintf(rname, sizeof(rname), "result");
                    if (make_slot_sym(v, rname, fn->ret_type_id, &retv)) {
                        val_ok = true;
                    }
                }
            }
            {
                Outcome o = state_to_outcome(s, true, has_result, retv);
                if (!val_ok) {
                    o.unsupported = true;
                }
                if (!olist_push(done, &o)) {
                    v->overflow = true;
                }
            }
        }
        olist_free(active);
        *active = next;
        return;
    }
    default:
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
            env_invalidate_all(active->items[i].env, nslots);
        }
        return;
    }
}

static bool build_entry_slot_env(Verifier *v, FunctionDecl *fn,
                                 SymVal *env) {
    size_t i;
    size_t nslots = fn->local_count;
    for (i = 0; i < nslots; i++) {
        char name[64];
        if (i < fn->nparams) {
            char *nm = vstrndup(fn->params[i].name.data,
                                fn->params[i].name.len);
            char *tmp = (char *)malloc(strlen(nm) + 8u);
            if (tmp == NULL) {
                internal_error_fatal("out of memory in verifier");
            }
            sprintf(tmp, "cur_%s", nm);
            (void)make_slot_sym(v, tmp, fn->local_types[i], &env[i]);
            free(tmp);
            free(nm);
        } else {
            snprintf(name, sizeof(name), "cur_l%zu", i);
            (void)make_slot_sym(v, name, fn->local_types[i], &env[i]);
        }
    }
    return true;
}

static bool extract_ensures_obligation(ExtractCtx *x, FunctionDecl *fn,
                                       EntryEnv *ent, Outcome *outcomes,
                                       size_t noutcomes, ContractClause *cl,
                                       const char *func_name, uint32_t idx) {
    Verifier *v = x->v;
    size_t nslots = fn->local_count;
    FNode *goal_all = f_true(v);
    bool unsupported = false;
    bool used_fallback = false;
    const char *reason = "ensures expression outside verified fragment";
    size_t oi;
    FNode *formula = NULL;
    bool formula_ok = false;
    char *desc;
    char idbuf[512];
    char *expr_text;
    char *clause_text;
    for (oi = 0; oi < noutcomes; oi++) {
        Outcome *o = &outcomes[oi];
        if (o->unsupported) {
            unsupported = true;
            break;
        }
    }
    if (!unsupported && !v->overflow) {
        for (oi = 0; oi < noutcomes; oi++) {
            Outcome *o = &outcomes[oi];
            SymVal *env = env_copy(v, o->env, nslots);
            SymVal goal;
            FNode *imp;
            if (fn->result_slot != UINT32_MAX) {
                if ((size_t)fn->result_slot < nslots && o->has_result &&
                    o->result.valid) {
                    env[fn->result_slot] = o->result;
                } else if ((size_t)fn->result_slot < nslots) {
                    memset(&env[fn->result_slot], 0, sizeof(SymVal));
                }
            }
            v->unsup = NULL;
            if (!eval_sym_expr(v, cl->expr, env, nslots, &goal) ||
                !goal.valid || !goal.is_bool) {
                reason = v->unsup != NULL ? v->unsup
                                         : "ensures expression outside verified fragment";
                v->unsup = NULL;
                unsupported = true;
                break;
            }
            imp = f_or(v, f_not(v, o->path), goal.bf);
            goal_all = f_and(v, goal_all, imp);
        }
    } else {
        unsupported = true;
    }
    if (unsupported || v->overflow) {
        /* Universal fallback: current/old/result values are independent of
         * the unanalyzed body. Tautologies can still be proved. */
        SymVal *env = nslots > 0 ? (SymVal *)arena_alloc(
                                       &v->arena, nslots * sizeof(SymVal))
                                 : NULL;
        SymVal goal;
        used_fallback = true;
        v->overflow = false;
        v->unsup = NULL;
        build_entry_slot_env(v, fn, env);
        if (eval_sym_expr(v, cl->expr, env, nslots, &goal) &&
            goal.valid && goal.is_bool) {
            formula = f_and(v, ent->pre, f_not(v, goal.bf));
            formula_ok = true;
        } else {
            reason = v->unsup != NULL ? v->unsup
                                     : "ensures expression outside verified fragment";
            v->unsup = NULL;
            formula_ok = false;
        }
    } else {
        formula = f_and(v, ent->pre, f_not(v, goal_all));
        formula_ok = true;
    }
    (void)used_fallback;
    clause_text = span_text_copy(v, cl->span);
    expr_text = span_text_copy(v, cl->expr->span);
    (void)expr_text;
    desc = (char *)malloc(strlen(func_name) + strlen(clause_text) + 8u);
    if (desc == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    sprintf(desc, "%s:%s", func_name, clause_text);
    snprintf(idbuf, sizeof(idbuf), "V%s.%s.ensures.%u", x->module,
             func_name, (unsigned)idx);
    v->unsup = reason;
    add_obligation(x, "ensures", func_name, NULL, idbuf, cl->kw_offset,
                   formula, formula_ok, reason, desc,
                   !ent->pre_ok || used_fallback);
    free(desc);
    free(expr_text);
    free(clause_text);
    return true;
}

/* ------------------------------------------------------------------ */
/* Loop invariant / decreases extraction                               */
/* ------------------------------------------------------------------ */

static void exec_loop_body_stmt(Verifier *v, FunctionDecl *fn, Stmt *st,
                                size_t nslots, OutcomeList *active,
                                OutcomeList *cont) {
    size_t i;
    if (st == NULL) {
        return;
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count && active->n > 0; i++) {
            exec_loop_body_stmt(v, fn, st->u.block.items[i], nslots, active,
                                cont);
        }
        return;
    case ST_UNCHECKED:
        exec_loop_body_stmt(v, fn, st->u.unchecked_s.body, nslots, active,
                            cont);
        return;
    case ST_LABEL:
        exec_loop_body_stmt(v, fn, st->u.label_s.body, nslots, active,
                            cont);
        break;
    case ST_THROW:
    case ST_TRY:
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
        }
        return;
    case ST_EMPTY:
    case ST_CONST:
        return;
    case ST_LOCAL:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            uint32_t slot = st->u.local.slot;
            if (expr_mutating_call(v, st->u.local.init)) {
                s->unsupported = true;
            }
            if (eval_sym_expr(v, st->u.local.init, s->env, nslots, &val) &&
                val.valid && (size_t)slot < nslots) {
                s->env[slot] = val;
            } else if ((size_t)slot < nslots) {
                memset(&s->env[slot], 0, sizeof(SymVal));
            }
            v->unsup = NULL;
        }
        return;
    case ST_ASSIGN:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            if (st->u.assign.is_compound) {
                if (st->u.assign.target->kind == EX_VAR) {
                    (void)assign_compound_env(v, fn, st, s->env, nslots);
                    if (expr_mutating_call(v, st->u.assign.value)) {
                        s->unsupported = true;
                    }
                } else {
                    s->unsupported = true;
                }
                v->unsup = NULL;
                continue;
            }
            if (st->u.assign.target->kind == EX_VAR &&
                eval_sym_expr(v, st->u.assign.value, s->env, nslots,
                              &val) &&
                val.valid) {
                uint32_t slot = st->u.assign.target->local_slot;
                if ((size_t)slot < nslots) {
                    s->env[slot] = val;
                }
            } else {
                s->unsupported = true;
            }
            v->unsup = NULL;
        }
        return;
    case ST_IF: {
        OutcomeList then_a;
        OutcomeList else_a;
        OutcomeList next;
        bool overflow = false;
        olist_init(&then_a);
        olist_init(&else_a);
        olist_init(&next);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal cond;
            bool ok = eval_sym_expr(v, st->u.if_s.cond, s->env, nslots,
                                    &cond) &&
                      cond.valid && cond.is_bool;
            v->unsup = NULL;
            if (ok) {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                t.path = f_and(v, s->path, cond.bf);
                e.path = f_and(v, s->path, f_not(v, cond.bf));
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            } else {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                t.unsupported = true;
                e.unsupported = true;
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            }
        }
        if (overflow) {
            v->overflow = true;
            olist_free(&then_a);
            olist_free(&else_a);
            active->n = 0;
            return;
        }
        exec_loop_body_stmt(v, fn, st->u.if_s.then_stmt, nslots, &then_a,
                            cont);
        if (st->u.if_s.else_stmt != NULL) {
            exec_loop_body_stmt(v, fn, st->u.if_s.else_stmt, nslots,
                                &else_a, cont);
        }
        for (i = 0; i < then_a.n; i++) {
            if (!olist_push(&next, &then_a.items[i])) {
                v->overflow = true;
                break;
            }
        }
        if (!v->overflow) {
            for (i = 0; i < else_a.n; i++) {
                if (!olist_push(&next, &else_a.items[i])) {
                    v->overflow = true;
                    break;
                }
            }
        }
        olist_free(&then_a);
        olist_free(&else_a);
        olist_free(active);
        *active = next;
        return;
    }
    case ST_CONTINUE:
        for (i = 0; i < active->n; i++) {
            if (!olist_push(cont, &active->items[i])) {
                v->overflow = true;
            }
        }
        active->n = 0;
        return;
    case ST_BREAK:
        active->n = 0;
        return;
    case ST_RETURN:
        active->n = 0;
        return;
    default:
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
        }
        return;
    }
}

typedef struct LoopView {
    ContractClause *clauses;
    size_t nclauses;
    Expr *cond;
    Stmt *body;
    Stmt *step;
} LoopView;

static LoopView loop_view(Stmt *w) {
    LoopView lv;
    memset(&lv, 0, sizeof(lv));
    if (w->kind == ST_WHILE) {
        lv.clauses = w->u.while_s.clauses;
        lv.nclauses = w->u.while_s.nclauses;
        lv.cond = w->u.while_s.cond;
        lv.body = w->u.while_s.body;
    } else {
        lv.clauses = w->u.for_s.clauses;
        lv.nclauses = w->u.for_s.nclauses;
        lv.cond = w->u.for_s.cond;
        lv.body = w->u.for_s.body;
        lv.step = w->u.for_s.step;
    }
    return lv;
}

static FNode *loop_invariants_conj(Verifier *v, Stmt *w, SymVal *env,
                                   size_t nslots, bool *ok) {
    FNode *all = f_true(v);
    LoopView lv = loop_view(w);
    size_t ci;
    for (ci = 0; ci < lv.nclauses; ci++) {
        ContractClause *cl = &lv.clauses[ci];
        SymVal sv;
        if (cl->kind != CONTRACT_INVARIANT) {
            continue;
        }
        v->unsup = NULL;
        if (!eval_sym_expr(v, cl->expr, env, nslots, &sv) || !sv.valid ||
            !sv.is_bool) {
            *ok = false;
            return all;
        }
        all = f_and(v, all, sv.bf);
    }
    return all;
}

static void collect_loops_stmt(ExtractCtx *x, FunctionDecl *fn,
                               EntryEnv *ent, Stmt *st,
                               OutcomeList *active);

static void collect_loop_obligation(ExtractCtx *x, FunctionDecl *fn,
                                    EntryEnv *ent, Stmt *w,
                                    OutcomeList *active, ContractClause *cl,
                                    const char *func_name, uint32_t idx,
                                    ContractClause *all_clauses,
                                    size_t nclauses) {
    Verifier *v = x->v;
    size_t nslots = fn->local_count;
    FNode *goal_all = f_true(v);
    bool unsupported = false;
    size_t si;
    FNode *formula = NULL;
    bool formula_ok = false;
    char idbuf[512];
    char *clause_text;
    char *desc;
    const char *kind_name =
        cl->kind == CONTRACT_INVARIANT ? "invariant" : "decreases";
    LoopView lv = loop_view(w);
    for (si = 0; si < active->n; si++) {
        Outcome *s = &active->items[si];
        SymVal base_val;
        FNode *base_target;
        FNode *base_imp;
        FNode *goal_state;
        FNode *inv_all;
        bool inv_ok = true;
        SymVal cond_val;
        bool cond_ok;
        FNode *condF;
        OutcomeList body_states;
        OutcomeList cont;
        FNode *pres_all;
        bool pres_ok = true;
        SymVal entry_measure;
        bool have_entry_measure = false;
        if (s->unsupported) {
            unsupported = true;
            break;
        }
        v->unsup = NULL;
        if (cl->kind == CONTRACT_INVARIANT) {
            if (!eval_sym_expr(v, cl->expr, s->env, nslots, &base_val) ||
                !base_val.valid || !base_val.is_bool) {
                unsupported = true;
                break;
            }
            base_target = base_val.bf;
        } else {
            if (!eval_sym_expr(v, cl->expr, s->env, nslots, &entry_measure) ||
                !entry_measure.valid || entry_measure.is_bool) {
                unsupported = true;
                break;
            }
            have_entry_measure = true;
            base_target = f_int_cmp(v, BIN_GE, entry_measure.lin,
                                    lin_const(v, 0));
        }
        base_imp = f_or(v, f_not(v, s->path), base_target);
        inv_all = loop_invariants_conj(v, w, s->env, nslots, &inv_ok);
        if (!inv_ok) {
            unsupported = true;
            break;
        }
        v->unsup = NULL;
        cond_ok = eval_sym_expr(v, lv.cond, s->env, nslots,
                                &cond_val) &&
                  cond_val.valid && cond_val.is_bool;
        if (!cond_ok) {
            unsupported = true;
            break;
        }
        condF = cond_val.bf;
        olist_init(&body_states);
        olist_init(&cont);
        {
            Outcome start;
            memset(&start, 0, sizeof(start));
            start.env = env_copy(v, s->env, nslots);
            start.path = f_true(v);
            if (!olist_push(&body_states, &start)) {
                unsupported = true;
            }
        }
        if (!unsupported) {
            exec_loop_body_stmt(v, fn, lv.body, nslots,
                                &body_states, &cont);
        }
        for (si = 0; si < body_states.n; si++) {
            if (!olist_push(&cont, &body_states.items[si])) {
                v->overflow = true;
            }
        }
        olist_free(&body_states);
        if (!unsupported && lv.step != NULL) {
            OutcomeList step_cont;
            olist_init(&step_cont);
            exec_loop_body_stmt(v, fn, lv.step, nslots, &cont, &step_cont);
            olist_free(&step_cont);
        }
        if (v->overflow) {
            v->overflow = false;
            unsupported = true;
        }
        pres_all = f_true(v);
        if (!unsupported) {
            FNode *full = f_and(v, f_and(v, s->path, inv_all), condF);
            size_t pi;
            for (pi = 0; pi < cont.n; pi++) {
                Outcome *p = &cont.items[pi];
                SymVal target_val;
                FNode *target;
                FNode *imp;
                if (p->unsupported) {
                    pres_ok = false;
                    break;
                }
                v->unsup = NULL;
                if (cl->kind == CONTRACT_INVARIANT) {
                    if (!eval_sym_expr(v, cl->expr, p->env, nslots,
                                       &target_val) ||
                        !target_val.valid || !target_val.is_bool) {
                        pres_ok = false;
                        break;
                    }
                    target = target_val.bf;
                } else {
                    SymVal post_measure;
                    if (!eval_sym_expr(v, cl->expr, p->env, nslots,
                                       &post_measure) ||
                        !post_measure.valid || post_measure.is_bool ||
                        !have_entry_measure) {
                        pres_ok = false;
                        break;
                    }
                    target = f_and(
                        v,
                        f_int_cmp(v, BIN_GE, post_measure.lin,
                                  lin_const(v, 0)),
                        f_int_cmp(v, BIN_LT, post_measure.lin,
                                  entry_measure.lin));
                }
                imp = f_or(v, f_not(v, f_and(v, full, p->path)), target);
                pres_all = f_and(v, pres_all, imp);
            }
        }
        olist_free(&cont);
        if (!pres_ok) {
            unsupported = true;
        }
        if (!unsupported) {
            goal_state = f_and(v, base_imp, pres_all);
            goal_all = f_and(v, goal_all, goal_state);
        } else {
            break;
        }
    }
    if (unsupported || v->overflow) {
        v->overflow = false;
        formula_ok = false;
    } else {
        formula = f_and(v, ent->pre, f_not(v, goal_all));
        formula_ok = true;
    }
    clause_text = span_text_copy(v, cl->span);
    desc = (char *)malloc(strlen(func_name) + strlen(clause_text) + 8u);
    if (desc == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    sprintf(desc, "%s:%s", func_name, clause_text);
    snprintf(idbuf, sizeof(idbuf), "V%s.%s.%s.%u", x->module, func_name,
             kind_name, (unsigned)idx);
    add_obligation(x, kind_name, func_name, NULL, idbuf, cl->kw_offset,
                   formula, formula_ok,
                   "loop contract expression outside verified fragment", desc,
                   !ent->pre_ok);
    free(desc);
    free(clause_text);
    (void)all_clauses;
    (void)nclauses;
}

static void collect_loops_stmt(ExtractCtx *x, FunctionDecl *fn,
                               EntryEnv *ent, Stmt *st,
                               OutcomeList *active) {
    Verifier *v = x->v;
    size_t nslots = fn->local_count;
    size_t i;
    if (st == NULL) {
        return;
    }
    for (i = 0; i < active->n; i++) {
        if (active->items[i].unsupported) {
            /* still walk to emit unknown obligations below */
        }
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count && active->n > 0; i++) {
            collect_loops_stmt(x, fn, ent, st->u.block.items[i], active);
        }
        return;
    case ST_UNCHECKED:
        collect_loops_stmt(x, fn, ent, st->u.unchecked_s.body, active);
        return;
    case ST_LABEL:
        collect_loops_stmt(x, fn, ent, st->u.label_s.body, active);
        return;
    case ST_DEFER:
        collect_loops_stmt(x, fn, ent, st->u.defer_s.body, active);
        return;
    case ST_EMPTY:
    case ST_CONST:
        return;
    case ST_LOCAL:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            uint32_t slot = st->u.local.slot;
            if (expr_mutating_call(v, st->u.local.init)) {
                s->unsupported = true;
            }
            if (eval_sym_expr(v, st->u.local.init, s->env, nslots, &val) &&
                val.valid && (size_t)slot < nslots) {
                s->env[slot] = val;
            } else if ((size_t)slot < nslots) {
                memset(&s->env[slot], 0, sizeof(SymVal));
            }
            v->unsup = NULL;
        }
        return;
    case ST_ASSIGN:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            if (st->u.assign.is_compound) {
                if (st->u.assign.target->kind == EX_VAR) {
                    (void)assign_compound_env(v, fn, st, s->env, nslots);
                    if (expr_mutating_call(v, st->u.assign.value)) {
                        s->unsupported = true;
                    }
                } else {
                    s->unsupported = true;
                }
                v->unsup = NULL;
                continue;
            }
            if (st->u.assign.target->kind == EX_VAR &&
                eval_sym_expr(v, st->u.assign.value, s->env, nslots,
                              &val) &&
                val.valid) {
                uint32_t slot = st->u.assign.target->local_slot;
                if ((size_t)slot < nslots) {
                    s->env[slot] = val;
                }
            } else if (st->u.assign.target->kind == EX_VAR) {
                uint32_t slot = st->u.assign.target->local_slot;
                if ((size_t)slot < nslots) {
                    memset(&s->env[slot], 0, sizeof(SymVal));
                }
            } else {
                s->unsupported = true;
            }
            v->unsup = NULL;
        }
        return;
    case ST_IF: {
        OutcomeList then_a;
        OutcomeList else_a;
        OutcomeList next;
        bool overflow = false;
        olist_init(&then_a);
        olist_init(&else_a);
        olist_init(&next);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal cond;
            bool ok = eval_sym_expr(v, st->u.if_s.cond, s->env, nslots,
                                    &cond) &&
                      cond.valid && cond.is_bool;
            v->unsup = NULL;
            if (ok) {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                t.path = f_and(v, s->path, cond.bf);
                e.path = f_and(v, s->path, f_not(v, cond.bf));
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            } else {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                t.unsupported = true;
                e.unsupported = true;
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            }
        }
        if (overflow) {
            v->overflow = true;
            olist_free(&then_a);
            olist_free(&else_a);
            active->n = 0;
            return;
        }
        collect_loops_stmt(x, fn, ent, st->u.if_s.then_stmt, &then_a);
        if (st->u.if_s.else_stmt != NULL) {
            collect_loops_stmt(x, fn, ent, st->u.if_s.else_stmt, &else_a);
        }
        for (i = 0; i < then_a.n; i++) {
            if (!olist_push(&next, &then_a.items[i])) {
                v->overflow = true;
                break;
            }
        }
        if (!v->overflow) {
            for (i = 0; i < else_a.n; i++) {
                if (!olist_push(&next, &else_a.items[i])) {
                    v->overflow = true;
                    break;
                }
            }
        }
        olist_free(&then_a);
        olist_free(&else_a);
        olist_free(active);
        *active = next;
        return;
    }
    case ST_RETURN:
        active->n = 0;
        return;
    case ST_BREAK:
    case ST_CONTINUE:
        active->n = 0;
        return;
    case ST_WHILE: {
        size_t ci;
        OutcomeList nested;
        OutcomeList invalid;
        char *fname = fn_name_str(fn);
        for (ci = 0; ci < st->u.while_s.nclauses; ci++) {
            ContractClause *cl = &st->u.while_s.clauses[ci];
            uint32_t idx;
            if (cl->kind == CONTRACT_INVARIANT) {
                idx = x->loop_inv_count++;
            } else {
                idx = x->loop_dec_count++;
            }
            collect_loop_obligation(x, fn, ent, st, active, cl, fname, idx,
                                    st->u.while_s.clauses,
                                    st->u.while_s.nclauses);
        }
        free(fname);
        /* Walk nested loops with an unsupported state. */
        olist_init(&nested);
        {
            Outcome s;
            memset(&s, 0, sizeof(s));
            s.env = nslots > 0 ? (SymVal *)arena_alloc(
                                     &v->arena, nslots * sizeof(SymVal))
                               : NULL;
            s.path = f_true(v);
            s.unsupported = true;
            (void)olist_push(&nested, &s);
        }
        collect_loops_stmt(x, fn, ent, st->u.while_s.body, &nested);
        olist_free(&nested);
        /* Subsequent statements execute with unknown loop-modified state. */
        olist_init(&invalid);
        for (i = 0; i < active->n; i++) {
            Outcome s = active->items[i];
            s.env = env_copy(v, active->items[i].env, nslots);
            env_invalidate_all(s.env, nslots);
            s.unsupported = true;
            if (!olist_push(&invalid, &s)) {
                v->overflow = true;
            }
        }
        olist_free(active);
        *active = invalid;
        return;
    }
    case ST_MATCH: {
        size_t ai;
        OutcomeList nested;
        olist_init(&nested);
        {
            Outcome s;
            memset(&s, 0, sizeof(s));
            s.env = nslots > 0 ? (SymVal *)arena_alloc(
                                     &v->arena, nslots * sizeof(SymVal))
                               : NULL;
            s.path = f_true(v);
            s.unsupported = true;
            (void)olist_push(&nested, &s);
        }
        for (ai = 0; ai < st->u.match_s.narms; ai++) {
            OutcomeList one;
            olist_init(&one);
            for (i = 0; i < nested.n; i++) {
                (void)olist_push(&one, &nested.items[i]);
            }
            collect_loops_stmt(x, fn, ent, st->u.match_s.arms[ai].body,
                               &one);
            olist_free(&one);
        }
        olist_free(&nested);
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
        }
        return;
    }
    case ST_FOR: {
        OutcomeList nested;
        OutcomeList entry_states;
        size_t ci;
        char *fname;
        olist_init(&entry_states);
        for (i = 0; i < active->n; i++) {
            Outcome s = active->items[i];
            s.env = env_copy(v, active->items[i].env, nslots);
            if (!olist_push(&entry_states, &s)) {
                v->overflow = true;
            }
        }
        if (!v->overflow && st->u.for_s.init != NULL) {
            collect_loops_stmt(x, fn, ent, st->u.for_s.init,
                               &entry_states);
        }
        if (st->u.for_s.nclauses > 0 && !v->overflow) {
            fname = fn_name_str(fn);
            for (ci = 0; ci < st->u.for_s.nclauses; ci++) {
                ContractClause *cl = &st->u.for_s.clauses[ci];
                uint32_t idx;
                if (cl->kind == CONTRACT_INVARIANT) {
                    idx = x->loop_inv_count++;
                } else {
                    idx = x->loop_dec_count++;
                }
                collect_loop_obligation(
                    x, fn, ent, st, &entry_states, cl, fname, idx,
                    st->u.for_s.clauses, st->u.for_s.nclauses);
            }
            free(fname);
        }
        olist_free(&entry_states);
        olist_init(&nested);
        {
            Outcome s;
            memset(&s, 0, sizeof(s));
            s.env = nslots > 0 ? (SymVal *)arena_alloc(
                                     &v->arena, nslots * sizeof(SymVal))
                               : NULL;
            s.path = f_true(v);
            s.unsupported = true;
            (void)olist_push(&nested, &s);
        }
        if (st->u.for_s.init != NULL) {
            collect_loops_stmt(x, fn, ent, st->u.for_s.init, &nested);
        }
        collect_loops_stmt(x, fn, ent, st->u.for_s.body, &nested);
        if (st->u.for_s.step != NULL) {
            collect_loops_stmt(x, fn, ent, st->u.for_s.step, &nested);
        }
        olist_free(&nested);
        for (i = 0; i < active->n; i++) {
            Outcome s = active->items[i];
            s.env = env_copy(v, active->items[i].env, nslots);
            env_invalidate_all(s.env, nslots);
            s.unsupported = true;
            active->items[i] = s;
        }
        return;
    }
    case ST_LOOP:
    case ST_DO_WHILE: {
        OutcomeList nested;
        olist_init(&nested);
        {
            Outcome s;
            memset(&s, 0, sizeof(s));
            s.env = nslots > 0 ? (SymVal *)arena_alloc(
                                     &v->arena, nslots * sizeof(SymVal))
                               : NULL;
            s.path = f_true(v);
            s.unsupported = true;
            (void)olist_push(&nested, &s);
        }
        if (st->kind == ST_LOOP) {
            collect_loops_stmt(x, fn, ent, st->u.loop_s.body, &nested);
        } else {
            collect_loops_stmt(x, fn, ent, st->u.do_s.body, &nested);
        }
        olist_free(&nested);
        for (i = 0; i < active->n; i++) {
            Outcome s = active->items[i];
            s.env = env_copy(v, active->items[i].env, nslots);
            env_invalidate_all(s.env, nslots);
            s.unsupported = true;
            active->items[i] = s;
        }
        return;
    }
    default:
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
        }
        return;
    }
}


/* ------------------------------------------------------------------ */
/* Call-site requires extraction                                       */
/* ------------------------------------------------------------------ */

static char *fn_name_str(const FunctionDecl *fn) {
    if (fn->name.data == NULL) {
        return vstrdup("fn");
    }
    return vstrndup(fn->name.data, fn->name.len);
}

static bool fn_has_ref_param(const Program *prog, const FunctionDecl *fn) {
    size_t i;
    for (i = 0; i < fn->nparams; i++) {
        TypeId t = fn->params[i].type.resolved;
        if ((size_t)t < prog->ntypes) {
            TypeKind k = prog->types[t].kind;
            if (k == TY_REF_SHARED || k == TY_REF_MUT) {
                return true;
            }
        }
    }
    return false;
}

static void state_invalidate_all(Outcome *st, size_t nslots) {
    env_invalidate_all(st->env, nslots);
}

static void emit_call_requires(ExtractCtx *x, FunctionDecl *caller,
                               EntryEnv *ent, Outcome *st,
                               FunctionDecl *callee, SymVal *args,
                               size_t nargs, size_t call_offset) {
    Verifier *v = x->v;
    size_t i;
    bool any = false;
    char *caller_name;
    char *callee_name;
    for (i = 0; i < callee->nclauses; i++) {
        if (callee->clauses[i].kind == CONTRACT_REQUIRES) {
            any = true;
            break;
        }
    }
    if (!any) {
        return;
    }
    caller_name = fn_name_str(caller);
    callee_name = fn_name_str(callee);
    for (i = 0; i < callee->nclauses; i++) {
        ContractClause *cl = &callee->clauses[i];
        SymVal *cenv;
        SymVal req;
        FNode *formula = NULL;
        bool formula_ok = false;
        uint32_t idx = x->call_req_count++;
        char idbuf[512];
        char *clause_text;
        char *desc;
        size_t pi;
        if (cl->kind != CONTRACT_REQUIRES) {
            continue;
        }
        cenv = callee->local_count > 0
                   ? (SymVal *)arena_alloc(
                         &v->arena,
                         callee->local_count * sizeof(SymVal))
                   : NULL;
        for (pi = 0; pi < callee->nparams && pi < nargs; pi++) {
            if (cenv != NULL && pi < callee->local_count) {
                cenv[pi] = args[pi];
            }
        }
        v->unsup = NULL;
        if (eval_sym_expr(v, cl->expr, cenv, callee->local_count, &req) &&
            req.valid && req.is_bool) {
            FNode *assume = f_and(v, ent->pre, st->path);
            formula = f_and(v, assume, f_not(v, req.bf));
            formula_ok = true;
        }
        clause_text = span_text_copy(v, cl->span);
        desc = (char *)malloc(strlen(caller_name) + strlen(callee_name) +
                              strlen(clause_text) + 8u);
        if (desc == NULL) {
            internal_error_fatal("out of memory in verifier");
        }
        sprintf(desc, "%s->%s:%s", caller_name, callee_name, clause_text);
        snprintf(idbuf, sizeof(idbuf), "V%s.%s.requires.%u", x->module,
                 caller_name, (unsigned)idx);
        add_obligation(x, "requires", caller_name, callee_name, idbuf,
                       call_offset, formula, formula_ok,
                       "callee precondition outside verified fragment", desc,
                       !ent->pre_ok || st->unsupported);
        free(desc);
        free(clause_text);
    }
    free(caller_name);
    free(callee_name);
}

static void combine_sym_bin(Verifier *v, BinOp op, TypeId op_ty,
                            SymVal *lhs, SymVal *rhs, SymVal *out) {
    memset(out, 0, sizeof(*out));
    if (!lhs->valid || !rhs->valid) {
        return;
    }
    if (op == BIN_AND || op == BIN_OR) {
        if (!lhs->is_bool || !rhs->is_bool) {
            return;
        }
        out->valid = true;
        out->is_bool = true;
        out->bf = op == BIN_AND ? f_and(v, lhs->bf, rhs->bf)
                                : f_or(v, lhs->bf, rhs->bf);
        return;
    }
    if (op == BIN_EQ || op == BIN_NE) {
        bool is_eq = op == BIN_EQ;
        if (lhs->is_bool && rhs->is_bool) {
            out->valid = true;
            out->is_bool = true;
            out->bf = f_bool_eq2(v, lhs->bf, rhs->bf, is_eq);
            return;
        }
        if (lhs->is_bool != rhs->is_bool) {
            return;
        }
        out->valid = true;
        out->is_bool = true;
        out->bf = f_int_cmp(v, op, lhs->lin, rhs->lin);
        return;
    }
    if (op == BIN_LT || op == BIN_LE || op == BIN_GT || op == BIN_GE) {
        if (lhs->is_bool || rhs->is_bool) {
            return;
        }
        out->valid = true;
        out->is_bool = true;
        out->bf = f_int_cmp(v, op, lhs->lin, rhs->lin);
        return;
    }
    if (lhs->is_bool || rhs->is_bool || !vtype_is_signed_int(v, op_ty)) {
        return;
    }
    if (op == BIN_BITAND || op == BIN_BITOR || op == BIN_BITXOR ||
        op == BIN_SHL || op == BIN_SHR) {
        return;
    }
    if (op == BIN_ADD) {
        out->valid = true;
        out->is_bool = false;
        out->lin = lin_add2(v, lhs->lin, rhs->lin, false);
    } else if (op == BIN_SUB) {
        out->valid = true;
        out->is_bool = false;
        out->lin = lin_add2(v, lhs->lin, rhs->lin, true);
    } else if (op == BIN_MUL) {
        if (lin_is_const(lhs->lin)) {
            out->valid = true;
            out->is_bool = false;
            out->lin = lin_scale(v, rhs->lin, lin_const_value(lhs->lin));
        } else if (lin_is_const(rhs->lin)) {
            out->valid = true;
            out->is_bool = false;
            out->lin = lin_scale(v, lhs->lin, lin_const_value(rhs->lin));
        }
    } else {
        i128 a;
        i128 b;
        if (lin_is_const(lhs->lin) && lin_is_const(rhs->lin)) {
            a = lin_const_value(lhs->lin);
            b = lin_const_value(rhs->lin);
            if (b != 0) {
                out->valid = true;
                out->is_bool = false;
                out->lin = lin_const(v, op == BIN_DIV ? a / b : a % b);
            }
        }
    }
}

static void weval_expr(ExtractCtx *x, FunctionDecl *caller, EntryEnv *ent,
                       Outcome *st, Expr *e, SymVal *out) {
    Verifier *v = x->v;
    size_t nslots = caller->local_count;
    memset(out, 0, sizeof(*out));
    if (e == NULL) {
        return;
    }
    if (e->has_int_const) {
        out->valid = true;
        out->is_bool = false;
        out->lin = lin_const(v, e->int_const_neg
                                   ? -(i128)e->int_const_mag
                                   : (i128)e->int_const_mag);
        return;
    }
    if (e->is_const && e->const_kind == CONST_BOOL) {
        out->valid = true;
        out->is_bool = true;
        out->bf = f_bool_const(v, e->const_bool);
        return;
    }
    switch (e->kind) {
    case EX_INT:
        out->valid = true;
        out->is_bool = false;
        out->lin = lin_const(v, (i128)e->u.int_lit.value);
        return;
    case EX_BOOL:
        out->valid = true;
        out->is_bool = true;
        out->bf = f_bool_const(v, e->u.bool_lit.value);
        return;
    case EX_VAR: {
        uint32_t slot = e->local_slot;
        if (e->is_const) {
            return;
        }
        if ((size_t)slot < nslots) {
            *out = st->env[slot];
        }
        return;
    }
    case EX_GROUP:
        weval_expr(x, caller, ent, st, e->u.group.inner, out);
        return;
    case EX_UNARY: {
        SymVal in;
        weval_expr(x, caller, ent, st, e->u.unary.operand, &in);
        if (!in.valid) {
            return;
        }
        if (e->u.unary.op == UNARY_NEG && !in.is_bool) {
            out->valid = true;
            out->is_bool = false;
            out->lin = lin_neg(v, in.lin);
        } else if (e->u.unary.op == UNARY_NOT && in.is_bool) {
            out->valid = true;
            out->is_bool = true;
            out->bf = f_not(v, in.bf);
        } else if (e->u.unary.op == UNARY_DEREF) {
            state_invalidate_all(st, nslots);
        }
        return;
    }
    case EX_CHAIN: {
        Expr *first = e->u.chain.first;
        SymVal cur;
        bool logical = e->u.chain.count > 0 &&
                       (e->u.chain.ops[0].op == BIN_AND ||
                        e->u.chain.ops[0].op == BIN_OR);
        size_t i;
        weval_expr(x, caller, ent, st, first, &cur);
        if (logical) {
            bool is_and = e->u.chain.ops[0].op == BIN_AND;
            FNode *orig_path = st->path;
            FNode *eval_cond = cur.valid && cur.is_bool
                                   ? (is_and ? cur.bf : f_not(v, cur.bf))
                                   : f_true(v);
            for (i = 0; i < e->u.chain.count; i++) {
                SymVal rhs;
                FNode *before = st->path;
                st->path = f_and(v, orig_path, eval_cond);
                weval_expr(x, caller, ent, st, e->u.chain.rest[i], &rhs);
                st->path = before;
                if (cur.valid && rhs.valid && cur.is_bool && rhs.is_bool) {
                    cur.bf = is_and ? f_and(v, cur.bf, rhs.bf)
                                    : f_or(v, cur.bf, rhs.bf);
                } else {
                    cur.valid = false;
                }
                if (eval_cond->kind != F_TRUE) {
                    if (rhs.valid && rhs.is_bool) {
                        eval_cond = f_and(v, eval_cond,
                                          is_and ? rhs.bf
                                                 : f_not(v, rhs.bf));
                    } else {
                        eval_cond = f_true(v);
                    }
                }
            }
            st->path = orig_path;
            *out = cur;
            return;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            SymVal rhs;
            SymVal next;
            weval_expr(x, caller, ent, st, e->u.chain.rest[i], &rhs);
            combine_sym_bin(v, e->u.chain.ops[i].op,
                            first->resolved_type, &cur, &rhs, &next);
            cur = next;
        }
        *out = cur;
        return;
    }
    case EX_METHOD_CALL: {
        SymVal tmp;
        size_t di;
        weval_expr(x, caller, ent, st, e->u.method_call.receiver, &tmp);
        for (di = 0; di < e->u.method_call.nargs; di++) {
            weval_expr(x, caller, ent, st, e->u.method_call.args[di], &tmp);
        }
        state_invalidate_all(st, nslots);
        st->unsupported = true;
        memset(out, 0, sizeof(*out));
        return;
    }
    case EX_CALL: {
        SymVal argvals[256];
        size_t nargs = e->u.call.nargs;
        size_t i;
        if (nargs > 256u) {
            nargs = 256u;
        }
        for (i = 0; i < nargs; i++) {
            weval_expr(x, caller, ent, st, e->u.call.args[i],
                       &argvals[i]);
        }
        if (e->call_is_builtin) {
            if (e->call_target < (uint32_t)BI_COUNT) {
                const BuiltinSig *sig = &SEMA_BUILTINS[e->call_target];
                size_t pi;
                for (pi = 0; pi < sig->nparams && pi < nargs; pi++) {
                    if (sig->params[pi].is_ref) {
                        Expr *ae = e->u.call.args[pi];
                        if (ae->kind == EX_BORROW &&
                            ae->u.borrow.operand != NULL &&
                            ae->u.borrow.operand->kind == EX_VAR) {
                            uint32_t slot =
                                ae->u.borrow.operand->local_slot;
                            if ((size_t)slot < nslots) {
                                memset(&st->env[slot], 0, sizeof(SymVal));
                            }
                        } else {
                            state_invalidate_all(st, nslots);
                        }
                    }
                }
            }
        } else if (e->call_target < x->v->prog->nfuncs) {
            FunctionDecl *callee = x->v->prog->funcs[e->call_target];
            emit_call_requires(x, caller, ent, st, callee, argvals, nargs,
                               e->u.call.callee.offset);
            if (fn_has_ref_param(x->v->prog, callee)) {
                /* Conservatively forget scalar locals that may alias a
                 * reference argument. */
                state_invalidate_all(st, nslots);
            }
        }
        return;
    }
    case EX_SPAWN: {
        SymVal argvals[256];
        size_t nargs = e->u.spawn.nargs;
        size_t i;
        if (nargs > 256u) {
            nargs = 256u;
        }
        for (i = 0; i < nargs; i++) {
            weval_expr(x, caller, ent, st, e->u.spawn.args[i],
                       &argvals[i]);
        }
        if (e->call_target < x->v->prog->nfuncs) {
            FunctionDecl *callee = x->v->prog->funcs[e->call_target];
            emit_call_requires(x, caller, ent, st, callee, argvals, nargs,
                               e->u.spawn.kw_offset);
        }
        return;
    }
    case EX_FIELD:
        weval_expr(x, caller, ent, st, e->u.field.base, out);
        memset(out, 0, sizeof(*out));
        return;
    case EX_BORROW:
        if (e->u.borrow.operand != NULL &&
            e->u.borrow.operand->kind != EX_VAR) {
            weval_expr(x, caller, ent, st, e->u.borrow.operand, out);
        }
        memset(out, 0, sizeof(*out));
        return;
    case EX_CAST:
        weval_expr(x, caller, ent, st, e->u.cast.operand, out);
        memset(out, 0, sizeof(*out));
        return;
    case EX_VARIANT: {
        size_t i;
        for (i = 0; i < e->u.variant.nargs; i++) {
            SymVal tmp;
            weval_expr(x, caller, ent, st, e->u.variant.args[i], &tmp);
        }
        return;
    }
    case EX_STRUCT_LIT: {
        size_t i;
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            SymVal tmp;
            weval_expr(x, caller, ent, st,
                       e->u.struct_lit.fields[i].value, &tmp);
        }
        return;
    }
    case EX_INDEX: {
        SymVal tmp;
        weval_expr(x, caller, ent, st, e->u.index.base, &tmp);
        weval_expr(x, caller, ent, st, e->u.index.index, &tmp);
        return;
    }
    case EX_SLICE: {
        SymVal tmp;
        weval_expr(x, caller, ent, st, e->u.slice.base, &tmp);
        weval_expr(x, caller, ent, st, e->u.slice.lo, &tmp);
        weval_expr(x, caller, ent, st, e->u.slice.hi, &tmp);
        memset(out, 0, sizeof(*out));
        state_invalidate_all(st, nslots);
        st->unsupported = true;
        return;
    }
    case EX_ARRAY_LIT: {
        size_t i;
        for (i = 0; i < e->u.array_lit.count; i++) {
            SymVal tmp;
            weval_expr(x, caller, ent, st, e->u.array_lit.items[i], &tmp);
        }
        return;
    }
    case EX_TRY: {
        SymVal tmp;
        weval_expr(x, caller, ent, st, e->u.try_expr.operand, &tmp);
        state_invalidate_all(st, nslots);
        st->unsupported = true;
        return;
    }
    case EX_MATCH: {
        SymVal tmp;
        size_t ai;
        weval_expr(x, caller, ent, st, e->u.match_e.scrutinee, &tmp);
        for (ai = 0; ai < e->u.match_e.narms; ai++) {
            MatchArm *arm = &e->u.match_e.arms[ai];
            if (arm->guard != NULL) {
                weval_expr(x, caller, ent, st, arm->guard, &tmp);
            }
            weval_expr(x, caller, ent, st, arm->value, &tmp);
        }
        memset(out, 0, sizeof(*out));
        state_invalidate_all(st, nslots);
        st->unsupported = true;
        return;
    }
    case EX_INTERP: {
        size_t pi;
        for (pi = 0; pi < e->u.interp.nparts; pi++) {
            if (e->u.interp.parts[pi].is_expr) {
                SymVal tmp;
                weval_expr(x, caller, ent, st, e->u.interp.parts[pi].expr,
                           &tmp);
            }
        }
        memset(out, 0, sizeof(*out));
        return;
    }
    case EX_STR:
    default:
        return;
    }
}

static void walk_calls_stmt(ExtractCtx *x, FunctionDecl *caller,
                            EntryEnv *ent, OutcomeList *active, Stmt *st);

static void walk_calls_block(ExtractCtx *x, FunctionDecl *caller,
                             EntryEnv *ent, OutcomeList *active,
                             Stmt *block) {
    size_t i;
    for (i = 0; i < block->u.block.count && active->n > 0; i++) {
        walk_calls_stmt(x, caller, ent, active, block->u.block.items[i]);
    }
}

static void collapse_states(OutcomeList *active, size_t nslots) {
    if (active->n <= 1) {
        return;
    }
    active->items[0].unsupported = true;
    active->items[0].path = active->items[0].path;
    if (nslots > 0) {
        env_invalidate_all(active->items[0].env, nslots);
    }
    active->n = 1;
}

static void walk_calls_stmt(ExtractCtx *x, FunctionDecl *caller,
                            EntryEnv *ent, OutcomeList *active, Stmt *st) {
    Verifier *v = x->v;
    size_t nslots = caller->local_count;
    size_t i;
    if (st == NULL) {
        return;
    }
    switch (st->kind) {
    case ST_BLOCK:
        walk_calls_block(x, caller, ent, active, st);
        return;
    case ST_UNCHECKED:
        walk_calls_stmt(x, caller, ent, active, st->u.unchecked_s.body);
        return;
    case ST_LABEL:
        walk_calls_stmt(x, caller, ent, active, st->u.label_s.body);
        return;
    case ST_GOTO:
        for (i = 0; i < active->n; i++) {
            active->items[i].unsupported = true;
        }
        return;
    case ST_DEFER:
        walk_calls_stmt(x, caller, ent, active, st->u.defer_s.body);
        return;
    case ST_THROW:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal tmp;
            weval_expr(x, caller, ent, s, st->u.throw_s.value, &tmp);
            state_invalidate_all(s, nslots);
            s->unsupported = true;
        }
        return;
    case ST_TRY:
        for (i = 0; i < active->n; i++) {
            state_invalidate_all(&active->items[i], nslots);
            active->items[i].unsupported = true;
        }
        return;
    case ST_SCOPE:
        walk_calls_stmt(x, caller, ent, active, st->u.scope_s.body);
        return;
    case ST_SELECT:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            s->unsupported = true;
            env_invalidate_all(s->env, nslots);
        }
        return;
    case ST_EMPTY:
    case ST_CONST:
        return;
    case ST_LOCAL:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            uint32_t slot = st->u.local.slot;
            weval_expr(x, caller, ent, s, st->u.local.init, &val);
            if (val.valid && (size_t)slot < nslots) {
                s->env[slot] = val;
            } else if ((size_t)slot < nslots) {
                memset(&s->env[slot], 0, sizeof(SymVal));
            }
        }
        return;
    case ST_ASSIGN:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal val;
            Expr *tgt = st->u.assign.target;
            if (st->u.assign.is_compound) {
                weval_expr(x, caller, ent, s, st->u.assign.value, &val);
                if (tgt->kind == EX_VAR &&
                    (size_t)tgt->local_slot < nslots &&
                    !expr_mutating_call(v, st->u.assign.value)) {
                    SymVal out;
                    combine_sym_bin(v, st->u.assign.op,
                                    tgt->resolved_type,
                                    &s->env[tgt->local_slot], &val, &out);
                    if (out.valid) {
                        s->env[tgt->local_slot] = out;
                    } else {
                        memset(&s->env[tgt->local_slot], 0, sizeof(SymVal));
                    }
                } else {
                    state_invalidate_all(s, nslots);
                    s->unsupported = true;
                }
                continue;
            }
            if (tgt->kind == EX_VAR) {
                weval_expr(x, caller, ent, s, st->u.assign.value, &val);
                if (val.valid &&
                    (size_t)tgt->local_slot < nslots) {
                    s->env[tgt->local_slot] = val;
                } else if ((size_t)tgt->local_slot < nslots) {
                    memset(&s->env[tgt->local_slot], 0, sizeof(SymVal));
                }
            } else if (tgt->kind == EX_UNARY) {
                weval_expr(x, caller, ent, s, st->u.assign.value, &val);
                state_invalidate_all(s, nslots);
            } else {
                weval_expr(x, caller, ent, s, st->u.assign.value, &val);
            }
        }
        return;
    case ST_EXPR:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal tmp;
            weval_expr(x, caller, ent, s, st->u.expr_s.expr, &tmp);
        }
        return;
    case ST_IF: {
        OutcomeList then_a;
        OutcomeList else_a;
        OutcomeList next;
        bool overflow = false;
        olist_init(&then_a);
        olist_init(&else_a);
        olist_init(&next);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal cond;
            bool ok;
            weval_expr(x, caller, ent, s, st->u.if_s.cond, &cond);
            ok = cond.valid && cond.is_bool;
            if (!ok) {
                state_invalidate_all(s, nslots);
            }
            {
                Outcome t = *s;
                Outcome e = *s;
                t.env = env_copy(v, s->env, nslots);
                e.env = env_copy(v, s->env, nslots);
                if (ok) {
                    t.path = f_and(v, s->path, cond.bf);
                    e.path = f_and(v, s->path, f_not(v, cond.bf));
                } else {
                    t.unsupported = true;
                    e.unsupported = true;
                }
                if (!olist_push(&then_a, &t) || !olist_push(&else_a, &e)) {
                    overflow = true;
                }
            }
        }
        if (overflow) {
            collapse_states(active, nslots);
            olist_free(&then_a);
            olist_free(&else_a);
            return;
        }
        walk_calls_stmt(x, caller, ent, &then_a, st->u.if_s.then_stmt);
        if (st->u.if_s.else_stmt != NULL) {
            walk_calls_stmt(x, caller, ent, &else_a, st->u.if_s.else_stmt);
        }
        for (i = 0; i < then_a.n; i++) {
            if (!olist_push(&next, &then_a.items[i])) {
                overflow = true;
                break;
            }
        }
        if (!overflow) {
            for (i = 0; i < else_a.n; i++) {
                if (!olist_push(&next, &else_a.items[i])) {
                    overflow = true;
                    break;
                }
            }
        }
        olist_free(&then_a);
        olist_free(&else_a);
        olist_free(active);
        *active = next;
        if (overflow) {
            collapse_states(active, nslots);
        }
        return;
    }
    case ST_RETURN:
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            if (st->u.return_s.value != NULL) {
                SymVal tmp;
                weval_expr(x, caller, ent, s, st->u.return_s.value, &tmp);
            }
        }
        active->n = 0;
        return;
    case ST_WHILE: {
        OutcomeList body;
        olist_init(&body);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal cond;
            FNode *orig_path = s->path;
            state_invalidate_all(s, nslots);
            weval_expr(x, caller, ent, s, st->u.while_s.cond, &cond);
            if (st->u.while_s.nclauses > 0) {
                /* Contract expressions themselves are verified by the loop
                 * obligation pass; calls inside them are not permitted. */
            }
            {
                Outcome b = *s;
                b.env = env_copy(v, s->env, nslots);
                if (cond.valid && cond.is_bool) {
                    b.path = f_and(v, orig_path, cond.bf);
                } else {
                    b.path = orig_path;
                }
                if (!olist_push(&body, &b)) {
                    v->overflow = true;
                }
            }
            s->path = orig_path;
            s->unsupported = true;
        }
        if (!v->overflow) {
            walk_calls_stmt(x, caller, ent, &body, st->u.while_s.body);
        } else {
            v->overflow = false;
        }
        olist_free(&body);
        return;
    }
    case ST_FOR: {
        OutcomeList body;
        olist_init(&body);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            Outcome b = *s;
            SymVal cond;
            b.env = env_copy(v, s->env, nslots);
            state_invalidate_all(s, nslots);
            weval_expr(x, caller, ent, s, st->u.for_s.cond, &cond);
            b.unsupported = true;
            if (!olist_push(&body, &b)) {
                v->overflow = true;
            }
            s->unsupported = true;
        }
        if (!v->overflow) {
            if (st->u.for_s.init != NULL) {
                walk_calls_stmt(x, caller, ent, &body, st->u.for_s.init);
            }
            walk_calls_stmt(x, caller, ent, &body, st->u.for_s.body);
            if (st->u.for_s.step != NULL) {
                walk_calls_stmt(x, caller, ent, &body, st->u.for_s.step);
            }
        } else {
            v->overflow = false;
        }
        olist_free(&body);
        return;
    }
    case ST_LOOP: {
        OutcomeList body;
        olist_init(&body);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            Outcome b = *s;
            b.env = env_copy(v, s->env, nslots);
            state_invalidate_all(&b, nslots);
            b.unsupported = true;
            if (!olist_push(&body, &b)) {
                v->overflow = true;
            }
            s->unsupported = true;
        }
        if (!v->overflow) {
            walk_calls_stmt(x, caller, ent, &body, st->u.loop_s.body);
        } else {
            v->overflow = false;
        }
        olist_free(&body);
        return;
    }
    case ST_DO_WHILE: {
        OutcomeList body;
        olist_init(&body);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            Outcome b = *s;
            b.env = env_copy(v, s->env, nslots);
            state_invalidate_all(&b, nslots);
            b.unsupported = true;
            if (!olist_push(&body, &b)) {
                v->overflow = true;
            }
            state_invalidate_all(s, nslots);
            s->unsupported = true;
        }
        if (!v->overflow) {
            walk_calls_stmt(x, caller, ent, &body, st->u.do_s.body);
        } else {
            v->overflow = false;
        }
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal cond;
            weval_expr(x, caller, ent, s, st->u.do_s.cond, &cond);
        }
        olist_free(&body);
        return;
    }
    case ST_MATCH: {
        OutcomeList arm_a;
        OutcomeList arm_next;
        size_t ai;
        olist_init(&arm_a);
        olist_init(&arm_next);
        for (i = 0; i < active->n; i++) {
            Outcome *s = &active->items[i];
            SymVal tmp;
            weval_expr(x, caller, ent, s, st->u.match_s.scrutinee, &tmp);
            state_invalidate_all(s, nslots);
            s->unsupported = true;
        }
        for (ai = 0; ai < st->u.match_s.narms; ai++) {
            for (i = 0; i < active->n; i++) {
                Outcome a = active->items[i];
                a.env = env_copy(v, active->items[i].env, nslots);
                a.unsupported = true;
                if (!olist_push(&arm_a, &a)) {
                    v->overflow = true;
                }
            }
            if (!v->overflow) {
                MatchArm *arm = &st->u.match_s.arms[ai];
                if (arm->guard != NULL) {
                    for (i = 0; i < arm_a.n; i++) {
                        SymVal tmp;
                        weval_expr(x, caller, ent, &arm_a.items[i],
                                   arm->guard, &tmp);
                    }
                }
                walk_calls_stmt(x, caller, ent, &arm_a, arm->body);
            }
            v->overflow = false;
            olist_free(&arm_a);
            olist_init(&arm_a);
        }
        olist_free(&arm_a);
        olist_free(&arm_next);
        return;
    }
    case ST_BREAK:
    case ST_CONTINUE:
        active->n = 0;
        return;
    }
}


/* ------------------------------------------------------------------ */
/* Waivers, reporting, and public entry points                         */
/* ------------------------------------------------------------------ */

static bool type_ffi_safe_prog_depth(const Program *prog, TypeId t,
                                     uint8_t *visiting) {
    const TypeDef *td;
    if ((size_t)t >= prog->ntypes) {
        return false;
    }
    td = &prog->types[t];
    switch (td->kind) {
    case TY_BOOL:
    case TY_I32:
    case TY_I64:
    case TY_U32:
    case TY_U64:
    case TY_F32:
    case TY_F64:
    case TY_STR:
        return true;
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
        return true;
    case TY_PTR:
    case TY_PTR_MUT:
    case TY_REF_SHARED:
    case TY_REF_MUT: {
        TypeKind bk;
        if ((size_t)td->base >= prog->ntypes) {
            return false;
        }
        if (td->base == TID_VOID) {
            return td->kind == TY_PTR || td->kind == TY_PTR_MUT;
        }
        bk = prog->types[td->base].kind;
        if (bk == TY_BOOL || typekind_is_integer(bk) ||
            typekind_is_float(bk) || bk == TY_STR) {
            return true;
        }
        if (bk == TY_STRUCT) {
            if (visiting[td->base] != 0u) {
                return true;
            }
            return type_ffi_safe_prog_depth(prog, td->base, visiting);
        }
        return false;
    }
    case TY_FN_PTR: {
        uint32_t pi;
        if ((size_t)td->base >= prog->ntypes || td->nfn_params > 16u ||
            (td->nfn_params > 0 && td->fn_params == NULL)) {
            return false;
        }
        if (td->base != TID_VOID &&
            !type_ffi_safe_prog_depth(prog, td->base, visiting)) {
            return false;
        }
        for (pi = 0; pi < td->nfn_params; pi++) {
            if (td->fn_params[pi] == TID_VOID ||
                !type_ffi_safe_prog_depth(prog, td->fn_params[pi],
                                          visiting)) {
                return false;
            }
        }
        return true;
    }
    case TY_STRUCT: {
        size_t i;
        if (td->st == NULL || visiting[t] != 0u) {
            return false;
        }
        visiting[t] = 1u;
        for (i = 0; i < td->st->nfields; i++) {
            if (!type_ffi_safe_prog_depth(
                    prog, td->st->fields[i].type.resolved, visiting)) {
                visiting[t] = 0u;
                return false;
            }
        }
        visiting[t] = 0u;
        return true;
    }
    default:
        return false;
    }
}

static bool type_ffi_safe_prog(const Program *prog, TypeId t) {
    uint8_t *visiting;
    bool ok;
    if (prog == NULL || prog->ntypes == 0 || (size_t)t >= prog->ntypes) {
        return false;
    }
    visiting = (uint8_t *)calloc(prog->ntypes, sizeof(uint8_t));
    if (visiting == NULL) {
        return false;
    }
    ok = type_ffi_safe_prog_depth(prog, t, visiting);
    free(visiting);
    return ok;
}

bool verify_extern_waiver_justified(const Program *prog,
                                    const FunctionDecl *fn) {
    size_t i;
    if (prog == NULL || fn == NULL || !fn->is_extern) {
        return false;
    }
    if (fn->abi_len != 1u || fn->abi_data == NULL ||
        fn->abi_data[0] != (uint8_t)'C') {
        return false;
    }
    if (fn->ret_type_id != TID_VOID &&
        !type_ffi_safe_prog(prog, fn->ret_type_id)) {
        return false;
    }
    for (i = 0; i < fn->nparams; i++) {
        TypeId pt = fn->params[i].type.resolved;
        if ((size_t)pt >= prog->ntypes ||
            prog->types[pt].kind == TY_VOID ||
            !type_ffi_safe_prog(prog, pt)) {
            return false;
        }
    }
    return true;
}

static void report_push_waiver(VerifyReport *rep, VerifyWaiver *w) {
    VerifyWaiver *tmp = (VerifyWaiver *)realloc(
        rep->waivers, (rep->nwaivers + 1u) * sizeof(VerifyWaiver));
    if (tmp == NULL) {
        internal_error_fatal("out of memory in verifier report");
    }
    rep->waivers = tmp;
    rep->waivers[rep->nwaivers++] = *w;
}

static char *module_from_path(const char *path) {
    const char *base = strrchr(path, '/');
    const char *dot;
    size_t len;
    char *out;
    size_t i;
    base = base == NULL ? path : base + 1;
    dot = strrchr(base, '.');
    len = (dot != NULL && strcmp(dot, ".agr") == 0)
              ? (size_t)(dot - base)
              : strlen(base);
    if (len == 0) {
        return vstrdup("module");
    }
    out = (char *)malloc(len + 1u);
    if (out == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)base[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_') {
            out[i] = (char)c;
        } else {
            out[i] = '_';
        }
    }
    out[len] = '\0';
    return out;
}

static void free_vars(Verifier *v) {
    size_t i;
    for (i = 0; i < v->nvars; i++) {
        free(v->vars[i].name);
        v->vars[i].name = NULL;
    }
    v->nvars = 0;
}

static void reset_verifier(Verifier *v) {
    free_vars(v);
    arena_destroy(&v->arena);
    arena_init(&v->arena);
    v->unsup = NULL;
    v->overflow = false;
}

static const char *status_name(VerifyStatus st) {
    switch (st) {
    case VERIFY_PROVED: return "proved";
    case VERIFY_FAILED: return "failed";
    case VERIFY_RUNTIME: return "runtime";
    default: return "unknown";
    }
}

static void sb_json_str(StrBuf *b, const char *s) {
    size_t i;
    sb_str(b, "\"");
    if (s != NULL) {
        for (i = 0; s[i] != '\0'; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"' || c == '\\') {
                char esc[2];
                esc[0] = '\\';
                esc[1] = (char)c;
                sb_bytes(b, esc, 2);
            } else if (c == '\n') {
                sb_str(b, "\\n");
            } else if (c == '\r') {
                sb_str(b, "\\r");
            } else if (c == '\t') {
                sb_str(b, "\\t");
            } else if (c < 0x20u) {
                char hex[8];
                snprintf(hex, sizeof(hex), "\\u%04x", (unsigned)c);
                sb_str(b, hex);
            } else {
                sb_bytes(b, (const char *)&c, 1);
            }
        }
    }
    sb_str(b, "\"");
}

static void sb_obligation_fields(StrBuf *b, const VerifyObligation *ob,
                                 bool for_report) {
    size_t i;
    sb_str(b, "{\"id\":");
    sb_json_str(b, ob->id);
    if (!for_report) {
        sb_str(b, ",\"kind\":");
        sb_json_str(b, ob->kind);
        sb_str(b, ",\"func\":");
        sb_json_str(b, ob->func);
        if (ob->callee != NULL) {
            sb_str(b, ",\"callee\":");
            sb_json_str(b, ob->callee);
        } else {
            sb_str(b, ",\"callee\":null");
        }
        sb_str(b, ",\"file\":");
        sb_json_str(b, ob->file);
        sb_str(b, ",\"status\":");
        sb_json_str(b, status_name(ob->status));
        sb_str(b, ",\"hash\":");
        sb_json_str(b, ob->hash);
        sb_str(b, ",\"solver\":");
        sb_json_str(b, ob->solver != NULL ? ob->solver : "builtin");
    }
    {
        char num[64];
        sb_str(b, ",\"line\":");
        snprintf(num, sizeof(num), "%zu", ob->line);
        sb_str(b, num);
        sb_str(b, ",\"col\":");
        snprintf(num, sizeof(num), "%zu", ob->col);
        sb_str(b, num);
        sb_str(b, ",\"solver_time_ms\":");
        snprintf(num, sizeof(num), "%ld", ob->solver_time_ms);
        sb_str(b, num);
    }
    if (ob->note != NULL) {
        sb_str(b, ",\"note\":");
        sb_json_str(b, ob->note);
    } else {
        sb_str(b, ",\"note\":null");
    }
    if (ob->nmodel > 0) {
        sb_str(b, ",\"counterexample\":{");
        for (i = 0; i < ob->nmodel; i++) {
            if (i > 0) {
                sb_str(b, ",");
            }
            sb_json_str(b, ob->model[i].name);
            sb_str(b, ":");
            sb_json_str(b, ob->model[i].value);
        }
        sb_str(b, "}");
    } else {
        sb_str(b, ",\"counterexample\":null");
    }
    if (for_report) {
        char num[64];
        sb_str(b, ",\"kind\":");
        sb_json_str(b, ob->kind);
        sb_str(b, ",\"func\":");
        sb_json_str(b, ob->func);
        sb_str(b, ",\"callee\":");
        if (ob->callee != NULL) {
            sb_json_str(b, ob->callee);
        } else {
            sb_str(b, "null");
        }
        sb_str(b, ",\"file\":");
        sb_json_str(b, ob->file);
        sb_str(b, ",\"status\":");
        sb_json_str(b, status_name(ob->status));
        sb_str(b, ",\"hash\":");
        sb_json_str(b, ob->hash);
        sb_str(b, ",\"solver\":");
        sb_json_str(b, ob->solver != NULL ? ob->solver : "builtin");
        (void)num;
    }
    sb_str(b, "}");
}

static void sb_waiver_fields(StrBuf *b, const VerifyWaiver *w) {
    char num[64];
    sb_str(b, "{\"kind\":");
    sb_json_str(b, w->kind);
    sb_str(b, ",\"name\":");
    sb_json_str(b, w->name);
    sb_str(b, ",\"file\":");
    sb_json_str(b, w->file);
    sb_str(b, ",\"line\":");
    snprintf(num, sizeof(num), "%zu", w->line);
    sb_str(b, num);
    sb_str(b, ",\"col\":");
    snprintf(num, sizeof(num), "%zu", w->col);
    sb_str(b, num);
    sb_str(b, ",\"justification\":");
    sb_json_str(b, w->justification);
    sb_str(b, ",\"justified\":");
    sb_str(b, w->justified ? "true" : "false");
    sb_str(b, "}");
}

static char *build_obligations_json(const VerifyReport *rep) {
    StrBuf b;
    size_t i;
    char num[64];
    sb_init(&b);
    sb_str(&b, "{\n  \"schema_version\": 1,\n  \"compiler_version\": ");
    sb_json_str(&b, AEGIR_VERSION);
    sb_str(&b, ",\n  \"source\": ");
    sb_json_str(&b, rep->source);
    sb_str(&b, ",\n  \"summary\": {");
    sb_str(&b, "\"proved\": ");
    snprintf(num, sizeof(num), "%zu", rep->proved);
    sb_str(&b, num);
    sb_str(&b, ", \"failed\": ");
    snprintf(num, sizeof(num), "%zu", rep->failed);
    sb_str(&b, num);
    sb_str(&b, ", \"unknown\": ");
    snprintf(num, sizeof(num), "%zu", rep->unknown);
    sb_str(&b, num);
    sb_str(&b, ", \"runtime\": ");
    snprintf(num, sizeof(num), "%zu", rep->runtime);
    sb_str(&b, num);
    sb_str(&b, "},\n  \"obligations\": [");
    for (i = 0; i < rep->nobligations; i++) {
        if (i > 0) {
            sb_str(&b, ",");
        }
        sb_str(&b, "\n    ");
        sb_obligation_fields(&b, &rep->obligations[i], false);
    }
    if (rep->nobligations > 0) {
        sb_str(&b, "\n  ");
    }
    sb_str(&b, "]\n}\n");
    if (b.failed) {
        sb_free(&b);
        return NULL;
    }
    return b.data;
}

static char *build_waivers_json(const VerifyReport *rep) {
    StrBuf b;
    size_t i;
    char num[64];
    sb_init(&b);
    sb_str(&b, "{\n  \"schema_version\": 1,\n  \"compiler_version\": ");
    sb_json_str(&b, AEGIR_VERSION);
    sb_str(&b, ",\n  \"source\": ");
    sb_json_str(&b, rep->source);
    sb_str(&b, ",\n  \"waivers\": [");
    for (i = 0; i < rep->nwaivers; i++) {
        if (i > 0) {
            sb_str(&b, ",");
        }
        sb_str(&b, "\n    ");
        sb_waiver_fields(&b, &rep->waivers[i]);
    }
    if (rep->nwaivers > 0) {
        sb_str(&b, "\n  ");
    }
    sb_str(&b, "]\n}\n");
    (void)num;
    if (b.failed) {
        sb_free(&b);
        return NULL;
    }
    return b.data;
}

int verify_run(const Program *prog, const SourceFile *src, const char *path,
               const VerifyOptions *opts_in, VerifyReport **out) {
    VerifyOptions defaults;
    const VerifyOptions *opts = opts_in;
    VerifyReport *rep;
    ExtractCtx x;
    Verifier v;
    size_t fi;
    char *build_dir;
    char *ob_path;
    char *wa_path;
    char *ob_json;
    char *wa_json;
    bool write_ok = true;

    if (opts == NULL) {
        memset(&defaults, 0, sizeof(defaults));
        defaults.timeout_ms = 2000;
        defaults.build_dir = "build/verify";
        opts = &defaults;
    }
    memset(&defaults, 0, sizeof(defaults));
    (void)defaults;
    *out = NULL;
    rep = (VerifyReport *)calloc(1, sizeof(VerifyReport));
    if (rep == NULL) {
        internal_error_fatal("out of memory in verifier");
    }
    rep->source = vstrdup(path);
    build_dir = vstrdup(opts->build_dir != NULL ? opts->build_dir
                                                : "build/verify");
    if (!ensure_dir(build_dir)) {
        fprintf(stderr, "aegir: error: cannot create verify output directory '%s'\n",
                build_dir);
        free(build_dir);
        verify_report_free(rep);
        return 2;
    }
    if (!opts->no_cache) {
        char *cache_dir = path_join2(build_dir, "cache");
        if (!ensure_dir(cache_dir)) {
            fprintf(stderr, "aegir: error: cannot create verify cache directory\n");
            free(cache_dir);
            free(build_dir);
            verify_report_free(rep);
            return 2;
        }
        free(cache_dir);
    }
    memset(&v, 0, sizeof(v));
    v.prog = prog;
    v.src = src;
    v.path = path;
    arena_init(&v.arena);
    memset(&x, 0, sizeof(x));
    x.v = &v;
    x.opts = opts;
    x.rep = rep;
    x.module = module_from_path(path);
    x.file = path;
    x.build_dir = build_dir;

    /* Waivers for extern "C" declarations. */
    for (fi = 0; fi < prog->nfuncs; fi++) {
        FunctionDecl *fn = prog->funcs[fi];
        if (!fn->is_extern) {
            continue;
        }
        {
            VerifyWaiver w;
            size_t line = 1;
            size_t col = 1;
            char *nm = fn_name_str(fn);
            memset(&w, 0, sizeof(w));
            if (prog != NULL && prog->srcmap != NULL &&
                source_map_lookup(prog->srcmap, fn->name_offset, &line,
                                  &col, NULL)) {
                /* mapped */
            } else {
                source_position(src, fn->name_offset, &line, &col);
            }
            w.kind = vstrdup("extern");
            w.name = nm;
            w.file = vstrdup(path);
            w.line = line;
            w.col = col;
            w.justified = verify_extern_waiver_justified(prog, fn);
            if (w.justified) {
                w.justification = vstrdup(
                    "C-compatible extern \"C\" declaration checked by sema "
                    "(E0330) and spec/ffi.md §11.2-§11.3; pointer/slice/"
                    "string/callback calls require audited unchecked blocks");
            } else {
                w.justification = vstrdup(
                    "UNJUSTIFIED: extern declaration is not covered by the "
                    "C FFI contract");
            }
            if (!w.justified) {
                rep->waivers_ok = false;
            }
            report_push_waiver(rep, &w);
        }
    }
    rep->waivers_ok = true;
    for (fi = 0; fi < rep->nwaivers; fi++) {
        if (!rep->waivers[fi].justified) {
            rep->waivers_ok = false;
        }
    }

    for (fi = 0; fi < prog->nfuncs; fi++) {
        FunctionDecl *fn = prog->funcs[fi];
        char *fname;
        EntryEnv ent;
        OutcomeList active;
        OutcomeList done;
        size_t ci;
        if (fn->is_extern || fn->is_template || fn->body == NULL) {
            continue;
        }
        reset_verifier(&v);
        x.call_req_count = 0;
        x.loop_inv_count = 0;
        x.loop_dec_count = 0;
        fname = fn_name_str(fn);
        build_entry_env(&v, fn, &ent);
        /* Ensure clauses. */
        olist_init(&active);
        olist_init(&done);
        {
            Outcome start;
            memset(&start, 0, sizeof(start));
            start.env = env_copy(&v, ent.env, ent.nslots);
            start.path = f_true(&v);
            start.unsupported = false;
            (void)olist_push(&active, &start);
        }
        exec_ensures_stmt(&v, fn, fn->body, ent.nslots, &active, &done);
        for (ci = 0; ci < active.n; ci++) {
            Outcome o = active.items[ci];
            o.returned = false;
            o.has_result = false;
            memset(&o.result, 0, sizeof(o.result));
            if (!olist_push(&done, &o)) {
                v.overflow = true;
            }
        }
        olist_free(&active);
        {
            uint32_t eidx = 0;
            for (ci = 0; ci < fn->nclauses; ci++) {
                ContractClause *cl = &fn->clauses[ci];
                if (cl->kind != CONTRACT_ENSURES) {
                    continue;
                }
                v.unsup = NULL;
                extract_ensures_obligation(&x, fn, &ent, done.items,
                                           done.n, cl, fname, eidx++);
            }
        }
        olist_free(&done);

        /* Loop clauses. */
        olist_init(&active);
        {
            Outcome start;
            memset(&start, 0, sizeof(start));
            reset_verifier(&v);
            build_entry_env(&v, fn, &ent);
            start.env = env_copy(&v, ent.env, ent.nslots);
            start.path = f_true(&v);
            (void)olist_push(&active, &start);
            collect_loops_stmt(&x, fn, &ent, fn->body, &active);
            olist_free(&active);
        }

        /* Call-site precondition obligations. */
        olist_init(&active);
        {
            Outcome start;
            memset(&start, 0, sizeof(start));
            reset_verifier(&v);
            build_entry_env(&v, fn, &ent);
            start.env = env_copy(&v, ent.env, ent.nslots);
            start.path = f_true(&v);
            (void)olist_push(&active, &start);
            walk_calls_stmt(&x, fn, &ent, &active, fn->body);
            olist_free(&active);
        }
        free(fname);
    }
    reset_verifier(&v);
    arena_destroy(&v.arena);
    free_vars(&v);
    free(x.module);

    rep->proved = 0;
    rep->failed = 0;
    rep->unknown = 0;
    rep->runtime = 0;
    for (fi = 0; fi < rep->nobligations; fi++) {
        switch (rep->obligations[fi].status) {
        case VERIFY_PROVED: rep->proved++; break;
        case VERIFY_FAILED: rep->failed++; break;
        case VERIFY_RUNTIME: rep->runtime++; break;
        default: rep->unknown++; break;
        }
    }
    rep->ok = (rep->failed == 0 && rep->unknown == 0 && rep->waivers_ok);

    ob_path = path_join2(build_dir, "obligations.json");
    wa_path = path_join2(build_dir, "waivers.json");
    ob_json = build_obligations_json(rep);
    wa_json = build_waivers_json(rep);
    if (ob_json == NULL || wa_json == NULL ||
        !write_text_file(ob_path, ob_json != NULL ? ob_json : "",
                         ob_json != NULL ? strlen(ob_json) : 0) ||
        !write_text_file(wa_path, wa_json != NULL ? wa_json : "",
                         wa_json != NULL ? strlen(wa_json) : 0)) {
        write_ok = false;
    }
    free(ob_json);
    free(wa_json);
    free(ob_path);
    free(wa_path);
    free(build_dir);
    if (!write_ok) {
        fprintf(stderr, "aegir: error: cannot write verify report files\n");
        verify_report_free(rep);
        return 2;
    }
    *out = rep;
    return rep->ok ? 0 : 1;
}

void verify_report_free(VerifyReport *report) {
    size_t i;
    size_t j;
    if (report == NULL) {
        return;
    }
    free(report->source);
    for (i = 0; i < report->nobligations; i++) {
        VerifyObligation *ob = &report->obligations[i];
        free(ob->id);
        free(ob->kind);
        free(ob->func);
        free(ob->callee);
        free(ob->file);
        free(ob->hash);
        free(ob->note);
        for (j = 0; j < ob->nmodel; j++) {
            free(ob->model[j].name);
            free(ob->model[j].value);
        }
        free(ob->model);
    }
    free(report->obligations);
    for (i = 0; i < report->nwaivers; i++) {
        free(report->waivers[i].kind);
        free(report->waivers[i].name);
        free(report->waivers[i].file);
        free(report->waivers[i].justification);
    }
    free(report->waivers);
    free(report);
}

static void print_counterexample(const VerifyObligation *ob) {
    size_t i;
    if (ob->nmodel == 0) {
        return;
    }
    printf("  counterexample:");
    for (i = 0; i < ob->nmodel; i++) {
        printf("%s %s = %s", i == 0 ? "" : ",", ob->model[i].name,
               ob->model[i].value);
    }
    printf("\n");
}

void verify_print_human(const VerifyReport *rep, const VerifyOptions *opts) {
    size_t i;
    char *mod = module_from_path(rep->source);
    (void)opts;
    if (opts != NULL && opts->list) {
        printf("%-36s %-8s %-10s %s\n", "ID", "STATUS", "KIND", "LOCATION");
        for (i = 0; i < rep->nobligations; i++) {
            const VerifyObligation *ob = &rep->obligations[i];
            printf("%-36s %-8s %-10s %s:%zu:%zu in %s", ob->id,
                   status_name(ob->status), ob->kind, ob->file, ob->line,
                   ob->col, ob->func);
            if (ob->callee != NULL) {
                printf(" (calls %s)", ob->callee);
            }
            printf("\n");
            if (ob->status == VERIFY_FAILED) {
                print_counterexample(ob);
            } else if (ob->note != NULL &&
                       (ob->status == VERIFY_UNKNOWN ||
                        ob->status == VERIFY_RUNTIME)) {
                printf("  note: %s\n", ob->note);
            }
        }
        for (i = 0; i < rep->nwaivers; i++) {
            const VerifyWaiver *w = &rep->waivers[i];
            printf("WAIVER %-10s %s at %s:%zu:%zu (%s)\n", w->kind, w->name,
                   w->file, w->line, w->col,
                   w->justified ? "justified" : "UNJUSTIFIED");
        }
    } else {
        for (i = 0; i < rep->nobligations; i++) {
            const VerifyObligation *ob = &rep->obligations[i];
            if (ob->status == VERIFY_FAILED) {
                printf("verify: FAILED %s at %s:%zu:%zu in %s\n", ob->id,
                       ob->file, ob->line, ob->col, ob->func);
                print_counterexample(ob);
            } else if (ob->status == VERIFY_UNKNOWN ||
                       ob->status == VERIFY_RUNTIME) {
                printf("verify: %s %s at %s:%zu:%zu in %s: %s\n",
                       ob->status == VERIFY_UNKNOWN ? "UNKNOWN" : "RUNTIME",
                       ob->id, ob->file, ob->line, ob->col, ob->func,
                       ob->note != NULL ? ob->note : "");
            }
        }
        for (i = 0; i < rep->nwaivers; i++) {
            if (!rep->waivers[i].justified) {
                printf("verify: UNJUSTIFIED waiver %s at %s:%zu:%zu\n",
                       rep->waivers[i].name, rep->waivers[i].file,
                       rep->waivers[i].line, rep->waivers[i].col);
            }
        }
    }
    printf("verify: %s: %zu proved, %zu failed, %zu unknown, %zu runtime, "
           "%zu obligation(s), %zu waiver(s) -> %s\n",
           mod, rep->proved, rep->failed, rep->unknown, rep->runtime,
           rep->nobligations, rep->nwaivers, rep->ok ? "OK" : "FAILED");
    free(mod);
}

void verify_print_json(const VerifyReport *rep, const VerifyOptions *opts) {
    StrBuf b;
    size_t i;
    char num[64];
    sb_init(&b);
    sb_str(&b, "{\"schema_version\":1,\"tool\":\"aegir-verify\","
               "\"compiler_version\":");
    sb_json_str(&b, AEGIR_VERSION);
    sb_str(&b, ",\"mode\":");
    sb_json_str(&b, (opts != NULL && opts->allow_runtime)
                        ? "allow-runtime" : "static");
    sb_str(&b, ",\"source\":");
    sb_json_str(&b, rep->source);
    sb_str(&b, ",\"ok\":");
    sb_str(&b, rep->ok ? "true" : "false");
    sb_str(&b, ",\"summary\":{\"proved\":");
    snprintf(num, sizeof(num), "%zu", rep->proved);
    sb_str(&b, num);
    sb_str(&b, ",\"failed\":");
    snprintf(num, sizeof(num), "%zu", rep->failed);
    sb_str(&b, num);
    sb_str(&b, ",\"unknown\":");
    snprintf(num, sizeof(num), "%zu", rep->unknown);
    sb_str(&b, num);
    sb_str(&b, ",\"runtime\":");
    snprintf(num, sizeof(num), "%zu", rep->runtime);
    sb_str(&b, num);
    sb_str(&b, ",\"obligations\":");
    snprintf(num, sizeof(num), "%zu", rep->nobligations);
    sb_str(&b, num);
    sb_str(&b, ",\"waivers\":");
    snprintf(num, sizeof(num), "%zu", rep->nwaivers);
    sb_str(&b, num);
    sb_str(&b, "},\"obligations\":[");
    for (i = 0; i < rep->nobligations; i++) {
        if (i > 0) {
            sb_str(&b, ",");
        }
        sb_obligation_fields(&b, &rep->obligations[i], true);
    }
    sb_str(&b, "],\"waivers\":[");
    for (i = 0; i < rep->nwaivers; i++) {
        if (i > 0) {
            sb_str(&b, ",");
        }
        sb_waiver_fields(&b, &rep->waivers[i]);
    }
    sb_str(&b, "],\"diagnostics\":[]}\n");
    if (!b.failed) {
        (void)io_write_all(1, b.data, b.len);
    }
    sb_free(&b);
}

static void sb_lean_str(StrBuf *b, const char *s) {
    size_t i;
    sb_str(b, "\"");
    if (s != NULL) {
        for (i = 0; s[i] != '\0'; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"' || c == '\\') {
                char esc[2];
                esc[0] = '\\';
                esc[1] = (char)c;
                sb_bytes(b, esc, 2);
            } else if (c == '\n') {
                sb_str(b, "\\n");
            } else if (c == '\r') {
                sb_str(b, "\\r");
            } else if (c == '\t') {
                sb_str(b, "\\t");
            } else if (c < 0x20u || c == 0x7Fu) {
                char hex[8];
                snprintf(hex, sizeof(hex), "\\x%02x", (unsigned)c);
                sb_str(b, hex);
            } else {
                sb_bytes(b, (const char *)&c, 1);
            }
        }
    }
    sb_str(b, "\"");
}

bool verify_format_lean(const VerifyReport *rep, char **out_data,
                        size_t *out_len, const char **err) {
    StrBuf b;
    char num[64];
    size_t i;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (rep == NULL) {
        *err = "null verify report";
        return false;
    }
    sb_init(&b);
    sb_str(&b, "/-\n"
               "Generated Aegir verification obligation summary for Lean 4.\n"
               "-/\n"
               "namespace Aegir.Generated.VerifyObligations\n\n");
    sb_str(&b, "def sourcePath : String := ");
    sb_lean_str(&b, rep->source);
    snprintf(num, sizeof(num), "%zu", rep->nobligations);
    sb_str(&b, "\ndef obligationCount : Nat := ");
    sb_str(&b, num);
    snprintf(num, sizeof(num), "%zu", rep->proved);
    sb_str(&b, "\ndef provedCount : Nat := ");
    sb_str(&b, num);
    snprintf(num, sizeof(num), "%zu", rep->failed);
    sb_str(&b, "\ndef failedCount : Nat := ");
    sb_str(&b, num);
    snprintf(num, sizeof(num), "%zu", rep->unknown);
    sb_str(&b, "\ndef unknownCount : Nat := ");
    sb_str(&b, num);
    snprintf(num, sizeof(num), "%zu", rep->runtime);
    sb_str(&b, "\ndef runtimeCount : Nat := ");
    sb_str(&b, num);
    sb_str(&b, "\ndef waiversOk : Bool := ");
    sb_str(&b, rep->waivers_ok ? "true" : "false");
    sb_str(&b, "\ndef allOk : Bool := ");
    sb_str(&b, rep->ok ? "true" : "false");
    sb_str(&b, "\n\nstructure Obligation where\n"
               "  id : String\n"
               "  kind : String\n"
               "  func : String\n"
               "  status : String\n"
               "  line : Nat\n"
               "  col : Nat\n"
               "  hash : String\n"
               "  deriving DecidableEq, Repr\n\n"
               "structure Waiver where\n"
               "  kind : String\n"
               "  name : String\n"
               "  justified : Bool\n"
               "  line : Nat\n"
               "  col : Nat\n"
               "  deriving DecidableEq, Repr\n\n"
               "def obligations : List Obligation := [\n");
    for (i = 0; i < rep->nobligations; i++) {
        const VerifyObligation *ob = &rep->obligations[i];
        if (i > 0) {
            sb_str(&b, ",\n");
        }
        sb_str(&b, "  { id := ");
        sb_lean_str(&b, ob->id);
        sb_str(&b, ", kind := ");
        sb_lean_str(&b, ob->kind);
        sb_str(&b, ", func := ");
        sb_lean_str(&b, ob->func);
        sb_str(&b, ", status := ");
        sb_lean_str(&b, status_name(ob->status));
        snprintf(num, sizeof(num), ", line := %zu, col := %zu, hash := ",
                 ob->line, ob->col);
        sb_str(&b, num);
        sb_lean_str(&b, ob->hash);
        sb_str(&b, " }");
    }
    if (rep->nobligations > 0) {
        sb_str(&b, "\n");
    }
    sb_str(&b, "]\n\ndef waivers : List Waiver := [\n");
    for (i = 0; i < rep->nwaivers; i++) {
        const VerifyWaiver *w = &rep->waivers[i];
        if (i > 0) {
            sb_str(&b, ",\n");
        }
        sb_str(&b, "  { kind := ");
        sb_lean_str(&b, w->kind);
        sb_str(&b, ", name := ");
        sb_lean_str(&b, w->name);
        sb_str(&b, ", justified := ");
        sb_str(&b, w->justified ? "true" : "false");
        snprintf(num, sizeof(num), ", line := %zu, col := %zu }",
                 w->line, w->col);
        sb_str(&b, num);
    }
    if (rep->nwaivers > 0) {
        sb_str(&b, "\n");
    }
    sb_str(&b, "]\n\n");
    snprintf(num, sizeof(num), "%zu", rep->nobligations);
    sb_str(&b, "theorem obligations_length_ok : obligations.length = ");
    sb_str(&b, num);
    sb_str(&b, " := rfl\n");
    snprintf(num, sizeof(num), "%zu", rep->proved);
    sb_str(&b, "theorem proved_count_ok : (obligations.filter (fun o => o.status == \"proved\")).length = ");
    sb_str(&b, num);
    sb_str(&b, " := rfl\n");
    snprintf(num, sizeof(num), "%zu", rep->failed);
    sb_str(&b, "theorem failed_count_ok : (obligations.filter (fun o => o.status == \"failed\")).length = ");
    sb_str(&b, num);
    sb_str(&b, " := rfl\n");
    snprintf(num, sizeof(num), "%zu", rep->nwaivers);
    sb_str(&b, "theorem waivers_length_ok : waivers.length = ");
    sb_str(&b, num);
    sb_str(&b, " := rfl\n\nend Aegir.Generated.VerifyObligations\n");
    if (b.failed) {
        sb_free(&b);
        *err = "out of memory formatting Lean verification summary";
        return false;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}
