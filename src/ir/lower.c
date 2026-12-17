#include "ir/lower.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/diag.h"
#include "common/util.h"

#define LOWER_MAX_LOOPS 300u

typedef struct InsVec {
    BcInstr *items;
    uint32_t len;
    uint32_t cap;
} InsVec;

typedef struct LoopFrame {
    uint32_t continue_target;
    uint32_t *break_patches;
    size_t break_count;
    size_t break_cap;
} LoopFrame;

typedef struct Lower {
    const Program *prog;
    BcModule *mod;
    BcFunction *cur_fn;
    uint32_t str_cap;
    InsVec code;
    LoopFrame loops[LOWER_MAX_LOOPS];
    size_t loop_top;
} Lower;

_Noreturn static void lower_fail(const char *detail) {
    internal_error_fatal(detail);
}

static uint64_t i64_to_bits(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static void code_reserve(Lower *l, uint32_t need) {
    InsVec *v = &l->code;
    if (need <= v->cap) {
        return;
    }
    {
        uint32_t new_cap = v->cap == 0 ? 64u : v->cap;
        size_t bytes = 0;
        BcInstr *tmp;
        while (new_cap < need) {
            if (new_cap > UINT32_MAX / 2u) {
                new_cap = need;
                break;
            }
            new_cap *= 2u;
        }
        if (util_mul_overflow((size_t)new_cap, sizeof(BcInstr), &bytes)) {
            lower_fail("bytecode size overflow");
        }
        tmp = (BcInstr *)realloc(v->items, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        v->items = tmp;
        v->cap = new_cap;
    }
}

static uint32_t emit(Lower *l, BcOp op, uint32_t operand, uint64_t imm) {
    InsVec *v = &l->code;
    uint32_t idx;
    if (v->len == UINT32_MAX) {
        lower_fail("too many bytecode instructions");
    }
    code_reserve(l, v->len + 1u);
    idx = v->len;
    v->items[idx].op = (uint8_t)op;
    v->items[idx].operand = operand;
    v->items[idx].imm = imm;
    v->len++;
    return idx;
}

static void patch(Lower *l, uint32_t idx, uint32_t target) {
    if ((size_t)idx >= (size_t)l->code.len) {
        lower_fail("invalid bytecode patch index");
    }
    l->code.items[idx].operand = target;
}

static uint32_t add_string(Lower *l, const uint8_t *data, size_t len) {
    BcModule *mod = l->mod;
    BcString *s;
    uint32_t idx;
    if (len > BC_MAX_STRING_LEN) {
        lower_fail("string constant exceeds 65535 bytes");
    }
    if (mod->nstrings == UINT32_MAX) {
        lower_fail("too many string constants");
    }
    if ((size_t)mod->nstrings == (size_t)l->str_cap) {
        uint32_t new_cap = l->str_cap == 0 ? 8u : l->str_cap;
        size_t bytes = 0;
        BcString *tmp;
        while ((size_t)new_cap <= (size_t)mod->nstrings) {
            if (new_cap > UINT32_MAX / 2u) {
                new_cap = mod->nstrings + 1u;
                break;
            }
            new_cap *= 2u;
        }
        if (util_mul_overflow((size_t)new_cap, sizeof(BcString), &bytes)) {
            lower_fail("string table size overflow");
        }
        tmp = (BcString *)realloc(mod->strings, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        mod->strings = tmp;
        l->str_cap = new_cap;
    }
    idx = mod->nstrings;
    s = &mod->strings[idx];
    s->len = (uint32_t)len;
    s->data = NULL;
    if (len > 0) {
        if (data == NULL) {
            lower_fail("missing string constant bytes");
        }
        s->data = (uint8_t *)malloc(len);
        if (s->data == NULL) {
            lower_fail("out of memory while lowering");
        }
        memcpy(s->data, data, len);
    }
    mod->nstrings++;
    return idx;
}

static void loop_break_add(Lower *l, LoopFrame *lf, uint32_t idx) {
    if (lf->break_count == lf->break_cap) {
        size_t new_cap = lf->break_cap == 0 ? 8u : lf->break_cap * 2u;
        size_t bytes = 0;
        uint32_t *tmp;
        if (new_cap < lf->break_cap ||
            util_mul_overflow(new_cap, sizeof(uint32_t), &bytes)) {
            lower_fail("break patch table overflow");
        }
        tmp = (uint32_t *)realloc(lf->break_patches, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        lf->break_patches = tmp;
        lf->break_cap = new_cap;
    }
    lf->break_patches[lf->break_count++] = idx;
    (void)l;
}

static void emit_push_bool(Lower *l, bool value) {
    (void)emit(l, BC_PUSH_BOOL, 0, value ? 1u : 0u);
}

static void emit_int_const(Lower *l, Type t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    switch (t) {
    case TY_I32: {
        int64_t v;
        if (neg) {
            if (mag > UINT64_C(2147483648)) {
                lower_fail("i32 literal out of range during lowering");
            }
            v = -(int64_t)mag;
        } else {
            if (mag > UINT64_C(2147483647)) {
                lower_fail("i32 literal out of range during lowering");
            }
            v = (int64_t)mag;
        }
        (void)emit(l, BC_PUSH_I32, 0, i64_to_bits(v));
        return;
    }
    case TY_I64: {
        int64_t v;
        if (neg) {
            if (mag == UINT64_C(9223372036854775808)) {
                v = INT64_MIN;
            } else {
                if (mag > (uint64_t)INT64_MAX) {
                    lower_fail("i64 literal out of range during lowering");
                }
                v = -(int64_t)mag;
            }
        } else {
            if (mag > (uint64_t)INT64_MAX) {
                lower_fail("i64 literal out of range during lowering");
            }
            v = (int64_t)mag;
        }
        (void)emit(l, BC_PUSH_I64, 0, i64_to_bits(v));
        return;
    }
    case TY_U32:
        if (neg || mag > UINT64_C(4294967295)) {
            lower_fail("u32 literal out of range during lowering");
        }
        (void)emit(l, BC_PUSH_U32, 0, mag);
        return;
    case TY_U64:
        if (neg) {
            lower_fail("u64 literal out of range during lowering");
        }
        (void)emit(l, BC_PUSH_U64, 0, mag);
        return;
    default:
        lower_fail("integer constant with non-integer type");
    }
}

static BcOp arith_opcode(BinOp op, Type t) {
    switch (op) {
    case BIN_ADD:
        switch (t) {
        case TY_I32: return BC_ADD_I32;
        case TY_I64: return BC_ADD_I64;
        case TY_U32: return BC_ADD_U32;
        case TY_U64: return BC_ADD_U64;
        default: break;
        }
        break;
    case BIN_SUB:
        switch (t) {
        case TY_I32: return BC_SUB_I32;
        case TY_I64: return BC_SUB_I64;
        case TY_U32: return BC_SUB_U32;
        case TY_U64: return BC_SUB_U64;
        default: break;
        }
        break;
    case BIN_MUL:
        switch (t) {
        case TY_I32: return BC_MUL_I32;
        case TY_I64: return BC_MUL_I64;
        case TY_U32: return BC_MUL_U32;
        case TY_U64: return BC_MUL_U64;
        default: break;
        }
        break;
    case BIN_DIV:
        switch (t) {
        case TY_I32: return BC_DIV_I32;
        case TY_I64: return BC_DIV_I64;
        case TY_U32: return BC_DIV_U32;
        case TY_U64: return BC_DIV_U64;
        default: break;
        }
        break;
    case BIN_MOD:
        switch (t) {
        case TY_I32: return BC_MOD_I32;
        case TY_I64: return BC_MOD_I64;
        case TY_U32: return BC_MOD_U32;
        case TY_U64: return BC_MOD_U64;
        default: break;
        }
        break;
    default:
        break;
    }
    lower_fail("invalid arithmetic operator");
}

static BcOp rel_opcode(BinOp op, Type t) {
    bool is_signed = (t == TY_I32 || t == TY_I64);
    bool is_32 = (t == TY_I32 || t == TY_U32);
    switch (op) {
    case BIN_LT:
        if (is_signed) {
            return is_32 ? BC_LT_I32 : BC_LT_I64;
        }
        return is_32 ? BC_LT_U32 : BC_LT_U64;
    case BIN_LE:
        if (is_signed) {
            return is_32 ? BC_LE_I32 : BC_LE_I64;
        }
        return is_32 ? BC_LE_U32 : BC_LE_U64;
    case BIN_GT:
        if (is_signed) {
            return is_32 ? BC_GT_I32 : BC_GT_I64;
        }
        return is_32 ? BC_GT_U32 : BC_GT_U64;
    case BIN_GE:
        if (is_signed) {
            return is_32 ? BC_GE_I32 : BC_GE_I64;
        }
        return is_32 ? BC_GE_U32 : BC_GE_U64;
    default:
        break;
    }
    lower_fail("invalid relational operator");
}

static BcOp eq_opcode(BinOp op, Type t) {
    bool is_eq = (op == BIN_EQ);
    switch (t) {
    case TY_I32: return is_eq ? BC_EQ_I32 : BC_NE_I32;
    case TY_I64: return is_eq ? BC_EQ_I64 : BC_NE_I64;
    case TY_U32: return is_eq ? BC_EQ_U32 : BC_NE_U32;
    case TY_U64: return is_eq ? BC_EQ_U64 : BC_NE_U64;
    case TY_BOOL: return is_eq ? BC_EQ_BOOL : BC_NE_BOOL;
    default:
        break;
    }
    lower_fail("invalid equality operand type");
}

static void lower_expr(Lower *l, Expr *e);
static void lower_stmt(Lower *l, Stmt *st);

static void lower_expr(Lower *l, Expr *e) {
    if (e == NULL) {
        lower_fail("missing expression during lowering");
    }
    if (e->has_int_const) {
        if (e->resolved_type == TY_UNKNOWN) {
            lower_fail("constant expression has no resolved type");
        }
        emit_int_const(l, e->resolved_type, e->int_const_neg, e->int_const_mag);
        return;
    }
    switch (e->kind) {
    case EX_INT:
        lower_fail("integer literal was not annotated as a constant");
        break;
    case EX_BOOL:
        emit_push_bool(l, e->u.bool_lit.value);
        break;
    case EX_STR: {
        uint32_t idx = add_string(l, e->u.str_lit.data, e->u.str_lit.len);
        (void)emit(l, BC_PUSH_STR, idx, 0);
        break;
    }
    case EX_VAR:
        (void)emit(l, BC_LOAD, e->local_slot, 0);
        break;
    case EX_CALL: {
        size_t i;
        for (i = 0; i < e->u.call.nargs; i++) {
            lower_expr(l, e->u.call.args[i]);
        }
        if (e->call_is_builtin) {
            (void)emit(l, BC_CALL_BUILTIN, e->call_target, 0);
        } else {
            (void)emit(l, BC_CALL, e->call_target, 0);
        }
        break;
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_NEG) {
            lower_expr(l, e->u.unary.operand);
            if (e->resolved_type == TY_I32) {
                (void)emit(l, BC_NEG_I32, 0, 0);
            } else if (e->resolved_type == TY_I64) {
                (void)emit(l, BC_NEG_I64, 0, 0);
            } else {
                lower_fail("unary minus with invalid resolved type");
            }
        } else {
            lower_expr(l, e->u.unary.operand);
            (void)emit(l, BC_NOT_BOOL, 0, 0);
        }
        break;
    case EX_GROUP:
        lower_expr(l, e->u.group.inner);
        break;
    case EX_CHAIN: {
        Expr *first = e->u.chain.first;
        size_t count = e->u.chain.count;
        BinOp op0;
        if (count == 0 || e->u.chain.ops == NULL || e->u.chain.rest == NULL) {
            lower_fail("empty expression chain during lowering");
        }
        op0 = e->u.chain.ops[0].op;
        if (op0 == BIN_AND || op0 == BIN_OR) {
            bool is_and = (op0 == BIN_AND);
            uint32_t *jumps = (uint32_t *)malloc(count * sizeof(uint32_t));
            size_t i;
            uint32_t jend;
            uint32_t branch_label;
            uint32_t end_label;
            if (jumps == NULL) {
                lower_fail("out of memory while lowering");
            }
            for (i = 0; i < count; i++) {
                if (e->u.chain.ops[i].op != op0) {
                    free(jumps);
                    lower_fail("mixed logical operators in one chain");
                }
            }
            lower_expr(l, first);
            for (i = 0; i < count; i++) {
                jumps[i] = emit(l, is_and ? BC_JMP_IF_FALSE : BC_JMP_IF_TRUE,
                                0, 0);
                lower_expr(l, e->u.chain.rest[i]);
            }
            jend = emit(l, BC_JMP, 0, 0);
            branch_label = l->code.len;
            for (i = 0; i < count; i++) {
                patch(l, jumps[i], branch_label);
            }
            free(jumps);
            emit_push_bool(l, !is_and);
            end_label = l->code.len;
            patch(l, jend, end_label);
        } else {
            Type acc_ty = first->resolved_type;
            size_t i;
            if (acc_ty == TY_UNKNOWN) {
                lower_fail("expression chain operand has no resolved type");
            }
            lower_expr(l, first);
            for (i = 0; i < count; i++) {
                Expr *rhs = e->u.chain.rest[i];
                BinOp op = e->u.chain.ops[i].op;
                Type rhs_ty = rhs->resolved_type;
                if (rhs_ty == TY_UNKNOWN) {
                    lower_fail("chain operand has no resolved type");
                }
                lower_expr(l, rhs);
                switch (op) {
                case BIN_ADD:
                case BIN_SUB:
                case BIN_MUL:
                case BIN_DIV:
                case BIN_MOD:
                    if (acc_ty != rhs_ty || !type_is_integer(acc_ty)) {
                        lower_fail("arithmetic chain type mismatch");
                    }
                    (void)emit(l, arith_opcode(op, acc_ty), 0, 0);
                    break;
                case BIN_LT:
                case BIN_LE:
                case BIN_GT:
                case BIN_GE:
                    if (acc_ty != rhs_ty || !type_is_integer(acc_ty)) {
                        lower_fail("relational chain type mismatch");
                    }
                    (void)emit(l, rel_opcode(op, acc_ty), 0, 0);
                    acc_ty = TY_BOOL;
                    break;
                case BIN_EQ:
                case BIN_NE:
                    if (acc_ty != rhs_ty ||
                        (!type_is_integer(acc_ty) && acc_ty != TY_BOOL)) {
                        lower_fail("equality chain type mismatch");
                    }
                    (void)emit(l, eq_opcode(op, acc_ty), 0, 0);
                    acc_ty = TY_BOOL;
                    break;
                case BIN_AND:
                case BIN_OR:
                    lower_fail("unexpected logical operator in value chain");
                }
            }
        }
        break;
    }
    }
}

static void lower_block_items(Lower *l, Stmt *block) {
    size_t i;
    for (i = 0; i < block->u.block.count; i++) {
        lower_stmt(l, block->u.block.items[i]);
    }
}

static void lower_stmt(Lower *l, Stmt *st) {
    switch (st->kind) {
    case ST_BLOCK:
        lower_block_items(l, st);
        break;
    case ST_LOCAL:
        lower_expr(l, st->u.local.init);
        (void)emit(l, BC_STORE, st->u.local.slot, 0);
        break;
    case ST_IF: {
        uint32_t jfalse;
        lower_expr(l, st->u.if_s.cond);
        jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
        lower_stmt(l, st->u.if_s.then_stmt);
        if (st->u.if_s.else_stmt != NULL) {
            uint32_t jend = emit(l, BC_JMP, 0, 0);
            uint32_t else_label = l->code.len;
            patch(l, jfalse, else_label);
            lower_stmt(l, st->u.if_s.else_stmt);
            patch(l, jend, l->code.len);
        } else {
            patch(l, jfalse, l->code.len);
        }
        break;
    }
    case ST_WHILE: {
        uint32_t loop_start = l->code.len;
        uint32_t jfalse;
        uint32_t loop_end;
        LoopFrame *lf;
        size_t i;
        if (l->loop_top >= LOWER_MAX_LOOPS) {
            lower_fail("loop nesting overflow during lowering");
        }
        lower_expr(l, st->u.while_s.cond);
        jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
        lf = &l->loops[l->loop_top++];
        lf->continue_target = loop_start;
        lf->break_patches = NULL;
        lf->break_count = 0;
        lf->break_cap = 0;
        lower_stmt(l, st->u.while_s.body);
        (void)emit(l, BC_JMP, loop_start, 0);
        loop_end = l->code.len;
        patch(l, jfalse, loop_end);
        for (i = 0; i < lf->break_count; i++) {
            patch(l, lf->break_patches[i], loop_end);
        }
        free(lf->break_patches);
        lf->break_patches = NULL;
        l->loop_top--;
        break;
    }
    case ST_RETURN:
        if (st->u.return_s.value != NULL) {
            lower_expr(l, st->u.return_s.value);
            (void)emit(l, BC_RETURN_VALUE, 0, 0);
        } else {
            (void)emit(l, BC_RETURN_VOID, 0, 0);
        }
        break;
    case ST_BREAK: {
        uint32_t j;
        if (l->loop_top == 0) {
            lower_fail("break outside loop during lowering");
        }
        j = emit(l, BC_JMP, 0, 0);
        loop_break_add(l, &l->loops[l->loop_top - 1], j);
        break;
    }
    case ST_CONTINUE: {
        if (l->loop_top == 0) {
            lower_fail("continue outside loop during lowering");
        }
        (void)emit(l, BC_JMP, l->loops[l->loop_top - 1].continue_target, 0);
        break;
    }
    case ST_ASSIGN:
        lower_expr(l, st->u.assign.value);
        (void)emit(l, BC_STORE, st->u.assign.slot, 0);
        break;
    case ST_EXPR:
        lower_expr(l, st->u.expr_s.expr);
        if (st->u.expr_s.expr->resolved_type == TY_UNKNOWN) {
            lower_fail("expression statement has no resolved type");
        }
        if (st->u.expr_s.expr->resolved_type != TY_VOID) {
            (void)emit(l, BC_POP, 0, 0);
        }
        break;
    case ST_EMPTY:
        break;
    }
}

bool ir_lower_program(const Program *prog, BcModule **out, const char **err) {
    Lower l;
    BcModule *mod;
    size_t fi;

    *out = NULL;
    *err = NULL;
    if (prog == NULL || prog->nfuncs == 0 || prog->nfuncs > UINT32_MAX ||
        prog->main_index >= prog->nfuncs) {
        *err = "program has no valid function table";
        return false;
    }

    memset(&l, 0, sizeof(l));
    l.prog = prog;
    mod = (BcModule *)calloc(1, sizeof(BcModule));
    if (mod == NULL) {
        *err = "out of memory while lowering";
        return false;
    }
    l.mod = mod;
    mod->main_index = prog->main_index;
    mod->nfuncs = (uint32_t)prog->nfuncs;
    {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)mod->nfuncs, sizeof(BcFunction),
                              &bytes)) {
            free(mod);
            *err = "function table size overflow";
            return false;
        }
        mod->funcs = (BcFunction *)calloc(1, bytes);
        if (mod->funcs == NULL) {
            free(mod);
            *err = "out of memory while lowering";
            return false;
        }
    }

    for (fi = 0; fi < prog->nfuncs; fi++) {
        FunctionDecl *fd = prog->funcs[fi];
        BcFunction *bf = &mod->funcs[fi];
        size_t li;
        if (fd == NULL || fd->body == NULL) {
            bc_module_destroy(mod);
            free(mod);
            *err = "missing function body during lowering";
            return false;
        }
        bf->nparams = (uint32_t)fd->nparams;
        bf->local_count = fd->local_count;
        bf->ret_type = fd->ret_type.type;
        if (bf->nparams > bf->local_count) {
            bc_module_destroy(mod);
            free(mod);
            *err = "function parameter count exceeds locals";
            return false;
        }
        if (bf->local_count > 0) {
            size_t bytes = 0;
            if (fd->local_types == NULL ||
                util_mul_overflow((size_t)bf->local_count, sizeof(Type),
                                  &bytes)) {
                bc_module_destroy(mod);
                free(mod);
                *err = "invalid function local table";
                return false;
            }
            bf->local_types = (Type *)malloc(bytes);
            if (bf->local_types == NULL) {
                bc_module_destroy(mod);
                free(mod);
                *err = "out of memory while lowering";
                return false;
            }
            for (li = 0; li < (size_t)bf->local_count; li++) {
                bf->local_types[li] = fd->local_types[li];
            }
        }
        l.cur_fn = bf;
        l.code.items = NULL;
        l.code.len = 0;
        l.code.cap = 0;
        l.loop_top = 0;
        lower_block_items(&l, fd->body);
        if (bf->ret_type == TY_VOID) {
            (void)emit(&l, BC_RETURN_VOID, 0, 0);
        } else {
            (void)emit(&l, BC_TRAP_INTERNAL, 0, 0);
        }
        bf->code = l.code.items;
        bf->code_len = l.code.len;
        if (bf->code_len == 0) {
            bc_module_destroy(mod);
            free(mod);
            *err = "function lowered to empty code";
            return false;
        }
    }

    *out = mod;
    return true;
}
