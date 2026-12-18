#include "ir/optimize.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"

typedef struct CodeVec {
    BcInstr *items;
    uint32_t len;
    uint32_t cap;
} CodeVec;

static bool cv_reserve(CodeVec *v, uint32_t need, const char **err) {
    uint32_t new_cap;
    size_t bytes = 0;
    BcInstr *tmp;
    if (need <= v->cap) {
        return true;
    }
    new_cap = v->cap == 0 ? 64u : v->cap;
    while (new_cap < need) {
        if (new_cap > UINT32_MAX / 2u) {
            new_cap = need;
            break;
        }
        new_cap *= 2u;
    }
    if (util_mul_overflow((size_t)new_cap, sizeof(BcInstr), &bytes)) {
        *err = "optimizer code size overflow";
        return false;
    }
    tmp = (BcInstr *)realloc(v->items, bytes);
    if (tmp == NULL) {
        *err = "out of memory in optimizer";
        return false;
    }
    v->items = tmp;
    v->cap = new_cap;
    return true;
}

static bool cv_push(CodeVec *v, BcOp op, uint32_t operand, uint64_t imm,
                    uint32_t line, uint32_t col, const char **err) {
    BcInstr ins;
    if (!cv_reserve(v, v->len + 1u, err)) {
        return false;
    }
    memset(&ins, 0, sizeof(ins));
    ins.op = (uint8_t)op;
    ins.operand = operand;
    ins.imm = imm;
    ins.line = line;
    ins.col = col;
    v->items[v->len++] = ins;
    return true;
}

static int64_t bits_i64(uint64_t u) {
    int64_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static uint64_t i64_bits(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static bool is_terminal(BcOp op) {
    return op == BC_RETURN_VALUE || op == BC_RETURN_VOID ||
           op == BC_TRAP_INTERNAL;
}

static bool is_jump(BcOp op) {
    return op == BC_JMP || op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE;
}

static bool is_uncond_jump(BcOp op) {
    return op == BC_JMP;
}

static bool has_fallthrough(BcOp op) {
    return !is_terminal(op) && !is_uncond_jump(op);
}

/* Remove unreachable instructions and dead NOPs, remapping jump targets. */
static bool pass_dce(const BcModule *mod, BcFunction *fn, OptStats *stats,
                     const char **err) {
    uint32_t n = fn->code_len;
    uint8_t *reach = (uint8_t *)calloc(n == 0 ? 1u : n, 1u);
    uint32_t *stack = (uint32_t *)malloc((n == 0 ? 1u : n) * sizeof(uint32_t));
    int32_t *map = (int32_t *)malloc((n == 0 ? 1u : n) * sizeof(int32_t));
    CodeVec out = {NULL, 0, 0};
    uint32_t sp = 0;
    uint32_t i;
    bool changed = false;
    (void)mod;
    if (reach == NULL || stack == NULL || map == NULL) {
        free(reach);
        free(stack);
        free(map);
        *err = "out of memory in DCE";
        return false;
    }
    for (i = 0; i < n; i++) {
        map[i] = -1;
    }
    reach[0] = 1;
    stack[sp++] = 0;
    while (sp > 0) {
        uint32_t cur = stack[--sp];
        BcInstr ins = fn->code[cur];
        BcOp op = (BcOp)ins.op;
        if (is_jump(op) && ins.operand < n && !reach[ins.operand]) {
            reach[ins.operand] = 1;
            stack[sp++] = ins.operand;
        }
        if (has_fallthrough(op) && cur + 1u < n && !reach[cur + 1u]) {
            reach[cur + 1u] = 1;
            stack[sp++] = cur + 1u;
        }
    }
    for (i = 0; i < n; i++) {
        if (!reach[i]) {
            changed = true;
            continue;
        }
        if ((BcOp)fn->code[i].op == BC_NOP) {
            changed = true;
            continue;
        }
        map[i] = (int32_t)out.len;
        if (!cv_push(&out, (BcOp)fn->code[i].op, fn->code[i].operand,
                     fn->code[i].imm, fn->code[i].line, fn->code[i].col,
                     err)) {
            free(reach);
            free(stack);
            free(map);
            free(out.items);
            return false;
        }
    }
    /* Map deleted jump targets forward to the next kept instruction. */
    for (i = 0; i < n; i++) {
        uint32_t j;
        if (map[i] >= 0) {
            continue;
        }
        for (j = i + 1u; j < n; j++) {
            if (map[j] >= 0) {
                map[i] = map[j];
                break;
            }
        }
        if (map[i] < 0) {
            map[i] = (int32_t)out.len;
        }
    }
    for (i = 0; i < out.len; i++) {
        BcOp op = (BcOp)out.items[i].op;
        if (is_jump(op)) {
            uint32_t target = out.items[i].operand;
            if (target < n) {
                out.items[i].operand = (uint32_t)map[target];
            }
        }
    }
    if (changed) {
        stats->removed += n - out.len;
        free(fn->code);
        fn->code = out.items;
        fn->code_len = out.len;
    } else {
        free(out.items);
    }
    free(reach);
    free(stack);
    free(map);
    return true;
}

static bool push_const_op(BcOp op, TypeId *out_ty, bool *is_bool) {
    switch (op) {
    case BC_PUSH_BOOL: *out_ty = TID_BOOL; *is_bool = true; return true;
    case BC_PUSH_I32: *out_ty = TID_I32; *is_bool = false; return true;
    case BC_PUSH_I64: *out_ty = TID_I64; *is_bool = false; return true;
    case BC_PUSH_U32: *out_ty = TID_U32; *is_bool = false; return true;
    case BC_PUSH_U64: *out_ty = TID_U64; *is_bool = false; return true;
    default: return false;
    }
}

static bool is_zero_const(const BcInstr *ins) {
    BcOp op = (BcOp)ins->op;
    if (op == BC_PUSH_I32 || op == BC_PUSH_I64 || op == BC_PUSH_U32 ||
        op == BC_PUSH_U64) {
        return ins->imm == 0;
    }
    return false;
}

static bool is_one_const(const BcInstr *ins) {
    BcOp op = (BcOp)ins->op;
    if (op == BC_PUSH_I32 || op == BC_PUSH_I64 || op == BC_PUSH_U32 ||
        op == BC_PUSH_U64) {
        return ins->imm == 1;
    }
    return false;
}

static bool pop_const_i64(const BcInstr *ins, int64_t *out) {
    BcOp op = (BcOp)ins->op;
    switch (op) {
    case BC_PUSH_I32: *out = (int64_t)(int32_t)(uint32_t)ins->imm; return true;
    case BC_PUSH_I64: *out = bits_i64(ins->imm); return true;
    case BC_PUSH_U32: *out = (int64_t)(uint32_t)ins->imm; return true;
    case BC_PUSH_U64: *out = (int64_t)ins->imm; return true;
    default: return false;
    }
}

static bool fold_binary(BcOp op, TypeId ty, const BcInstr *a,
                        const BcInstr *b, BcOp *out_op, uint64_t *out_imm,
                        bool *folded) {
    int64_t av = 0;
    int64_t bv = 0;
    (void)ty;
    *folded = false;
    if (!pop_const_i64(a, &av) || !pop_const_i64(b, &bv)) {
        return true;
    }
    switch (op) {
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64: {
        int64_t r;
        if (op == BC_ADD_I32 || op == BC_ADD_I64) {
            if (__builtin_add_overflow(av, bv, &r)) {
                return true;
            }
        } else if (op == BC_SUB_I32 || op == BC_SUB_I64) {
            if (__builtin_sub_overflow(av, bv, &r)) {
                return true;
            }
        } else {
            if (__builtin_mul_overflow(av, bv, &r)) {
                return true;
            }
        }
        if ((op == BC_ADD_I32 || op == BC_SUB_I32 || op == BC_MUL_I32) &&
            (r < INT32_MIN || r > INT32_MAX)) {
            return true;
        }
        *out_op = (op == BC_ADD_I32 || op == BC_SUB_I32 || op == BC_MUL_I32)
                      ? BC_PUSH_I32
                      : BC_PUSH_I64;
        *out_imm = (op == BC_ADD_I32 || op == BC_SUB_I32 ||
                    op == BC_MUL_I32)
                       ? i64_bits((int64_t)(int32_t)r)
                       : i64_bits(r);
        *folded = true;
        return true;
    }
    case BC_DIV_I32: case BC_MOD_I32: case BC_DIV_I64: case BC_MOD_I64: {
        int64_t r;
        int64_t min = (op == BC_DIV_I32 || op == BC_MOD_I32)
                          ? (int64_t)INT32_MIN
                          : INT64_MIN;
        if (bv == 0 || (av == min && bv == -1)) {
            return true; /* preserve trap */
        }
        r = (op == BC_DIV_I32 || op == BC_DIV_I64) ? (av / bv) : (av % bv);
        *out_op = (op == BC_DIV_I32 || op == BC_MOD_I32) ? BC_PUSH_I32
                                                         : BC_PUSH_I64;
        *out_imm = (op == BC_DIV_I32 || op == BC_MOD_I32)
                       ? i64_bits((int64_t)(int32_t)r)
                       : i64_bits(r);
        *folded = true;
        return true;
    }
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32: {
        uint32_t ua = (uint32_t)a->imm;
        uint32_t ub = (uint32_t)b->imm;
        uint32_t r = op == BC_ADD_U32 ? (uint32_t)(ua + ub)
                     : op == BC_SUB_U32 ? (uint32_t)(ua - ub)
                                        : (uint32_t)(ua * ub);
        *out_op = BC_PUSH_U32;
        *out_imm = r;
        *folded = true;
        return true;
    }
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64: {
        uint64_t ua = a->imm;
        uint64_t ub = b->imm;
        uint64_t r = op == BC_ADD_U64 ? ua + ub
                     : op == BC_SUB_U64 ? ua - ub : ua * ub;
        *out_op = BC_PUSH_U64;
        *out_imm = r;
        *folded = true;
        return true;
    }
    case BC_DIV_U32: case BC_MOD_U32: {
        uint32_t ua = (uint32_t)a->imm;
        uint32_t ub = (uint32_t)b->imm;
        if (ub == 0) {
            return true;
        }
        *out_op = BC_PUSH_U32;
        *out_imm = op == BC_DIV_U32 ? ua / ub : ua % ub;
        *folded = true;
        return true;
    }
    case BC_DIV_U64: case BC_MOD_U64: {
        uint64_t ua = a->imm;
        uint64_t ub = b->imm;
        if (ub == 0) {
            return true;
        }
        *out_op = BC_PUSH_U64;
        *out_imm = op == BC_DIV_U64 ? ua / ub : ua % ub;
        *folded = true;
        return true;
    }
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32: {
        int32_t x = (int32_t)(uint32_t)a->imm;
        int32_t y = (int32_t)(uint32_t)b->imm;
        bool r = false;
        if (op == BC_EQ_I32) r = x == y;
        else if (op == BC_NE_I32) r = x != y;
        else if (op == BC_LT_I32) r = x < y;
        else if (op == BC_LE_I32) r = x <= y;
        else if (op == BC_GT_I32) r = x > y;
        else r = x >= y;
        *out_op = BC_PUSH_BOOL;
        *out_imm = r ? 1u : 0u;
        *folded = true;
        return true;
    }
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64: {
        int64_t x = bits_i64(a->imm);
        int64_t y = bits_i64(b->imm);
        bool r = false;
        if (op == BC_EQ_I64) r = x == y;
        else if (op == BC_NE_I64) r = x != y;
        else if (op == BC_LT_I64) r = x < y;
        else if (op == BC_LE_I64) r = x <= y;
        else if (op == BC_GT_I64) r = x > y;
        else r = x >= y;
        *out_op = BC_PUSH_BOOL;
        *out_imm = r ? 1u : 0u;
        *folded = true;
        return true;
    }
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32: {
        uint32_t x = (uint32_t)a->imm;
        uint32_t y = (uint32_t)b->imm;
        bool r = op == BC_EQ_U32 ? x == y : op == BC_NE_U32 ? x != y
                 : op == BC_LT_U32 ? x < y : op == BC_LE_U32 ? x <= y
                 : op == BC_GT_U32 ? x > y : x >= y;
        *out_op = BC_PUSH_BOOL;
        *out_imm = r ? 1u : 0u;
        *folded = true;
        return true;
    }
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64: {
        uint64_t x = a->imm;
        uint64_t y = b->imm;
        bool r = op == BC_EQ_U64 ? x == y : op == BC_NE_U64 ? x != y
                 : op == BC_LT_U64 ? x < y : op == BC_LE_U64 ? x <= y
                 : op == BC_GT_U64 ? x > y : x >= y;
        *out_op = BC_PUSH_BOOL;
        *out_imm = r ? 1u : 0u;
        *folded = true;
        return true;
    }
    case BC_EQ_BOOL: case BC_NE_BOOL: {
        bool r = op == BC_EQ_BOOL ? (a->imm == b->imm)
                                  : (a->imm != b->imm);
        *out_op = BC_PUSH_BOOL;
        *out_imm = r ? 1u : 0u;
        *folded = true;
        return true;
    }
    default:
        return true;
    }
}

static bool fold_unary(BcOp op, const BcInstr *a, BcOp *out_op,
                       uint64_t *out_imm, bool *folded) {
    *folded = false;
    if (op == BC_NEG_I32 && (BcOp)a->op == BC_PUSH_I32) {
        int32_t v = (int32_t)(uint32_t)a->imm;
        if (v == INT32_MIN) {
            return true;
        }
        *out_op = BC_PUSH_I32;
        *out_imm = i64_bits((int64_t)(-v));
        *folded = true;
    } else if (op == BC_NEG_I64 && (BcOp)a->op == BC_PUSH_I64) {
        int64_t v = bits_i64(a->imm);
        if (v == INT64_MIN) {
            return true;
        }
        *out_op = BC_PUSH_I64;
        *out_imm = i64_bits(-v);
        *folded = true;
    } else if (op == BC_NOT_BOOL && (BcOp)a->op == BC_PUSH_BOOL) {
        *out_op = BC_PUSH_BOOL;
        *out_imm = a->imm == 0 ? 1u : 0u;
        *folded = true;
    }
    return true;
}

static bool fold_cast(const BcInstr *a, uint32_t target, BcOp *out_op,
                      uint64_t *out_imm, bool *folded) {
    int64_t sv;
    TypeId src_ty = TID_VOID;
    bool is_bool = false;
    uint64_t raw = 0;
    *folded = false;
    if (!push_const_op((BcOp)a->op, &src_ty, &is_bool)) {
        return true;
    }
    if (is_bool) {
        raw = a->imm != 0 ? 1u : 0u;
    } else {
        (void)pop_const_i64(a, &sv);
        if (src_ty == TID_I32) {
            raw = (uint64_t)(int64_t)(int32_t)(uint32_t)a->imm;
        } else if (src_ty == TID_I64) {
            raw = a->imm;
        } else if (src_ty == TID_U32) {
            raw = (uint64_t)(uint32_t)a->imm;
        } else {
            raw = a->imm;
        }
    }
    if (target == TID_I32) {
        *out_op = BC_PUSH_I32;
        *out_imm = i64_bits((int64_t)(int32_t)(uint32_t)raw);
    } else if (target == TID_I64) {
        *out_op = BC_PUSH_I64;
        *out_imm = raw;
    } else if (target == TID_U32) {
        *out_op = BC_PUSH_U32;
        *out_imm = raw & UINT32_MAX;
    } else if (target == TID_U64) {
        *out_op = BC_PUSH_U64;
        *out_imm = raw;
    } else {
        return true;
    }
    *folded = true;
    return true;
}

static bool identity_op(const BcInstr *push, BcOp op, bool check_elision,
                        int *rewrite_kind, BcOp *out_op, uint64_t *out_imm) {
    /* rewrite_kind: 0 none, 1 skip both, 2 replace with POP,PUSH0 */
    TypeId pty;
    bool pbool;
    *rewrite_kind = 0;
    if (!check_elision || !push_const_op((BcOp)push->op, &pty, &pbool) ||
        pbool) {
        return true;
    }
    (void)out_op;
    (void)out_imm;
    if (is_zero_const(push)) {
        switch (op) {
        case BC_ADD_I32: case BC_SUB_I32:
        case BC_ADD_I64: case BC_SUB_I64:
        case BC_ADD_U32: case BC_SUB_U32:
        case BC_ADD_U64: case BC_SUB_U64:
            *rewrite_kind = 1;
            break;
        case BC_MUL_I32: case BC_MUL_I64:
        case BC_MUL_U32: case BC_MUL_U64:
            *rewrite_kind = 2;
            *out_op = pty == TID_I32 ? BC_PUSH_I32
                      : pty == TID_I64 ? BC_PUSH_I64
                      : pty == TID_U32 ? BC_PUSH_U32 : BC_PUSH_U64;
            *out_imm = 0;
            break;
        default:
            break;
        }
    } else if (is_one_const(push)) {
        switch (op) {
        case BC_MUL_I32: case BC_MUL_I64:
        case BC_MUL_U32: case BC_MUL_U64:
        case BC_DIV_I32: case BC_DIV_I64:
        case BC_DIV_U32: case BC_DIV_U64:
            *rewrite_kind = 1;
            break;
        case BC_MOD_I32: case BC_MOD_I64:
        case BC_MOD_U32: case BC_MOD_U64:
            *rewrite_kind = 2;
            *out_op = pty == TID_I32 ? BC_PUSH_I32
                      : pty == TID_I64 ? BC_PUSH_I64
                      : pty == TID_U32 ? BC_PUSH_U32 : BC_PUSH_U64;
            *out_imm = 0;
            break;
        default:
            break;
        }
    }
    return true;
}

/* Peephole pass: constant folding, identity elision, push/pop removal. */
static bool pass_peephole(BcModule *mod, BcFunction *fn, bool check_elision,
                          OptStats *stats, const char **err) {
    uint32_t n = fn->code_len;
    uint8_t *target = (uint8_t *)calloc(n == 0 ? 1u : n, 1u);
    int32_t *map = (int32_t *)malloc((n == 0 ? 1u : n) * sizeof(int32_t));
    CodeVec out = {NULL, 0, 0};
    uint32_t i;
    bool changed = false;
    if (target == NULL || map == NULL) {
        free(target);
        free(map);
        *err = "out of memory in peephole optimizer";
        return false;
    }
    for (i = 0; i < n; i++) {
        BcOp op = (BcOp)fn->code[i].op;
        map[i] = -1;
        if (is_jump(op) && fn->code[i].operand < n) {
            target[fn->code[i].operand] = 1;
        }
    }
    i = 0;
    while (i < n) {
        BcInstr a = fn->code[i];
        BcOp opa = (BcOp)a.op;
        if (opa == BC_NOP) {
            changed = true;
            i++;
            continue;
        }
        /* push const ; pop */
        if (opa >= BC_PUSH_I32 && opa <= BC_PUSH_STR && i + 1u < n &&
            !target[i + 1u] && (BcOp)fn->code[i + 1u].op == BC_POP) {
            changed = true;
            i += 2u;
            continue;
        }
        /* push const ; cast target */
        if (opa >= BC_PUSH_I32 && opa <= BC_PUSH_BOOL && i + 1u < n &&
            !target[i + 1u] &&
            (BcOp)fn->code[i + 1u].op == BC_CAST) {
            BcOp rop;
            uint64_t rimm;
            bool folded = false;
            (void)fold_cast(&a, fn->code[i + 1u].operand, &rop, &rimm,
                            &folded);
            if (folded) {
                map[i] = (int32_t)out.len;
                if (!cv_push(&out, rop, 0, rimm, a.line, a.col, err)) {
                    goto fail;
                }
                stats->folded++;
                changed = true;
                i += 2u;
                continue;
            }
        }
        /* push const ; unary */
        if (opa >= BC_PUSH_I32 && opa <= BC_PUSH_BOOL && i + 1u < n &&
            !target[i + 1u]) {
            BcOp bop = (BcOp)fn->code[i + 1u].op;
            BcOp rop;
            uint64_t rimm;
            bool folded = false;
            (void)fold_unary(bop, &a, &rop, &rimm, &folded);
            if (folded) {
                map[i] = (int32_t)out.len;
                if (!cv_push(&out, rop, 0, rimm, a.line, a.col, err)) {
                    goto fail;
                }
                stats->folded++;
                changed = true;
                i += 2u;
                continue;
            }
        }
        /* push const ; binary */
        if (opa >= BC_PUSH_I32 && opa <= BC_PUSH_U64 && i + 2u < n &&
            !target[i + 1u] && !target[i + 2u] &&
            (BcOp)fn->code[i + 1u].op >= BC_PUSH_I32 &&
            (BcOp)fn->code[i + 1u].op <= BC_PUSH_U64) {
            BcOp bop = (BcOp)fn->code[i + 2u].op;
            TypeId pty;
            bool pbool;
            if (push_const_op(opa, &pty, &pbool) && !pbool) {
                BcOp rop;
                uint64_t rimm;
                bool folded = false;
                (void)fold_binary(bop, pty, &a, &fn->code[i + 1u], &rop,
                                  &rimm, &folded);
                if (folded) {
                    map[i] = (int32_t)out.len;
                    if (!cv_push(&out, rop, 0, rimm, a.line, a.col, err)) {
                        goto fail;
                    }
                    stats->folded++;
                    changed = true;
                    i += 3u;
                    continue;
                }
            }
            /* bool equality constant folding */
            if (opa == BC_PUSH_BOOL && (BcOp)fn->code[i + 1u].op ==
                                           BC_PUSH_BOOL &&
                (bop == BC_EQ_BOOL || bop == BC_NE_BOOL)) {
                map[i] = (int32_t)out.len;
                {
                    bool r = bop == BC_EQ_BOOL ? (a.imm == fn->code[i + 1u].imm)
                                               : (a.imm != fn->code[i + 1u].imm);
                    if (!cv_push(&out, BC_PUSH_BOOL, 0, r ? 1u : 0u, a.line, a.col, err)) {
                        goto fail;
                    }
                }
                stats->folded++;
                changed = true;
                i += 3u;
                continue;
            }
        }
        /* push const ; binary identity elision (2 instructions) */
        if (opa >= BC_PUSH_I32 && opa <= BC_PUSH_U64 && i + 1u < n &&
            !target[i + 1u]) {
            BcOp bop = (BcOp)fn->code[i + 1u].op;
            int kind = 0;
            BcOp rop = BC_NOP;
            uint64_t rimm = 0;
            (void)identity_op(&a, bop, check_elision, &kind, &rop, &rimm);
            if (kind == 1) {
                stats->elided++;
                changed = true;
                i += 2u;
                continue;
            }
            if (kind == 2) {
                map[i] = (int32_t)out.len;
                if (!cv_push(&out, BC_POP, 0, 0, a.line, a.col, err) ||
                    !cv_push(&out, rop, 0, rimm,
                             fn->code[i + 1u].line,
                             fn->code[i + 1u].col, err)) {
                    goto fail;
                }
                map[i + 1u] = (int32_t)out.len - 1;
                stats->elided++;
                changed = true;
                i += 2u;
                continue;
            }
        }
        map[i] = (int32_t)out.len;
        if (!cv_push(&out, opa, a.operand, a.imm, a.line, a.col, err)) {
            goto fail;
        }
        i++;
    }
    for (i = 0; i < n; i++) {
        uint32_t j;
        if (map[i] >= 0) {
            continue;
        }
        for (j = i + 1u; j < n; j++) {
            if (map[j] >= 0) {
                map[i] = map[j];
                break;
            }
        }
        if (map[i] < 0) {
            map[i] = (int32_t)out.len;
        }
    }
    for (i = 0; i < out.len; i++) {
        BcOp op = (BcOp)out.items[i].op;
        if (is_jump(op)) {
            uint32_t t = out.items[i].operand;
            if (t < n) {
                out.items[i].operand = (uint32_t)map[t];
            }
        }
    }
    if (changed) {
        free(fn->code);
        fn->code = out.items;
        fn->code_len = out.len;
    } else {
        free(out.items);
    }
    free(target);
    free(map);
    (void)mod;
    return true;
fail:
    free(target);
    free(map);
    free(out.items);
    return false;
}

static bool optimize_module_impl(BcModule *mod, int opt_level,
                                 bool check_elision, OptStats *stats,
                                 const char **err, bool require_main) {
    OptStats local;
    const char *dummy = NULL;
    uint32_t fi;
    int round;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    memset(&local, 0, sizeof(local));
    if (mod == NULL) {
        *err = "null module";
        return false;
    }
    if (!(require_main ? bc_verify(mod, err)
                       : bc_verify_library(mod, err))) {
        return false;
    }
    if (opt_level <= 0) {
        if (stats != NULL) {
            *stats = local;
        }
        return true;
    }
    for (fi = 0; fi < mod->nfuncs; fi++) {
        BcFunction *fn = &mod->funcs[fi];
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (round = 0; round < 8; round++) {
            uint32_t before = fn->code_len;
            uint32_t removed_before = local.removed;
            if (!pass_peephole(mod, fn, check_elision, &local, err)) {
                return false;
            }
            if (!(require_main ? bc_verify(mod, err)
                               : bc_verify_library(mod, err))) {
                return false;
            }
            if (!pass_dce(mod, fn, &local, err)) {
                return false;
            }
            if (!(require_main ? bc_verify(mod, err)
                               : bc_verify_library(mod, err))) {
                return false;
            }
            if (fn->code_len == before && local.removed == removed_before) {
                break;
            }
        }
    }
    if (!(require_main ? bc_verify(mod, err)
                       : bc_verify_library(mod, err))) {
        return false;
    }
    if (stats != NULL) {
        *stats = local;
    }
    return true;
}

bool optimize_module(BcModule *mod, int opt_level, bool check_elision,
                     OptStats *stats, const char **err) {
    return optimize_module_impl(mod, opt_level, check_elision, stats, err,
                                true);
}

bool optimize_module_library(BcModule *mod, int opt_level, bool check_elision,
                             OptStats *stats, const char **err) {
    return optimize_module_impl(mod, opt_level, check_elision, stats, err,
                                false);
}
