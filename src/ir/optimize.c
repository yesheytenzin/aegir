#include "ir/optimize.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/format.h"
#include "common/util.h"
#include "ir/analyze.h"
#include "ir/cfg.h"
#include "runtime/rt.h"
#include "sema/sema.h"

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

/* Exception-capable functions are left for the verifier/backend unchanged:
 * stack resets at handlers and unwind cleanup paths are not modeled by the
 * scalar optimizer. */
static bool fn_has_exception_ops(const BcFunction *fn) {
    uint32_t i;
    for (i = 0; i < fn->code_len; i++) {
        BcOp op = (BcOp)fn->code[i].op;
        if (op >= BC_THROW && op != BC_STR_RETAIN && op != BC_STR_RELEASE) {
            return true;
        }
    }
    return false;
}

/* Remove unreachable instructions and dead NOPs, remapping jump targets. */
static bool pass_dce(const BcModule *mod, BcFunction *fn, OptStats *stats,
                     const char **err) {
    uint32_t n = fn->code_len;
    uint8_t *reach;
    uint32_t *stack;
    int32_t *map;
    CodeVec out = {NULL, 0, 0};
    uint32_t sp = 0;
    uint32_t i;
    bool changed = false;
    (void)mod;
    (void)stats;
    (void)err;
    if (fn_has_exception_ops(fn)) {
        return true;
    }
    reach = (uint8_t *)calloc(n == 0 ? 1u : n, 1u);
    stack = (uint32_t *)malloc((n == 0 ? 1u : n) * sizeof(uint32_t));
    map = (int32_t *)malloc((n == 0 ? 1u : n) * sizeof(int32_t));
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
    if (out.len > 0u && !is_terminal((BcOp)out.items[out.len - 1u].op)) {
        BcInstr last = out.items[out.len - 1u];
        if (!cv_push(&out, BC_TRAP_INTERNAL, 0, 0, last.line, last.col, err)) {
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
    if (out.len == n &&
        memcmp(out.items, fn->code, (size_t)n * sizeof(BcInstr)) == 0) {
        changed = false;
    }
    if (changed) {
        if (n > out.len) {
            stats->removed += n - out.len;
        }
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

static bool is_numeric_const_push(BcOp op) {
    return op == BC_PUSH_I32 || op == BC_PUSH_I64 || op == BC_PUSH_U32 ||
           op == BC_PUSH_U64 || op == BC_PUSH_F32 || op == BC_PUSH_F64;
}

static bool is_const_push(BcOp op) {
    return (op >= BC_PUSH_I32 && op <= BC_PUSH_STR) ||
           op == BC_PUSH_F32 || op == BC_PUSH_F64;
}

static bool opt_intern_string(BcModule *mod, const char *data, size_t len,
                              uint32_t *out_idx, const char **err) {
    uint32_t i;
    BcString *tmp;
    size_t bytes = 0;
    if (len > BC_MAX_STRING_LEN) {
        *err = "optimizer string constant exceeds 65535 bytes";
        return false;
    }
    for (i = 0; i < mod->nstrings; i++) {
        const BcString *s = &mod->strings[i];
        if ((size_t)s->len == len &&
            (len == 0 || (s->data != NULL &&
                          memcmp(s->data, data, len) == 0))) {
            *out_idx = i;
            return true;
        }
    }
    if (mod->nstrings == UINT32_MAX ||
        util_mul_overflow((size_t)mod->nstrings + 1u, sizeof(BcString),
                          &bytes)) {
        *err = "optimizer string table overflow";
        return false;
    }
    tmp = (BcString *)realloc(mod->strings, bytes);
    if (tmp == NULL) {
        *err = "out of memory in optimizer string table";
        return false;
    }
    mod->strings = tmp;
    {
        BcString *s = &mod->strings[mod->nstrings];
        s->len = (uint32_t)len;
        s->data = NULL;
        if (len > 0) {
            uint8_t *copy = (uint8_t *)malloc(len);
            if (copy == NULL) {
                *err = "out of memory in optimizer string copy";
                return false;
            }
            memcpy(copy, data, len);
            s->data = copy;
        }
        *out_idx = mod->nstrings;
        mod->nstrings++;
    }
    return true;
}

static int str_bytes_cmp(const BcString *a, const BcString *b) {
    uint32_t n = a->len < b->len ? a->len : b->len;
    uint32_t i;
    for (i = 0; i < n; i++) {
        uint8_t ac = a->data != NULL ? a->data[i] : 0u;
        uint8_t bc = b->data != NULL ? b->data[i] : 0u;
        if (ac != bc) {
            return ac < bc ? -1 : 1;
        }
    }
    if (a->len < b->len) return -1;
    if (a->len > b->len) return 1;
    return 0;
}

static bool fold_float_binary(BcOp op, const BcInstr *a, const BcInstr *b,
                              BcOp *out_op, uint64_t *out_imm, bool *folded) {
    bool is32;
    bool is32_op = op == BC_ADD_F32 || op == BC_SUB_F32 ||
                   op == BC_MUL_F32 || op == BC_DIV_F32 ||
                   op == BC_EQ_F32 || op == BC_NE_F32 ||
                   op == BC_LT_F32 || op == BC_LE_F32 ||
                   op == BC_GT_F32 || op == BC_GE_F32;
    bool is64_op = op == BC_ADD_F64 || op == BC_SUB_F64 ||
                   op == BC_MUL_F64 || op == BC_DIV_F64 ||
                   op == BC_EQ_F64 || op == BC_NE_F64 ||
                   op == BC_LT_F64 || op == BC_LE_F64 ||
                   op == BC_GT_F64 || op == BC_GE_F64;
    if (is32_op) {
        is32 = true;
    } else if (is64_op) {
        is32 = false;
    } else {
        return false;
    }
    if (is32) {
        float x;
        float y;
        float r;
        if (a->op != (uint8_t)BC_PUSH_F32 || b->op != (uint8_t)BC_PUSH_F32) {
            return true;
        }
        x = rt_f32_from_bits((uint32_t)a->imm);
        y = rt_f32_from_bits((uint32_t)b->imm);
        if (op == BC_EQ_F32 || op == BC_NE_F32 || op == BC_LT_F32 ||
            op == BC_LE_F32 || op == BC_GT_F32 || op == BC_GE_F32) {
            bool cmp = op == BC_EQ_F32 ? (x == y)
                       : op == BC_NE_F32 ? (x != y)
                       : op == BC_LT_F32 ? (x < y)
                       : op == BC_LE_F32 ? (x <= y)
                       : op == BC_GT_F32 ? (x > y) : (x >= y);
            *out_op = BC_PUSH_BOOL;
            *out_imm = cmp ? 1u : 0u;
            *folded = true;
            return true;
        }
        if (op == BC_ADD_F32) {
            r = rt_add_f32(x, y);
        } else if (op == BC_SUB_F32) {
            r = rt_sub_f32(x, y);
        } else if (op == BC_MUL_F32) {
            r = rt_mul_f32(x, y);
        } else {
            r = rt_div_f32(x, y);
        }
        *out_op = BC_PUSH_F32;
        *out_imm = (uint64_t)rt_f32_bits(r);
        *folded = true;
        return true;
    } else {
        double x;
        double y;
        double r;
        if (a->op != (uint8_t)BC_PUSH_F64 || b->op != (uint8_t)BC_PUSH_F64) {
            return true;
        }
        x = rt_f64_from_bits(a->imm);
        y = rt_f64_from_bits(b->imm);
        if (op == BC_EQ_F64 || op == BC_NE_F64 || op == BC_LT_F64 ||
            op == BC_LE_F64 || op == BC_GT_F64 || op == BC_GE_F64) {
            bool cmp = op == BC_EQ_F64 ? (x == y)
                       : op == BC_NE_F64 ? (x != y)
                       : op == BC_LT_F64 ? (x < y)
                       : op == BC_LE_F64 ? (x <= y)
                       : op == BC_GT_F64 ? (x > y) : (x >= y);
            *out_op = BC_PUSH_BOOL;
            *out_imm = cmp ? 1u : 0u;
            *folded = true;
            return true;
        }
        if (op == BC_ADD_F64) {
            r = rt_add_f64(x, y);
        } else if (op == BC_SUB_F64) {
            r = rt_sub_f64(x, y);
        } else if (op == BC_MUL_F64) {
            r = rt_mul_f64(x, y);
        } else {
            r = rt_div_f64(x, y);
        }
        *out_op = BC_PUSH_F64;
        *out_imm = rt_f64_bits(r);
        *folded = true;
        return true;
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
    if (fold_float_binary(op, a, b, out_op, out_imm, folded)) {
        return true;
    }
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
    case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32: {
        uint32_t ua = (uint32_t)a->imm;
        uint32_t ub = (uint32_t)b->imm;
        uint32_t r = op == BC_AND_I32 ? (ua & ub)
                     : op == BC_OR_I32 ? (ua | ub) : (ua ^ ub);
        *out_op = BC_PUSH_I32;
        *out_imm = i64_bits((int64_t)(int32_t)r);
        *folded = true;
        return true;
    }
    case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64: {
        uint64_t ua = a->imm;
        uint64_t ub = b->imm;
        uint64_t r = op == BC_AND_I64 ? (ua & ub)
                     : op == BC_OR_I64 ? (ua | ub) : (ua ^ ub);
        *out_op = BC_PUSH_I64;
        *out_imm = r;
        *folded = true;
        return true;
    }
    case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32: {
        uint32_t ua = (uint32_t)a->imm;
        uint32_t ub = (uint32_t)b->imm;
        uint32_t r = op == BC_AND_U32 ? (ua & ub)
                     : op == BC_OR_U32 ? (ua | ub) : (ua ^ ub);
        *out_op = BC_PUSH_U32;
        *out_imm = r;
        *folded = true;
        return true;
    }
    case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64: {
        uint64_t ua = a->imm;
        uint64_t ub = b->imm;
        uint64_t r = op == BC_AND_U64 ? (ua & ub)
                     : op == BC_OR_U64 ? (ua | ub) : (ua ^ ub);
        *out_op = BC_PUSH_U64;
        *out_imm = r;
        *folded = true;
        return true;
    }
    case BC_SHL_I32: case BC_SHR_I32: {
        int64_t k = bv;
        int32_t x = (int32_t)(uint32_t)a->imm;
        uint32_t r;
        if (k < 0 || k >= 32) {
            return true; /* preserve shift-count trap */
        }
        if (op == BC_SHL_I32) {
            r = (uint32_t)x << (uint32_t)k;
        } else if (k == 0) {
            r = (uint32_t)x;
        } else if (x < 0) {
            r = ((uint32_t)x >> (uint32_t)k) |
                (~UINT32_C(0) << (32u - (uint32_t)k));
        } else {
            r = (uint32_t)x >> (uint32_t)k;
        }
        *out_op = BC_PUSH_I32;
        *out_imm = i64_bits((int64_t)(int32_t)r);
        *folded = true;
        return true;
    }
    case BC_SHL_I64: case BC_SHR_I64: {
        int64_t k = bv;
        uint64_t ua = a->imm;
        uint64_t r;
        if (k < 0 || k >= 64) {
            return true; /* preserve shift-count trap */
        }
        if (op == BC_SHL_I64) {
            r = ua << (uint32_t)k;
        } else if (k == 0) {
            r = ua;
        } else if ((ua >> 63) != 0u) {
            r = (ua >> (uint32_t)k) |
                (~UINT64_C(0) << (64u - (uint32_t)k));
        } else {
            r = ua >> (uint32_t)k;
        }
        *out_op = BC_PUSH_I64;
        *out_imm = r;
        *folded = true;
        return true;
    }
    case BC_SHL_U32: case BC_SHR_U32: {
        uint32_t ua = (uint32_t)a->imm;
        uint32_t k = (uint32_t)b->imm;
        if (k >= 32u) {
            return true; /* preserve shift-count trap */
        }
        *out_op = BC_PUSH_U32;
        *out_imm = op == BC_SHL_U32 ? (uint32_t)(ua << k)
                                    : (uint32_t)(ua >> k);
        *folded = true;
        return true;
    }
    case BC_SHL_U64: case BC_SHR_U64: {
        uint64_t ua = a->imm;
        uint64_t k = b->imm;
        if (k >= 64u) {
            return true; /* preserve shift-count trap */
        }
        *out_op = BC_PUSH_U64;
        *out_imm = op == BC_SHL_U64 ? (ua << k) : (ua >> k);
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
    } else if (op == BC_BITNOT_I32 && (BcOp)a->op == BC_PUSH_I32) {
        int32_t v = (int32_t)(uint32_t)a->imm;
        *out_op = BC_PUSH_I32;
        *out_imm = i64_bits((int64_t)(int32_t)(~(uint32_t)v));
        *folded = true;
    } else if (op == BC_BITNOT_I64 && (BcOp)a->op == BC_PUSH_I64) {
        *out_op = BC_PUSH_I64;
        *out_imm = ~a->imm;
        *folded = true;
    } else if (op == BC_BITNOT_U32 && (BcOp)a->op == BC_PUSH_U32) {
        *out_op = BC_PUSH_U32;
        *out_imm = (uint32_t)(~(uint32_t)a->imm);
        *folded = true;
    } else if (op == BC_BITNOT_U64 && (BcOp)a->op == BC_PUSH_U64) {
        *out_op = BC_PUSH_U64;
        *out_imm = ~a->imm;
        *folded = true;
    } else if (op == BC_NEG_F32 && (BcOp)a->op == BC_PUSH_F32) {
        *out_op = BC_PUSH_F32;
        *out_imm = (uint64_t)rt_f32_bits(
            rt_neg_f32(rt_f32_from_bits((uint32_t)a->imm)));
        *folded = true;
    } else if (op == BC_NEG_F64 && (BcOp)a->op == BC_PUSH_F64) {
        *out_op = BC_PUSH_F64;
        *out_imm = rt_f64_bits(rt_neg_f64(rt_f64_from_bits(a->imm)));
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
    bool src_is_f32 = ((BcOp)a->op == BC_PUSH_F32);
    bool src_is_f64 = ((BcOp)a->op == BC_PUSH_F64);
    *folded = false;
    if (src_is_f32 || src_is_f64) {
        float fv = src_is_f32 ? rt_f32_from_bits((uint32_t)a->imm) : 0.0f;
        double dv = src_is_f64 ? rt_f64_from_bits(a->imm) : (double)fv;
        if (target == TID_F32) {
            float r = src_is_f32 ? fv : rt_f32_from_f64(dv);
            *out_op = BC_PUSH_F32;
            *out_imm = (uint64_t)rt_f32_bits(r);
        } else if (target == TID_F64) {
            double r = src_is_f64 ? dv : rt_f64_from_f32(fv);
            *out_op = BC_PUSH_F64;
            *out_imm = rt_f64_bits(r);
        } else if (target == TID_I32) {
            *out_op = BC_PUSH_I32;
            *out_imm = i64_bits((int64_t)(src_is_f32
                                              ? rt_f32_to_i32(fv)
                                              : rt_f64_to_i32(dv)));
        } else if (target == TID_I64) {
            *out_op = BC_PUSH_I64;
            *out_imm = i64_bits(src_is_f32 ? rt_f32_to_i64(fv)
                                           : rt_f64_to_i64(dv));
        } else if (target == TID_U32) {
            *out_op = BC_PUSH_U32;
            *out_imm = (uint64_t)(src_is_f32 ? rt_f32_to_u32(fv)
                                             : rt_f64_to_u32(dv));
        } else if (target == TID_U64) {
            *out_op = BC_PUSH_U64;
            *out_imm = src_is_f32 ? rt_f32_to_u64(fv)
                                  : rt_f64_to_u64(dv);
        } else {
            return true;
        }
        *folded = true;
        return true;
    }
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
    if (target == TID_F32 || target == TID_F64) {
        bool f32 = (target == TID_F32);
        float fr;
        double dr;
        if (is_bool) {
            fr = raw != 0u ? 1.0f : 0.0f;
            dr = raw != 0u ? 1.0 : 0.0;
        } else if (src_ty == TID_I32) {
            int32_t v = (int32_t)(uint32_t)a->imm;
            fr = rt_f32_from_i32(v);
            dr = rt_f64_from_i32(v);
        } else if (src_ty == TID_I64) {
            int64_t v = bits_i64(a->imm);
            fr = rt_f32_from_i64(v);
            dr = rt_f64_from_i64(v);
        } else if (src_ty == TID_U32) {
            uint32_t v = (uint32_t)a->imm;
            fr = rt_f32_from_u32(v);
            dr = rt_f64_from_u32(v);
        } else {
            uint64_t v = a->imm;
            fr = rt_f32_from_u64(v);
            dr = rt_f64_from_u64(v);
        }
        if (f32) {
            *out_op = BC_PUSH_F32;
            *out_imm = (uint64_t)rt_f32_bits(fr);
        } else {
            *out_op = BC_PUSH_F64;
            *out_imm = rt_f64_bits(dr);
        }
        *folded = true;
        return true;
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
    uint8_t *target;
    int32_t *map;
    CodeVec out = {NULL, 0, 0};
    uint32_t i;
    bool changed = false;
    bool folded_branch = false;
    (void)mod;
    (void)check_elision;
    (void)stats;
    (void)err;
    if (fn_has_exception_ops(fn)) {
        return true;
    }
    target = (uint8_t *)calloc(n == 0 ? 1u : n, 1u);
    map = (int32_t *)malloc((n == 0 ? 1u : n) * sizeof(int32_t));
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
        if (is_const_push(opa) && i + 1u < n &&
            !target[i + 1u] && (BcOp)fn->code[i + 1u].op == BC_POP) {
            changed = true;
            i += 2u;
            continue;
        }
        /* push bool const ; conditional jump folding */
        if (opa == BC_PUSH_BOOL && i + 1u < n && !target[i + 1u]) {
            BcInstr b = fn->code[i + 1u];
            BcOp bop = (BcOp)b.op;
            if (bop == BC_JMP_IF_FALSE || bop == BC_JMP_IF_TRUE) {
                bool bval = (a.imm != 0u);
                bool taken = (bop == BC_JMP_IF_TRUE) ? bval : !bval;
                map[i] = (int32_t)out.len;
                if (taken) {
                    if (!cv_push(&out, BC_JMP, b.operand, 0, b.line, b.col,
                                 err)) {
                        goto fail;
                    }
                } else {
                    if (!cv_push(&out, BC_NOP, 0, 0, b.line, b.col, err)) {
                        goto fail;
                    }
                }
                stats->folded++;
                changed = true;
                folded_branch = true;
                i += 2u;
                continue;
            }
        }
        /* push const ; cast target */
        if (((opa >= BC_PUSH_I32 && opa <= BC_PUSH_BOOL) ||
             opa == BC_PUSH_F32 || opa == BC_PUSH_F64) &&
            i + 1u < n && !target[i + 1u] &&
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
        if (((opa >= BC_PUSH_I32 && opa <= BC_PUSH_BOOL) ||
             opa == BC_PUSH_F32 || opa == BC_PUSH_F64) &&
            i + 1u < n && !target[i + 1u]) {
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
        if (is_numeric_const_push(opa) && i + 2u < n &&
            !target[i + 1u] && !target[i + 2u] &&
            is_numeric_const_push((BcOp)fn->code[i + 1u].op)) {
            BcOp bop = (BcOp)fn->code[i + 2u].op;
            {
                BcOp rop;
                uint64_t rimm;
                bool folded = false;
                (void)fold_binary(bop, TID_VOID, &a, &fn->code[i + 1u],
                                  &rop, &rimm, &folded);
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
        }
        if (opa == BC_PUSH_BOOL && i + 2u < n &&
            !target[i + 1u] && !target[i + 2u] &&
            (BcOp)fn->code[i + 1u].op == BC_PUSH_BOOL) {
            BcOp bop = (BcOp)fn->code[i + 2u].op;
            /* bool equality constant folding */
            if (bop == BC_EQ_BOOL || bop == BC_NE_BOOL) {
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
        /* Static string literals carry no heap header: retain/release are no-ops. */
        if (opa == BC_PUSH_STR && i + 1u < n && !target[i + 1u]) {
            BcOp next_op = (BcOp)fn->code[i + 1u].op;
            if (next_op == BC_STR_RETAIN) {
                map[i] = (int32_t)out.len;
                if (!cv_push(&out, opa, a.operand, a.imm, a.line, a.col, err)) {
                    goto fail;
                }
                changed = true;
                i += 2u;
                continue;
            }
            if (next_op == BC_STR_RELEASE) {
                map[i] = (int32_t)out.len;
                changed = true;
                i += 2u;
                continue;
            }
        }
        /* push const ; str_from folding */
        if (is_const_push(opa) && i + 1u < n &&
            !target[i + 1u] &&
            (BcOp)fn->code[i + 1u].op == BC_STR_FROM) {
            BcInstr f = fn->code[i + 1u];
            TypeId src = (TypeId)f.operand;
            bool match = (opa == BC_PUSH_BOOL && src == TID_BOOL) ||
                         (opa == BC_PUSH_I32 && src == TID_I32) ||
                         (opa == BC_PUSH_I64 && src == TID_I64) ||
                         (opa == BC_PUSH_U32 && src == TID_U32) ||
                         (opa == BC_PUSH_U64 && src == TID_U64) ||
                         (opa == BC_PUSH_F32 && src == TID_F32) ||
                         (opa == BC_PUSH_F64 && src == TID_F64) ||
                         (opa == BC_PUSH_STR && src == TID_STR);
            if (match && fmt_spec_valid_bits(f.imm)) {
                FormatSpec sp = fmt_spec_unpack(f.imm);
                uint8_t *fbuf = NULL;
                size_t fcap = 0;
                size_t blen = 0;
                if (src == TID_STR) {
                    const BcString *ss;
                    if (a.operand >= mod->nstrings) {
                        goto fail;
                    }
                    ss = &mod->strings[a.operand];
                    fcap = (size_t)ss->len;
                    if (sp.present && (size_t)sp.width > fcap) {
                        fcap = (size_t)sp.width;
                    }
                    if (fcap > 0) {
                        fbuf = (uint8_t *)malloc(fcap);
                        if (fbuf == NULL) {
                            goto fail;
                        }
                        blen = rt_format_spec_str(ss->data, ss->len, f.imm,
                                                  (char *)fbuf, fcap);
                        if (blen != fcap) {
                            free(fbuf);
                            goto fail;
                        }
                    }
                } else {
                    fcap = (sp.present && (size_t)sp.width > 512u)
                               ? (size_t)sp.width : 512u;
                    fbuf = (uint8_t *)malloc(fcap);
                    if (fbuf == NULL) {
                        goto fail;
                    }
                    if (src == TID_BOOL) {
                        blen = rt_format_spec_bool(a.imm != 0 ? true : false,
                                                   f.imm, (char *)fbuf, fcap);
                    } else if (src == TID_I32) {
                        blen = rt_format_spec_i32((int32_t)(uint32_t)a.imm,
                                                  f.imm, (char *)fbuf, fcap);
                    } else if (src == TID_I64) {
                        blen = rt_format_spec_i64(bits_i64(a.imm), f.imm,
                                                  (char *)fbuf, fcap);
                    } else if (src == TID_U32) {
                        blen = rt_format_spec_u32((uint32_t)a.imm, f.imm,
                                                  (char *)fbuf, fcap);
                    } else if (src == TID_U64) {
                        blen = rt_format_spec_u64(a.imm, f.imm,
                                                  (char *)fbuf, fcap);
                    } else if (src == TID_F32) {
                        blen = rt_format_spec_f32(
                            rt_f32_from_bits((uint32_t)a.imm), f.imm,
                            (char *)fbuf, fcap);
                    } else {
                        blen = rt_format_spec_f64(rt_f64_from_bits(a.imm),
                                                  f.imm, (char *)fbuf, fcap);
                    }
                    if (blen == 0) {
                        free(fbuf);
                        goto fail;
                    }
                }
                {
                    uint32_t idx = 0;
                    if (!opt_intern_string(mod, (const char *)fbuf, blen,
                                           &idx, err)) {
                        free(fbuf);
                        goto fail;
                    }
                    free(fbuf);
                    map[i] = (int32_t)out.len;
                    if (!cv_push(&out, BC_PUSH_STR, idx, 0, a.line, a.col,
                                 err)) {
                        goto fail;
                    }
                }
                stats->folded++;
                changed = true;
                i += 2u;
                continue;
            }
        }
        /* string literal concatenation folding */
        if (opa == BC_PUSH_STR && i + 2u < n &&
            !target[i + 1u] && !target[i + 2u] &&
            a.operand < mod->nstrings &&
            (BcOp)fn->code[i + 1u].op == BC_PUSH_STR &&
            fn->code[i + 1u].operand < mod->nstrings &&
            (BcOp)fn->code[i + 2u].op == BC_CALL_BUILTIN &&
            fn->code[i + 2u].operand == (uint32_t)BI_STR_CONCAT) {
            const BcString *sa = &mod->strings[a.operand];
            const BcString *sb = &mod->strings[fn->code[i + 1u].operand];
            uint64_t total = (uint64_t)sa->len + (uint64_t)sb->len;
            if (total <= BC_MAX_STRING_LEN) {
                uint8_t *join = NULL;
                uint32_t idx = 0;
                if (total > 0) {
                    join = (uint8_t *)malloc((size_t)total);
                    if (join == NULL) {
                        goto fail;
                    }
                    if (sa->len > 0 && sa->data != NULL) {
                        memcpy(join, sa->data, sa->len);
                    }
                    if (sb->len > 0 && sb->data != NULL) {
                        memcpy(join + sa->len, sb->data, sb->len);
                    }
                }
                if (!opt_intern_string(mod, (const char *)join,
                                       (size_t)total, &idx, err)) {
                    free(join);
                    goto fail;
                }
                free(join);
                map[i] = (int32_t)out.len;
                if (!cv_push(&out, BC_PUSH_STR, idx, 0, a.line, a.col, err)) {
                    goto fail;
                }
                stats->folded++;
                changed = true;
                i += 3u;
                continue;
            }
        }
        /* string literal comparison and literal indexing folding */
        if (opa == BC_PUSH_STR && i + 2u < n &&
            !target[i + 1u] && !target[i + 2u] &&
            a.operand < mod->nstrings) {
            BcInstr b = fn->code[i + 1u];
            BcOp cop = (BcOp)fn->code[i + 2u].op;
            if ((BcOp)b.op == BC_PUSH_STR && b.operand < mod->nstrings &&
                (cop == BC_EQ_STR || cop == BC_NE_STR ||
                 cop == BC_LT_STR || cop == BC_LE_STR ||
                 cop == BC_GT_STR || cop == BC_GE_STR)) {
                int cmp = str_bytes_cmp(&mod->strings[a.operand],
                                        &mod->strings[b.operand]);
                bool r = cop == BC_EQ_STR ? cmp == 0
                         : cop == BC_NE_STR ? cmp != 0
                         : cop == BC_LT_STR ? cmp < 0
                         : cop == BC_LE_STR ? cmp <= 0
                         : cop == BC_GT_STR ? cmp > 0 : cmp >= 0;
                map[i] = (int32_t)out.len;
                if (!cv_push(&out, BC_PUSH_BOOL, 0, r ? 1u : 0u,
                             a.line, a.col, err)) {
                    goto fail;
                }
                stats->folded++;
                changed = true;
                i += 3u;
                continue;
            }
            if ((BcOp)b.op == BC_PUSH_I64 && cop == BC_STR_GET) {
                const BcString *s = &mod->strings[a.operand];
                int64_t idx = bits_i64(b.imm);
                if (idx >= 0 && (uint64_t)idx < (uint64_t)s->len &&
                    s->data != NULL) {
                    uint8_t byte = s->data[(size_t)idx];
                    map[i] = (int32_t)out.len;
                    if (!cv_push(&out, BC_PUSH_I32, 0,
                                 i64_bits((int64_t)(int32_t)byte),
                                 a.line, a.col, err)) {
                        goto fail;
                    }
                    stats->folded++;
                    changed = true;
                    i += 3u;
                    continue;
                }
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
    if (folded_branch && !pass_dce(mod, fn, stats, err)) {
        return false;
    }
    (void)mod;
    return true;
fail:
    free(target);
    free(map);
    free(out.items);
    return false;
}


/* ------------------------------------------------------------------ */
/* Small-function inlining                                             */
/* ------------------------------------------------------------------ */

#define INLINE_MAX_CODE 64u
#define INLINE_MAX_CALLEE_LOCALS 32u
#define INLINE_MAX_TOTAL_LOCALS 512u
#define INLINE_MAX_CALLER_CODE 4096u
#define INLINE_MAX_ROUNDS 3

typedef struct JumpPatch {
    uint32_t out_pc;
    uint32_t target_old;
} JumpPatch;

static bool is_call_op(BcOp op) {
    return op == BC_CALL;
}

/* Return true when `start` can reach itself through direct calls. */
static bool func_reaches_itself(const BcModule *mod, uint32_t start) {
    uint8_t *vis = (uint8_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs, 1u);
    uint32_t *stack = (uint32_t *)malloc((mod->nfuncs == 0 ? 1u : mod->nfuncs) *
                                         sizeof(uint32_t));
    uint32_t sp = 0;
    bool result = false;
    if (vis == NULL || stack == NULL) {
        free(vis);
        free(stack);
        return true; /* conservative */
    }
    {
        const BcFunction *sf = &mod->funcs[start];
        uint32_t pc;
        if ((sf->flags & BC_FUNC_EXTERN) != 0) {
            free(vis);
            free(stack);
            return true;
        }
        for (pc = 0; pc < sf->code_len; pc++) {
            if (is_call_op((BcOp)sf->code[pc].op)) {
                uint32_t callee = sf->code[pc].operand;
                if (callee == start) {
                    result = true;
                    break;
                }
                if (callee < mod->nfuncs && !vis[callee]) {
                    vis[callee] = 1;
                    stack[sp++] = callee;
                }
            }
        }
    }
    while (!result && sp > 0) {
        uint32_t cur = stack[--sp];
        const BcFunction *cf;
        uint32_t pc;
        if (cur >= mod->nfuncs) {
            continue;
        }
        cf = &mod->funcs[cur];
        if ((cf->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < cf->code_len; pc++) {
            if (!is_call_op((BcOp)cf->code[pc].op)) {
                continue;
            }
            if (cf->code[pc].operand == start) {
                result = true;
                break;
            }
            if (cf->code[pc].operand < mod->nfuncs &&
                !vis[cf->code[pc].operand]) {
                vis[cf->code[pc].operand] = 1;
                stack[sp++] = cf->code[pc].operand;
            }
        }
    }
    free(vis);
    free(stack);
    return result;
}

/* A callee that throws, or passes an exception on, stays a function of its
 * own: the exception's trace names it, and its handlers clear the operand
 * stack, which would hold values of the caller. */
static bool fn_can_be_inlined(const BcFunction *fn) {
    uint32_t i;
    for (i = 0; i < fn->code_len; i++) {
        BcOp op = (BcOp)fn->code[i].op;
        if (op >= BC_THROW && op != BC_ZERO && op != BC_PUSH_FN &&
            op != BC_CALL_INDIRECT && op != BC_CALL_FN &&
            op != BC_STR_RETAIN && op != BC_STR_RELEASE) {
            return false;
        }
    }
    return true;
}

/* Inline eligible BC_CALL sites in one function. Returns true if the code
 * changed. The caller is left verified-consistent for the pipeline's
 * bc_verify step. */
static bool inline_pass_function(const BcModule *mod, uint32_t caller_idx,
                                 OptStats *stats, const char **err) {
    BcFunction *caller = &mod->funcs[caller_idx];
    uint32_t old_len = caller->code_len;
    uint32_t *map;
    JumpPatch *patches;
    uint32_t npatch = 0;
    CodeVec out;
    uint32_t pc;
    bool changed = false;
    uint8_t *rec_cache = NULL;
    memset(&out, 0, sizeof(out));
    map = (uint32_t *)malloc((size_t)old_len * sizeof(uint32_t));
    patches = (JumpPatch *)malloc((size_t)old_len * sizeof(JumpPatch));
    rec_cache = (uint8_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs, 1u);
    if (map == NULL || patches == NULL || rec_cache == NULL) {
        free(map);
        free(patches);
        free(rec_cache);
        *err = "out of memory in inliner";
        return false;
    }
    for (pc = 0; pc < old_len; pc++) {
        map[pc] = UINT32_MAX;
    }
    for (pc = 0; pc < old_len; pc++) {
        BcInstr ins = caller->code[pc];
        BcOp op = (BcOp)ins.op;
        bool did_inline = false;
        if (is_call_op(op) && ins.operand < mod->nfuncs &&
            ins.operand != caller_idx) {
            uint32_t ci = ins.operand;
            const BcFunction *callee = &mod->funcs[ci];
            if ((callee->flags & BC_FUNC_EXTERN) == 0 &&
                fn_can_be_inlined(callee) &&
                callee->code_len > 0 &&
                callee->code_len <= INLINE_MAX_CODE &&
                callee->local_count <= INLINE_MAX_CALLEE_LOCALS &&
                caller->local_count + callee->local_count <=
                    INLINE_MAX_TOTAL_LOCALS &&
                old_len + out.len <= INLINE_MAX_CALLER_CODE) {
                bool cyclic;
                if (rec_cache[ci] == 0u) {
                    cyclic = func_reaches_itself(mod, ci);
                    rec_cache[ci] = cyclic ? 2u : 1u;
                } else {
                    cyclic = rec_cache[ci] == 2u;
                }
                if (!cyclic) {
                    uint32_t base = caller->local_count;
                    uint32_t new_count = caller->local_count + callee->local_count;
                    TypeId *new_types;
                    uint32_t k;
                    uint32_t body_start;
                    uint32_t end_pc;
                    if (new_count > 0) {
                        new_types = (TypeId *)realloc(
                            caller->local_types,
                            (size_t)new_count * sizeof(TypeId));
                        if (new_types == NULL) {
                            free(map); free(patches); free(rec_cache);
                            free(out.items);
                            *err = "out of memory in inliner";
                            return false;
                        }
                        caller->local_types = new_types;
                        if (callee->local_count > 0) {
                            memcpy(caller->local_types + base,
                                   callee->local_types,
                                   (size_t)callee->local_count * sizeof(TypeId));
                        }
                        caller->local_count = new_count;
                    }
                    map[pc] = out.len;
                    /* Store arguments from the stack into the copied parameter
                     * locals (top of stack is the last argument). */
                    for (k = callee->nparams; k > 0; k--) {
                        if (!cv_push(&out, BC_STORE, base + (k - 1u), 0,
                                     ins.line, ins.col, err)) {
                            goto fail;
                        }
                    }
                    body_start = out.len;
                    end_pc = body_start + callee->code_len;
                    for (k = 0; k < callee->code_len; k++) {
                        BcInstr ci_ins = callee->code[k];
                        BcOp cop = (BcOp)ci_ins.op;
                        if (cop == BC_RETURN_VALUE || cop == BC_RETURN_VOID) {
                            ci_ins.op = (uint8_t)BC_JMP;
                            ci_ins.operand = end_pc;
                            ci_ins.imm = 0;
                        } else if (is_jump(cop)) {
                            if (ci_ins.operand >= callee->code_len) {
                                *err = "invalid jump in inlined callee";
                                goto fail;
                            }
                            ci_ins.operand = body_start + ci_ins.operand;
                        } else if (cop == BC_LOAD || cop == BC_STORE ||
                                   cop == BC_MAKE_REF) {
                            if (ci_ins.operand + base < ci_ins.operand) {
                                *err = "local index overflow in inliner";
                                goto fail;
                            }
                            ci_ins.operand += base;
                        } else if (cop == BC_FIELD_SET_LOCAL) {
                            uint32_t field = (uint32_t)(ci_ins.imm >> 32);
                            uint32_t slot = (uint32_t)(ci_ins.imm & UINT32_MAX);
                            ci_ins.imm = ((uint64_t)field << 32) |
                                         (uint64_t)(slot + base);
                        } else if (cop == BC_ARRAY_SET_LOCAL ||
                                   cop == BC_ARRAY_SET_LOCAL_NC ||
                                   cop == BC_MAKE_SLICE) {
                            ci_ins.imm += (uint64_t)base;
                        }
                        if (!cv_push(&out, (BcOp)ci_ins.op, ci_ins.operand,
                                     ci_ins.imm, ci_ins.line, ci_ins.col,
                                     err)) {
                            goto fail;
                        }
                    }
                    stats->inlined++;
                    caller->opt_inlined++;
                    did_inline = true;
                    changed = true;
                }
            }
        }
        if (!did_inline) {
            map[pc] = out.len;
            if (is_jump(op) || op == BC_EXC_CHECK) {
                if (npatch >= old_len) {
                    *err = "inliner patch overflow";
                    goto fail;
                }
                patches[npatch].out_pc = out.len;
                patches[npatch].target_old = ins.operand;
                npatch++;
            }
            if (!cv_push(&out, op, ins.operand, ins.imm, ins.line, ins.col,
                         err)) {
                goto fail;
            }
        }
    }
    if (changed) {
        uint32_t i;
        for (i = 0; i < npatch; i++) {
            uint32_t target = patches[i].target_old;
            if (target >= old_len || map[target] == UINT32_MAX) {
                *err = "invalid inliner jump target";
                goto fail;
            }
            out.items[patches[i].out_pc].operand = map[target];
        }
        if (out.len > INLINE_MAX_CALLER_CODE) {
            *err = "inlined function exceeds code limit";
            goto fail;
        }
        free(caller->code);
        caller->code = out.items;
        caller->code_len = out.len;
    } else {
        free(out.items);
    }
    free(map);
    free(patches);
    free(rec_cache);
    return changed;
fail:
    free(map);
    free(patches);
    free(rec_cache);
    free(out.items);
    return false;
}

static bool inline_module_round(BcModule *mod, OptStats *stats,
                                bool *changed, const char **err) {
    uint32_t i;
    *changed = false;
    for (i = 0; i < mod->nfuncs; i++) {
        if ((mod->funcs[i].flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        {
            bool c = inline_pass_function(mod, i, stats, err);
            if (c) {
                *changed = true;
            } else if (*err != NULL) {
                return false;
            }
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Local constant/copy forwarding and scalar replacement               */
/* ------------------------------------------------------------------ */

static bool is_push_const(BcOp op) {
    return op == BC_PUSH_I32 || op == BC_PUSH_I64 || op == BC_PUSH_U32 ||
           op == BC_PUSH_U64 || op == BC_PUSH_BOOL || op == BC_PUSH_STR ||
           op == BC_PUSH_F32 || op == BC_PUSH_F64;
}

static bool local_type_matches_push(const BcFunction *fn, uint32_t slot,
                                    BcOp op) {
    TypeId t = fn->local_types[slot];
    if (op == BC_PUSH_I32) return t == (TypeId)TID_I32;
    if (op == BC_PUSH_I64) return t == (TypeId)TID_I64;
    if (op == BC_PUSH_U32) return t == (TypeId)TID_U32;
    if (op == BC_PUSH_U64) return t == (TypeId)TID_U64;
    if (op == BC_PUSH_F32) return t == (TypeId)TID_F32;
    if (op == BC_PUSH_F64) return t == (TypeId)TID_F64;
    if (op == BC_PUSH_BOOL) return t == (TypeId)TID_BOOL;
    if (op == BC_PUSH_STR) return t == (TypeId)TID_STR;
    return false;
}

typedef struct LocalInfo {
    uint8_t kind; /* 0 none, 1 const, 2 copy */
    BcOp push_op;
    uint32_t push_operand;
    uint64_t push_imm;
    uint32_t copy_src;
    uint32_t copy_src_ver;
} LocalInfo;

static bool pass_local_copy(const BcModule *mod, BcFunction *fn,
                            OptStats *stats, const char **err) {
    uint32_t n = fn->code_len;
    uint32_t nl = fn->local_count;
    uint8_t *target;
    uint8_t *escaped;
    LocalInfo *info;
    uint32_t *ver;
    uint32_t *map;
    JumpPatch *patches;
    uint32_t npatch = 0;
    (void)mod;
    (void)stats;
    (void)err;
    if (fn_has_exception_ops(fn)) {
        return true;
    }
    target = (uint8_t *)calloc(n == 0 ? 1u : n, 1u);
    escaped = (uint8_t *)calloc(nl == 0 ? 1u : nl, 1u);
    info = (LocalInfo *)calloc(nl == 0 ? 1u : nl, sizeof(LocalInfo));
    ver = (uint32_t *)calloc(nl == 0 ? 1u : nl, sizeof(uint32_t));
    map = (uint32_t *)malloc((n == 0 ? 1u : n) * sizeof(uint32_t));
    patches = (JumpPatch *)malloc((n == 0 ? 1u : n) * sizeof(JumpPatch));
    CodeVec out;
    uint32_t i;
    bool changed = false;
    memset(&out, 0, sizeof(out));
    if (target == NULL || escaped == NULL || info == NULL || ver == NULL ||
        map == NULL || patches == NULL) {
        free(target); free(escaped); free(info); free(ver);
        free(map); free(patches);
        *err = "out of memory in local copy pass";
        return false;
    }
    for (i = 0; i < n; i++) {
        BcOp op = (BcOp)fn->code[i].op;
        map[i] = UINT32_MAX;
        if (is_jump(op) && fn->code[i].operand < n) {
            target[fn->code[i].operand] = 1;
        }
        if (op == BC_MAKE_REF && fn->code[i].operand < nl) {
            escaped[fn->code[i].operand] = 1;
        }
    }
    for (i = 0; i < nl; i++) {
        TypeKind lk = TY_VOID;
        if ((size_t)fn->local_types[i] < (size_t)mod->ntypes) {
            lk = (TypeKind)mod->types[fn->local_types[i]].kind;
        }
        if (lk == TY_REF_SHARED || lk == TY_REF_MUT) {
            escaped[i] = 1;
        }
    }
    i = 0;
    while (i < n) {
        BcInstr ins = fn->code[i];
        BcOp op = (BcOp)ins.op;
        if (target[i]) {
            memset(info, 0, (size_t)(nl == 0 ? 1u : nl) * sizeof(LocalInfo));
        }
        if (op == BC_LOAD && i + 1u < n && !target[i + 1u]) {
            BcInstr next = fn->code[i + 1u];
            BcOp nop = (BcOp)next.op;
            if (nop == BC_POP) {
                map[i] = out.len;
                map[i + 1u] = out.len;
                changed = true;
                i += 2u;
                continue;
            }
            if (nop == BC_STORE && next.operand < nl) {
                uint32_t x = ins.operand;
                uint32_t y = next.operand;
                if (x < nl) {
                    if (x == y) {
                        map[i] = out.len;
                        map[i + 1u] = out.len;
                        stats->copies_removed++;
                        changed = true;
                        i += 2u;
                        continue;
                    }
                    map[i] = out.len;
                    if (!cv_push(&out, BC_LOAD, x, 0, ins.line, ins.col,
                                 err)) {
                        goto fail;
                    }
                    map[i + 1u] = out.len;
                    if (!cv_push(&out, BC_STORE, y, 0, next.line, next.col,
                                 err)) {
                        goto fail;
                    }
                    if (ver[y] == UINT32_MAX) ver[y] = 0;
                    ver[y]++;
                    memset(&info[y], 0, sizeof(LocalInfo));
                    if (!escaped[x] && !escaped[y]) {
                        info[y].kind = 2;
                        info[y].copy_src = x;
                        info[y].copy_src_ver = ver[x];
                    }
                    i += 2u;
                    continue;
                }
            }
        }
        if (is_push_const(op) && i + 1u < n && !target[i + 1u] &&
            (BcOp)fn->code[i + 1u].op == BC_STORE) {
            uint32_t y = fn->code[i + 1u].operand;
            if (y < nl && !escaped[y] &&
                local_type_matches_push(fn, y, op)) {
                BcInstr next = fn->code[i + 1u];
                map[i] = out.len;
                if (!cv_push(&out, op, ins.operand, ins.imm, ins.line,
                             ins.col, err)) {
                    goto fail;
                }
                map[i + 1u] = out.len;
                if (!cv_push(&out, BC_STORE, y, 0, next.line, next.col,
                             err)) {
                    goto fail;
                }
                if (ver[y] == UINT32_MAX) ver[y] = 0;
                ver[y]++;
                memset(&info[y], 0, sizeof(LocalInfo));
                info[y].kind = 1;
                info[y].push_op = op;
                info[y].push_operand = ins.operand;
                info[y].push_imm = ins.imm;
                i += 2u;
                continue;
            }
        }
        if (op == BC_LOAD && ins.operand < nl && !escaped[ins.operand]) {
            uint32_t y = ins.operand;
            if (info[y].kind == 1) {
                map[i] = out.len;
                if (!cv_push(&out, info[y].push_op, info[y].push_operand,
                             info[y].push_imm, ins.line, ins.col, err)) {
                    goto fail;
                }
                stats->scalar_replaced++;
                changed = true;
                i++;
                continue;
            }
            if (info[y].kind == 2 && info[y].copy_src < nl &&
                ver[info[y].copy_src] == info[y].copy_src_ver) {
                map[i] = out.len;
                if (!cv_push(&out, BC_LOAD, info[y].copy_src, 0, ins.line,
                             ins.col, err)) {
                    goto fail;
                }
                stats->copies_removed++;
                changed = true;
                i++;
                continue;
            }
        }
        map[i] = out.len;
        if (is_jump(op)) {
            if (npatch >= n) {
                *err = "local copy patch overflow";
                goto fail;
            }
            patches[npatch].out_pc = out.len;
            patches[npatch].target_old = ins.operand;
            npatch++;
        }
        if (!cv_push(&out, op, ins.operand, ins.imm, ins.line, ins.col,
                     err)) {
            goto fail;
        }
        if (op == BC_STORE && ins.operand < nl) {
            uint32_t y = ins.operand;
            if (ver[y] == UINT32_MAX) ver[y] = 0;
            ver[y]++;
            memset(&info[y], 0, sizeof(LocalInfo));
        }
        if (op == BC_CALL || op == BC_CALL_BUILTIN || op == BC_CALL_INDIRECT ||
            op == BC_SPAWN || op == BC_MAKE_REF || op == BC_DEREF_STORE ||
            op == BC_FIELD_SET_REF || op == BC_FIELD_SET_LOCAL ||
            op == BC_FIELD_SET || op == BC_ARRAY_SET_LOCAL ||
            op == BC_ARRAY_SET_LOCAL_NC || op == BC_SLICE_SET ||
            is_jump(op) ||
            op == BC_RETURN_VALUE || op == BC_RETURN_VOID ||
            op == BC_TRAP_INTERNAL) {
            memset(info, 0, (size_t)(nl == 0 ? 1u : nl) * sizeof(LocalInfo));
        }
        i++;
    }
    if (changed) {
        for (i = 0; i < npatch; i++) {
            uint32_t tgt = patches[i].target_old;
            if (tgt >= n || map[tgt] == UINT32_MAX) {
                *err = "invalid local copy jump target";
                goto fail;
            }
            out.items[patches[i].out_pc].operand = map[tgt];
        }
        stats->removed += n - out.len;
        free(fn->code);
        fn->code = out.items;
        fn->code_len = out.len;
    } else {
        free(out.items);
    }
    free(target); free(escaped); free(info); free(ver);
    free(map); free(patches);
    return true;
fail:
    free(target); free(escaped); free(info); free(ver);
    free(map); free(patches); free(out.items);
    return false;
}

/* ------------------------------------------------------------------ */
/* Shared pure/non-trapping instruction classification                 */
/* ------------------------------------------------------------------ */

static bool opt_scalar_type(const BcModule *mod, TypeId tid) {
    TypeKind k;
    if ((size_t)tid >= (size_t)mod->ntypes) {
        return false;
    }
    k = (TypeKind)mod->types[tid].kind;
    return k == TY_BOOL || k == TY_I32 || k == TY_I64 || k == TY_U32 ||
           k == TY_U64 || k == TY_F32 || k == TY_F64 || k == TY_STR;
}

/* Strictly pure, unconditionally non-trapping opcodes eligible for
 * multi-instruction dead-store slicing, GVN, and LICM.
 * Never includes trapping ops (signed add/sub/mul/neg, div/mod, shl/shr,
 * field_get, array_get, str_get, call*, contract_check, global_load, etc.). */
static bool is_pure_nontrap_op(BcOp op, uint32_t *out_pops,
                                uint32_t *out_pushes) {
    uint32_t pops = 0;
    uint32_t pushes = 0;
    switch (op) {
    case BC_NOP:
        pops = 0; pushes = 0; break;
    case BC_PUSH_I32: case BC_PUSH_I64: case BC_PUSH_U32: case BC_PUSH_U64:
    case BC_PUSH_F32: case BC_PUSH_F64:
    case BC_PUSH_BOOL: case BC_PUSH_STR:
    case BC_LOAD:
        pops = 0; pushes = 1; break;
    case BC_NOT_BOOL:
    case BC_BITNOT_I32: case BC_BITNOT_I64:
    case BC_BITNOT_U32: case BC_BITNOT_U64:
    case BC_NEG_F32: case BC_NEG_F64:
    case BC_CAST:
    case BC_SLICE_LEN:
        pops = 1; pushes = 1; break;
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
    case BC_AND_I32: case BC_AND_I64: case BC_AND_U32: case BC_AND_U64:
    case BC_OR_I32:  case BC_OR_I64:  case BC_OR_U32:  case BC_OR_U64:
    case BC_XOR_I32: case BC_XOR_I64: case BC_XOR_U32: case BC_XOR_U64:
    case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
    case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32:
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64:
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32:
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64:
    case BC_EQ_BOOL: case BC_NE_BOOL:
    case BC_EQ_STR: case BC_NE_STR:
    case BC_LT_STR: case BC_LE_STR: case BC_GT_STR: case BC_GE_STR:
    case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
    case BC_GT_F32: case BC_GE_F32:
    case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
    case BC_GT_F64: case BC_GE_F64:
        pops = 2; pushes = 1; break;
    default:
        return false;
    }
    if (out_pops != NULL) *out_pops = pops;
    if (out_pushes != NULL) *out_pushes = pushes;
    return true;
}

static bool is_commutative_pure_binop(BcOp op) {
    switch (op) {
    case BC_ADD_U32: case BC_MUL_U32:
    case BC_ADD_U64: case BC_MUL_U64:
    case BC_AND_I32: case BC_AND_I64: case BC_AND_U32: case BC_AND_U64:
    case BC_OR_I32:  case BC_OR_I64:  case BC_OR_U32:  case BC_OR_U64:
    case BC_XOR_I32: case BC_XOR_I64: case BC_XOR_U32: case BC_XOR_U64:
    case BC_EQ_I32: case BC_NE_I32:
    case BC_EQ_I64: case BC_NE_I64:
    case BC_EQ_U32: case BC_NE_U32:
    case BC_EQ_U64: case BC_NE_U64:
    case BC_EQ_BOOL: case BC_NE_BOOL:
    case BC_EQ_STR: case BC_NE_STR:
        return true;
    default:
        return false;
    }
}

static bool pure_op_result_type(const BcModule *mod, const BcInstr *ins,
                                TypeId *out_ty) {
    BcOp op = (BcOp)ins->op;
    switch (op) {
    case BC_NOT_BOOL:
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32:
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64:
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32:
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64:
    case BC_EQ_BOOL: case BC_NE_BOOL:
    case BC_EQ_STR: case BC_NE_STR:
    case BC_LT_STR: case BC_LE_STR: case BC_GT_STR: case BC_GE_STR:
    case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
    case BC_GT_F32: case BC_GE_F32:
    case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
    case BC_GT_F64: case BC_GE_F64:
        *out_ty = (TypeId)TID_BOOL; return true;
    case BC_BITNOT_I32:
    case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
        *out_ty = (TypeId)TID_I32; return true;
    case BC_BITNOT_I64:
    case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
    case BC_SLICE_LEN:
        *out_ty = (TypeId)TID_I64; return true;
    case BC_BITNOT_U32:
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
    case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
        *out_ty = (TypeId)TID_U32; return true;
    case BC_BITNOT_U64:
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
    case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64:
        *out_ty = (TypeId)TID_U64; return true;
    case BC_NEG_F32:
    case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
        *out_ty = (TypeId)TID_F32; return true;
    case BC_NEG_F64:
    case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
        *out_ty = (TypeId)TID_F64; return true;
    case BC_CAST:
        if (ins->operand >= mod->ntypes) {
            return false;
        }
        *out_ty = (TypeId)ins->operand;
        return opt_scalar_type(mod, *out_ty);
    default:
        return false;
    }
}

/* ------------------------------------------------------------------ */
/* SSA-based constant propagation, copy propagation, and DSE           */
/* ------------------------------------------------------------------ */

static bool pass_ssa_cfg(const BcModule *mod, BcFunction *fn,
                         OptStats *stats, bool *out_changed,
                         const char **err) {
    IrCfg cfg;
    IrSsa ssa;
    bool have_cfg = false;
    bool have_ssa = false;
    bool changed = false;
    uint8_t *del = NULL;
    uint32_t *map = NULL;
    uint8_t *live = NULL;
    uint32_t *cur_ver = NULL;
    CodeVec out;
    const char *dummy = NULL;
    memset(&cfg, 0, sizeof(cfg));
    memset(&ssa, 0, sizeof(ssa));
    memset(&out, 0, sizeof(out));
    *out_changed = false;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    if (fn_has_exception_ops(fn)) {
        return true;
    }
    if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
        return false;
    }
    have_cfg = true;
    have_ssa = true;
    /* 1. SSA constant propagation (direct constants, copy chains, phis). */
    if (ssa.available && ssa.neligible > 0u && ssa.nversions > 0u) {
        uint32_t nv = ssa.nversions;
        uint8_t *kind = (uint8_t *)calloc((size_t)nv + 1u, 1u);
        uint8_t *cop = (uint8_t *)calloc((size_t)nv + 1u, 1u);
        uint32_t *copnd = (uint32_t *)calloc((size_t)nv + 1u,
                                             sizeof(uint32_t));
        uint64_t *cimm = (uint64_t *)calloc((size_t)nv + 1u,
                                            sizeof(uint64_t));
        uint32_t pc;
        bool const_changed = false;
        if (kind == NULL || cop == NULL || copnd == NULL || cimm == NULL) {
            free(kind);
            free(cop);
            free(copnd);
            free(cimm);
            *err = "out of memory in SSA constant propagation";
            goto fail;
        }
        for (uint32_t v = 1u; v <= nv; v++) {
            const IrSsaVersion *ver = &ssa.versions[v - 1u];
            if (ver->const_valid) {
                kind[v] = 1;
                cop[v] = ver->const_op;
                copnd[v] = ver->const_operand;
                cimm[v] = ver->const_imm;
            }
        }
        for (bool progress = true; progress;) {
            progress = false;
            for (uint32_t v = 1u; v <= nv; v++) {
                const IrSsaVersion *ver = &ssa.versions[v - 1u];
                uint32_t src;
                if (kind[v] != 0u) {
                    continue;
                }
                if (ver->copy_valid) {
                    src = ver->copy_src_version;
                    if (src == 0u || src > nv || kind[src] == 0u) {
                        continue;
                    }
                    if (!local_type_matches_push(fn, ver->slot,
                                                 (BcOp)cop[src])) {
                        continue;
                    }
                    kind[v] = 1;
                    cop[v] = cop[src];
                    copnd[v] = copnd[src];
                    cimm[v] = cimm[src];
                    progress = true;
                } else if (ver->is_phi && ver->block < ssa.nblocks) {
                    const IrSsaBlock *sb = &ssa.blocks[ver->block];
                    const IrSsaPhi *phi = NULL;
                    uint32_t pi;
                    for (pi = 0; pi < sb->nphis; pi++) {
                        if (sb->phis[pi].version == v) {
                            phi = &sb->phis[pi];
                            break;
                        }
                    }
                    if (phi != NULL && phi->nincoming > 0u) {
                        bool have_val = false;
                        bool all_same = true;
                        uint8_t c_op = 0;
                        uint32_t c_opnd = 0;
                        uint64_t c_imm = 0;
                        for (pi = 0; pi < phi->nincoming; pi++) {
                            uint32_t in_v = phi->incoming[pi];
                            if (in_v == v) {
                                continue;
                            }
                            if (in_v == 0u || in_v > nv || kind[in_v] == 0u) {
                                all_same = false;
                                break;
                            }
                            if (!have_val) {
                                c_op = cop[in_v];
                                c_opnd = copnd[in_v];
                                c_imm = cimm[in_v];
                                have_val = true;
                            } else if (cop[in_v] != c_op ||
                                       copnd[in_v] != c_opnd ||
                                       cimm[in_v] != c_imm) {
                                all_same = false;
                                break;
                            }
                        }
                        if (all_same && have_val &&
                            local_type_matches_push(fn, ver->slot,
                                                    (BcOp)c_op)) {
                            kind[v] = 1;
                            cop[v] = c_op;
                            copnd[v] = c_opnd;
                            cimm[v] = c_imm;
                            progress = true;
                        }
                    }
                }
            }
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            BcInstr *ins = &fn->code[pc];
            uint32_t slot;
            uint32_t ei;
            uint32_t v;
            BcOp pop;
            if ((BcOp)ins->op != BC_LOAD) {
                continue;
            }
            slot = ins->operand;
            if (slot >= ssa.nloc) {
                continue;
            }
            ei = ssa.slot_index[slot];
            if (ei >= ssa.neligible) {
                continue;
            }
            v = ssa.instrs[pc].use_version;
            if (v == 0u || v > nv || kind[v] == 0u) {
                continue;
            }
            pop = (BcOp)cop[v];
            if (!local_type_matches_push(fn, slot, pop)) {
                continue;
            }
            ins->op = (uint8_t)pop;
            ins->operand = copnd[v];
            ins->imm = cimm[v];
            stats->const_propagated++;
            const_changed = true;
            changed = true;
        }
        free(kind);
        free(cop);
        free(copnd);
        free(cimm);
        if (const_changed) {
            ir_cfg_destroy(&cfg);
            ir_ssa_destroy(&ssa);
            have_cfg = false;
            have_ssa = false;
            if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
                return false;
            }
            have_cfg = true;
            have_ssa = true;
        }
    }
    /* 2. SSA copy propagation (follow copy_valid chains with cycle guard). */
    if (ssa.available && ssa.neligible > 0u && ssa.nversions > 0u) {
        uint32_t nv = ssa.nversions;
        uint32_t bi;
        bool cp_changed = false;
        cur_ver = (uint32_t *)malloc((size_t)ssa.neligible * sizeof(uint32_t));
        if (cur_ver == NULL) {
            *err = "out of memory in SSA copy propagation";
            goto fail;
        }
        for (bi = 0; bi < cfg.nblocks; bi++) {
            const IrCfgBlock *blk = &cfg.blocks[bi];
            uint32_t pc;
            if (!blk->reachable) {
                continue;
            }
            memcpy(cur_ver, ssa.blocks[bi].entry_vers,
                   (size_t)ssa.neligible * sizeof(uint32_t));
            for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
                BcInstr *ins = &fn->code[pc];
                BcOp op = (BcOp)ins->op;
                if (op == BC_LOAD) {
                    uint32_t y = ins->operand;
                    uint32_t v = ssa.instrs[pc].use_version;
                    uint32_t root_v = v;
                    uint32_t steps = 0;
                    if (y >= ssa.nloc ||
                        ssa.slot_index[y] >= ssa.neligible ||
                        v == 0u || v > nv) {
                        continue;
                    }
                    while (root_v > 0u && root_v <= nv && steps < nv) {
                        const IrSsaVersion *rv = &ssa.versions[root_v - 1u];
                        uint32_t next_v;
                        if (!rv->copy_valid) {
                            break;
                        }
                        next_v = rv->copy_src_version;
                        if (next_v == 0u || next_v > nv || next_v == root_v) {
                            break;
                        }
                        root_v = next_v;
                        steps++;
                    }
                    if (steps < nv && root_v != v &&
                        root_v > 0u && root_v <= nv) {
                        uint32_t root_slot = ssa.versions[root_v - 1u].slot;
                        if (root_slot != y && root_slot < ssa.nloc) {
                            uint32_t rei = ssa.slot_index[root_slot];
                            if (rei < ssa.neligible &&
                                fn->local_types[root_slot] ==
                                    fn->local_types[y] &&
                                cur_ver[rei] == root_v) {
                                ins->operand = root_slot;
                                stats->copies_removed++;
                                cp_changed = true;
                                changed = true;
                            }
                        }
                    }
                } else if (op == BC_STORE) {
                    uint32_t s = ins->operand;
                    if (s < ssa.nloc) {
                        uint32_t ei = ssa.slot_index[s];
                        uint32_t dv = ssa.instrs[pc].def_version;
                        if (ei < ssa.neligible && dv > 0u) {
                            cur_ver[ei] = dv;
                        }
                    }
                }
            }
        }
        free(cur_ver);
        cur_ver = NULL;
        if (cp_changed) {
            ir_cfg_destroy(&cfg);
            ir_ssa_destroy(&ssa);
            have_cfg = false;
            have_ssa = false;
            if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
                return false;
            }
            have_cfg = true;
            have_ssa = true;
        }
    }
    /* 3. Transitive dead-phi & multi-instruction pure dead-store elimination. */
    if (ssa.available && ssa.neligible > 0u && ssa.nversions > 0u) {
        uint32_t n = fn->code_len;
        uint32_t nv = ssa.nversions;
        uint32_t dead_count = 0;
        uint32_t bi;
        uint32_t pc;
        bool dse_changed = false;
        live = (uint8_t *)calloc((size_t)nv + 1u, 1u);
        del = (uint8_t *)calloc(n == 0 ? 1u : (size_t)n, 1u);
        map = (uint32_t *)malloc((n == 0 ? 1u : (size_t)n) *
                                 sizeof(uint32_t));
        if (live == NULL || del == NULL || map == NULL) {
            *err = "out of memory in SSA dead-store elimination";
            goto fail;
        }
        for (bi = 0; bi < cfg.nblocks; bi++) {
            const IrCfgBlock *blk = &cfg.blocks[bi];
            if (!blk->reachable) {
                continue;
            }
            for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
                if ((BcOp)fn->code[pc].op == BC_LOAD) {
                    uint32_t uv = ssa.instrs[pc].use_version;
                    if (uv > 0u && uv <= nv) {
                        live[uv] = 1;
                    }
                }
            }
        }
        for (bool prog = true; prog;) {
            prog = false;
            for (bi = 0; bi < cfg.nblocks; bi++) {
                const IrSsaBlock *sb;
                uint32_t pi;
                if (!cfg.blocks[bi].reachable) {
                    continue;
                }
                sb = &ssa.blocks[bi];
                for (pi = 0; pi < sb->nphis; pi++) {
                    const IrSsaPhi *phi = &sb->phis[pi];
                    uint32_t ki;
                    if (phi->version == 0u || phi->version > nv ||
                        !live[phi->version]) {
                        continue;
                    }
                    for (ki = 0; ki < phi->nincoming; ki++) {
                        uint32_t inv = phi->incoming[ki];
                        if (inv > 0u && inv <= nv && !live[inv]) {
                            live[inv] = 1;
                            prog = true;
                        }
                    }
                }
            }
        }
        for (bi = 0; bi < cfg.nblocks; bi++) {
            const IrCfgBlock *blk = &cfg.blocks[bi];
            if (!blk->reachable) {
                continue;
            }
            for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
                const BcInstr *ins = &fn->code[pc];
                uint32_t slot;
                uint32_t dv;
                uint32_t need = 1u;
                uint32_t j;
                bool ok_slice = false;
                if ((BcOp)ins->op != BC_STORE || del[pc]) {
                    continue;
                }
                slot = ins->operand;
                if (slot >= ssa.nloc ||
                    ssa.slot_index[slot] >= ssa.neligible) {
                    continue;
                }
                dv = ssa.instrs[pc].def_version;
                if (dv == 0u || dv > nv || live[dv]) {
                    continue;
                }
                if (pc == blk->start_pc) {
                    continue;
                }
                j = pc;
                while (j > blk->start_pc) {
                    uint32_t pops = 0;
                    uint32_t pushes = 0;
                    j--;
                    if (del[j]) {
                        break;
                    }
                    if (!is_pure_nontrap_op((BcOp)fn->code[j].op,
                                            &pops, &pushes)) {
                        break;
                    }
                    if (pushes > need) {
                        break;
                    }
                    need = need - pushes + pops;
                    if (need == 0u) {
                        ok_slice = true;
                        break;
                    }
                }
                if (ok_slice) {
                    uint32_t k;
                    for (k = j; k <= pc; k++) {
                        del[k] = 1;
                    }
                    dead_count++;
                }
            }
        }
        if (dead_count > 0u) {
            uint32_t i;
            for (pc = 0; pc < n; pc++) {
                map[pc] = UINT32_MAX;
            }
            for (pc = 0; pc < n; pc++) {
                const BcInstr *ins = &fn->code[pc];
                if (del[pc]) {
                    continue;
                }
                map[pc] = out.len;
                if (!cv_push(&out, (BcOp)ins->op, ins->operand, ins->imm,
                             ins->line, ins->col, err)) {
                    goto fail;
                }
            }
            for (pc = 0; pc < n; pc++) {
                uint32_t j;
                if (!del[pc]) {
                    continue;
                }
                j = pc + 1u;
                while (j < n && del[j]) {
                    j++;
                }
                if (j >= n || map[j] == UINT32_MAX) {
                    *err = "SSA dead-store deletion removed function tail";
                    goto fail;
                }
                map[pc] = map[j];
            }
            for (i = 0; i < out.len; i++) {
                uint32_t old;
                BcInstr *ins = &out.items[i];
                if (!is_jump((BcOp)ins->op)) {
                    continue;
                }
                old = ins->operand;
                if (old >= n || map[old] == UINT32_MAX ||
                    map[old] >= out.len) {
                    *err = "invalid jump target after SSA dead-store removal";
                    goto fail;
                }
                ins->operand = map[old];
            }
            free(fn->code);
            fn->code = out.items;
            fn->code_len = out.len;
            out.items = NULL;
            out.len = 0;
            out.cap = 0;
            stats->dead_stores += dead_count;
            dse_changed = true;
            changed = true;
        }
        free(live);
        free(del);
        free(map);
        live = NULL;
        del = NULL;
        map = NULL;
        if (dse_changed) {
            ir_cfg_destroy(&cfg);
            ir_ssa_destroy(&ssa);
            have_cfg = false;
            have_ssa = false;
            if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
                return false;
            }
            have_cfg = true;
            have_ssa = true;
        }
    }
    if (have_cfg) {
        ir_cfg_destroy(&cfg);
    }
    if (have_ssa) {
        ir_ssa_destroy(&ssa);
    }
    *out_changed = changed;
    return true;
fail:
    free(live);
    free(cur_ver);
    free(del);
    free(map);
    free(out.items);
    if (have_cfg) {
        ir_cfg_destroy(&cfg);
    }
    if (have_ssa) {
        ir_ssa_destroy(&ssa);
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Dominator-scoped Global Value Numbering (GVN)                       */
/* ------------------------------------------------------------------ */

#define GVN_MAX_EXPRS 1024u

typedef struct GvnAtom {
    uint8_t kind;     /* 0 = const, 1 = SSA local load */
    uint8_t op;       /* push_* or BC_LOAD */
    uint32_t operand; /* const operand or local slot */
    uint64_t imm;     /* const imm */
    uint32_t ver;     /* SSA version for local load */
} GvnAtom;

typedef struct GvnExpr {
    uint8_t arity;
    uint8_t op;
    uint32_t op_operand;
    GvnAtom a0;
    GvnAtom a1;
    TypeId res_type;
    uint32_t holder_slot;
    uint32_t holder_ver;
} GvnExpr;

typedef struct GvnFrame {
    uint32_t block;
    uint32_t next_child;
    uint32_t mark;
} GvnFrame;

static int gvn_atom_cmp(const GvnAtom *a, const GvnAtom *b) {
    if (a->kind != b->kind) return a->kind < b->kind ? -1 : 1;
    if (a->op != b->op) return a->op < b->op ? -1 : 1;
    if (a->operand != b->operand) return a->operand < b->operand ? -1 : 1;
    if (a->imm != b->imm) return a->imm < b->imm ? -1 : 1;
    if (a->ver != b->ver) return a->ver < b->ver ? -1 : 1;
    return 0;
}

static bool gvn_atom_from_pc(const BcFunction *fn, const IrSsa *ssa,
                             uint32_t pc, GvnAtom *out) {
    const BcInstr *ins = &fn->code[pc];
    BcOp op = (BcOp)ins->op;
    memset(out, 0, sizeof(*out));
    if (is_const_push(op)) {
        out->kind = 0;
        out->op = ins->op;
        out->operand = ins->operand;
        out->imm = ins->imm;
        out->ver = 0;
        return true;
    }
    if (op == BC_LOAD && ins->operand < ssa->nloc &&
        ssa->slot_index[ins->operand] < ssa->neligible &&
        ssa->instrs[pc].use_version > 0u) {
        out->kind = 1;
        out->op = (uint8_t)BC_LOAD;
        out->operand = ins->operand;
        out->imm = 0;
        out->ver = ssa->instrs[pc].use_version;
        return true;
    }
    return false;
}

static bool gvn_expr_key_eq(const GvnExpr *a, const GvnExpr *b) {
    if (a->arity != b->arity || a->op != b->op ||
        a->op_operand != b->op_operand || a->res_type != b->res_type) {
        return false;
    }
    if (gvn_atom_cmp(&a->a0, &b->a0) != 0) {
        return false;
    }
    if (a->arity == 2u && gvn_atom_cmp(&a->a1, &b->a1) != 0) {
        return false;
    }
    return true;
}

static bool pass_ssa_gvn(const BcModule *mod, BcFunction *fn,
                         OptStats *stats, bool *out_changed,
                         const char **err) {
    IrCfg cfg;
    IrSsa ssa;
    bool have_cfg = false;
    bool have_ssa = false;
    uint32_t *dom_head = NULL;
    uint32_t *dom_next = NULL;
    GvnFrame *frames = NULL;
    GvnExpr *table = NULL;
    uint32_t *cur_ver = NULL;
    uint8_t *del = NULL;
    uint32_t *repl = NULL;
    uint32_t *map = NULL;
    CodeVec out;
    uint32_t table_len = 0;
    uint32_t sp = 0;
    uint32_t replaced = 0;
    uint32_t bi;
    uint32_t n;
    memset(&cfg, 0, sizeof(cfg));
    memset(&ssa, 0, sizeof(ssa));
    memset(&out, 0, sizeof(out));
    *out_changed = false;
    if (fn_has_exception_ops(fn)) {
        return true;
    }
    if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
        return false;
    }
    have_cfg = true;
    have_ssa = true;
    if (!ssa.available || ssa.neligible == 0u || ssa.nversions == 0u ||
        cfg.nblocks == 0u || !cfg.blocks[0].reachable) {
        ir_cfg_destroy(&cfg);
        ir_ssa_destroy(&ssa);
        return true;
    }
    n = fn->code_len;
    dom_head = (uint32_t *)malloc((size_t)cfg.nblocks * sizeof(uint32_t));
    dom_next = (uint32_t *)malloc((size_t)cfg.nblocks * sizeof(uint32_t));
    frames = (GvnFrame *)malloc((size_t)cfg.nblocks * sizeof(GvnFrame));
    table = (GvnExpr *)malloc((size_t)GVN_MAX_EXPRS * sizeof(GvnExpr));
    cur_ver = (uint32_t *)malloc((size_t)ssa.neligible * sizeof(uint32_t));
    del = (uint8_t *)calloc(n == 0 ? 1u : (size_t)n, 1u);
    repl = (uint32_t *)malloc((n == 0 ? 1u : (size_t)n) * sizeof(uint32_t));
    if (dom_head == NULL || dom_next == NULL || frames == NULL ||
        table == NULL || cur_ver == NULL || del == NULL || repl == NULL) {
        *err = "out of memory in GVN";
        goto fail;
    }
    for (bi = 0; bi < cfg.nblocks; bi++) {
        dom_head[bi] = UINT32_MAX;
        dom_next[bi] = UINT32_MAX;
    }
    for (bi = 0; bi < n; bi++) {
        repl[bi] = UINT32_MAX;
    }
    for (bi = cfg.nblocks; bi > 0u; bi--) {
        uint32_t b = bi - 1u;
        uint32_t idom;
        if (!cfg.blocks[b].reachable || b == 0u) {
            continue;
        }
        idom = cfg.blocks[b].idom;
        if (idom < cfg.nblocks && idom != b && cfg.blocks[idom].reachable) {
            dom_next[b] = dom_head[idom];
            dom_head[idom] = b;
        }
    }
    frames[sp].block = 0u;
    frames[sp].next_child = dom_head[0];
    frames[sp].mark = 0u;
    sp++;
    while (sp > 0u) {
        GvnFrame *fr = &frames[sp - 1u];
        if (fr->next_child == dom_head[fr->block]) {
            /* First entry into fr->block: scan instructions. */
            const IrCfgBlock *blk = &cfg.blocks[fr->block];
            uint32_t pc;
            memcpy(cur_ver, ssa.blocks[fr->block].entry_vers,
                   (size_t)ssa.neligible * sizeof(uint32_t));
            for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
                const BcInstr *ins = &fn->code[pc];
                BcOp op = (BcOp)ins->op;
                if (op == BC_STORE) {
                    uint32_t s = ins->operand;
                    if (s < ssa.nloc) {
                        uint32_t ei = ssa.slot_index[s];
                        uint32_t dv = ssa.instrs[pc].def_version;
                        if (ei < ssa.neligible && dv > 0u) {
                            cur_ver[ei] = dv;
                        }
                    }
                    continue;
                }
                /* Try 2-op (arg0; arg1; binop) then 1-op (arg0; unop). */
                uint32_t arity = 0;
                for (uint32_t try_a = 2u; try_a >= 1u; try_a--) {
                    uint32_t end_pc = pc + try_a;
                    uint32_t pops = 0;
                    uint32_t pushes = 0;
                    const BcInstr *op_ins;
                    TypeId res_ty = TID_VOID;
                    GvnExpr key;
                    if (end_pc > blk->end_pc) {
                        continue;
                    }
                    op_ins = &fn->code[end_pc];
                    if (!is_pure_nontrap_op((BcOp)op_ins->op, &pops, &pushes) ||
                        pops != try_a || pushes != 1u) {
                        continue;
                    }
                    if (!pure_op_result_type(mod, op_ins, &res_ty)) {
                        continue;
                    }
                    memset(&key, 0, sizeof(key));
                    if (!gvn_atom_from_pc(fn, &ssa, pc, &key.a0)) {
                        continue;
                    }
                    if (try_a == 2u) {
                        if (!gvn_atom_from_pc(fn, &ssa, pc + 1u, &key.a1)) {
                            continue;
                        }
                        if (is_commutative_pure_binop((BcOp)op_ins->op) &&
                            gvn_atom_cmp(&key.a1, &key.a0) < 0) {
                            GvnAtom tmp = key.a0;
                            key.a0 = key.a1;
                            key.a1 = tmp;
                        }
                    }
                    key.arity = (uint8_t)try_a;
                    key.op = op_ins->op;
                    key.op_operand = op_ins->operand;
                    key.res_type = res_ty;
                    arity = try_a;
                    {
                        uint32_t ti;
                        bool matched = false;
                        for (ti = table_len; ti > 0u; ti--) {
                            const GvnExpr *e = &table[ti - 1u];
                            uint32_t hei;
                            if (!gvn_expr_key_eq(e, &key)) {
                                continue;
                            }
                            if (e->holder_slot >= ssa.nloc ||
                                fn->local_types[e->holder_slot] != res_ty) {
                                continue;
                            }
                            hei = ssa.slot_index[e->holder_slot];
                            if (hei < ssa.neligible &&
                                cur_ver[hei] == e->holder_ver) {
                                uint32_t k;
                                for (k = pc; k < end_pc; k++) {
                                    del[k] = 1;
                                }
                                repl[end_pc] = e->holder_slot;
                                replaced++;
                                matched = true;
                                break;
                            }
                        }
                        if (!matched && end_pc + 1u <= blk->end_pc &&
                            (BcOp)fn->code[end_pc + 1u].op == BC_STORE &&
                            table_len < GVN_MAX_EXPRS) {
                            uint32_t hs = fn->code[end_pc + 1u].operand;
                            uint32_t dv = ssa.instrs[end_pc + 1u].def_version;
                            if (hs < ssa.nloc &&
                                ssa.slot_index[hs] < ssa.neligible &&
                                dv > 0u &&
                                fn->local_types[hs] == res_ty) {
                                key.holder_slot = hs;
                                key.holder_ver = dv;
                                table[table_len++] = key;
                            }
                        }
                    }
                    break;
                }
                if (arity > 0u) {
                    /* Advance to end_pc; loop increment moves to end_pc + 1. */
                    pc += arity;
                }
            }
        }
        if (fr->next_child != UINT32_MAX) {
            uint32_t child = fr->next_child;
            fr->next_child = dom_next[child];
            frames[sp].block = child;
            frames[sp].next_child = dom_head[child];
            frames[sp].mark = table_len;
            sp++;
        } else {
            table_len = fr->mark;
            sp--;
        }
    }
    if (replaced > 0u) {
        uint32_t pc;
        uint32_t i;
        map = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
        if (map == NULL) {
            *err = "out of memory in GVN jump map";
            goto fail;
        }
        for (pc = 0; pc < n; pc++) {
            map[pc] = UINT32_MAX;
        }
        for (pc = 0; pc < n; pc++) {
            const BcInstr *ins = &fn->code[pc];
            if (del[pc]) {
                continue;
            }
            map[pc] = out.len;
            if (repl[pc] != UINT32_MAX) {
                if (!cv_push(&out, BC_LOAD, repl[pc], 0,
                             ins->line, ins->col, err)) {
                    goto fail;
                }
            } else {
                if (!cv_push(&out, (BcOp)ins->op, ins->operand, ins->imm,
                             ins->line, ins->col, err)) {
                    goto fail;
                }
            }
        }
        for (pc = 0; pc < n; pc++) {
            uint32_t j;
            if (!del[pc]) {
                continue;
            }
            j = pc + 1u;
            while (j < n && del[j]) {
                j++;
            }
            if (j >= n || map[j] == UINT32_MAX) {
                *err = "GVN deletion removed function tail";
                goto fail;
            }
            map[pc] = map[j];
        }
        for (i = 0; i < out.len; i++) {
            BcInstr *ins = &out.items[i];
            if (is_jump((BcOp)ins->op)) {
                uint32_t old = ins->operand;
                if (old >= n || map[old] == UINT32_MAX ||
                    map[old] >= out.len) {
                    *err = "invalid jump target after GVN";
                    goto fail;
                }
                ins->operand = map[old];
            }
        }
        free(fn->code);
        fn->code = out.items;
        fn->code_len = out.len;
        out.items = NULL;
        out.len = 0;
        out.cap = 0;
        stats->copies_removed += replaced;
        *out_changed = true;
    }
    free(dom_head);
    free(dom_next);
    free(frames);
    free(table);
    free(cur_ver);
    free(del);
    free(repl);
    free(map);
    ir_cfg_destroy(&cfg);
    ir_ssa_destroy(&ssa);
    return true;
fail:
    free(dom_head);
    free(dom_next);
    free(frames);
    free(table);
    free(cur_ver);
    free(del);
    free(repl);
    free(map);
    free(out.items);
    if (have_cfg) ir_cfg_destroy(&cfg);
    if (have_ssa) ir_ssa_destroy(&ssa);
    return false;
}

/* ------------------------------------------------------------------ */
/* Loop-Invariant Code Motion (LICM)                                   */
/* ------------------------------------------------------------------ */

typedef struct LicmHoist {
    uint32_t start_pc;
    uint32_t end_pc;
    uint32_t tmp_slot;
    TypeId res_type;
} LicmHoist;

static bool licm_block_in_loop(const IrCfgLoop *loop, uint32_t block_id) {
    uint32_t i;
    for (i = 0; i < loop->nbody; i++) {
        if (loop->body[i] == block_id) {
            return true;
        }
    }
    return false;
}

static bool pass_licm(const BcModule *mod, BcFunction *fn,
                      OptStats *stats, bool *out_changed,
                      const char **err) {
    IrCfg cfg;
    IrSsa ssa;
    bool have_cfg = false;
    bool have_ssa = false;
    uint32_t *order = NULL;
    uint8_t *claimed = NULL;
    LicmHoist *hoists = NULL;
    uint32_t nhoists = 0;
    uint32_t hoist_cap = 0;
    uint32_t hoist_pre = UINT32_MAX;
    bool insert_before = false;
    uint32_t *map = NULL;
    CodeVec out;
    uint32_t li;
    uint32_t n;
    memset(&cfg, 0, sizeof(cfg));
    memset(&ssa, 0, sizeof(ssa));
    memset(&out, 0, sizeof(out));
    *out_changed = false;
    if (fn_has_exception_ops(fn) || fn->local_count >= IR_SSA_MAX_LOCALS) {
        return true;
    }
    if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
        return false;
    }
    have_cfg = true;
    have_ssa = true;
    if (!ssa.available || ssa.neligible == 0u || cfg.nloops == 0u) {
        ir_cfg_destroy(&cfg);
        ir_ssa_destroy(&ssa);
        return true;
    }
    n = fn->code_len;
    order = (uint32_t *)malloc((size_t)cfg.nloops * sizeof(uint32_t));
    claimed = (uint8_t *)calloc(n == 0 ? 1u : (size_t)n, 1u);
    hoist_cap = IR_SSA_MAX_LOCALS - fn->local_count;
    hoists = (LicmHoist *)malloc((size_t)hoist_cap * sizeof(LicmHoist));
    if (order == NULL || claimed == NULL || hoists == NULL) {
        *err = "out of memory in LICM";
        goto fail;
    }
    for (li = 0; li < cfg.nloops; li++) {
        order[li] = li;
    }
    /* Sort loops innermost-first (ascending body size, tie-break header). */
    for (li = 1u; li < cfg.nloops; li++) {
        uint32_t key = order[li];
        uint32_t j = li;
        while (j > 0u) {
            uint32_t prev = order[j - 1u];
            if (cfg.loops[prev].nbody < cfg.loops[key].nbody ||
                (cfg.loops[prev].nbody == cfg.loops[key].nbody &&
                 cfg.loops[prev].header <= cfg.loops[key].header)) {
                break;
            }
            order[j] = prev;
            j--;
        }
        order[j] = key;
    }
    for (li = 0; li < cfg.nloops && nhoists == 0u; li++) {
        const IrCfgLoop *loop = &cfg.loops[order[li]];
        uint32_t header = loop->header;
        uint32_t pre = UINT32_MAX;
        uint32_t n_outside = 0;
        uint32_t pi;
        uint32_t bi;
        uint32_t total_added = 0;
        BcOp pre_end_op;
        if (header >= cfg.nblocks || !cfg.blocks[header].reachable) {
            continue;
        }
        for (pi = 0; pi < cfg.blocks[header].npreds; pi++) {
            uint32_t p = cfg.blocks[header].preds[pi].target;
            if (p >= cfg.nblocks || !cfg.blocks[p].reachable) {
                continue;
            }
            if (!licm_block_in_loop(loop, p)) {
                pre = p;
                n_outside++;
            }
        }
        if (n_outside != 1u || pre == UINT32_MAX || pre == header) {
            continue;
        }
        if (cfg.blocks[pre].nsucc != 1u ||
            cfg.blocks[pre].succ[0].target != header) {
            continue;
        }
        pre_end_op = (BcOp)fn->code[cfg.blocks[pre].end_pc].op;
        if (is_terminal(pre_end_op) || pre_end_op == BC_JMP_IF_FALSE ||
            pre_end_op == BC_JMP_IF_TRUE) {
            continue;
        }
        if (pre_end_op == BC_JMP) {
            if (fn->code[cfg.blocks[pre].end_pc].operand !=
                cfg.blocks[header].start_pc) {
                continue;
            }
            insert_before = true;
        } else {
            insert_before = false;
        }
        hoist_pre = pre;
        for (bi = 0; bi < loop->nbody && nhoists < hoist_cap; bi++) {
            uint32_t b = loop->body[bi];
            const IrCfgBlock *blk;
            uint32_t end_pc;
            if (b >= cfg.nblocks || !cfg.blocks[b].reachable) {
                continue;
            }
            blk = &cfg.blocks[b];
            for (end_pc = blk->start_pc;
                 end_pc <= blk->end_pc && nhoists < hoist_cap; end_pc++) {
                const BcInstr *op_ins = &fn->code[end_pc];
                BcOp eop = (BcOp)op_ins->op;
                uint32_t pops = 0;
                uint32_t pushes = 0;
                uint32_t need;
                uint32_t start_pc;
                bool ok_slice = false;
                TypeId res_ty = TID_VOID;
                if (claimed[end_pc] || eop == BC_NOP || eop == BC_LOAD ||
                    is_const_push(eop)) {
                    continue;
                }
                if (!is_pure_nontrap_op(eop, &pops, &pushes) ||
                    pushes != 1u || pops == 0u) {
                    continue;
                }
                if (!pure_op_result_type(mod, op_ins, &res_ty) ||
                    !opt_scalar_type(mod, res_ty)) {
                    continue;
                }
                need = pops;
                start_pc = end_pc;
                while (start_pc > blk->start_pc) {
                    uint32_t kpops = 0;
                    uint32_t kpushes = 0;
                    BcOp kop;
                    start_pc--;
                    if (claimed[start_pc]) {
                        break;
                    }
                    kop = (BcOp)fn->code[start_pc].op;
                    if (kop == BC_NOP ||
                        !is_pure_nontrap_op(kop, &kpops, &kpushes)) {
                        break;
                    }
                    if (kop == BC_LOAD) {
                        uint32_t s = fn->code[start_pc].operand;
                        uint32_t ei;
                        uint32_t uv;
                        if (s >= ssa.nloc) {
                            break;
                        }
                        ei = ssa.slot_index[s];
                        if (ei >= ssa.neligible) {
                            break;
                        }
                        uv = ssa.instrs[start_pc].use_version;
                        if (uv == 0u ||
                            uv != ssa.blocks[pre].exit_vers[ei]) {
                            break;
                        }
                    }
                    if (kpushes > need) {
                        break;
                    }
                    need = need - kpushes + kpops;
                    if (need == 0u) {
                        ok_slice = true;
                        break;
                    }
                }
                if (ok_slice && end_pc > start_pc) {
                    uint32_t slen = end_pc - start_pc + 1u;
                    uint32_t k;
                    if (n + total_added + slen + 1u > IR_SSA_MAX_CODE) {
                        break;
                    }
                    for (k = start_pc; k <= end_pc; k++) {
                        claimed[k] = 1;
                    }
                    hoists[nhoists].start_pc = start_pc;
                    hoists[nhoists].end_pc = end_pc;
                    hoists[nhoists].tmp_slot = fn->local_count + nhoists;
                    hoists[nhoists].res_type = res_ty;
                    nhoists++;
                    total_added += slen + 1u;
                }
            }
        }
    }
    if (nhoists > 0u) {
        uint32_t new_lcount = fn->local_count + nhoists;
        TypeId *new_ltypes = (TypeId *)realloc(
            fn->local_types, (size_t)new_lcount * sizeof(TypeId));
        uint32_t pre_end_pc = cfg.blocks[hoist_pre].end_pc;
        uint32_t pc;
        uint32_t hi;
        uint32_t i;
        if (new_ltypes == NULL) {
            *err = "out of memory growing locals in LICM";
            goto fail;
        }
        fn->local_types = new_ltypes;
        for (hi = 0; hi < nhoists; hi++) {
            fn->local_types[hoists[hi].tmp_slot] = hoists[hi].res_type;
        }
        fn->local_count = new_lcount;
        map = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
        if (map == NULL) {
            *err = "out of memory in LICM jump map";
            goto fail;
        }
        for (pc = 0; pc < n; pc++) {
            map[pc] = UINT32_MAX;
        }
        pc = 0u;
        while (pc < n) {
            bool matched_hoist = false;
            if (insert_before && pc == pre_end_pc) {
                /* Jumps targeting pre_end_pc run the hoisted slice before
                 * executing the BC_JMP to header. */
                map[pc] = out.len;
                for (hi = 0; hi < nhoists; hi++) {
                    uint32_t k;
                    for (k = hoists[hi].start_pc;
                         k <= hoists[hi].end_pc; k++) {
                        const BcInstr *hins = &fn->code[k];
                        if (!cv_push(&out, (BcOp)hins->op, hins->operand,
                                     hins->imm, hins->line, hins->col, err)) {
                            goto fail;
                        }
                    }
                    if (!cv_push(&out, BC_STORE, hoists[hi].tmp_slot, 0,
                                 fn->code[hoists[hi].end_pc].line,
                                 fn->code[hoists[hi].end_pc].col, err)) {
                        goto fail;
                    }
                }
                if (!cv_push(&out, (BcOp)fn->code[pc].op,
                             fn->code[pc].operand, fn->code[pc].imm,
                             fn->code[pc].line, fn->code[pc].col, err)) {
                    goto fail;
                }
                pc++;
                continue;
            }
            for (hi = 0; hi < nhoists; hi++) {
                if (pc == hoists[hi].start_pc) {
                    uint32_t k;
                    map[pc] = out.len;
                    for (k = hoists[hi].start_pc + 1u;
                         k <= hoists[hi].end_pc; k++) {
                        map[k] = out.len;
                    }
                    if (!cv_push(&out, BC_LOAD, hoists[hi].tmp_slot, 0,
                                 fn->code[hoists[hi].end_pc].line,
                                 fn->code[hoists[hi].end_pc].col, err)) {
                        goto fail;
                    }
                    pc = hoists[hi].end_pc + 1u;
                    matched_hoist = true;
                    break;
                }
            }
            if (matched_hoist) {
                continue;
            }
            map[pc] = out.len;
            if (!cv_push(&out, (BcOp)fn->code[pc].op,
                         fn->code[pc].operand, fn->code[pc].imm,
                         fn->code[pc].line, fn->code[pc].col, err)) {
                goto fail;
            }
            if (!insert_before && pc == pre_end_pc) {
                /* Fallthrough preheader: hoisted slice runs right after
                 * pre_end_pc, while map[H->start_pc] points past it so
                 * back-edge jumps to H never re-execute the hoisted slice. */
                for (hi = 0; hi < nhoists; hi++) {
                    uint32_t k;
                    for (k = hoists[hi].start_pc;
                         k <= hoists[hi].end_pc; k++) {
                        const BcInstr *hins = &fn->code[k];
                        if (!cv_push(&out, (BcOp)hins->op, hins->operand,
                                     hins->imm, hins->line, hins->col, err)) {
                            goto fail;
                        }
                    }
                    if (!cv_push(&out, BC_STORE, hoists[hi].tmp_slot, 0,
                                 fn->code[hoists[hi].end_pc].line,
                                 fn->code[hoists[hi].end_pc].col, err)) {
                        goto fail;
                    }
                }
            }
            pc++;
        }
        for (i = 0; i < out.len; i++) {
            BcInstr *ins = &out.items[i];
            if (is_jump((BcOp)ins->op)) {
                uint32_t old = ins->operand;
                if (old >= n || map[old] == UINT32_MAX ||
                    map[old] >= out.len) {
                    *err = "invalid jump target after LICM";
                    goto fail;
                }
                ins->operand = map[old];
            }
        }
        free(fn->code);
        fn->code = out.items;
        fn->code_len = out.len;
        out.items = NULL;
        out.len = 0;
        out.cap = 0;
        stats->elided += nhoists;
        *out_changed = true;
    }
    free(order);
    free(claimed);
    free(hoists);
    free(map);
    ir_cfg_destroy(&cfg);
    ir_ssa_destroy(&ssa);
    return true;
fail:
    free(order);
    free(claimed);
    free(hoists);
    free(map);
    free(out.items);
    if (have_cfg) ir_cfg_destroy(&cfg);
    if (have_ssa) ir_ssa_destroy(&ssa);
    return false;
}

/* ------------------------------------------------------------------ */
/* Escape analysis & Scalar Replacement of Aggregates (SROA)           */
/* ------------------------------------------------------------------ */

#define SROA_MAX_FIELDS 16u

static bool pass_sroa(const BcModule *mod, BcFunction *fn,
                      OptStats *stats, bool *out_changed,
                      const char **err) {
    IrCfg cfg;
    IrSsa ssa;
    bool have_cfg = false;
    bool have_ssa = false;
    uint32_t nl = fn->local_count;
    uint32_t n = fn->code_len;
    uint8_t *cand = NULL;
    uint8_t *saw_new = NULL;
    uint32_t *base = NULL;
    uint8_t *in_init = NULL;
    uint8_t *out_init = NULL;
    uint32_t *map = NULL;
    CodeVec out;
    uint32_t nreplaced = 0;
    uint32_t new_lcount = nl;
    uint32_t s;
    uint32_t pc;
    memset(&cfg, 0, sizeof(cfg));
    memset(&ssa, 0, sizeof(ssa));
    memset(&out, 0, sizeof(out));
    *out_changed = false;
    if (fn_has_exception_ops(fn) || nl == 0u || n == 0u ||
        nl >= IR_SSA_MAX_LOCALS) {
        return true;
    }
    if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
        return false;
    }
    have_cfg = true;
    have_ssa = true;
    cand = (uint8_t *)calloc((size_t)nl, 1u);
    saw_new = (uint8_t *)calloc((size_t)nl, 1u);
    base = (uint32_t *)malloc((size_t)nl * sizeof(uint32_t));
    in_init = (uint8_t *)malloc((size_t)cfg.nblocks);
    out_init = (uint8_t *)malloc((size_t)cfg.nblocks);
    if (cand == NULL || saw_new == NULL || base == NULL ||
        in_init == NULL || out_init == NULL) {
        *err = "out of memory in SROA";
        goto fail;
    }
    for (s = 0; s < nl; s++) {
        base[s] = UINT32_MAX;
    }
    /* Initial candidate screening: non-param local structs with 1..16
     * scalar fields. */
    for (s = fn->nparams; s < nl; s++) {
        TypeId tid = fn->local_types[s];
        const BcTypeDef *td;
        uint32_t fi;
        bool all_scalar = true;
        if (tid >= mod->ntypes) {
            continue;
        }
        td = &mod->types[tid];
        if (td->kind != (uint32_t)TY_STRUCT ||
            td->nfields < 1u || td->nfields > SROA_MAX_FIELDS) {
            continue;
        }
        for (fi = 0; fi < td->nfields; fi++) {
            if (!opt_scalar_type(mod, td->field_types[fi])) {
                all_scalar = false;
                break;
            }
        }
        if (all_scalar) {
            cand[s] = 1;
        }
    }
    /* Disqualify any candidate that escapes or has unsupported uses. */
    for (pc = 0; pc < n; pc++) {
        const BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        if (op == BC_MAKE_REF && ins->operand < nl) {
            cand[ins->operand] = 0;
        } else if (op == BC_MAKE_SLICE && ins->imm < (uint64_t)nl) {
            cand[(uint32_t)ins->imm] = 0;
        } else if ((op == BC_ARRAY_SET_LOCAL ||
                    op == BC_ARRAY_SET_LOCAL_NC) &&
                   ins->imm < (uint64_t)nl) {
            cand[(uint32_t)ins->imm] = 0;
        } else if (op == BC_EXC_TAKE && ins->operand < nl) {
            cand[ins->operand] = 0;
        } else if (op == BC_STORE && ins->operand < nl) {
            uint32_t slot = ins->operand;
            if (cand[slot]) {
                TypeId tid = fn->local_types[slot];
                if (pc == 0u ||
                    cfg.pc_block[pc - 1u] != cfg.pc_block[pc]) {
                    cand[slot] = 0;
                } else {
                    const BcInstr *prev = &fn->code[pc - 1u];
                    BcOp pop = (BcOp)prev->op;
                    if ((pop != BC_STRUCT_NEW && pop != BC_ZERO) ||
                        prev->operand != (uint32_t)tid) {
                        cand[slot] = 0;
                    } else if (pop == BC_STRUCT_NEW) {
                        saw_new[slot] = 1;
                    }
                }
            }
        } else if (op == BC_LOAD && ins->operand < nl) {
            uint32_t slot = ins->operand;
            if (cand[slot]) {
                TypeId tid = fn->local_types[slot];
                uint32_t nf = mod->types[tid].nfields;
                if (pc + 1u >= n ||
                    cfg.pc_block[pc + 1u] != cfg.pc_block[pc]) {
                    cand[slot] = 0;
                } else {
                    const BcInstr *next = &fn->code[pc + 1u];
                    BcOp nop = (BcOp)next->op;
                    if (nop == BC_POP) {
                        /* Allowed: dead load removed during rewrite. */
                    } else if (nop == BC_FIELD_GET &&
                               next->operand == (uint32_t)tid &&
                               next->imm < (uint64_t)nf) {
                        /* Allowed: replaced with field local load. */
                    } else {
                        cand[slot] = 0;
                    }
                }
            }
        } else if (op == BC_FIELD_SET_LOCAL) {
            uint32_t slot = (uint32_t)(ins->imm & UINT32_MAX);
            uint32_t fidx = (uint32_t)(ins->imm >> 32);
            if (slot < nl && cand[slot]) {
                TypeId tid = fn->local_types[slot];
                if (ins->operand != (uint32_t)tid ||
                    fidx >= mod->types[tid].nfields) {
                    cand[slot] = 0;
                }
            }
        }
    }
    /* Definite-init forward CFG dataflow (must be initialized on all
     * reachable paths before any BC_LOAD or BC_FIELD_SET_LOCAL). */
    for (s = fn->nparams; s < nl; s++) {
        uint32_t bi;
        bool df_changed;
        uint32_t nf;
        if (!cand[s] || !saw_new[s]) {
            cand[s] = 0;
            continue;
        }
        nf = mod->types[fn->local_types[s]].nfields;
        if (new_lcount + nf > IR_SSA_MAX_LOCALS) {
            cand[s] = 0;
            continue;
        }
        for (bi = 0; bi < cfg.nblocks; bi++) {
            in_init[bi] = (bi == 0u) ? (uint8_t)0u : (uint8_t)1u;
            out_init[bi] = 1u;
        }
        df_changed = true;
        while (df_changed) {
            df_changed = false;
            for (bi = 0; bi < cfg.nblocks; bi++) {
                const IrCfgBlock *blk = &cfg.blocks[bi];
                uint8_t cur;
                uint32_t k;
                if (!blk->reachable) {
                    continue;
                }
                if (bi == 0u) {
                    cur = 0u;
                } else {
                    uint32_t pi;
                    cur = 1u;
                    for (pi = 0; pi < blk->npreds; pi++) {
                        uint32_t p = blk->preds[pi].target;
                        if (p < cfg.nblocks && cfg.blocks[p].reachable) {
                            cur = (uint8_t)(cur & out_init[p]);
                        }
                    }
                }
                in_init[bi] = cur;
                for (k = blk->start_pc; k <= blk->end_pc; k++) {
                    const BcInstr *kins = &fn->code[k];
                    if ((BcOp)kins->op == BC_STORE && kins->operand == s) {
                        cur = 1u;
                    }
                }
                if (out_init[bi] != cur) {
                    out_init[bi] = cur;
                    df_changed = true;
                }
            }
        }
        for (bi = 0; bi < cfg.nblocks && cand[s]; bi++) {
            const IrCfgBlock *blk = &cfg.blocks[bi];
            uint8_t cur;
            uint32_t k;
            if (!blk->reachable) {
                continue;
            }
            cur = in_init[bi];
            for (k = blk->start_pc; k <= blk->end_pc; k++) {
                const BcInstr *kins = &fn->code[k];
                BcOp kop = (BcOp)kins->op;
                if ((kop == BC_LOAD && kins->operand == s) ||
                    (kop == BC_FIELD_SET_LOCAL &&
                     (uint32_t)(kins->imm & UINT32_MAX) == s)) {
                    if (!cur) {
                        cand[s] = 0;
                        break;
                    }
                } else if (kop == BC_STORE && kins->operand == s) {
                    cur = 1u;
                }
            }
        }
        if (cand[s]) {
            base[s] = new_lcount;
            new_lcount += nf;
            nreplaced++;
        }
    }
    if (nreplaced > 0u) {
        TypeId *new_ltypes = (TypeId *)realloc(
            fn->local_types, (size_t)new_lcount * sizeof(TypeId));
        uint32_t i;
        if (new_ltypes == NULL) {
            *err = "out of memory growing locals in SROA";
            goto fail;
        }
        fn->local_types = new_ltypes;
        for (s = fn->nparams; s < nl; s++) {
            if (cand[s]) {
                const BcTypeDef *td = &mod->types[fn->local_types[s]];
                uint32_t fi;
                for (fi = 0; fi < td->nfields; fi++) {
                    fn->local_types[base[s] + fi] = td->field_types[fi];
                }
            }
        }
        fn->local_count = new_lcount;
        map = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
        if (map == NULL) {
            *err = "out of memory in SROA jump map";
            goto fail;
        }
        for (pc = 0; pc < n; pc++) {
            map[pc] = UINT32_MAX;
        }
        pc = 0u;
        while (pc < n) {
            const BcInstr *ins = &fn->code[pc];
            BcOp op = (BcOp)ins->op;
            if ((op == BC_STRUCT_NEW || op == BC_ZERO) &&
                pc + 1u < n &&
                (BcOp)fn->code[pc + 1u].op == BC_STORE &&
                fn->code[pc + 1u].operand < nl &&
                cand[fn->code[pc + 1u].operand]) {
                uint32_t slot = fn->code[pc + 1u].operand;
                const BcTypeDef *td = &mod->types[fn->local_types[slot]];
                uint32_t nf = td->nfields;
                uint32_t fi;
                map[pc] = out.len;
                if (op == BC_STRUCT_NEW) {
                    for (fi = nf; fi > 0u; fi--) {
                        if (!cv_push(&out, BC_STORE,
                                     base[slot] + (fi - 1u), 0,
                                     fn->code[pc + 1u].line,
                                     fn->code[pc + 1u].col, err)) {
                            goto fail;
                        }
                    }
                } else {
                    for (fi = 0u; fi < nf; fi++) {
                        if (!cv_push(&out, BC_ZERO,
                                     (uint32_t)td->field_types[fi], 0,
                                     ins->line, ins->col, err) ||
                            !cv_push(&out, BC_STORE, base[slot] + fi, 0,
                                     fn->code[pc + 1u].line,
                                     fn->code[pc + 1u].col, err)) {
                            goto fail;
                        }
                    }
                }
                map[pc + 1u] = out.len - 1u;
                pc += 2u;
                continue;
            }
            if (op == BC_LOAD && ins->operand < nl && cand[ins->operand]) {
                uint32_t slot = ins->operand;
                const BcInstr *next = &fn->code[pc + 1u];
                if ((BcOp)next->op == BC_FIELD_GET) {
                    map[pc] = out.len;
                    if (!cv_push(&out, BC_LOAD,
                                 base[slot] + (uint32_t)next->imm, 0,
                                 next->line, next->col, err)) {
                        goto fail;
                    }
                    map[pc + 1u] = UINT32_MAX;
                } else {
                    /* BC_LOAD s; BC_POP */
                    map[pc] = UINT32_MAX;
                    map[pc + 1u] = UINT32_MAX;
                }
                pc += 2u;
                continue;
            }
            if (op == BC_FIELD_SET_LOCAL) {
                uint32_t slot = (uint32_t)(ins->imm & UINT32_MAX);
                uint32_t fidx = (uint32_t)(ins->imm >> 32);
                if (slot < nl && cand[slot]) {
                    map[pc] = out.len;
                    if (!cv_push(&out, BC_STORE, base[slot] + fidx, 0,
                                 ins->line, ins->col, err)) {
                        goto fail;
                    }
                    pc++;
                    continue;
                }
            }
            map[pc] = out.len;
            if (!cv_push(&out, op, ins->operand, ins->imm,
                         ins->line, ins->col, err)) {
                goto fail;
            }
            pc++;
        }
        for (pc = 0; pc < n; pc++) {
            uint32_t j;
            if (map[pc] != UINT32_MAX) {
                continue;
            }
            j = pc + 1u;
            while (j < n && map[j] == UINT32_MAX) {
                j++;
            }
            if (j >= n || map[j] == UINT32_MAX) {
                *err = "SROA deletion removed function tail";
                goto fail;
            }
            map[pc] = map[j];
        }
        for (i = 0; i < out.len; i++) {
            BcInstr *ins = &out.items[i];
            if (is_jump((BcOp)ins->op)) {
                uint32_t old = ins->operand;
                if (old >= n || map[old] == UINT32_MAX ||
                    map[old] >= out.len) {
                    *err = "invalid jump target after SROA";
                    goto fail;
                }
                ins->operand = map[old];
            }
        }
        free(fn->code);
        fn->code = out.items;
        fn->code_len = out.len;
        out.items = NULL;
        out.len = 0;
        out.cap = 0;
        stats->scalar_replaced += nreplaced;
        *out_changed = true;
    }
    free(cand);
    free(saw_new);
    free(base);
    free(in_init);
    free(out_init);
    free(map);
    ir_cfg_destroy(&cfg);
    ir_ssa_destroy(&ssa);
    return true;
fail:
    free(cand);
    free(saw_new);
    free(base);
    free(in_init);
    free(out_init);
    free(map);
    free(out.items);
    if (have_cfg) ir_cfg_destroy(&cfg);
    if (have_ssa) ir_ssa_destroy(&ssa);
    return false;
}

/* ------------------------------------------------------------------ */
/* Proof-backed check elision                                          */
/* ------------------------------------------------------------------ */

static bool op_flag_eligible(BcOp op) {
    switch (op) {
    case BC_NEG_I32: case BC_NEG_I64:
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_DIV_U64: case BC_MOD_U64:
        return true;
    default:
        return false;
    }
}

static bool op_is_overflow_check(BcOp op) {
    switch (op) {
    case BC_NEG_I32: case BC_NEG_I64:
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
        return true;
    default:
        return false;
    }
}

static bool op_is_div_check(BcOp op) {
    switch (op) {
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_DIV_U64: case BC_MOD_U64:
        return true;
    default:
        return false;
    }
}

void optimize_check_stats(const BcFunction *fn, OptCheckStats *out) {
    uint32_t pc;
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (fn == NULL || (fn->flags & BC_FUNC_EXTERN) != 0 || fn->code == NULL) {
        return;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        bool nocheck = (ins->operand & BC_OPF_NOCHECK) != 0;
        if (op == BC_ARRAY_GET || op == BC_ARRAY_SET_LOCAL) {
            out->bounds_retained++;
        } else if (op == BC_ARRAY_GET_NC || op == BC_ARRAY_SET_LOCAL_NC) {
            out->bounds_elided++;
        } else if (op_is_overflow_check(op)) {
            if (nocheck) {
                out->overflow_elided++;
            } else {
                out->overflow_retained++;
            }
        } else if (op_is_div_check(op)) {
            if (nocheck) {
                out->div_elided++;
            } else {
                out->div_retained++;
            }
        }
    }
}

static bool pass_check_elision(const BcModule *mod, BcFunction *fn,
                               OptStats *stats, bool *out_changed,
                               const char **err) {
    uint8_t *flags = NULL;
    uint32_t pc;
    bool changed = false;
    *out_changed = false;
    if (fn_has_exception_ops(fn)) {
        return true;
    }
    if (!bc_analyze_checks(mod, fn, &flags, err)) {
        return false;
    }
    if (flags == NULL) {
        return true;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        if (op == BC_ARRAY_GET && (flags[pc] & BC_PROOF_BOUNDS) != 0) {
            ins->op = (uint8_t)BC_ARRAY_GET_NC;
            stats->bounds_elided++;
            changed = true;
        } else if (op == BC_ARRAY_SET_LOCAL &&
                   (flags[pc] & BC_PROOF_BOUNDS) != 0) {
            ins->op = (uint8_t)BC_ARRAY_SET_LOCAL_NC;
            stats->bounds_elided++;
            changed = true;
        } else if (op_flag_eligible(op) &&
                   (ins->operand & BC_OPF_NOCHECK) == 0) {
            if (op_is_overflow_check(op) &&
                (flags[pc] & BC_PROOF_OVERFLOW) != 0) {
                ins->operand |= BC_OPF_NOCHECK;
                stats->overflow_elided++;
                changed = true;
            } else if (!op_is_overflow_check(op) &&
                       (flags[pc] & BC_PROOF_DIV) != 0) {
                ins->operand |= BC_OPF_NOCHECK;
                stats->div_elided++;
                changed = true;
            }
        }
    }
    free(flags);
    *out_changed = changed;
    return true;
}

static void add_round_stats(BcFunction *fn, const OptStats *delta) {
    fn->opt_folded += delta->folded;
    fn->opt_elided += delta->elided;
    fn->opt_removed += delta->removed;
    fn->opt_overflow_elided += delta->overflow_elided;
    fn->opt_div_elided += delta->div_elided;
    fn->opt_bounds_elided += delta->bounds_elided;
    fn->opt_copies_removed += delta->copies_removed;
    fn->opt_scalar_replaced += delta->scalar_replaced;
    fn->opt_const_propagated += delta->const_propagated;
    fn->opt_dead_stores += delta->dead_stores;
}

static OptStats stats_delta(const OptStats *after, const OptStats *before) {
    OptStats d;
    memset(&d, 0, sizeof(d));
    d.folded = after->folded - before->folded;
    d.elided = after->elided - before->elided;
    d.removed = after->removed - before->removed;
    d.inlined = after->inlined - before->inlined;
    d.overflow_elided = after->overflow_elided - before->overflow_elided;
    d.div_elided = after->div_elided - before->div_elided;
    d.bounds_elided = after->bounds_elided - before->bounds_elided;
    d.copies_removed = after->copies_removed - before->copies_removed;
    d.scalar_replaced = after->scalar_replaced - before->scalar_replaced;
    d.const_propagated = after->const_propagated -
                         before->const_propagated;
    d.dead_stores = after->dead_stores - before->dead_stores;
    return d;
}

static bool stats_nonzero(const OptStats *d) {
    return d->folded != 0 || d->elided != 0 || d->removed != 0 ||
           d->inlined != 0 || d->overflow_elided != 0 ||
           d->div_elided != 0 || d->bounds_elided != 0 ||
           d->copies_removed != 0 || d->scalar_replaced != 0 ||
           d->const_propagated != 0 || d->dead_stores != 0;
}

static AEGIR_THREAD_LOCAL char opt_verify_err[512];

static const char *stats_phase_name(const char *phase) {
    return phase != NULL ? phase : "after";
}

/* Identifies the code and locals of a function between rounds. */
static uint64_t function_fingerprint(const BcFunction *fn) {
    uint64_t h = UINT64_C(0x9E3779B97F4A7C15) ^ fn->code_len ^
                 ((uint64_t)fn->local_count << 32);
    uint32_t i;
    for (i = 0; i < fn->local_count; i++) {
        h = (h ^ fn->local_types[i]) * UINT64_C(0xFF51AFD7ED558CCD);
        h ^= h >> 32;
    }
    for (i = 0; i < fn->code_len; i++) {
        const BcInstr *ins = &fn->code[i];
        h = (h ^ ins->op ^ ((uint64_t)ins->operand << 16)) *
            UINT64_C(0xFF51AFD7ED558CCD);
        h ^= h >> 32;
        h = (h ^ ins->imm) * UINT64_C(0xC4CEB9FE1A85EC53);
        h ^= h >> 32;
        h = (h ^ ins->line ^ ((uint64_t)ins->col << 32)) *
            UINT64_C(0x9FB21C651E98DF25);
        h ^= h >> 32;
    }
    return h;
}

/* Fail closed with a pass/function context when a pass leaves invalid IR.
 * Functions marked in settled (may be NULL) were not touched since the last
 * check of the whole module.
 * The returned detail string is static storage valid until the next check. */
static bool verify_stage(const BcModule *mod, bool require_main,
                         const bool *settled, const char *phase,
                         const char *pass, const BcFunction *fn,
                         const char **err) {
    const char *detail = NULL;
    bool ok = bc_verify_except(mod, require_main, settled, &detail);
    if (ok) {
        return true;
    }
    if (fn != NULL) {
        (void)snprintf(opt_verify_err, sizeof(opt_verify_err),
                       "optimizer invariant failed: module invalid %s pass "
                       "'%s' in function '%.*s': %s",
                       stats_phase_name(phase), pass, (int)fn->name_len,
                       fn->name != NULL ? (const char *)fn->name : "",
                       detail != NULL ? detail : "invalid module");
    } else {
        (void)snprintf(opt_verify_err, sizeof(opt_verify_err),
                       "optimizer invariant failed: module invalid %s pass "
                       "'%s': %s",
                       stats_phase_name(phase), pass,
                       detail != NULL ? detail : "invalid module");
    }
    *err = opt_verify_err;
    return false;
}

static bool optimize_module_impl(BcModule *mod, int opt_level,
                                 bool check_elision, bool enable_inlining,
                                 OptStats *stats, const char **err,
                                 bool require_main) {
    OptStats local;
    const char *dummy = NULL;
    uint32_t fi;
    int round;
    int inround;
    bool *settled = NULL;
    uint64_t *prints = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    memset(&local, 0, sizeof(local));
    if (mod == NULL) {
        *err = "null module";
        return false;
    }
    if (opt_level <= 0) {
        if (stats != NULL) {
            *stats = local;
        }
        return true;
    }
    if (!verify_stage(mod, require_main, NULL, "before", "pipeline", NULL, err)) {
        return false;
    }
    /* A pass starts from the module its predecessor left, which was checked
     * then, so each pass is only checked after it ran. */
    /* Remove unreachable instructions before inlining so copied callee
     * bodies contain only reachable CFG blocks (unreachable blocks in a
     * callee would otherwise be seeded with an empty stack on inline and
     * could disagree with the caller's stack at joins). */
    for (fi = 0; fi < mod->nfuncs; fi++) {
        BcFunction *fn = &mod->funcs[fi];
        OptStats before;
        OptStats delta;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        before = local;
        if (!pass_dce(mod, fn, &local, err)) {
            return false;
        }
        delta = stats_delta(&local, &before);
        add_round_stats(fn, &delta);
    }
    if (!verify_stage(mod, require_main, NULL, "after", "dce", NULL, err)) {
        return false;
    }
    /* Inlining is a module-level pass; verify before and after each round. */
    for (inround = 0; enable_inlining && inround < INLINE_MAX_ROUNDS;
         inround++) {
        bool inchanged = false;
        if (!inline_module_round(mod, &local, &inchanged, err)) {
            return false;
        }
        if (!verify_stage(mod, require_main, NULL, "after", "inline", NULL, err)) {
            return false;
        }
        if (!inchanged) {
            break;
        }
    }
    /* Scalar replacement of non-escaping local structs before the fixpoint
     * loop so newly exposed scalar fields benefit from all scalar passes. */
    for (fi = 0; fi < mod->nfuncs; fi++) {
        BcFunction *fn = &mod->funcs[fi];
        OptStats before;
        OptStats delta;
        bool sroa_changed = false;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        before = local;
        if (!pass_sroa(mod, fn, &local, &sroa_changed, err)) {
            return false;
        }
        delta = stats_delta(&local, &before);
        add_round_stats(fn, &delta);
        (void)sroa_changed;
    }
    if (!verify_stage(mod, require_main, NULL, "after", "sroa", NULL, err)) {
        return false;
    }
    /* Each function pass runs over the whole module as one verified pass. A
     * pass sees only the function and the signatures of its callees, so a
     * function that a whole round left alone is settled. */
    settled = (bool *)calloc((size_t)mod->nfuncs + 1u, sizeof(bool));
    prints = (uint64_t *)calloc((size_t)mod->nfuncs + 1u, sizeof(uint64_t));
    if (settled == NULL || prints == NULL) {
        *err = "out of memory optimizing module";
        goto fail;
    }
    for (fi = 0; fi < mod->nfuncs; fi++) {
        if ((mod->funcs[fi].flags & BC_FUNC_EXTERN) != 0) {
            settled[fi] = true;
        } else {
            prints[fi] = function_fingerprint(&mod->funcs[fi]);
        }
    }
    for (round = 0; round < 8; round++) {
        bool round_changed = false;
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            if (settled[fi]) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_peephole(mod, fn, check_elision, &local, err)) {
                goto fail;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (fn->code_len != before_len || stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, settled, "after", "peephole", NULL,
                          err)) {
            goto fail;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            if (settled[fi]) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_dce(mod, fn, &local, err)) {
                goto fail;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (fn->code_len != before_len || stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, settled, "after", "dce", NULL, err)) {
            goto fail;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            if (settled[fi]) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_local_copy(mod, fn, &local, err)) {
                goto fail;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (fn->code_len != before_len || stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, settled, "after", "local_copy", NULL,
                          err)) {
            goto fail;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            bool ssa_changed = false;
            if (settled[fi]) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_ssa_cfg(mod, fn, &local, &ssa_changed, err)) {
                goto fail;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (ssa_changed || fn->code_len != before_len ||
                stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, settled, "after", "ssa_cfg", NULL,
                          err)) {
            goto fail;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            bool gvn_changed = false;
            if (settled[fi]) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_ssa_gvn(mod, fn, &local, &gvn_changed, err)) {
                goto fail;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (gvn_changed || fn->code_len != before_len ||
                stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, settled, "after", "ssa_gvn", NULL,
                          err)) {
            goto fail;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            bool licm_changed = false;
            if (settled[fi]) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_licm(mod, fn, &local, &licm_changed, err)) {
                goto fail;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (licm_changed || fn->code_len != before_len ||
                stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, settled, "after", "licm", NULL, err)) {
            goto fail;
        }
        if (!round_changed) {
            break;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            uint64_t print;
            if (settled[fi]) {
                continue;
            }
            print = function_fingerprint(&mod->funcs[fi]);
            settled[fi] = print == prints[fi];
            prints[fi] = print;
        }
    }
    free(settled);
    free(prints);
    /* Run proof-backed check elision once on the final optimized IR. */
    if (check_elision) {
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            bool elided_changed = false;
            if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                continue;
            }
            before = local;
            if (!pass_check_elision(mod, fn, &local, &elided_changed, err)) {
                return false;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            (void)elided_changed;
        }
    }
    if (!verify_stage(mod, require_main, NULL, "after",
                      check_elision ? "check_elision" : "pipeline", NULL,
                      err)) {
        return false;
    }
    if (stats != NULL) {
        *stats = local;
    }
    return true;
fail:
    free(settled);
    free(prints);
    return false;
}

bool optimize_module(BcModule *mod, int opt_level, bool check_elision,
                     OptStats *stats, const char **err) {
    return optimize_module_impl(mod, opt_level, check_elision, true, stats, err,
                                true);
}

bool optimize_module_ex(BcModule *mod, int opt_level, bool check_elision,
                        bool enable_inlining, OptStats *stats,
                        const char **err) {
    return optimize_module_impl(mod, opt_level, check_elision,
                                enable_inlining, stats, err, true);
}

bool optimize_module_library(BcModule *mod, int opt_level, bool check_elision,
                             OptStats *stats, const char **err) {
    return optimize_module_impl(mod, opt_level, check_elision, true, stats, err,
                                false);
}
