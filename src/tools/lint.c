#include "tools/lint.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/io.h"
#include "common/util.h"

static const char *const LINT_CODES[] = {
    "W0101", "W0102", "W0103", "W0104", "W0105", "W0106", "W0199", "W0200"
};

static bool lint_code_known(const char *code) {
    size_t i;
    for (i = 0; i < sizeof(LINT_CODES) / sizeof(LINT_CODES[0]); i++) {
        if (strcmp(LINT_CODES[i], code) == 0) {
            return true;
        }
    }
    return false;
}

void lint_result_init(LintResult *r) {
    memset(r, 0, sizeof(*r));
}

static void issue_free(LintIssue *it) {
    free(it->code);
    free(it->message);
    free(it->fix_text);
}

void lint_result_destroy(LintResult *r) {
    size_t i;
    for (i = 0; i < r->count; i++) {
        issue_free(&r->items[i]);
    }
    free(r->items);
    memset(r, 0, sizeof(*r));
}

static char *dup_str(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)malloc(n);
    if (p != NULL) {
        memcpy(p, s, n);
    }
    return p;
}

static bool lint_push(LintResult *r, const char *code, const char *msg,
                      size_t offset, size_t len, bool has_fix,
                      size_t fix_start, size_t fix_end, const char *fix_text) {
    size_t i;
    for (i = 0; i < r->count; i++) {
        if (r->items[i].offset == offset &&
            strcmp(r->items[i].code, code) == 0) {
            return true; /* deduplicate generic instantiations */
        }
    }
    if (r->count == r->cap) {
        size_t nc = r->cap == 0 ? 16 : r->cap * 2;
        LintIssue *tmp = (LintIssue *)realloc(r->items,
                                               nc * sizeof(LintIssue));
        if (tmp == NULL) {
            return false;
        }
        r->items = tmp;
        r->cap = nc;
    }
    {
        LintIssue *it = &r->items[r->count++];
        memset(it, 0, sizeof(*it));
        it->code = dup_str(code);
        it->message = dup_str(msg);
        it->offset = offset;
        it->len = len == 0 ? 1 : len;
        it->has_fix = has_fix;
        it->fix_start = fix_start;
        it->fix_end = fix_end;
        it->fix_text = fix_text != NULL ? dup_str(fix_text) : NULL;
        if (it->code == NULL || it->message == NULL) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Suppressions                                                        */
/* ------------------------------------------------------------------ */

typedef struct Suppress {
    size_t line;
    char code[8];
    bool valid;
    size_t offset;
} Suppress;

typedef struct SuppressList {
    Suppress *items;
    size_t count;
    size_t cap;
} SuppressList;

static void suppress_parse(const SourceFile *src, SuppressList *out,
                           LintResult *res) {
    size_t line;
    memset(out, 0, sizeof(*out));
    for (line = 1; line <= src->line_count; line++) {
        size_t start = 0;
        size_t end = 0;
        const char *p;
        const char *lim;
        const char *mark;
        source_line_bounds(src, line, &start, &end);
        p = (const char *)src->data + start;
        lim = (const char *)src->data + end;
        while (p < lim) {
            if (p + 1 < lim && p[0] == '/' && p[1] == '/') {
                const char *c = p + 2;
                while (c < lim && (*c == ' ' || *c == '\t')) {
                    c++;
                }
                mark = "lint:";
                if ((size_t)(lim - c) >= 5 && memcmp(c, mark, 5) == 0) {
                    const char *q = c + 5;
                    while (q < lim && (*q == ' ' || *q == '\t')) q++;
                    if ((size_t)(lim - q) >= 5 && memcmp(q, "allow", 5) == 0) {
                        const char *r = q + 5;
                        while (r < lim && (*r == ' ' || *r == '\t')) r++;
                        if (r < lim && *r == '(') {
                            const char *code_start = ++r;
                            while (r < lim && *r != ')' && *r != ' ') r++;
                            if (r < lim && *r == ')') {
                                size_t clen = (size_t)(r - code_start);
                                char code[8];
                                const char *after = r + 1;
                                bool reason_ok = false;
                                if (clen < sizeof(code)) {
                                    memcpy(code, code_start, clen);
                                    code[clen] = '\0';
                                    while (after < lim &&
                                           (*after == ' ' || *after == '\t')) {
                                        after++;
                                    }
                                    if (after < lim && *after == ':') {
                                        const char *reason = after + 1;
                                        while (reason < lim &&
                                               (*reason == ' ' ||
                                                *reason == '\t')) {
                                            reason++;
                                        }
                                        reason_ok = reason < lim;
                                    }
                                } else {
                                    code[0] = '\0';
                                }
                                if (code[0] == '\0' ||
                                    !lint_code_known(code)) {
                                    (void)lint_push(
                                        res, "W0199",
                                        "unknown or malformed lint code in suppression",
                                        start + (size_t)(p - ((const char *)src->data + start)),
                                        (size_t)(lim - p), false, 0, 0, NULL);
                                    (void)lint_push(
                                        res, "W0199",
                                        "suppression comment has invalid syntax",
                                        start + (size_t)(code_start - ((const char *)src->data + start)),
                                        clen == 0 ? 1 : clen, false, 0, 0, NULL);
                                } else if (!reason_ok) {
                                    (void)lint_push(
                                        res, "W0199",
                                        "lint suppression requires a reason after ':'",
                                        start + (size_t)(p - ((const char *)src->data + start)),
                                        (size_t)(lim - p), false, 0, 0, NULL);
                                } else {
                                    if (out->count == out->cap) {
                                        size_t nc = out->cap == 0 ? 8
                                                                  : out->cap * 2;
                                        Suppress *tmp = (Suppress *)realloc(
                                            out->items, nc * sizeof(Suppress));
                                        if (tmp != NULL) {
                                            out->items = tmp;
                                            out->cap = nc;
                                        }
                                    }
                                    if (out->count < out->cap) {
                                        Suppress *sp = &out->items[out->count++];
                                        memset(sp, 0, sizeof(*sp));
                                        sp->line = line;
                                        memcpy(sp->code, code, sizeof(code));
                                        sp->valid = true;
                                        sp->offset = start +
                                            (size_t)(p - ((const char *)src->data + start));
                                    }
                                }
                            }
                        }
                    }
                }
                break;
            }
            p++;
        }
    }
    (void)res;
}

static bool is_suppressed(const SuppressList *sl, const char *code,
                          size_t line) {
    size_t i;
    for (i = 0; i < sl->count; i++) {
        if (!sl->items[i].valid) {
            continue;
        }
        if (strcmp(sl->items[i].code, code) == 0 &&
            (sl->items[i].line == line ||
             sl->items[i].line + 1 == line)) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* AST traversal                                                       */
/* ------------------------------------------------------------------ */

typedef struct LocalDeclRec {
    Ident name;
    uint32_t slot;
    size_t offset;
} LocalDeclRec;

typedef struct LintCtx {
    const AegirCompile *c;
    const Program *prog;
    LintResult res;
    LintResult raw; /* pre-suppression */
    LocalDeclRec *decls;
    size_t ndecls;
    size_t decls_cap;
    uint8_t *used;
    size_t used_len;
    Ident *scope_names[260];
    size_t scope_lens[260];
    size_t scope_caps[260];
    size_t scope_depth;
    bool is_entry;
    const SuppressList *suppress;
} LintCtx;

static bool add_decl(LintCtx *x, Ident name, uint32_t slot, size_t offset) {
    if (slot >= x->used_len) {
        return true;
    }
    if (x->ndecls == x->decls_cap) {
        size_t nc = x->decls_cap == 0 ? 16 : x->decls_cap * 2;
        LocalDeclRec *tmp = (LocalDeclRec *)realloc(
            x->decls, nc * sizeof(LocalDeclRec));
        if (tmp == NULL) {
            return false;
        }
        x->decls = tmp;
        x->decls_cap = nc;
    }
    x->decls[x->ndecls].name = name;
    x->decls[x->ndecls].slot = slot;
    x->decls[x->ndecls].offset = offset;
    x->ndecls++;
    return true;
}

static void push_scope_l(LintCtx *x) {
    if (x->scope_depth >= 260) {
        return;
    }
    x->scope_names[x->scope_depth] = NULL;
    x->scope_lens[x->scope_depth] = 0;
    x->scope_caps[x->scope_depth] = 0;
    x->scope_depth++;
}

static void pop_scope_l(LintCtx *x) {
    if (x->scope_depth == 0) {
        return;
    }
    x->scope_depth--;
    free(x->scope_names[x->scope_depth]);
    x->scope_names[x->scope_depth] = NULL;
    x->scope_lens[x->scope_depth] = 0;
    x->scope_caps[x->scope_depth] = 0;
}

static bool ident_eq_id(Ident a, Ident b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static bool scope_shadowed(const LintCtx *x, Ident name) {
    size_t si;
    size_t i;
    for (si = 0; si + 1 < x->scope_depth; si++) {
        for (i = 0; i < x->scope_lens[si]; i++) {
            if (ident_eq_id(x->scope_names[si][i], name)) {
                return true;
            }
        }
    }
    return false;
}

static void scope_add_l(LintCtx *x, Ident name) {
    size_t si;
    if (x->scope_depth == 0) {
        return;
    }
    si = x->scope_depth - 1;
    if (x->scope_lens[si] == x->scope_caps[si]) {
        size_t nc = x->scope_caps[si] == 0 ? 8 : x->scope_caps[si] * 2;
        Ident *tmp = (Ident *)realloc(x->scope_names[si],
                                       nc * sizeof(Ident));
        if (tmp == NULL) {
            return;
        }
        x->scope_names[si] = tmp;
        x->scope_caps[si] = nc;
    }
    x->scope_names[si][x->scope_lens[si]++] = name;
}

/* Extract `@deprecated <since> <replacement> ...` from the contiguous /// doc
 * block immediately preceding a function declaration. */
static bool func_deprecated(const AegirCompile *c, const FunctionDecl *fn,
                            char *out, size_t cap) {
    const char *path = NULL;
    size_t line = 0;
    size_t col = 0;
    size_t local = 0;
    const SourceModule *mod = NULL;
    size_t i;
    if (fn == NULL || cap == 0) {
        return false;
    }
    if (!aegir_compile_locate(c, fn->name_offset, &path, &line, &col,
                              &local)) {
        return false;
    }
    for (i = 0; i < c->map.nmods; i++) {
        if (strcmp(c->map.mods[i].path, path) == 0) {
            mod = &c->map.mods[i];
            break;
        }
    }
    if (mod == NULL || line <= 1) {
        return false;
    }
    {
        size_t l = line - 1;
        while (l >= 1) {
            size_t ls = 0;
            size_t le = 0;
            const char *p;
            const char *end;
            const char *hit = NULL;
            source_line_bounds(mod->src, l, &ls, &le);
            p = (const char *)mod->src->data + ls;
            end = (const char *)mod->src->data + le;
            while (p < end && (*p == ' ' || *p == '\t')) {
                p++;
            }
            if ((size_t)(end - p) < 3 || p[0] != '/' || p[1] != '/' ||
                p[2] != '/') {
                break;
            }
            {
                const char *q = p;
                while (q + 11 <= end) {
                    if (memcmp(q, "@deprecated", 11) == 0) {
                        hit = q + 11;
                        break;
                    }
                    q++;
                }
            }
            if (hit != NULL) {
                const char *q = hit;
                const char *rs;
                size_t rn;
                while (q < end && (*q == ' ' || *q == '\t')) q++;
                while (q < end && *q != ' ' && *q != '\t') q++;
                while (q < end && (*q == ' ' || *q == '\t')) q++;
                rs = q;
                while (q < end && (isalnum((unsigned char)*q) || *q == '_' ||
                                   *q == ':')) {
                    q++;
                }
                rn = (size_t)(q - rs);
                if (rn > 0 && rn + 1u < cap) {
                    memcpy(out, rs, rn);
                    out[rn] = '\0';
                    return true;
                }
                return false;
            }
            if (l == 1) {
                break;
            }
            l--;
        }
    }
    return false;
}

static void lint_expr(LintCtx *x, Expr *e);
static void lint_stmt(LintCtx *x, Stmt *st, bool control_body);

static const char *expr_source_text(const AegirCompile *c, const Expr *e,
                                    char **out) {
    const char *path = NULL;
    size_t line = 0;
    size_t col = 0;
    size_t local = 0;
    const SourceModule *mod = NULL;
    size_t i;
    *out = NULL;
    if (!aegir_compile_locate(c, e->span.offset, &path, &line, &col,
                              &local)) {
        return NULL;
    }
    for (i = 0; i < c->map.nmods; i++) {
        if (strcmp(c->map.mods[i].path, path) == 0) {
            mod = &c->map.mods[i];
            break;
        }
    }
    if (mod == NULL || local + e->span.len > mod->src->len) {
        return NULL;
    }
    *out = (char *)malloc(e->span.len + 1u);
    if (*out == NULL) {
        return NULL;
    }
    memcpy(*out, mod->src->data + local, e->span.len);
    (*out)[e->span.len] = '\0';
    return *out;
}

static void lint_expr(LintCtx *x, Expr *e) {
    size_t i;
    if (e == NULL) {
        return;
    }
    switch (e->kind) {
    case EX_VAR:
        if (!e->is_const && !e->is_global && !e->is_fn_ref &&
            e->local_slot < x->used_len) {
            x->used[e->local_slot] = 1;
        }
        break;
    case EX_METHOD_CALL:
        lint_expr(x, e->u.method_call.receiver);
        for (i = 0; i < e->u.method_call.nargs; i++) {
            lint_expr(x, e->u.method_call.args[i]);
        }
        break;
    case EX_CALL:
        if (e->call_is_indirect && !e->call_indirect_global &&
            e->call_indirect_slot < x->used_len) {
            x->used[e->call_indirect_slot] = 1;
        }
        for (i = 0; i < e->u.call.nargs; i++) {
            lint_expr(x, e->u.call.args[i]);
        }
        if (e->call_is_indirect && e->call_cb_slot < x->used_len) {
            x->used[e->call_cb_slot] = 1;
        }
        if (!e->call_is_builtin && !e->call_is_indirect &&
            e->call_target < x->prog->nfuncs) {
            char rep[128];
            if (func_deprecated(x->c, x->prog->funcs[e->call_target], rep,
                                sizeof(rep))) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "use of deprecated item: use '%s' instead", rep);
                (void)lint_push(&x->raw, "W0200", msg,
                                e->u.call.callee.offset,
                                e->u.call.callee.len, true,
                                e->u.call.callee.offset,
                                e->u.call.callee.offset +
                                    e->u.call.callee.len,
                                rep);
            }
        }
        break;
    case EX_UNARY:
        lint_expr(x, e->u.unary.operand);
        break;
    case EX_CHAIN:
        lint_expr(x, e->u.chain.first);
        for (i = 0; i < e->u.chain.count; i++) {
            lint_expr(x, e->u.chain.rest[i]);
        }
        break;
    case EX_GROUP:
        lint_expr(x, e->u.group.inner);
        break;
    case EX_FIELD:
        lint_expr(x, e->u.field.base);
        break;
    case EX_BORROW:
        lint_expr(x, e->u.borrow.operand);
        break;
    case EX_CAST:
        lint_expr(x, e->u.cast.operand);
        if (e->u.cast.operand->resolved_type == (TypeId)e->cast_target &&
            e->u.cast.operand->resolved_type != TID_INVALID) {
            char *text = NULL;
            if (expr_source_text(x->c, e->u.cast.operand, &text) != NULL) {
                (void)lint_push(&x->raw, "W0104",
                                "redundant cast to the operand's own type",
                                e->span.offset, e->span.len, true,
                                e->span.offset,
                                e->span.offset + e->span.len, text);
                free(text);
            } else {
                (void)lint_push(&x->raw, "W0104",
                                "redundant cast to the operand's own type",
                                e->span.offset, e->span.len, false, 0, 0,
                                NULL);
            }
        }
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            lint_expr(x, e->u.struct_lit.fields[i].value);
        }
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            lint_expr(x, e->u.variant.args[i]);
        }
        break;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++) {
            lint_expr(x, e->u.spawn.args[i]);
        }
        break;
    case EX_INDEX:
        lint_expr(x, e->u.index.base);
        lint_expr(x, e->u.index.index);
        break;
    case EX_SLICE:
        lint_expr(x, e->u.slice.base);
        lint_expr(x, e->u.slice.lo);
        lint_expr(x, e->u.slice.hi);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            lint_expr(x, e->u.array_lit.items[i]);
        }
        break;
    case EX_TRY:
        lint_expr(x, e->u.try_expr.operand);
        break;
    case EX_MATCH:
        lint_expr(x, e->u.match_e.scrutinee);
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            size_t bi;
            push_scope_l(x);
            for (bi = 0; bi < arm->nbinds; bi++) {
                if (scope_shadowed(x, arm->binds[bi])) {
                    (void)lint_push(&x->raw, "W0105",
                                    "match binding shadows a variable in an outer scope",
                                    arm->binds[bi].offset,
                                    arm->binds[bi].len, false, 0, 0, NULL);
                }
                scope_add_l(x, arm->binds[bi]);
                if (arm->bind_slots != NULL) {
                    (void)add_decl(x, arm->binds[bi], arm->bind_slots[bi],
                                   arm->binds[bi].offset);
                }
            }
            lint_expr(x, arm->guard);
            lint_expr(x, arm->value);
            pop_scope_l(x);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr) {
                lint_expr(x, e->u.interp.parts[i].expr);
            }
        }
        break;
    case EX_LAMBDA:
        for (i = 0; i < e->u.lambda.ncap; i++) {
            uint32_t cs = e->u.lambda.cap_slots[i];
            if (cs < x->used_len) {
                x->used[cs] = 1;
            }
        }
        break;
    case EX_INT:
    case EX_FLOAT:
    case EX_BOOL:
    case EX_STR:
        break;
    }
}

static bool stmt_terminates(const Stmt *st) {
    size_t i;
    if (st == NULL) {
        return false;
    }
    switch (st->kind) {
    case ST_RETURN:
    case ST_BREAK:
    case ST_CONTINUE:
    case ST_GOTO:
    case ST_THROW:
        return true;
    case ST_LABEL:
        return stmt_terminates(st->u.label_s.body);
    case ST_UNCHECKED:
        return stmt_terminates(st->u.unchecked_s.body);
    case ST_SCOPE:
        return stmt_terminates(st->u.scope_s.body);
    case ST_SELECT: {
        if (st->u.select_s.narms == 0) {
            return false;
        }
        for (i = 0; i < st->u.select_s.narms; i++) {
            if (!stmt_terminates(st->u.select_s.arms[i].body)) {
                return false;
            }
        }
        return true;
    }
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            if (stmt_terminates(st->u.block.items[i])) {
                return true;
            }
        }
        return false;
    case ST_IF:
        return st->u.if_s.else_stmt != NULL &&
               stmt_terminates(st->u.if_s.then_stmt) &&
               stmt_terminates(st->u.if_s.else_stmt);
    case ST_MATCH:
        if (st->u.match_s.narms == 0) {
            return false;
        }
        for (i = 0; i < st->u.match_s.narms; i++) {
            if (!stmt_terminates(st->u.match_s.arms[i].body)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

static void lint_warn_ignored(LintCtx *x, Expr *e) {
    TypeId t = e->resolved_type;
    if (t == TID_INVALID || (size_t)t >= x->prog->ntypes) {
        return;
    }
    if (x->prog->types[t].kind == TY_ENUM &&
        x->prog->types[t].en != NULL) {
        const EnumDecl *ed = x->prog->types[t].en;
        if ((ed->name.len == 6 && memcmp(ed->name.data, "Option", 6) == 0) ||
            (ed->name.len == 6 && memcmp(ed->name.data, "Result", 6) == 0)) {
            (void)lint_push(&x->raw, "W0103",
                            "ignored Option/Result value; inspect it explicitly",
                            e->span.offset, e->span.len, false, 0, 0, NULL);
        }
    }
}

static void lint_block(LintCtx *x, Stmt *b, bool is_function_body) {
    size_t i;
    bool unreachable = false;
    bool warned_unreachable = false;
    if (!is_function_body && b->u.block.count == 0) {
        (void)lint_push(&x->raw, "W0106", "empty block",
                        b->span.offset, b->span.len, false, 0, 0, NULL);
    }
    push_scope_l(x);
    for (i = 0; i < b->u.block.count; i++) {
        Stmt *item = b->u.block.items[i];
        if (unreachable) {
            if (!warned_unreachable) {
                size_t fix_end = b->u.block.rbrace_offset;
                (void)lint_push(&x->raw, "W0102",
                                "unreachable statement after control transfer",
                                item->span.offset, item->span.len, true,
                                item->span.offset, fix_end, "");
                warned_unreachable = true;
            }
        }
        lint_stmt(x, item, false);
        if (stmt_terminates(item)) {
            unreachable = true;
        }
    }
    pop_scope_l(x);
}

static void lint_stmt(LintCtx *x, Stmt *st, bool control_body) {
    size_t i;
    if (st == NULL) {
        return;
    }
    switch (st->kind) {
    case ST_BLOCK:
        lint_block(x, st, false);
        break;
    case ST_UNCHECKED:
        if (st->u.unchecked_s.body != NULL &&
            st->u.unchecked_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.unchecked_s.body, false);
        } else {
            lint_stmt(x, st->u.unchecked_s.body, false);
        }
        break;
    case ST_LOCAL: {
        Ident name = st->u.local.name;
        if (scope_shadowed(x, name)) {
            (void)lint_push(&x->raw, "W0105",
                            "local variable shadows a variable in an outer scope",
                            name.offset, name.len, false, 0, 0, NULL);
        }
        scope_add_l(x, name);
        (void)add_decl(x, name, st->u.local.slot, name.offset);
        lint_expr(x, st->u.local.init);
        break;
    }
    case ST_CONST: {
        ConstDecl *cd = st->u.const_stmt.decl;
        if (cd != NULL) {
            scope_add_l(x, cd->name);
            lint_expr(x, cd->init);
        }
        break;
    }
    case ST_IF:
        lint_expr(x, st->u.if_s.cond);
        if (st->u.if_s.then_stmt != NULL &&
            st->u.if_s.then_stmt->kind == ST_BLOCK) {
            lint_block(x, st->u.if_s.then_stmt, false);
        } else {
            lint_stmt(x, st->u.if_s.then_stmt, true);
        }
        if (st->u.if_s.else_stmt != NULL) {
            if (st->u.if_s.else_stmt->kind == ST_BLOCK) {
                lint_block(x, st->u.if_s.else_stmt, false);
            } else {
                lint_stmt(x, st->u.if_s.else_stmt, true);
            }
        }
        break;
    case ST_WHILE:
        lint_expr(x, st->u.while_s.cond);
        for (i = 0; i < st->u.while_s.nclauses; i++) {
            lint_expr(x, st->u.while_s.clauses[i].expr);
        }
        if (st->u.while_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.while_s.body, false);
        } else {
            lint_stmt(x, st->u.while_s.body, true);
        }
        break;
    case ST_FOR:
        push_scope_l(x);
        if (st->u.for_s.init != NULL) {
            lint_stmt(x, st->u.for_s.init, false);
        }
        for (i = 0; i < st->u.for_s.nclauses; i++) {
            lint_expr(x, st->u.for_s.clauses[i].expr);
        }
        lint_expr(x, st->u.for_s.cond);
        if (st->u.for_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.for_s.body, false);
        } else {
            lint_stmt(x, st->u.for_s.body, true);
        }
        if (st->u.for_s.step != NULL) {
            lint_stmt(x, st->u.for_s.step, false);
        }
        pop_scope_l(x);
        break;
    case ST_LOOP:
        if (st->u.loop_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.loop_s.body, false);
        } else {
            lint_stmt(x, st->u.loop_s.body, true);
        }
        break;
    case ST_DO_WHILE:
        if (st->u.do_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.do_s.body, false);
        } else {
            lint_stmt(x, st->u.do_s.body, false);
        }
        lint_expr(x, st->u.do_s.cond);
        break;
    case ST_RETURN:
        lint_expr(x, st->u.return_s.value);
        break;
    case ST_ASSIGN:
        if (st->u.assign.target->kind == EX_VAR) {
            if (!st->u.assign.target->is_global &&
                st->u.assign.target->local_slot < x->used_len) {
                x->used[st->u.assign.target->local_slot] = 1;
            }
        } else {
            lint_expr(x, st->u.assign.target);
        }
        lint_expr(x, st->u.assign.value);
        break;
    case ST_EXPR:
        lint_warn_ignored(x, st->u.expr_s.expr);
        lint_expr(x, st->u.expr_s.expr);
        break;
    case ST_MATCH:
        lint_expr(x, st->u.match_s.scrutinee);
        for (i = 0; i < st->u.match_s.narms; i++) {
            MatchArm *arm = &st->u.match_s.arms[i];
            size_t bi;
            push_scope_l(x);
            for (bi = 0; bi < arm->nbinds; bi++) {
                if (scope_shadowed(x, arm->binds[bi])) {
                    (void)lint_push(&x->raw, "W0105",
                                    "match binding shadows a variable in an outer scope",
                                    arm->binds[bi].offset,
                                    arm->binds[bi].len, false, 0, 0, NULL);
                }
                scope_add_l(x, arm->binds[bi]);
                if (arm->bind_slots != NULL) {
                    (void)add_decl(x, arm->binds[bi],
                                   arm->bind_slots[bi],
                                   arm->binds[bi].offset);
                }
            }
            lint_expr(x, arm->guard);
            lint_stmt(x, arm->body, false);
            pop_scope_l(x);
        }
        break;
    case ST_DEFER:
        lint_stmt(x, st->u.defer_s.body, false);
        break;
    case ST_LABEL:
        if (st->u.label_s.body != NULL &&
            st->u.label_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.label_s.body, false);
        } else {
            lint_stmt(x, st->u.label_s.body, control_body);
        }
        break;
    case ST_THROW:
        lint_expr(x, st->u.throw_s.value);
        break;
    case ST_TRY:
        lint_stmt(x, st->u.try_s.body, false);
        push_scope_l(x);
        scope_add_l(x, st->u.try_s.catch_name);
        (void)add_decl(x, st->u.try_s.catch_name,
                       st->u.try_s.catch_slot,
                       st->u.try_s.catch_name_offset);
        lint_stmt(x, st->u.try_s.catch_body, false);
        pop_scope_l(x);
        break;
    case ST_SCOPE:
        if (st->u.scope_s.body != NULL &&
            st->u.scope_s.body->kind == ST_BLOCK) {
            lint_block(x, st->u.scope_s.body, false);
        } else {
            lint_stmt(x, st->u.scope_s.body, false);
        }
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            lint_expr(x, arm->action);
            lint_stmt(x, arm->body, false);
        }
        break;
    case ST_BREAK:
    case ST_CONTINUE:
    case ST_GOTO:
    case ST_EMPTY:
        break;
    }
    (void)control_body;
}

static void lint_function(LintCtx *x, FunctionDecl *fn) {
    size_t pi;
    size_t i;
    if (fn->is_extern || fn->is_template || fn->body == NULL) {
        return;
    }
    x->ndecls = 0;
    x->used_len = fn->local_count;
    x->used = (uint8_t *)calloc(fn->local_count == 0 ? 1u : fn->local_count,
                                1u);
    if (x->used == NULL) {
        return;
    }
    x->scope_depth = 0;
    push_scope_l(x);
    for (pi = 0; pi < fn->nparams; pi++) {
        scope_add_l(x, fn->params[pi].name);
    }
    for (i = 0; i < fn->nclauses; i++) {
        lint_expr(x, fn->clauses[i].expr);
    }
    push_scope_l(x);
    for (i = 0; i < fn->body->u.block.count; i++) {
        Stmt *item = fn->body->u.block.items[i];
        if (stmt_terminates(item) && i + 1u < fn->body->u.block.count) {
            Stmt *next = fn->body->u.block.items[i + 1u];
            size_t fix_end = fn->body->u.block.rbrace_offset;
            (void)lint_push(&x->raw, "W0102",
                            "unreachable statement after control transfer",
                            next->span.offset, next->span.len, true,
                            next->span.offset, fix_end, "");
            /* walk remaining statements for other warnings */
            for (; i + 1u < fn->body->u.block.count; i++) {
                lint_stmt(x, fn->body->u.block.items[i + 1u], false);
            }
            break;
        }
        lint_stmt(x, item, false);
    }
    pop_scope_l(x);
    pop_scope_l(x);
    for (i = 0; i < x->ndecls; i++) {
        LocalDeclRec *d = &x->decls[i];
        if (d->slot < x->used_len && !x->used[d->slot]) {
            if (d->name.len > 0 && d->name.data[0] == '_') {
                continue;
            }
            (void)lint_push(&x->raw, "W0101",
                            "unused local variable",
                            d->offset, d->name.len, false, 0, 0, NULL);
        }
    }
    free(x->used);
    x->used = NULL;
    x->used_len = 0;
}

static int issue_cmp(const void *a, const void *b) {
    const LintIssue *ia = (const LintIssue *)a;
    const LintIssue *ib = (const LintIssue *)b;
    if (ia->offset < ib->offset) return -1;
    if (ia->offset > ib->offset) return 1;
    return strcmp(ia->code, ib->code);
}

bool aegir_lint_analyze(const AegirCompile *c, LintResult *out) {
    LintCtx x;
    size_t fi;
    size_t i;
    SuppressList sl;
    memset(&x, 0, sizeof(x));
    x.c = c;
    x.prog = c->prog;
    lint_result_init(&x.raw);
    memset(&sl, 0, sizeof(sl));
    lint_result_init(out);
    (void)issue_cmp;
    suppress_parse(&c->src, &sl, &x.raw);
    {
        size_t entry_base = 0;
        size_t entry_len = c->src.len;
        size_t mi;
        for (mi = 0; mi < c->nmods; mi++) {
            if (c->mods[mi].is_entry) {
                entry_base = c->mods[mi].base;
                entry_len = c->mods[mi].src != NULL
                                ? c->mods[mi].src->len
                                : 0;
                break;
            }
        }
        for (fi = 0; fi < c->prog->nfuncs; fi++) {
            FunctionDecl *fn = c->prog->funcs[fi];
            if (fn->name_offset < entry_base ||
                fn->name_offset >= entry_base + entry_len) {
                continue;
            }
            lint_function(&x, fn);
        }
    }
    free(x.decls);
    /* Sort deterministically, then filter suppressions into out. */
    if (x.raw.count > 1) {
        qsort(x.raw.items, x.raw.count, sizeof(LintIssue), issue_cmp);
    }
    for (i = 0; i < x.raw.count; i++) {
        LintIssue *it = &x.raw.items[i];
        const char *path = NULL;
        size_t line = 0;
        size_t col = 0;
        bool suppressed = false;
        if (aegir_compile_locate(c, it->offset, &path, &line, &col, NULL) &&
            path != NULL && strcmp(path, c->map.mods[0].path) == 0) {
            suppressed = is_suppressed(&sl, it->code, line);
        }
        if (suppressed) {
            continue;
        }
        if (!lint_push(out, it->code, it->message, it->offset, it->len,
                       it->has_fix, it->fix_start, it->fix_end,
                       it->fix_text)) {
            lint_result_destroy(&x.raw);
            free(sl.items);
            return false;
        }
    }
    lint_result_destroy(&x.raw);
    free(sl.items);
    return true;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void json_escape(const char *s) {
    size_t i;
    putchar('"');
    for (i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            putchar('\\');
            putchar((int)c);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20) {
            printf("\\u%04x", (unsigned)c);
        } else {
            putchar((int)c);
        }
    }
    putchar('"');
}

static bool read_file_all(const char *path, uint8_t **out, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    size_t cap = 8192;
    size_t len = 0;
    uint8_t *buf;
    if (f == NULL) {
        return false;
    }
    buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        fclose(f);
        return false;
    }
    for (;;) {
        size_t n;
        size_t want;
        if (len == cap) {
            uint8_t *tmp;
            cap *= 2;
            tmp = (uint8_t *)realloc(buf, cap);
            if (tmp == NULL) {
                free(buf);
                fclose(f);
                return false;
            }
            buf = tmp;
        }
        want = cap - len;
        n = fread(buf + len, 1, want, f);
        if (n == 0) {
            break;
        }
        len += n;
        if (n < want) {
            break;
        }
    }
    if (ferror(f)) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);
    *out = buf;
    *out_len = len;
    return true;
}

static bool write_file_replace(const char *path, const uint8_t *data,
                               size_t len) {
    size_t plen = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(plen + 32u);
    FILE *f;
    struct stat sb;
    mode_t mode = 0644;
    snprintf(tmp, plen + 32u, "%s.lint.tmp.%ld", path, (long)getpid());
    if (stat(path, &sb) == 0) {
        mode = sb.st_mode & 0777u;
    }
    f = fopen(tmp, "wb");
    if (f == NULL) {
        free(tmp);
        return false;
    }
    (void)chmod(tmp, mode);
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        (void)unlink(tmp);
        free(tmp);
        return false;
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
}

static void render_issue_human(const AegirCompile *c, const LintIssue *it,
                               bool is_error) {
    const char *path = NULL;
    size_t line = 1;
    size_t col = 1;
    size_t local = 0;
    const SourceModule *mod = NULL;
    size_t i;
    if (!aegir_compile_locate(c, it->offset, &path, &line, &col, &local)) {
        path = "<unknown>";
    }
    fprintf(stderr, "%s:%zu:%zu: %s[%s]: %s\n", path, line, col,
            is_error ? "error" : "warning", it->code, it->message);
    for (i = 0; i < c->map.nmods; i++) {
        if (path != NULL && strcmp(c->map.mods[i].path, path) == 0) {
            mod = &c->map.mods[i];
            break;
        }
    }
    if (mod != NULL) {
        size_t ls = 0;
        size_t le = 0;
        source_line_bounds(mod->src, line, &ls, &le);
        fprintf(stderr, "  %.*s\n", (int)(le - ls), mod->src->data + ls);
        fprintf(stderr, "  ");
        for (i = 1; i < col && ls + i - 1 < le; i++) {
            unsigned char ch = mod->src->data[ls + i - 1];
            fputc(ch == '\t' ? '\t' : ' ', stderr);
        }
        fprintf(stderr, "^\n");
    }
}

static bool lint_known_code(const char *code) {
    return lint_code_known(code);
}

static bool has_rule(const char *const *rules, size_t n, const char *code) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (rules[i] != NULL && strcmp(rules[i], code) == 0) {
            return true;
        }
    }
    return false;
}

static bool fix_code_selected(const LintIssue *it,
                              const char *const *codes, size_t ncodes) {
    size_t i;
    if (!it->has_fix) {
        return false;
    }
    if (ncodes == 0) {
        return true;
    }
    for (i = 0; i < ncodes; i++) {
        if (strcmp(codes[i], it->code) == 0) {
            return true;
        }
    }
    return false;
}

static bool apply_fixes_select(const char *path, LintResult *all,
                               const char *const *codes, size_t ncodes,
                               bool write, size_t *fixed, bool *changed) {
    uint8_t *data = NULL;
    size_t len = 0;
    size_t i;
    LintIssue **fixes = NULL;
    size_t nfix = 0;
    size_t cap = 0;
    *fixed = 0;
    *changed = false;
    for (i = 0; i < all->count; i++) {
        if (!fix_code_selected(&all->items[i], codes, ncodes)) {
            continue;
        }
        if (nfix == cap) {
            LintIssue **tmp;
            cap = cap == 0 ? 8 : cap * 2;
            tmp = (LintIssue **)realloc(fixes, cap * sizeof(LintIssue *));
            if (tmp == NULL) {
                free(fixes);
                return false;
            }
            fixes = tmp;
        }
        fixes[nfix++] = &all->items[i];
    }
    if (nfix == 0) {
        free(fixes);
        return true;
    }
    if (!read_file_all(path, &data, &len)) {
        free(fixes);
        return false;
    }
    {
        size_t a;
        size_t b;
        for (a = 1; a < nfix; a++) {
            LintIssue *key = fixes[a];
            b = a;
            while (b > 0 &&
                   (fixes[b - 1]->fix_start > key->fix_start ||
                    (fixes[b - 1]->fix_start == key->fix_start &&
                     (fixes[b - 1]->fix_end > key->fix_end ||
                      (fixes[b - 1]->fix_end == key->fix_end &&
                       strcmp(fixes[b - 1]->code, key->code) > 0))))) {
                fixes[b] = fixes[b - 1];
                b--;
            }
            fixes[b] = key;
        }
    }
    {
        size_t pos = 0;
        char *buf = NULL;
        size_t blen = 0;
        size_t bcap = len + 64u;
        buf = (char *)malloc(bcap);
        if (buf == NULL) {
            free(fixes);
            free(data);
            return false;
        }
        for (i = 0; i < nfix; i++) {
            LintIssue *it = fixes[i];
            size_t fs = it->fix_start;
            size_t fe = it->fix_end;
            const char *rep = it->fix_text != NULL ? it->fix_text : "";
            size_t rl = strlen(rep);
            if (fs < pos || fs > len || fe > len || fe < fs) {
                continue;
            }
            while (blen + (fs - pos) + rl + 1u > bcap) {
                char *tmp;
                bcap *= 2;
                tmp = (char *)realloc(buf, bcap);
                if (tmp == NULL) {
                    free(buf);
                    free(fixes);
                    free(data);
                    return false;
                }
                buf = tmp;
            }
            memcpy(buf + blen, data + pos, fs - pos);
            blen += fs - pos;
            memcpy(buf + blen, rep, rl);
            blen += rl;
            pos = fe;
            (*fixed)++;
        }
        while (blen + (len - pos) + 1u > bcap) {
            char *tmp;
            bcap *= 2;
            tmp = (char *)realloc(buf, bcap);
            if (tmp == NULL) {
                free(buf);
                free(fixes);
                free(data);
                return false;
            }
            buf = tmp;
        }
        memcpy(buf + blen, data + pos, len - pos);
        blen += len - pos;
        *changed = (blen != len || memcmp(buf, data, len) != 0);
        if (*changed && write) {
            if (!write_file_replace(path, (const uint8_t *)buf, blen)) {
                free(buf);
                free(fixes);
                free(data);
                return false;
            }
        }
        free(buf);
    }
    free(fixes);
    free(data);
    return true;
}

static bool apply_fixes_file(const char *path, LintResult *all, size_t *fixed) {
    bool changed = false;
    return apply_fixes_select(path, all, NULL, 0, true, fixed, &changed);
}

int cmd_lint(int argc, char **argv) {
    bool json = false;
    bool fix = false;
    const char *files[256];
    size_t nfiles = 0;
    const char *deny[32];
    size_t ndeny = 0;
    const char *allow[32];
    size_t nallow = 0;
    int i = 2;
    int rc = 0;
    bool any_issue = false;
    size_t total = 0;

    static const char *const LINT_USAGE =
        "usage: lang lint <files...> [--json] [--fix] [--allow W####] "
        "[--deny W####]\n";
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("%s", LINT_USAGE);
            return 0;
        } else if (strcmp(a, "--json") == 0) {
            json = true;
        } else if (strcmp(a, "--fix") == 0) {
            fix = true;
        } else if (strcmp(a, "--deny") == 0 || strcmp(a, "--allow") == 0) {
            bool is_deny = strcmp(a, "--deny") == 0;
            if (i + 1 >= argc) {
                fprintf(stderr, "lang: error: missing argument for '%s'\n%s",
                        a, LINT_USAGE);
                return 2;
            }
            if (!lint_known_code(argv[i + 1])) {
                fprintf(stderr, "lang: error: unknown lint code '%s'\n",
                        argv[i + 1]);
                return 2;
            }
            if (is_deny) { if (ndeny < 32) deny[ndeny++] = argv[++i]; }
            else { if (nallow < 32) allow[nallow++] = argv[++i]; }
        } else if (strncmp(a, "--deny=", 7) == 0) {
            if (!lint_known_code(a + 7)) {
                fprintf(stderr, "lang: error: unknown lint code '%s'\n", a + 7);
                return 2;
            }
            if (ndeny < 32) deny[ndeny++] = a + 7;
        } else if (strncmp(a, "--allow=", 8) == 0) {
            if (!lint_known_code(a + 8)) {
                fprintf(stderr, "lang: error: unknown lint code '%s'\n", a + 8);
                return 2;
            }
            if (nallow < 32) allow[nallow++] = a + 8;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "lang: error: unknown option '%s'\n", a);
            return 2;
        } else {
            if (nfiles >= 256) {
                fprintf(stderr, "lang: error: too many files\n");
                return 2;
            }
            files[nfiles++] = a;
        }
    }
    if (nfiles == 0) {
        fprintf(stderr, "lang: error: missing input file\n");
        return 2;
    }
    if (json) {
        /* Preflight compile errors so --json always emits one diagnostics
         * object (never a partially written array). */
        for (i = 0; i < (int)nfiles; i++) {
            AegirCompile c;
            Diag diag;
            int err_no = 0;
            int lrc;
            memset(&diag, 0, sizeof(diag));
            lrc = aegir_compile_load_path(files[i], &c, &diag, &err_no, true);
            if (lrc == 2) {
                fprintf(stderr, "lang: error: cannot read '%s': %s\n",
                        files[i], strerror(err_no));
                aegir_compile_destroy(&c);
                return 2;
            }
            if (lrc == 1) {
                if (c.map.nmods > 0) {
                    aegir_compile_render_diag(&c, files[i], &diag, true);
                } else {
                    diag_render_json(files[i], &c.src, &diag);
                }
                aegir_compile_destroy(&c);
                return 1;
            }
            if (aegir_compile_check_library(&c, &diag) != 0) {
                aegir_compile_render_diag(&c, files[i], &diag, true);
                aegir_compile_destroy(&c);
                return 1;
            }
            aegir_compile_destroy(&c);
        }
        printf("{\"schema_version\":1,\"diagnostics\":[");
    }
    {
        bool first_diag = true;
        for (i = 0; i < (int)nfiles; i++) {
            AegirCompile c;
            Diag diag;
            int err_no = 0;
            int lrc;
            LintResult res;
            size_t k;
            memset(&diag, 0, sizeof(diag));
            lrc = aegir_compile_load_path(files[i], &c, &diag, &err_no, true);
            if (lrc == 2) {
                fprintf(stderr, "lang: error: cannot read '%s': %s\n",
                        files[i], strerror(err_no));
                rc = 2;
                continue;
            }
            if (lrc == 1) {
                aegir_compile_render_diag(&c, files[i], &diag, false);
                aegir_compile_destroy(&c);
                rc = 1;
                continue;
            }
            if (aegir_compile_check_library(&c, &diag) != 0) {
                aegir_compile_render_diag(&c, files[i], &diag, false);
                aegir_compile_destroy(&c);
                rc = 1;
                continue;
            }
            lint_result_init(&res);
            if (!aegir_lint_analyze(&c, &res)) {
                free(res.items);
                aegir_compile_destroy(&c);
                rc = 1;
                continue;
            }
            if (fix) {
                size_t fixed = 0;
                (void)apply_fixes_file(files[i], &res, &fixed);
                lint_result_destroy(&res);
                aegir_compile_destroy(&c);
                continue;
            }
            for (k = 0; k < res.count; k++) {
                LintIssue *it = &res.items[k];
                if (has_rule(allow, nallow, it->code)) {
                    continue;
                }
                any_issue = true;
                total++;
                {
                    bool is_error = has_rule(deny, ndeny, it->code);
                    if (json) {
                        const char *path = NULL;
                        size_t line = 1;
                        size_t col = 1;
                        size_t local = 0;
                        size_t end_line;
                        size_t end_col;
                        const SourceModule *lmod = NULL;
                        size_t mi;
                        (void)aegir_compile_locate(&c, it->offset, &path,
                                                   &line, &col, &local);
                        if (!first_diag) {
                            printf(",");
                        }
                        first_diag = false;
                        printf("{\"severity\":\"%s\",\"code\":",
                               is_error ? "error" : "warning");
                        json_escape(it->code);
                        printf(",\"message\":");
                        json_escape(it->message);
                        end_line = line;
                        end_col = col + it->len;
                        for (mi = 0; mi < c.map.nmods; mi++) {
                            if (path != NULL &&
                                strcmp(c.map.mods[mi].path, path) == 0) {
                                lmod = &c.map.mods[mi];
                                break;
                            }
                        }
                        if (lmod != NULL && local <= lmod->src->len) {
                            size_t elocal = local + it->len;
                            if (elocal > lmod->src->len) {
                                elocal = lmod->src->len;
                            }
                            source_position(lmod->src, elocal, &end_line,
                                            &end_col);
                        }
                        printf(",\"spans\":[{\"file\":");
                        json_escape(path != NULL ? path : files[i]);
                        printf(",\"start\":%zu,\"end\":%zu,\"line\":%zu,"
                               "\"col\":%zu,\"endLine\":%zu,\"endCol\":%zu}]",
                               it->offset, it->offset + it->len, line, col,
                               end_line, end_col);
                        if (it->has_fix) {
                            printf(",\"fix\":{\"start\":%zu,\"end\":%zu,"
                                   "\"text\":",
                                   it->fix_start, it->fix_end);
                            json_escape(it->fix_text != NULL
                                            ? it->fix_text
                                            : "");
                            printf("}");
                        }
                        printf(",\"notes\":[],\"help\":");
                        {
                            char help[128];
                            snprintf(help, sizeof(help),
                                     "see docs/reference/errors.md#%s",
                                     it->code);
                            json_escape(help);
                        }
                        printf("}");
                    } else {
                        render_issue_human(&c, it, is_error);
                    }
                }
            }
            lint_result_destroy(&res);
            aegir_compile_destroy(&c);
        }
    }
    if (json) {
        printf("],\"count\":%zu,\"ok\":%s}\n", total,
               any_issue ? "false" : "true");
    }
    if (rc == 0 && any_issue) {
        rc = 1;
    }
    return rc;
}

static bool fix_rule_code(const char *name, const char **out_code) {
    if (strcmp(name, "deprecated-item") == 0) {
        *out_code = "W0200";
        return true;
    }
    if (strcmp(name, "redundant-cast") == 0) {
        *out_code = "W0104";
        return true;
    }
    if (strcmp(name, "unreachable-statement") == 0) {
        *out_code = "W0102";
        return true;
    }
    return false;
}

static int fix_preflight(const char *path, bool json) {
    AegirCompile c;
    Diag diag;
    int err_no = 0;
    int lrc;
    memset(&diag, 0, sizeof(diag));
    lrc = aegir_compile_load_path(path, &c, &diag, &err_no, true);
    if (lrc == 2) {
        fprintf(stderr, "lang: error: cannot read '%s': %s\n", path,
                strerror(err_no));
        aegir_compile_destroy(&c);
        return 2;
    }
    if (lrc == 1) {
        if (json) {
            if (c.map.nmods > 0) {
                aegir_compile_render_diag(&c, path, &diag, true);
            } else {
                diag_render_json(path, &c.src, &diag);
            }
        } else {
            aegir_compile_render_diag(&c, path, &diag, false);
        }
        aegir_compile_destroy(&c);
        return 1;
    }
    if (aegir_compile_check_library(&c, &diag) != 0) {
        aegir_compile_render_diag(&c, path, &diag, json);
        aegir_compile_destroy(&c);
        return 1;
    }
    aegir_compile_destroy(&c);
    return 0;
}

int cmd_fix(int argc, char **argv) {
    static const char *const FIX_USAGE =
        "usage: lang fix [files...] [--rule <name>] [--check] [--json] "
        "[--write]\n"
        "rules: deprecated-item, redundant-cast, unreachable-statement\n";
    const char *files[256];
    size_t nfiles = 0;
    const char *rule_codes[16];
    size_t nrules = 0;
    bool check = false;
    bool json = false;
    bool write_flag = false;
    int i = 2;
    bool *changed_arr = NULL;
    bool *ok_arr = NULL;
    size_t *fixed_arr = NULL;
    bool any_changed = false;
    bool any_error = false;
    int rc = 0;

    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("%s", FIX_USAGE);
            return 0;
        } else if (strcmp(a, "--check") == 0) {
            check = true;
        } else if (strcmp(a, "--json") == 0) {
            json = true;
        } else if (strcmp(a, "--write") == 0) {
            write_flag = true;
        } else if (strcmp(a, "--rule") == 0 || strcmp(a, "--rule=") == 0 ||
                   strncmp(a, "--rule=", 7) == 0) {
            const char *name;
            const char *code = NULL;
            if (a[6] == '=') {
                name = a + 7;
            } else {
                if (i + 1 >= argc) {
                    fprintf(stderr, "lang: error: missing argument for "
                                    "'--rule'\n%s", FIX_USAGE);
                    return 2;
                }
                name = argv[++i];
            }
            if (!fix_rule_code(name, &code)) {
                fprintf(stderr, "lang: error: unknown fix rule '%s'\n%s",
                        name, FIX_USAGE);
                return 2;
            }
            if (nrules < sizeof(rule_codes) / sizeof(rule_codes[0])) {
                rule_codes[nrules++] = code;
            }
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "lang: error: unknown option '%s'\n%s", a,
                    FIX_USAGE);
            return 2;
        } else {
            if (nfiles >= sizeof(files) / sizeof(files[0])) {
                fprintf(stderr, "lang: error: too many files\n");
                return 2;
            }
            files[nfiles++] = a;
        }
    }
    if (nfiles == 0) {
        fprintf(stderr, "lang: error: missing input file\n%s", FIX_USAGE);
        return 2;
    }
    if (check && write_flag) {
        fprintf(stderr, "lang: error: --check cannot be combined with --write\n%s",
                FIX_USAGE);
        return 2;
    }
    /* Preflight every file so parse/type errors never leave partial edits. */
    for (i = 0; i < (int)nfiles; i++) {
        int prc = fix_preflight(files[i], json);
        if (prc != 0) {
            return prc;
        }
    }
    changed_arr = (bool *)calloc(nfiles, sizeof(bool));
    ok_arr = (bool *)calloc(nfiles, sizeof(bool));
    fixed_arr = (size_t *)calloc(nfiles, sizeof(size_t));
    if (changed_arr == NULL || ok_arr == NULL || fixed_arr == NULL) {
        free(changed_arr);
        free(ok_arr);
        free(fixed_arr);
        fprintf(stderr, "lang: error: out of memory\n");
        return 2;
    }
    for (i = 0; i < (int)nfiles; i++) {
        AegirCompile c;
        Diag diag;
        int err_no = 0;
        int lrc;
        LintResult res;
        size_t fixed = 0;
        bool changed = false;
        bool ok = true;
        memset(&diag, 0, sizeof(diag));
        lrc = aegir_compile_load_path(files[i], &c, &diag, &err_no, true);
        if (lrc != 0) {
            ok = false;
        } else if (aegir_compile_check_library(&c, &diag) != 0) {
            ok = false;
        } else {
            lint_result_init(&res);
            if (!aegir_lint_analyze(&c, &res)) {
                lint_result_destroy(&res);
                ok = false;
            } else {
                ok = apply_fixes_select(files[i], &res, rule_codes, nrules,
                                        !check, &fixed, &changed);
                lint_result_destroy(&res);
            }
        }
        aegir_compile_destroy(&c);
        changed_arr[i] = changed;
        ok_arr[i] = ok;
        fixed_arr[i] = fixed;
        if (changed) {
            any_changed = true;
        }
        if (!ok) {
            any_error = true;
        }
    }
    if (json) {
        printf("{\"schema_version\":1,\"files\":[");
        for (i = 0; i < (int)nfiles; i++) {
            printf("%s{\"path\":", i == 0 ? "" : ",");
            json_escape(files[i]);
            printf(",\"changed\":%s,\"ok\":%s,\"fixes\":%zu}",
                   changed_arr[i] ? "true" : "false",
                   ok_arr[i] ? "true" : "false", fixed_arr[i]);
        }
        printf("],\"changed\":%s,\"ok\":%s,\"diagnostics\":[]}\n",
               any_changed ? "true" : "false",
               any_error ? "false" : "true");
    } else {
        for (i = 0; i < (int)nfiles; i++) {
            if (!ok_arr[i]) {
                fprintf(stderr, "lang: error: cannot fix '%s'\n", files[i]);
            } else if (changed_arr[i]) {
                if (check) {
                    printf("would fix %s (%zu replacement(s))\n", files[i],
                           fixed_arr[i]);
                } else {
                    printf("fixed %s (%zu replacement(s))\n", files[i],
                           fixed_arr[i]);
                }
            }
        }
    }
    if (any_error) {
        rc = 2;
    } else if (check && any_changed) {
        rc = 1;
    }
    free(changed_arr);
    free(ok_arr);
    free(fixed_arr);
    return rc;
}
