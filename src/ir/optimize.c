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
        if ((BcOp)fn->code[i].op >= BC_THROW) {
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
    if (fn_has_exception_ops(caller)) {
        return false;
    }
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
                !fn_has_exception_ops(callee) &&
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
            if (is_jump(op)) {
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
/* SSA-based constant propagation and dead-store elimination           */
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
    if (ssa.available && ssa.neligible > 0u && ssa.nversions > 0u) {
        uint32_t nv = ssa.nversions;
        uint8_t *kind = (uint8_t *)calloc((size_t)nv + 1u, 1u);
        uint8_t *cop = (uint8_t *)calloc((size_t)nv + 1u, 1u);
        uint32_t *copnd = (uint32_t *)calloc((size_t)nv + 1u,
                                             sizeof(uint32_t));
        uint64_t *cimm = (uint64_t *)calloc((size_t)nv + 1u,
                                            sizeof(uint64_t));
        uint32_t pc;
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
                if (kind[v] != 0u || !ver->copy_valid) {
                    continue;
                }
                src = ver->copy_src_version;
                if (src == 0u || src > nv || kind[src] == 0u) {
                    continue;
                }
                if (!local_type_matches_push(fn, ver->slot, (BcOp)cop[src])) {
                    continue;
                }
                kind[v] = 1;
                cop[v] = cop[src];
                copnd[v] = copnd[src];
                cimm[v] = cimm[src];
                progress = true;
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
            changed = true;
        }
        free(kind);
        free(cop);
        free(copnd);
        free(cimm);
        if (changed) {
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
    if (ssa.available && ssa.neligible > 0u) {
        uint32_t n = fn->code_len;
        uint32_t pairs = 0;
        uint32_t pc;
        del = (uint8_t *)calloc(n == 0 ? 1u : (size_t)n, 1u);
        map = (uint32_t *)malloc((n == 0 ? 1u : (size_t)n) *
                                 sizeof(uint32_t));
        if (del == NULL || map == NULL) {
            *err = "out of memory in SSA dead-store elimination";
            goto fail;
        }
        for (pc = 1u; pc < n; pc++) {
            const BcInstr *ins = &fn->code[pc];
            const BcInstr *prev = &fn->code[pc - 1u];
            uint32_t slot;
            uint32_t b;
            uint32_t dv;
            if ((BcOp)ins->op != BC_STORE) {
                continue;
            }
            slot = ins->operand;
            if (slot >= ssa.nloc ||
                ssa.slot_index[slot] >= ssa.neligible) {
                continue;
            }
            b = cfg.pc_block[pc];
            if (!cfg.blocks[b].reachable ||
                cfg.pc_block[pc - 1u] != b) {
                continue;
            }
            if (!is_const_push((BcOp)prev->op) &&
                (BcOp)prev->op != BC_LOAD) {
                continue;
            }
            dv = ssa.instrs[pc].def_version;
            if (dv == 0u || dv > ssa.nversions ||
                ssa.versions[dv - 1u].use_count != 0u) {
                continue;
            }
            if (del[pc - 1u] || del[pc]) {
                continue;
            }
            del[pc - 1u] = 1;
            del[pc] = 1;
            pairs++;
        }
        if (pairs > 0u) {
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
            stats->dead_stores += pairs;
            changed = true;
        }
        free(del);
        free(map);
        del = NULL;
        map = NULL;
    }
    if (changed) {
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
    if (have_cfg) {
        ir_cfg_destroy(&cfg);
    }
    if (have_ssa) {
        ir_ssa_destroy(&ssa);
    }
    *out_changed = changed;
    return true;
fail:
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

/* Fail closed with a pass/function context when a pass leaves invalid IR.
 * The returned detail string is static storage valid until the next check. */
static bool verify_stage(const BcModule *mod, bool require_main,
                         const char *phase, const char *pass,
                         const BcFunction *fn, const char **err) {
    const char *detail = NULL;
    bool ok = require_main ? bc_verify(mod, &detail)
                           : bc_verify_library(mod, &detail);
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
    if (!verify_stage(mod, require_main, "before", "pipeline", NULL, err)) {
        return false;
    }
    /* Remove unreachable instructions before inlining so copied callee
     * bodies contain only reachable CFG blocks (unreachable blocks in a
     * callee would otherwise be seeded with an empty stack on inline and
     * could disagree with the caller's stack at joins). */
    if (!verify_stage(mod, require_main, "before", "dce", NULL, err)) {
        return false;
    }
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
    if (!verify_stage(mod, require_main, "after", "dce", NULL, err)) {
        return false;
    }
    /* Inlining is a module-level pass; verify before and after each round. */
    for (inround = 0; enable_inlining && inround < INLINE_MAX_ROUNDS;
         inround++) {
        bool inchanged = false;
        if (!verify_stage(mod, require_main, "before", "inline", NULL, err)) {
            return false;
        }
        if (!inline_module_round(mod, &local, &inchanged, err)) {
            return false;
        }
        if (!verify_stage(mod, require_main, "after", "inline", NULL, err)) {
            return false;
        }
        if (!inchanged) {
            break;
        }
    }
    /* Each function pass runs over the whole module as one verified pass. */
    for (round = 0; round < 8; round++) {
        bool round_changed = false;
        if (!verify_stage(mod, require_main, "before", "peephole", NULL,
                          err)) {
            return false;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_peephole(mod, fn, check_elision, &local, err)) {
                return false;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (fn->code_len != before_len || stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, "after", "peephole", NULL,
                          err)) {
            return false;
        }
        if (!verify_stage(mod, require_main, "before", "dce", NULL, err)) {
            return false;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_dce(mod, fn, &local, err)) {
                return false;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (fn->code_len != before_len || stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, "after", "dce", NULL, err)) {
            return false;
        }
        if (!verify_stage(mod, require_main, "before", "local_copy", NULL,
                          err)) {
            return false;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_local_copy(mod, fn, &local, err)) {
                return false;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (fn->code_len != before_len || stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, "after", "local_copy", NULL,
                          err)) {
            return false;
        }
        if (!verify_stage(mod, require_main, "before", "ssa_cfg", NULL,
                          err)) {
            return false;
        }
        for (fi = 0; fi < mod->nfuncs; fi++) {
            BcFunction *fn = &mod->funcs[fi];
            OptStats before;
            OptStats delta;
            uint32_t before_len;
            bool ssa_changed = false;
            if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                continue;
            }
            before = local;
            before_len = fn->code_len;
            if (!pass_ssa_cfg(mod, fn, &local, &ssa_changed, err)) {
                return false;
            }
            delta = stats_delta(&local, &before);
            add_round_stats(fn, &delta);
            if (ssa_changed || fn->code_len != before_len ||
                stats_nonzero(&delta)) {
                round_changed = true;
            }
        }
        if (!verify_stage(mod, require_main, "after", "ssa_cfg", NULL,
                          err)) {
            return false;
        }
        if (check_elision) {
            if (!verify_stage(mod, require_main, "before", "check_elision",
                              NULL, err)) {
                return false;
            }
            for (fi = 0; fi < mod->nfuncs; fi++) {
                BcFunction *fn = &mod->funcs[fi];
                OptStats before;
                OptStats delta;
                uint32_t before_len;
                bool elided_changed = false;
                if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                    continue;
                }
                before = local;
                before_len = fn->code_len;
                if (!pass_check_elision(mod, fn, &local, &elided_changed,
                                        err)) {
                    return false;
                }
                delta = stats_delta(&local, &before);
                add_round_stats(fn, &delta);
                if (elided_changed || fn->code_len != before_len ||
                    stats_nonzero(&delta)) {
                    round_changed = true;
                }
            }
            if (!verify_stage(mod, require_main, "after", "check_elision",
                              NULL, err)) {
                return false;
            }
        }
        if (!round_changed) {
            break;
        }
    }
    if (!verify_stage(mod, require_main, "after", "pipeline", NULL, err)) {
        return false;
    }
    if (stats != NULL) {
        *stats = local;
    }
    return true;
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
