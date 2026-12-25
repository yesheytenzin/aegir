#include "tools/pkg_artifact.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/sha256.h"
#include "common/source.h"
#include "common/util.h"
#include "driver/frontend.h"
#include "ir/layout.h"
#include "ir/lower.h"
#include "ir/optimize.h"
#include "verify/verify.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "runtime/rt.h"

#ifndef AEGIR_VERSION
#define AEGIR_VERSION "0.6.0-m5"
#endif

#define PKG_MONO_MAX_BYTES ((size_t)64u * 1024u * 1024u)

typedef struct ABuf {
    char *data;
    size_t len;
    size_t cap;
} ABuf;

static void ab_add(ABuf *b, const char *s, size_t n) {
    if (b->data == NULL || b->len + n + 1u > b->cap) {
        size_t nc = b->cap == 0 ? 512 : b->cap;
        while (nc < b->len + n + 1u) nc *= 2u;
        b->data = (char *)xrealloc_or_fatal(b->data, nc);
        b->cap = nc;
    }
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void ab_puts(ABuf *b, const char *s) { ab_add(b, s, strlen(s)); }

static void ab_fmt(ABuf *b, const char *fmt, ...) AEGIR_PRINTF_FMT(2, 3);
static void ab_fmt(ABuf *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0 && (size_t)n < sizeof(tmp)) ab_add(b, tmp, (size_t)n);
}

static char *adup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)xmalloc_or_fatal(n);
    memcpy(p, s, n);
    return p;
}

static void aset_err(char *err, size_t cap, const char *fmt, ...)
    AEGIR_PRINTF_FMT(3, 4);
static void aset_err(char *err, size_t cap, const char *fmt, ...) {
    va_list ap;
    if (err == NULL || cap == 0) return;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static bool a_mkdir_p(const char *path) {
    char buf[4096];
    size_t len = strlen(path);
    size_t i;
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1u);
    for (i = 1; i <= len; i++) {
        if (buf[i] != '/' && buf[i] != '\0') continue;
        {
            char saved = buf[i];
            buf[i] = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) return false;
            buf[i] = saved;
        }
    }
    return true;
}

static bool a_read_file(const char *path, char **out, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    ABuf b;
    char tmp[8192];
    size_t n;
    memset(&b, 0, sizeof(b));
    if (f == NULL) return false;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) {
        ab_add(&b, tmp, n);
    }
    if (ferror(f)) {
        fclose(f);
        free(b.data);
        return false;
    }
    fclose(f);
    if (b.data == NULL) b.data = adup("");
    *out = b.data;
    if (out_len != NULL) *out_len = b.len;
    return true;
}

static bool a_write_atomic(const char *path, const char *data, size_t len) {
    size_t plen = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(plen + 40u);
    int fd;
    size_t off = 0;
    snprintf(tmp, plen + 40u, "%s.tmp.%ld", path, (long)getpid());
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        free(tmp);
        return false;
    }
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            free(tmp);
            return false;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
}

static bool hash_file_into(Sha256 *sh, const char *path) {
    FILE *f = fopen(path, "rb");
    char buf[8192];
    size_t n;
    if (f == NULL) return false;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        sha256_update(sh, buf, n);
    }
    if (ferror(f)) {
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

static char *a_file_sha256_hex(const char *path) {
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    sha256_init(&sh);
    if (!hash_file_into(&sh, path)) {
        free(hex);
        return NULL;
    }
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    return hex;
}

typedef struct AStrList {
    char **items;
    size_t count;
    size_t cap;
} AStrList;

static void sl_add(AStrList *l, const char *s) {
    if (l->count == l->cap) {
        size_t nc = l->cap == 0 ? 32 : l->cap * 2u;
        l->items = (char **)xrealloc_or_fatal(l->items, nc * sizeof(char *));
        l->cap = nc;
    }
    l->items[l->count++] = adup(s);
}

static void sl_free(AStrList *l) {
    size_t i;
    for (i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static int cmp_strp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void collect_files_rec(const char *dir, const char *rel, bool agr_only,
                              AStrList *out) {
    DIR *d = opendir(dir);
    struct dirent *de;
    if (d == NULL) return;
    while ((de = readdir(d)) != NULL) {
        char full[4096];
        char rel2[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        if (strcmp(de->d_name, "build") == 0 ||
            strcmp(de->d_name, "vendor") == 0 ||
            strcmp(de->d_name, ".git") == 0) {
            continue;
        }
        if (strcmp(de->d_name, "lang.lock") == 0 ||
            strncmp(de->d_name, "lang.lock.tmp.", 14) == 0) {
            continue;
        }
        if (snprintf(full, sizeof(full), "%s/%s", dir, de->d_name) >=
            (int)sizeof(full)) {
            continue;
        }
        if (rel[0] == '\0') {
            snprintf(rel2, sizeof(rel2), "%s", de->d_name);
        } else {
            snprintf(rel2, sizeof(rel2), "%s/%s", rel, de->d_name);
        }
        if (lstat(full, &sb) != 0) continue;
        if (S_ISLNK(sb.st_mode)) continue;
        if (S_ISDIR(sb.st_mode)) {
            collect_files_rec(full, rel2, agr_only, out);
        } else if (S_ISREG(sb.st_mode)) {
            size_t n = strlen(de->d_name);
            if (agr_only && !(n >= 4 && strcmp(de->d_name + n - 4, ".agr") == 0)) {
                continue;
            }
            sl_add(out, rel2);
        }
    }
    closedir(d);
}

static char *a_join(const char *a, const char *b) {
    size_t n = strlen(a) + 1u + strlen(b) + 1u;
    char *out = (char *)xmalloc_or_fatal(n);
    if (a[0] == '\0' || strcmp(a, ".") == 0) snprintf(out, n, "%s", b);
    else if (b[0] == '/') snprintf(out, n, "%s", b);
    else snprintf(out, n, "%s/%s", a, b);
    return out;
}

char *pkg_tree_hash(const char *dir) {
    AStrList files;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    size_t i;
    memset(&files, 0, sizeof(files));
    collect_files_rec(dir, "", false, &files);
    if (files.count > 1) {
        qsort(files.items, files.count, sizeof(char *), cmp_strp);
    }
    sha256_init(&sh);
    for (i = 0; i < files.count; i++) {
        char *full = a_join(dir, files.items[i]);
        sha256_update(&sh, files.items[i], strlen(files.items[i]));
        sha256_update(&sh, "\0", 1);
        (void)hash_file_into(&sh, full);
        sha256_update(&sh, "\0", 1);
        free(full);
    }
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    sl_free(&files);
    return hex;
}

/* ------------------------------------------------------------------ */
/* Interface descriptors                                               */
/* ------------------------------------------------------------------ */

static char *a_strndup(const char *s, size_t n) {
    char *p = (char *)xmalloc_or_fatal(n + 1u);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static void canon_typeref(const TypeRef *tr, ABuf *b) {
    if (tr->is_ptr) {
        ab_puts(b, tr->ptr_mut ? "*mut " : "*");
    }
    if (tr->is_ref) {
        if (tr->is_slice) {
            ab_puts(b, tr->ref_mut ? "&mut [" : "&[");
        } else {
            ab_puts(b, tr->ref_mut ? "&mut " : "&");
        }
    }
    if (tr->is_fn) {
        size_t i;
        ab_puts(b, "fn(");
        for (i = 0; i < tr->nfn_params; i++) {
            if (i > 0) ab_puts(b, ",");
            canon_typeref(&tr->fn_params[i], b);
        }
        ab_puts(b, ")->");
        if (tr->fn_ret != NULL) {
            canon_typeref(tr->fn_ret, b);
        }
        return;
    }
    if (!tr->is_named) {
        switch (tr->builtin) {
        case TY_VOID: ab_puts(b, "void"); break;
        case TY_BOOL: ab_puts(b, "bool"); break;
        case TY_I32: ab_puts(b, "i32"); break;
        case TY_I64: ab_puts(b, "i64"); break;
        case TY_U32: ab_puts(b, "u32"); break;
        case TY_U64: ab_puts(b, "u64"); break;
        case TY_F32: ab_puts(b, "f32"); break;
        case TY_F64: ab_puts(b, "f64"); break;
        case TY_STR: ab_puts(b, "str"); break;
        case TY_CHAN: ab_puts(b, "chan"); break;
        case TY_MUTEX: ab_puts(b, "mutex"); break;
        case TY_ATOMIC: ab_puts(b, "atomic"); break;
        case TY_THREAD: ab_puts(b, "Thread"); break;
        case TY_BUF: ab_puts(b, "buf"); break;
        default: ab_fmt(b, "b%u", (unsigned)tr->builtin); break;
        }
    } else {
        ab_add(b, tr->name.data, tr->name.len);
    }
    if (tr->ntype_args > 0) {
        size_t i;
        ab_puts(b, "[");
        for (i = 0; i < tr->ntype_args; i++) {
            if (i > 0) ab_puts(b, ",");
            canon_typeref(&tr->type_args[i], b);
        }
        ab_puts(b, "]");
    }
    if (tr->is_projection) {
        ab_puts(b, "::");
        ab_add(b, tr->projection.data, tr->projection.len);
    }
    if (tr->is_slice) ab_puts(b, "]");
    if (tr->is_array) ab_fmt(b, "[%u]", (unsigned)tr->array_len);
}

static void ab_generic_params(ABuf *b, GenericParamDecl *params,
                              size_t n) {
    size_t i;
    if (n == 0) {
        return;
    }
    ab_puts(b, "[");
    for (i = 0; i < n; i++) {
        size_t bi;
        if (i > 0) ab_puts(b, ",");
        ab_add(b, params[i].name.data, params[i].name.len);
        if (params[i].kind_arity > 0) {
            size_t ki;
            ab_puts(b, "[");
            for (ki = 0; ki < params[i].kind_arity; ki++) {
                if (ki > 0) ab_puts(b, ",");
                ab_puts(b, "_");
            }
            ab_puts(b, "]");
        }
        for (bi = 0; bi < params[i].nbounds; bi++) {
            size_t ai;
            ab_puts(b, bi == 0 ? ":" : "+");
            ab_add(b, params[i].bounds[bi].name.data,
                   params[i].bounds[bi].name.len);
            if (params[i].bounds[bi].ntype_args > 0) {
                ab_puts(b, "[");
                for (ai = 0; ai < params[i].bounds[bi].ntype_args; ai++) {
                    if (ai > 0) ab_puts(b, ",");
                    canon_typeref(&params[i].bounds[bi].type_args[ai], b);
                }
                ab_puts(b, "]");
            }
        }
    }
    ab_puts(b, "]");
}

static void ab_method_sig(ABuf *b, const FunctionDecl *m) {
    size_t pi;
    canon_typeref(&m->ret_type, b);
    ab_puts(b, " ");
    ab_add(b, m->name.data, m->name.len);
    ab_generic_params(b, m->type_params, m->ntype_params);
    ab_puts(b, "(");
    for (pi = 0; pi < m->nparams; pi++) {
        if (pi > 0) ab_puts(b, ",");
        canon_typeref(&m->params[pi].type, b);
    }
    ab_puts(b, ")");
}

typedef struct ParsedUnit {
    char *rel;
    char *path;
    SourceFile src;
    Arena arena;
    TokenList tokens;
    Program *prog;
} ParsedUnit;

typedef struct LayoutCtx {
    ParsedUnit *units;
    size_t nunits;
    StructDecl *sstack[32];
    EnumDecl *estack[32];
    size_t sdepth;
    size_t edepth;
} LayoutCtx;

static StructDecl *find_struct_decl(LayoutCtx *ctx, const char *name,
                                    size_t len) {
    size_t i;
    for (i = 0; i < ctx->nunits; i++) {
        Program *p = ctx->units[i].prog;
        size_t k;
        for (k = 0; k < p->nstructs; k++) {
            StructDecl *sd = p->structs[k];
            if (sd->origin == NULL && sd->ntype_params == 0 &&
                sd->name.len == len && memcmp(sd->name.data, name, len) == 0) {
                return sd;
            }
        }
    }
    return NULL;
}

static EnumDecl *find_enum_decl(LayoutCtx *ctx, const char *name, size_t len) {
    size_t i;
    for (i = 0; i < ctx->nunits; i++) {
        Program *p = ctx->units[i].prog;
        size_t k;
        for (k = 0; k < p->nenums; k++) {
            EnumDecl *ed = p->enums[k];
            if (ed->origin == NULL && ed->ntype_params == 0 &&
                ed->name.len == len && memcmp(ed->name.data, name, len) == 0) {
                return ed;
            }
        }
    }
    return NULL;
}

static bool align_up_u64(uint64_t v, uint64_t a, uint64_t *out) {
    uint64_t rem;
    if (a == 0) return false;
    rem = v % a;
    if (rem == 0) {
        *out = v;
        return true;
    }
    if (v > UINT64_MAX - (a - rem)) return false;
    *out = v + (a - rem);
    return true;
}

static bool ast_typeref_reaches(LayoutCtx *ctx, const TypeRef *tr,
                                  const void *target, const void **seen,
                                  size_t *nseen, int depth) {
    StructDecl *sd;
    EnumDecl *ed;
    void *cur;
    size_t i;
    if (tr == NULL || depth > 32 || tr->is_ref || !tr->is_named) {
        return false;
    }
    if (tr->ntype_args > 0) {
        if (tr->type_args == NULL) {
            return false;
        }
        for (i = 0; i < tr->ntype_args; i++) {
            if (ast_typeref_reaches(ctx, &tr->type_args[i], target, seen,
                                    nseen, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    sd = find_struct_decl(ctx, tr->name.data, tr->name.len);
    ed = sd != NULL ? NULL :
         find_enum_decl(ctx, tr->name.data, tr->name.len);
    cur = sd != NULL ? (void *)sd : (void *)ed;
    if (cur == NULL) {
        return false;
    }
    if (cur == target) {
        return true;
    }
    for (i = 0; i < *nseen; i++) {
        if (seen[i] == cur) {
            return false;
        }
    }
    if (*nseen >= 64u) {
        return false;
    }
    seen[(*nseen)++] = cur;
    if (sd != NULL) {
        for (i = 0; i < sd->nfields; i++) {
            if (ast_typeref_reaches(ctx, &sd->fields[i].type, target, seen,
                                    nseen, depth + 1)) {
                (*nseen)--;
                return true;
            }
        }
    } else if (ed != NULL) {
        size_t vi;
        for (vi = 0; vi < ed->nvariants; vi++) {
            size_t pi;
            for (pi = 0; pi < ed->variants[vi].npayload; pi++) {
                if (ast_typeref_reaches(ctx,
                                        &ed->variants[vi].payload[pi],
                                        target, seen, nseen, depth + 1)) {
                    (*nseen)--;
                    return true;
                }
            }
        }
    }
    (*nseen)--;
    return false;
}

static bool ast_decl_is_recursive(LayoutCtx *ctx, StructDecl *sd,
                                  EnumDecl *ed) {
    const void *trimmed[64];
    size_t nseen = 0;
    const void *target = sd != NULL ? (const void *)sd : (const void *)ed;
    size_t i;
    if (sd != NULL) {
        for (i = 0; i < sd->nfields; i++) {
            if (ast_typeref_reaches(ctx, &sd->fields[i].type, target, trimmed,
                                    &nseen, 0)) {
                return true;
            }
        }
    } else if (ed != NULL) {
        size_t vi;
        for (vi = 0; vi < ed->nvariants; vi++) {
            size_t pi;
            for (pi = 0; pi < ed->variants[vi].npayload; pi++) {
                if (ast_typeref_reaches(ctx, &ed->variants[vi].payload[pi],
                                        target, trimmed, &nseen, 0)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool ast_layout_typeref(LayoutCtx *ctx, const TypeRef *tr, uint64_t *size,
                               uint64_t *align, int depth);
static bool ast_layout_struct(LayoutCtx *ctx, StructDecl *sd, uint64_t *size,
                              uint64_t *align, int depth);

static bool ast_layout_struct(LayoutCtx *ctx, StructDecl *sd, uint64_t *size,
                              uint64_t *align, int depth) {
    uint64_t off = 0;
    uint64_t max_align = 1;
    size_t i;
    if (depth > 16) return false;
    if (ast_decl_is_recursive(ctx, sd, NULL)) {
        *size = AEGIR_LAYOUT_PTR_SIZE;
        *align = AEGIR_LAYOUT_PTR_SIZE;
        return true;
    }
    for (i = 0; i < ctx->sdepth; i++) {
        if (ctx->sstack[i] == sd) return false;
    }
    if (ctx->sdepth >= 32) return false;
    ctx->sstack[ctx->sdepth++] = sd;
    for (i = 0; i < sd->nfields; i++) {
        uint64_t fs = 0, fa = 1, aligned;
        if (!ast_layout_typeref(ctx, &sd->fields[i].type, &fs, &fa, depth + 1) ||
            !align_up_u64(off, fa, &aligned)) {
            ctx->sdepth--;
            return false;
        }
        if (aligned > UINT64_MAX - fs) {
            ctx->sdepth--;
            return false;
        }
        off = aligned + fs;
        if (fa > max_align) max_align = fa;
    }
    ctx->sdepth--;
    {
        uint64_t total;
        if (!align_up_u64(off, max_align, &total)) return false;
        *size = total;
        *align = max_align;
    }
    return true;
}

static bool ast_layout_enum(LayoutCtx *ctx, EnumDecl *ed, uint64_t *size,
                            uint64_t *align, int depth) {
    uint64_t union_size = 0;
    uint64_t union_align = 1;
    size_t vi;
    if (depth > 16) return false;
    if (ast_decl_is_recursive(ctx, NULL, ed)) {
        *size = AEGIR_LAYOUT_PTR_SIZE;
        *align = AEGIR_LAYOUT_PTR_SIZE;
        return true;
    }
    for (vi = 0; vi < ctx->edepth; vi++) {
        if (ctx->estack[vi] == ed) return false;
    }
    if (ctx->edepth >= 32) return false;
    ctx->estack[ctx->edepth++] = ed;
    for (vi = 0; vi < ed->nvariants; vi++) {
        VariantDecl *vd = &ed->variants[vi];
        uint64_t voff = 0, valign = 1, vsize;
        size_t pi;
        if (vd->npayload == 0) {
            if (union_size < 1u) union_size = 1u;
            continue;
        }
        for (pi = 0; pi < vd->npayload; pi++) {
            uint64_t fs = 0, fa = 1, aligned;
            if (!ast_layout_typeref(ctx, &vd->payload[pi], &fs, &fa, depth + 1) ||
                !align_up_u64(voff, fa, &aligned) ||
                aligned > UINT64_MAX - fs) {
                ctx->edepth--;
                return false;
            }
            voff = aligned + fs;
            if (fa > valign) valign = fa;
        }
        if (!align_up_u64(voff, valign, &vsize)) {
            ctx->edepth--;
            return false;
        }
        if (vsize > union_size) union_size = vsize;
        if (valign > union_align) union_align = valign;
    }
    ctx->edepth--;
    {
        uint64_t payload_off;
        uint64_t total;
        uint64_t salign = union_align > 4u ? union_align : 4u;
        if (!align_up_u64(4u, union_align, &payload_off) ||
            payload_off > UINT64_MAX - union_size ||
            !align_up_u64(payload_off + union_size, salign, &total)) {
            return false;
        }
        *size = total;
        *align = salign;
    }
    return true;
}

static bool ast_layout_typeref(LayoutCtx *ctx, const TypeRef *tr, uint64_t *size,
                               uint64_t *align, int depth) {
    uint64_t bs = 0, ba = 1;
    if (depth > 20) return false;
    if (tr->is_slice) {
        bs = AEGIR_LAYOUT_PTR_SIZE * 2u;
        ba = AEGIR_LAYOUT_PTR_SIZE;
    } else if (tr->is_ptr) {
        bs = AEGIR_LAYOUT_PTR_SIZE;
        ba = AEGIR_LAYOUT_PTR_SIZE;
    } else if (tr->is_ref) {
        bs = AEGIR_LAYOUT_PTR_SIZE;
        ba = AEGIR_LAYOUT_PTR_SIZE;
    } else if (tr->is_fn) {
        bs = AEGIR_LAYOUT_PTR_SIZE * 2u;
        ba = AEGIR_LAYOUT_PTR_SIZE;
    } else if (!tr->is_named) {
        switch (tr->builtin) {
        case TY_VOID: bs = 0; ba = 1; break;
        case TY_BOOL: bs = AEGIR_LAYOUT_BOOL_SIZE; ba = AEGIR_LAYOUT_BOOL_ALIGN; break;
        case TY_I32: case TY_U32: bs = AEGIR_LAYOUT_I32_SIZE; ba = AEGIR_LAYOUT_I32_ALIGN; break;
        case TY_I64: case TY_U64: bs = AEGIR_LAYOUT_I64_SIZE; ba = AEGIR_LAYOUT_I64_ALIGN; break;
        case TY_F32: bs = AEGIR_LAYOUT_F32_SIZE; ba = AEGIR_LAYOUT_F32_ALIGN; break;
        case TY_F64: bs = AEGIR_LAYOUT_F64_SIZE; ba = AEGIR_LAYOUT_F64_ALIGN; break;
        case TY_STR: bs = AEGIR_LAYOUT_STR_SIZE; ba = AEGIR_LAYOUT_STR_ALIGN; break;
        case TY_CHAN: case TY_MUTEX: case TY_ATOMIC: case TY_THREAD: case TY_BUF:
            bs = AEGIR_LAYOUT_PTR_SIZE; ba = AEGIR_LAYOUT_PTR_SIZE; break;
        default: return false;
        }
    } else {
        StructDecl *sd = find_struct_decl(ctx, tr->name.data, tr->name.len);
        if (sd != NULL) {
            if (!ast_layout_struct(ctx, sd, &bs, &ba, depth + 1)) return false;
        } else {
            EnumDecl *ed = find_enum_decl(ctx, tr->name.data, tr->name.len);
            if (ed == NULL) return false;
            if (!ast_layout_enum(ctx, ed, &bs, &ba, depth + 1)) return false;
        }
    }
    if (tr->is_array) {
        if (tr->array_len == 0 || bs == 0 || bs > UINT64_MAX / tr->array_len) {
            return false;
        }
        bs *= tr->array_len;
    }
    *size = bs;
    *align = ba;
    return true;
}

typedef struct ExportEntry {
    char *kind;
    char *name;
    char *text;
    char *layout;
} ExportEntry;

typedef struct ExportList {
    ExportEntry *items;
    size_t count;
    size_t cap;
} ExportList;

static void el_add(ExportList *l, const char *kind, const char *name,
                   const char *text, const char *layout) {
    if (l->count == l->cap) {
        size_t nc = l->cap == 0 ? 32 : l->cap * 2u;
        l->items = (ExportEntry *)xrealloc_or_fatal(l->items,
                                                    nc * sizeof(ExportEntry));
        l->cap = nc;
    }
    l->items[l->count].kind = adup(kind);
    l->items[l->count].name = adup(name);
    l->items[l->count].text = adup(text);
    l->items[l->count].layout = adup(layout != NULL ? layout : "");
    l->count++;
}

static void el_free(ExportList *l) {
    size_t i;
    for (i = 0; i < l->count; i++) {
        free(l->items[i].kind);
        free(l->items[i].name);
        free(l->items[i].text);
        free(l->items[i].layout);
    }
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static int cmp_export(const void *a, const void *b) {
    const ExportEntry *x = (const ExportEntry *)a;
    const ExportEntry *y = (const ExportEntry *)b;
    int c = strcmp(x->kind, y->kind);
    if (c != 0) return c;
    c = strcmp(x->name, y->name);
    if (c != 0) return c;
    return strcmp(x->text, y->text);
}

static char *abi_descriptor(void) {
    ABuf b;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    memset(&b, 0, sizeof(b));
    ab_puts(&b, "aegir-abi-v1\n");
    ab_puts(&b, "target=lp64\n");
    ab_puts(&b, "pointer_bytes=8\nstr_bytes=16\nstr_align=8\nbool_bytes=1\n");
    ab_fmt(&b, "i32_bytes=%u\ni64_bytes=%u\nrt_abi=%u\nbc_version=%u\n",
           (unsigned)AEGIR_LAYOUT_I32_SIZE, (unsigned)AEGIR_LAYOUT_I64_SIZE,
           (unsigned)AEGIR_RT_ABI_VERSION, (unsigned)BC_VERSION);
    sha256_init(&sh);
    sha256_update(&sh, b.data, b.len);
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    free(b.data);
    return hex;
}

static char *iface_cache_key(const char *pkg_name, const char *pkg_version,
                             const char *source_hash) {
    ABuf b;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    memset(&b, 0, sizeof(b));
    ab_fmt(&b, "iface-v3\ncompiler=%s\nir=%u\nabi=%u\ntarget=lp64\n", AEGIR_VERSION,
           (unsigned)BC_VERSION, (unsigned)AEGIR_RT_ABI_VERSION);
    ab_fmt(&b, "%s\n%s\n%s\n", pkg_name != NULL ? pkg_name : "",
           pkg_version != NULL ? pkg_version : "",
           source_hash != NULL ? source_hash : "");
    sha256_init(&sh);
    sha256_update(&sh, b.data, b.len);
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    free(b.data);
    return hex;
}

static bool read_cached_interface(const char *cache_dir, const char *name,
                                  const char *version, const char *source_hash,
                                  char **out_text, char **out_hash,
                                  char **out_layout) {
    char *key = iface_cache_key(name, version, source_hash);
    char path[4096];
    char *text = NULL;
    size_t len = 0;
    Sha256 sh;
    uint8_t d[32];
    char *hex;
    const char *layout_line;
    if (snprintf(path, sizeof(path), "%s/interfaces/%s.iface", cache_dir,
                 key) >= (int)sizeof(path)) {
        free(key);
        return false;
    }
    free(key);
    if (!a_read_file(path, &text, &len) || text == NULL) {
        free(text);
        return false;
    }
    layout_line = strstr(text, "layout ");
    if (layout_line == NULL) {
        free(text);
        return false;
    }
    {
        const char *nl = strchr(layout_line, '\n');
        size_t n = nl != NULL ? (size_t)(nl - layout_line) : strlen(layout_line);
        *out_layout = a_strndup(layout_line + 7u, n > 7u ? n - 7u : 0);
    }
    sha256_init(&sh);
    sha256_update(&sh, text, len);
    sha256_final(&sh, d);
    hex = (char *)xmalloc_or_fatal(65);
    sha256_hex(d, hex);
    *out_hash = hex;
    *out_text = text;
    return true;
}

static void write_cached_interface(const char *cache_dir, const char *name,
                                   const char *version, const char *source_hash,
                                   const char *text, size_t len) {
    char *key;
    char dir[4096];
    char path[4096];
    if (cache_dir == NULL || cache_dir[0] == '\0') return;
    if (snprintf(dir, sizeof(dir), "%s/interfaces", cache_dir) >=
        (int)sizeof(dir)) {
        return;
    }
    if (!a_mkdir_p(dir)) return;
    key = iface_cache_key(name, version, source_hash);
    if (snprintf(path, sizeof(path), "%s/%s.iface", dir, key) <
        (int)sizeof(path)) {
        (void)a_write_atomic(path, text, len);
    }
    free(key);
}

bool pkg_interface_describe(const char *dir, const char *pkg_name,
                            const char *pkg_version, const char *cache_dir,
                            bool allow_cache, char **out_text,
                            char **out_hash, char **out_layout_hash,
                            char **out_source_hash, char *err, size_t err_cap) {
    char *source_hash;
    AStrList files;
    ParsedUnit *units = NULL;
    size_t nunits = 0;
    size_t i;
    LayoutCtx lctx;
    ExportList exports;
    ABuf text;
    ABuf layout_buf;
    char *abi;
    Sha256 sh;
    uint8_t d[32];
    char *iface_hash;
    char *layout_hash;
    *out_text = NULL;
    *out_hash = NULL;
    *out_layout_hash = NULL;
    *out_source_hash = NULL;
    source_hash = pkg_tree_hash(dir);
    *out_source_hash = adup(source_hash);
    if (allow_cache && cache_dir != NULL && cache_dir[0] != '\0') {
        if (read_cached_interface(cache_dir, pkg_name, pkg_version, source_hash,
                                  out_text, out_hash, out_layout_hash)) {
            free(source_hash);
            return true;
        }
    }
    memset(&files, 0, sizeof(files));
    collect_files_rec(dir, "", true, &files);
    if (files.count > 1) {
        qsort(files.items, files.count, sizeof(char *), cmp_strp);
    }
    units = (ParsedUnit *)xcalloc_or_fatal(files.count == 0 ? 1 : files.count,
                                           sizeof(ParsedUnit));
    for (i = 0; i < files.count; i++) {
        char *full = a_join(dir, files.items[i]);
        char *data = NULL;
        size_t len = 0;
        Diag diag;
        ParsedUnit *u = &units[nunits];
        memset(&diag, 0, sizeof(diag));
        if (!a_read_file(full, &data, &len)) {
            free(full);
            continue;
        }
        u->rel = adup(files.items[i]);
        u->path = full;
        source_init_take(&u->src, (uint8_t *)data, len);
        arena_init(&u->arena);
        memset(&u->tokens, 0, sizeof(u->tokens));
        if (lex_source(&u->src, &u->arena, &u->tokens, &diag) &&
            parse_source(&u->src, &u->tokens, &u->arena, &diag, &u->prog)) {
            nunits++;
        } else {
            token_list_free(&u->tokens);
            arena_destroy(&u->arena);
            source_destroy(&u->src);
            free(u->rel);
            free(u->path);
        }
    }
    sl_free(&files);
    memset(&lctx, 0, sizeof(lctx));
    lctx.units = units;
    lctx.nunits = nunits;
    memset(&exports, 0, sizeof(exports));
    for (i = 0; i < nunits; i++) {
        Program *p = units[i].prog;
        size_t k;
        for (k = 0; k < p->nstructs; k++) {
            StructDecl *sd = p->structs[k];
            ABuf b;
            char *name;
            char layout[128];
            size_t fi;
            if (sd->origin != NULL || !sd->is_pub) continue;
            memset(&b, 0, sizeof(b));
            ab_add(&b, sd->name.data, sd->name.len);
            ab_generic_params(&b, sd->type_params, sd->ntype_params);
            ab_puts(&b, " { ");
            for (fi = 0; fi < sd->nfields; fi++) {
                if (fi > 0) ab_puts(&b, "; ");
                if (sd->fields[fi].is_pub) ab_puts(&b, "pub ");
                canon_typeref(&sd->fields[fi].type, &b);
                ab_puts(&b, " ");
                ab_add(&b, sd->fields[fi].name.data,
                       sd->fields[fi].name.len);
            }
            ab_puts(&b, " }");
            layout[0] = '\0';
            if (sd->ntype_params == 0) {
                uint64_t sz = 0, al = 1;
                if (ast_layout_struct(&lctx, sd, &sz, &al, 0)) {
                    snprintf(layout, sizeof(layout), "size=%llu align=%llu",
                             (unsigned long long)sz, (unsigned long long)al);
                } else {
                    snprintf(layout, sizeof(layout), "size=unknown align=unknown");
                }
            } else {
                snprintf(layout, sizeof(layout), "generic");
            }
            name = a_strndup(sd->name.data, sd->name.len);
            el_add(&exports, "struct", name, b.data != NULL ? b.data : "",
                   layout);
            free(name);
            free(b.data);
        }
        for (k = 0; k < p->nenums; k++) {
            EnumDecl *ed = p->enums[k];
            ABuf b;
            char *name;
            char layout[128];
            size_t vi;
            if (ed->origin != NULL || !ed->is_pub) continue;
            memset(&b, 0, sizeof(b));
            ab_add(&b, ed->name.data, ed->name.len);
            ab_generic_params(&b, ed->type_params, ed->ntype_params);
            ab_puts(&b, " { ");
            for (vi = 0; vi < ed->nvariants; vi++) {
                VariantDecl *vd = &ed->variants[vi];
                size_t pi;
                if (vi > 0) ab_puts(&b, " | ");
                ab_add(&b, vd->name.data, vd->name.len);
                if (vd->npayload > 0) {
                    ab_puts(&b, "(");
                    for (pi = 0; pi < vd->npayload; pi++) {
                        if (pi > 0) ab_puts(&b, ",");
                        canon_typeref(&vd->payload[pi], &b);
                    }
                    ab_puts(&b, ")");
                }
            }
            ab_puts(&b, " }");
            layout[0] = '\0';
            if (ed->ntype_params == 0) {
                uint64_t sz = 0, al = 1;
                if (ast_layout_enum(&lctx, ed, &sz, &al, 0)) {
                    snprintf(layout, sizeof(layout), "size=%llu align=%llu",
                             (unsigned long long)sz, (unsigned long long)al);
                } else {
                    snprintf(layout, sizeof(layout), "size=unknown align=unknown");
                }
            } else {
                snprintf(layout, sizeof(layout), "generic");
            }
            name = a_strndup(ed->name.data, ed->name.len);
            el_add(&exports, "enum", name, b.data != NULL ? b.data : "",
                   layout);
            free(name);
            free(b.data);
        }
        for (k = 0; k < p->nconsts; k++) {
            ConstDecl *cd = p->consts[k];
            ABuf b;
            if (!cd->is_pub) continue;
            char *name;
            size_t qi;
            size_t off = cd->init != NULL ? cd->init->span.offset : 0;
            size_t len = cd->init != NULL ? cd->init->span.len : 0;
            memset(&b, 0, sizeof(b));
            ab_add(&b, cd->name.data, cd->name.len);
            ab_puts(&b, " : ");
            canon_typeref(&cd->type, &b);
            ab_puts(&b, " = ");
            if (off <= units[i].src.len && len <= units[i].src.len - off) {
                for (qi = 0; qi < len; qi++) {
                    unsigned char ch = units[i].src.data[off + qi];
                    if (ch == '\n' || ch == '\r' || ch == '\t') {
                        ab_puts(&b, " ");
                    } else {
                        char cch = (char)ch;
                        ab_add(&b, &cch, 1u);
                    }
                }
            }
            name = a_strndup(cd->name.data, cd->name.len);
            el_add(&exports, "const", name, b.data != NULL ? b.data : "",
                   "");
            free(name);
            free(b.data);
        }
        for (k = 0; k < p->nglobals; k++) {
            GlobalDecl *gd = p->globals[k];
            ABuf b;
            if (!gd->is_pub) continue;
            char *name;
            size_t qi;
            size_t off = gd->init != NULL ? gd->init->span.offset : 0;
            size_t len = gd->init != NULL ? gd->init->span.len : 0;
            memset(&b, 0, sizeof(b));
            ab_add(&b, gd->name.data, gd->name.len);
            ab_puts(&b, " : ");
            canon_typeref(&gd->type, &b);
            ab_puts(&b, " = ");
            if (off <= units[i].src.len && len <= units[i].src.len - off) {
                for (qi = 0; qi < len; qi++) {
                    unsigned char ch = units[i].src.data[off + qi];
                    if (ch == '\n' || ch == '\r' || ch == '\t') {
                        ab_puts(&b, " ");
                    } else {
                        char cch = (char)ch;
                        ab_add(&b, &cch, 1u);
                    }
                }
            }
            name = a_strndup(gd->name.data, gd->name.len);
            el_add(&exports, "global", name, b.data != NULL ? b.data : "",
                   "");
            free(name);
            free(b.data);
        }
        for (k = 0; k < p->nfuncs; k++) {
            FunctionDecl *fn = p->funcs[k];
            ABuf b;
            char *name;
            size_t pi;
            if (fn->origin != NULL || fn->is_impl_method || !fn->is_pub) continue;
            memset(&b, 0, sizeof(b));
            ab_add(&b, fn->name.data, fn->name.len);
            ab_generic_params(&b, fn->type_params, fn->ntype_params);
            ab_puts(&b, "(");
            for (pi = 0; pi < fn->nparams; pi++) {
                if (pi > 0) ab_puts(&b, ", ");
                canon_typeref(&fn->params[pi].type, &b);
            }
            ab_puts(&b, ") -> ");
            canon_typeref(&fn->ret_type, &b);
            if (fn->is_extern) ab_puts(&b, " extern \"C\"");
            name = a_strndup(fn->name.data, fn->name.len);
            el_add(&exports, "fn", name, b.data != NULL ? b.data : "", "");
            free(name);
            free(b.data);
        }
        for (k = 0; k < p->ntraits; k++) {
            TraitDecl *td = p->traits[k];
            ABuf b;
            char *name;
            size_t mi;
            if (!td->is_pub) continue;
            memset(&b, 0, sizeof(b));
            ab_add(&b, td->name.data, td->name.len);
            ab_generic_params(&b, td->type_params, td->ntype_params);
            if (td->nsupertraits > 0) {
                size_t si;
                ab_puts(&b, " : ");
                for (si = 0; si < td->nsupertraits; si++) {
                    size_t ai;
                    if (si > 0) ab_puts(&b, "+");
                    ab_add(&b, td->supertraits[si].name.data,
                           td->supertraits[si].name.len);
                    if (td->supertraits[si].ntype_args > 0) {
                        ab_puts(&b, "[");
                        for (ai = 0; ai < td->supertraits[si].ntype_args;
                             ai++) {
                            if (ai > 0) ab_puts(&b, ",");
                            canon_typeref(
                                &td->supertraits[si].type_args[ai], &b);
                        }
                        ab_puts(&b, "]");
                    }
                }
            }
            ab_puts(&b, " { ");
            for (mi = 0; mi < td->nassoc_types; mi++) {
                if (mi > 0) ab_puts(&b, "; ");
                ab_puts(&b, "type ");
                ab_add(&b, td->assoc_types[mi].name.data,
                       td->assoc_types[mi].name.len);
                ab_puts(&b, ";");
            }
            for (mi = 0; mi < td->nmethods; mi++) {
                if (mi > 0 || td->nassoc_types > 0) ab_puts(&b, "; ");
                ab_method_sig(&b, td->methods[mi]);
            }
            ab_puts(&b, " }");
            name = a_strndup(td->name.data, td->name.len);
            el_add(&exports, "trait", name, b.data != NULL ? b.data : "",
                   "");
            free(name);
            free(b.data);
        }
        for (k = 0; k < p->nimpls; k++) {
            ImplDecl *im = p->impls[k];
            ABuf b;
            ABuf nb;
            char *name;
            size_t mi;
            if (!im->is_pub) continue;
            memset(&b, 0, sizeof(b));
            memset(&nb, 0, sizeof(nb));
            ab_puts(&b, "impl");
            ab_generic_params(&b, im->type_params, im->ntype_params);
            ab_puts(&b, " ");
            if (!im->is_inherent) {
                size_t ai;
                ab_add(&b, im->trait_name.data, im->trait_name.len);
                if (im->ntrait_args > 0) {
                    ab_puts(&b, "[");
                    for (ai = 0; ai < im->ntrait_args; ai++) {
                        if (ai > 0) ab_puts(&b, ",");
                        canon_typeref(&im->trait_args[ai], &b);
                    }
                    ab_puts(&b, "]");
                }
                ab_puts(&b, " for ");
            }
            canon_typeref(&im->target, &b);
            ab_puts(&b, " { ");
            for (mi = 0; mi < im->nassoc_bindings; mi++) {
                if (mi > 0) ab_puts(&b, "; ");
                ab_puts(&b, "type ");
                ab_add(&b, im->assoc_bindings[mi].name.data,
                       im->assoc_bindings[mi].name.len);
                ab_puts(&b, " = ");
                canon_typeref(&im->assoc_bindings[mi].type, &b);
                ab_puts(&b, ";");
            }
            for (mi = 0; mi < im->nmethods; mi++) {
                if (mi > 0 || im->nassoc_bindings > 0) ab_puts(&b, "; ");
                ab_method_sig(&b, im->methods[mi]);
            }
            ab_puts(&b, " }");
            if (!im->is_inherent) {
                ab_add(&nb, im->trait_name.data, im->trait_name.len);
                ab_puts(&nb, "_for_");
            } else {
                ab_puts(&nb, "inherent_");
            }
            canon_typeref(&im->target, &nb);
            name = a_strndup(nb.data != NULL ? nb.data : "", nb.len);
            el_add(&exports, "impl", name, b.data != NULL ? b.data : "",
                   "");
            free(name);
            free(nb.data);
            free(b.data);
        }
        for (k = 0; k < p->nprotos; k++) {
            FunctionDecl *pr = p->protos[k];
            ABuf b;
            char *name;
            size_t pi;
            size_t ci;
            memset(&b, 0, sizeof(b));
            ab_add(&b, pr->name.data, pr->name.len);
            if (pr->ntype_params > 0) {
                size_t gi;
                ab_puts(&b, "[");
                for (gi = 0; gi < pr->ntype_params; gi++) {
                    if (gi > 0) ab_puts(&b, ",");
                    ab_add(&b, pr->type_params[gi].name.data,
                           pr->type_params[gi].name.len);
                }
                ab_puts(&b, "]");
            }
            ab_puts(&b, "(");
            for (pi = 0; pi < pr->nparams; pi++) {
                if (pi > 0) ab_puts(&b, ", ");
                canon_typeref(&pr->params[pi].type, &b);
            }
            ab_puts(&b, ") -> ");
            canon_typeref(&pr->ret_type, &b);
            for (ci = 0; ci < pr->nclauses; ci++) {
                ContractClause *cl = &pr->clauses[ci];
                size_t off = cl->expr != NULL ? cl->expr->span.offset : 0;
                size_t len = cl->expr != NULL ? cl->expr->span.len : 0;
                size_t qi;
                ab_puts(&b, cl->kind == CONTRACT_REQUIRES ? " requires "
                                                          : " ensures ");
                if (off <= units[i].src.len &&
                    len <= units[i].src.len - off) {
                    for (qi = 0; qi < len; qi++) {
                        unsigned char ch = units[i].src.data[off + qi];
                        if (ch == '\n' || ch == '\r' || ch == '\t') {
                            ab_puts(&b, " ");
                        } else {
                            char cch = (char)ch;
                            ab_add(&b, &cch, 1u);
                        }
                    }
                }
            }
            name = a_strndup(pr->name.data, pr->name.len);
            el_add(&exports, "prototype", name,
                   b.data != NULL ? b.data : "", "");
            free(name);
            free(b.data);
        }
    }
    if (exports.count > 1) {
        qsort(exports.items, exports.count, sizeof(ExportEntry), cmp_export);
    }
    memset(&layout_buf, 0, sizeof(layout_buf));
    for (i = 0; i < exports.count; i++) {
        if (exports.items[i].layout[0] != '\0') {
            ab_fmt(&layout_buf, "%s %s %s\n", exports.items[i].kind,
                   exports.items[i].name, exports.items[i].layout);
        }
    }
    abi = abi_descriptor();
    ab_fmt(&layout_buf, "abi %s\n", abi);
    sha256_init(&sh);
    sha256_update(&sh, layout_buf.data != NULL ? layout_buf.data : "",
                  layout_buf.len);
    sha256_final(&sh, d);
    layout_hash = (char *)xmalloc_or_fatal(65);
    sha256_hex(d, layout_hash);
    memset(&text, 0, sizeof(text));
    ab_puts(&text, "aegir-interface 1\n");
    ab_fmt(&text, "package %s\n", pkg_name != NULL ? pkg_name : "");
    ab_fmt(&text, "version %s\n", pkg_version != NULL ? pkg_version : "");
    ab_fmt(&text, "abi %s\n", abi);
    ab_fmt(&text, "layout %s\n", layout_hash);
    ab_fmt(&text, "target lp64\n");
    ab_fmt(&text, "ir %u\n", (unsigned)BC_VERSION);
    for (i = 0; i < exports.count; i++) {
        ExportEntry *e = &exports.items[i];
        if (strcmp(e->kind, "fn") == 0) {
            ab_fmt(&text, "export fn %s\n", e->text);
        } else {
            ab_fmt(&text, "export %s %s\n", e->kind, e->text);
            if (e->layout[0] != '\0') {
                ab_fmt(&text, "export %s %s layout %s\n", e->kind, e->name,
                       e->layout);
            }
        }
    }
    sha256_init(&sh);
    sha256_update(&sh, text.data != NULL ? text.data : "", text.len);
    sha256_final(&sh, d);
    iface_hash = (char *)xmalloc_or_fatal(65);
    sha256_hex(d, iface_hash);
    write_cached_interface(cache_dir, pkg_name, pkg_version, source_hash,
                           text.data != NULL ? text.data : "", text.len);
    el_free(&exports);
    free(abi);
    free(layout_buf.data);
    free(source_hash);
    for (i = 0; i < nunits; i++) {
        token_list_free(&units[i].tokens);
        arena_destroy(&units[i].arena);
        source_destroy(&units[i].src);
        free(units[i].rel);
        free(units[i].path);
    }
    free(units);
    (void)err;
    (void)err_cap;
    *out_text = text.data != NULL ? text.data : adup("");
    *out_hash = iface_hash;
    *out_layout_hash = layout_hash;
    return true;
}

/* ------------------------------------------------------------------ */
/* Artifact keys, paths, and validity                                  */
/* ------------------------------------------------------------------ */

char *pkg_artifact_key(const char *compiler_version, const char *target,
                       int opt_level, bool check_elision, bool trap_frames,
                       const char *backend, const char *config,
                       const char *features, const char *source_hash,
                       const char *deps_desc) {
    ABuf b;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    memset(&b, 0, sizeof(b));
    ab_fmt(&b, "aegir-pkg-artifact-key 1\n");
    ab_fmt(&b, "compiler=%s\n", compiler_version != NULL ? compiler_version : "");
    ab_fmt(&b, "ir=%u\n", (unsigned)BC_VERSION);
    ab_fmt(&b, "abi=%u\n", (unsigned)AEGIR_RT_ABI_VERSION);
    ab_fmt(&b, "target=%s\n", target != NULL ? target : "lp64");
    ab_fmt(&b, "backend=%s\n", backend != NULL ? backend : "c");
    ab_fmt(&b, "config=%s\n", config != NULL ? config : "release");
    ab_fmt(&b, "opt=%d\ncheck_elision=%d\ntrap_frames=%d\n", opt_level,
           check_elision ? 1 : 0, trap_frames ? 1 : 0);
    ab_fmt(&b, "features=%s\n", features != NULL ? features : "");
    ab_fmt(&b, "source=%s\n", source_hash != NULL ? source_hash : "");
    ab_fmt(&b, "deps=%s\n", deps_desc != NULL ? deps_desc : "");
    sha256_init(&sh);
    sha256_update(&sh, b.data, b.len);
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    free(b.data);
    return hex;
}

/* ------------------------------------------------------------------ */
/* Artifact paths, validity, and normalized package IR                 */
/* ------------------------------------------------------------------ */

static char *artifact_pkg_path(const char *artifact_dir, const char *pkg_name,
                               const char *key, const char *ext) {
    size_t n = strlen(artifact_dir) + strlen("/packages/") +
               strlen(pkg_name) + 2u + strlen(key) + strlen(ext) + 1u;
    char *out = (char *)xmalloc_or_fatal(n);
    snprintf(out, n, "%s/packages/%s/%s%s", artifact_dir, pkg_name, key, ext);
    return out;
}

char *pkg_artifact_ir_path(const char *artifact_dir, const char *pkg_name,
                           const char *key) {
    return artifact_pkg_path(artifact_dir, pkg_name, key, ".ir");
}

char *pkg_artifact_meta_path(const char *artifact_dir, const char *pkg_name,
                             const char *key) {
    return artifact_pkg_path(artifact_dir, pkg_name, key, ".meta");
}

char *pkg_artifact_iface_path(const char *artifact_dir, const char *iface_hash) {
    size_t n = strlen(artifact_dir) + strlen("/interfaces/") +
               strlen(iface_hash) + 7u;
    char *out = (char *)xmalloc_or_fatal(n);
    snprintf(out, n, "%s/interfaces/%s.iface", artifact_dir, iface_hash);
    return out;
}

static bool meta_field(const char *meta, const char *key, char *out,
                       size_t cap) {
    size_t klen = strlen(key);
    const char *p = meta;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
        if (len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = len - klen - 1u;
            if (vlen >= cap) vlen = cap - 1u;
            memcpy(out, p + klen + 1u, vlen);
            out[vlen] = '\0';
            return true;
        }
        if (nl == NULL) break;
        p = nl + 1;
    }
    return false;
}

bool pkg_artifact_valid(const char *artifact_dir, const char *pkg_name,
                        const char *key) {
    char *meta_path = pkg_artifact_meta_path(artifact_dir, pkg_name, key);
    char *ir_path = pkg_artifact_ir_path(artifact_dir, pkg_name, key);
    char *meta = NULL;
    size_t mlen = 0;
    char keybuf[128];
    char shabuf[128];
    char *actual = NULL;
    bool ok = false;
    if (!a_read_file(meta_path, &meta, &mlen)) goto done;
    if (!meta_field(meta, "key", keybuf, sizeof(keybuf)) ||
        strcmp(keybuf, key) != 0) {
        goto done;
    }
    if (!meta_field(meta, "ir_sha256", shabuf, sizeof(shabuf))) goto done;
    actual = a_file_sha256_hex(ir_path);
    if (actual != NULL && strcmp(actual, shabuf) == 0) ok = true;
done:
    free(actual);
    free(meta);
    free(meta_path);
    free(ir_path);
    return ok;
}

static void write_file_if_changed(const char *path, const char *data,
                                  size_t len) {
    char *existing = NULL;
    size_t elen = 0;
    if (a_read_file(path, &existing, &elen) && elen == len &&
        (len == 0 || memcmp(existing, data, len) == 0)) {
        free(existing);
        return;
    }
    free(existing);
    (void)a_write_atomic(path, data, len);
}

static const char *bc_builtin_name(TypeKind k) {
    switch (k) {
    case TY_VOID: return "void";
    case TY_BOOL: return "bool";
    case TY_I32: return "i32";
    case TY_I64: return "i64";
    case TY_U32: return "u32";
    case TY_U64: return "u64";
    case TY_F32: return "f32";
    case TY_F64: return "f64";
    case TY_STR: return "str";
    case TY_CHAN: return "chan";
    case TY_MUTEX: return "mutex";
    case TY_ATOMIC: return "atomic";
    case TY_THREAD: return "Thread";
    case TY_BUF: return "buf";
    case TY_CTOR: return "ctor";
    default: return "?";
    }
}

static void bc_type_key_rec(const BcModule *mod, TypeId id, ABuf *b,
                            int depth, TypeId *stack, size_t nstack) {
    const BcTypeDef *td;
    uint32_t i;
    if (depth > 24 || (size_t)id >= (size_t)mod->ntypes) {
        ab_fmt(b, "?%u", (unsigned)id);
        return;
    }
    td = &mod->types[id];
    if (td->kind == (uint32_t)TY_STRUCT ||
        td->kind == (uint32_t)TY_ENUM) {
        size_t k;
        for (k = 0; k < nstack; k++) {
            if (stack[k] == id) {
                ab_fmt(b, "@%u", (unsigned)(nstack - 1u - k));
                return;
            }
        }
        if (nstack >= 64u) {
            ab_fmt(b, "?%u", (unsigned)id);
            return;
        }
        stack[nstack] = id;
        nstack++;
    }
    switch ((TypeKind)td->kind) {
    case TY_STRUCT: {
        ab_puts(b, "struct{");
        for (i = 0; i < td->nfields; i++) {
            if (i > 0) ab_puts(b, ",");
            bc_type_key_rec(mod, td->field_types[i], b, depth + 1, stack,
                            nstack);
        }
        ab_puts(b, "}");
        return;
    }
    case TY_ENUM: {
        ab_puts(b, "enum{");
        for (i = 0; i < td->nvariants; i++) {
            uint32_t j;
            const BcVariantDef *vd = &td->variants[i];
            if (i > 0) ab_puts(b, "|");
            for (j = 0; j < vd->nfields; j++) {
                if (j > 0) ab_puts(b, ",");
                bc_type_key_rec(mod, vd->field_types[j], b, depth + 1, stack,
                                nstack);
            }
        }
        ab_puts(b, "}");
        return;
    }
    case TY_ARRAY:
        ab_puts(b, "array<");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        ab_fmt(b, ">[%u]", (unsigned)td->array_len);
        return;
    case TY_REF_SHARED:
        ab_puts(b, "&");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        return;
    case TY_REF_MUT:
        ab_puts(b, "&mut ");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        return;
    case TY_SLICE_SHARED:
        ab_puts(b, "&[");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        ab_puts(b, "]");
        return;
    case TY_SLICE_MUT:
        ab_puts(b, "&mut [");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        ab_puts(b, "]");
        return;
    case TY_PTR:
        ab_puts(b, "*");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        return;
    case TY_PTR_MUT:
        ab_puts(b, "*mut ");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        return;
    case TY_CTOR:
        ab_fmt(b, "ctor{%u}<%u>", (unsigned)td->array_len,
               (unsigned)td->nfields);
        return;
    case TY_FN_PTR:
    case TY_FN: {
        uint32_t j;
        ab_puts(b, "fn(");
        for (j = 0; j < td->nfields; j++) {
            if (j > 0) ab_puts(b, ",");
            bc_type_key_rec(mod, td->field_types[j], b, depth + 1,
                            stack, nstack);
        }
        ab_puts(b, ")->");
        bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
        return;
    }
    case TY_CHAN:
    case TY_MUTEX:
    case TY_ATOMIC:
        if (td->base != 0 && id >= (TypeId)AEGIR_BUILTIN_TYPE_COUNT) {
            ab_puts(b, bc_builtin_name((TypeKind)td->kind));
            ab_puts(b, "<");
            bc_type_key_rec(mod, td->base, b, depth + 1, stack, nstack);
            ab_puts(b, ">");
            return;
        }
        ab_puts(b, bc_builtin_name((TypeKind)td->kind));
        return;
    default:
        ab_puts(b, bc_builtin_name((TypeKind)td->kind));
        return;
    }
}

static void bc_type_key(const BcModule *mod, TypeId id, ABuf *b, int depth) {
    TypeId stack[64];
    bc_type_key_rec(mod, id, b, depth, stack, 0);
}

static void bc_fn_sig_key(const BcModule *mod, const BcFunction *fn,
                          ABuf *b) {
    uint32_t i;
    ab_add(b, (const char *)fn->name, fn->name_len);
    ab_puts(b, "(");
    for (i = 0; i < fn->nparams; i++) {
        if (i > 0) ab_puts(b, ",");
        bc_type_key(mod, fn->local_types[i], b, 0);
    }
    ab_puts(b, ")->");
    bc_type_key(mod, fn->ret_type, b, 0);
}

static bool offset_pkg_owned(const AegirCompile *c, size_t offset,
                             bool *owned_mods) {
    size_t line = 0, col = 0;
    const SourceModule *sm = NULL;
    size_t idx;
    if (c == NULL || owned_mods == NULL) return false;
    if (!source_map_lookup(&c->map, offset, &line, &col, &sm) || sm == NULL) {
        return false;
    }
    idx = (size_t)(sm - c->map.mods);
    if (idx >= c->map.nmods) return false;
    return owned_mods[idx];
}

static void abbrev_add(ABuf *b, const uint8_t *data, uint32_t len) {
    uint32_t i;
    ab_puts(b, "\"");
    for (i = 0; i < len; i++) {
        unsigned char ch = data[i];
        if (ch == '"' || ch == '\\') {
            ab_puts(b, "\\");
            ab_add(b, (const char *)&ch, 1);
        } else if (ch == '\n') {
            ab_puts(b, "\\n");
        } else if (ch >= 0x20 && ch < 0x7f) {
            ab_add(b, (const char *)&ch, 1);
        } else {
            ab_fmt(b, "\\x%02x", (unsigned)ch);
        }
    }
    ab_puts(b, "\"");
}

static void normalize_bc_function(const BcModule *mod, const BcFunction *fn,
                                  ABuf *b) {
    uint32_t i;
    ABuf sig;
    memset(&sig, 0, sizeof(sig));
    bc_fn_sig_key(mod, fn, &sig);
    ab_fmt(b, "fn %s flags=%u params=%u locals=%u ret=", sig.data,
           (unsigned)fn->flags, (unsigned)fn->nparams,
           (unsigned)fn->local_count);
    bc_type_key(mod, fn->ret_type, b, 0);
    ab_puts(b, " local_types=");
    for (i = 0; i < fn->local_count; i++) {
        if (i > 0) ab_puts(b, ",");
        bc_type_key(mod, fn->local_types[i], b, 0);
    }
    ab_fmt(b, " code=%u\n", (unsigned)fn->code_len);
    free(sig.data);
    for (i = 0; i < fn->code_len; i++) {
        const BcInstr *in = &fn->code[i];
        BcOp op = (BcOp)in->op;
        ab_fmt(b, "  %u %s ", (unsigned)i, bc_op_name(op));
        switch (op) {
        case BC_PUSH_STR:
            if (in->operand < mod->nstrings) {
                abbrev_add(b, mod->strings[in->operand].data,
                           mod->strings[in->operand].len);
            } else {
                ab_puts(b, "?");
            }
            break;
        case BC_CALL:
        case BC_SPAWN:
            if (in->operand < mod->nfuncs) {
                ABuf ck;
                memset(&ck, 0, sizeof(ck));
                bc_fn_sig_key(mod, &mod->funcs[in->operand], &ck);
                ab_puts(b, ck.data != NULL ? ck.data : "?");
                free(ck.data);
            } else {
                ab_puts(b, "?");
            }
            break;
        case BC_STRUCT_NEW:
        case BC_ENUM_NEW:
        case BC_FIELD_GET:
        case BC_FIELD_SET:
        case BC_ENUM_TAG:
        case BC_ENUM_PAYLOAD:
        case BC_CAST:
        case BC_ARRAY_NEW:
        case BC_ARRAY_GET:
        case BC_ARRAY_SET_LOCAL:
        case BC_SLOT_LOAD:
        case BC_SLOT_STORE:
        case BC_SLOT_REF:
        case BC_SLOT_RESERVE:
        case BC_BOX_FREE:
        case BC_BOX_NONNULL:
        case BC_STR_RETAIN:
        case BC_STR_RELEASE:
        case BC_FIELD_REF:
        case BC_FIELD_SET_LOCAL:
        case BC_FIELD_SET_REF:
            bc_type_key(mod, in->operand, b, 0);
            break;
        case BC_GLOBAL_LOAD:
        case BC_GLOBAL_STORE:
        case BC_MAKE_GLOBAL_REF:
            if (in->operand < mod->nglobals) {
                bc_type_key(mod, mod->globals[in->operand].type, b, 0);
            } else {
                ab_puts(b, "?");
            }
            break;
        default:
            ab_fmt(b, "%u", (unsigned)in->operand);
            break;
        }
        ab_fmt(b, " imm=%llu loc=%u:%u\n", (unsigned long long)in->imm,
               (unsigned)in->line, (unsigned)in->col);
    }
}

typedef struct NormEntry {
    char *key;
    char *text;
} NormEntry;

typedef struct NormList {
    NormEntry *items;
    size_t count;
    size_t cap;
} NormList;

static void nl_add(NormList *l, const char *key, const char *text) {
    if (l->count == l->cap) {
        size_t nc = l->cap == 0 ? 32 : l->cap * 2u;
        l->items = (NormEntry *)xrealloc_or_fatal(l->items,
                                                  nc * sizeof(NormEntry));
        l->cap = nc;
    }
    l->items[l->count].key = adup(key);
    l->items[l->count].text = adup(text);
    l->count++;
}

static void nl_free(NormList *l) {
    size_t i;
    for (i = 0; i < l->count; i++) {
        free(l->items[i].key);
        free(l->items[i].text);
    }
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static int cmp_norm(const void *a, const void *b) {
    const NormEntry *x = (const NormEntry *)a;
    const NormEntry *y = (const NormEntry *)b;
    int c = strcmp(x->key, y->key);
    if (c != 0) return c;
    return strcmp(x->text, y->text);
}

typedef struct NormCtx {
    const AegirCompile *compile;
    const BcModule *mod;
    const char *pkg_canon;
    const char *pkg_source_hash;
    const char *artifact_dir;
    const char *compiler_version;
    const char *target;
    const char *config;
    const char *backend;
    int opt_level;
    bool check_elision;
    bool trap_frames;
    const PkgArtifactPkgInfo *pkgs;
    size_t npkgs;
    bool *owned_mods;
    size_t nmods;
    NormList *out;
} NormCtx;

static const char *pkg_source_for_path(const NormCtx *ctx, const char *modpath) {
    char *rp = realpath(modpath, NULL);
    size_t i;
    const char *best = ctx->pkg_source_hash;
    if (rp == NULL) return best;
    for (i = 0; i < ctx->npkgs; i++) {
        const char *d = ctx->pkgs[i].dir;
        size_t dl = strlen(d);
        if (strncmp(rp, d, dl) == 0 && (rp[dl] == '\0' || rp[dl] == '/')) {
            best = ctx->pkgs[i].source_hash;
            break;
        }
    }
    free(rp);
    return best;
}

static bool template_source_hash(const NormCtx *ctx, const FunctionDecl *tmpl,
                                 char out[65]) {
    size_t line = 0, col = 0;
    const SourceModule *sm = NULL;
    size_t start;
    size_t end;
    Sha256 sh;
    uint8_t d[32];
    if (ctx->compile == NULL || tmpl == NULL || tmpl->body == NULL ||
        tmpl->body->kind != ST_BLOCK) {
        return false;
    }
    if (!source_map_lookup(&ctx->compile->map, tmpl->name_offset, &line, &col,
                           &sm) || sm == NULL || sm->src == NULL) {
        return false;
    }
    if (tmpl->name_offset < sm->base || tmpl->body->u.block.rbrace_offset < sm->base) {
        return false;
    }
    start = tmpl->name_offset - sm->base;
    end = tmpl->body->u.block.rbrace_offset - sm->base + 1u;
    if (start >= end || end > sm->src->len) return false;
    sha256_init(&sh);
    sha256_update(&sh, sm->src->data + start, end - start);
    sha256_final(&sh, d);
    sha256_hex(d, out);
    return true;
}

static char *mono_key_for(const NormCtx *ctx, const FunctionDecl *fd,
                          const BcFunction *fn, const char *owner_hash) {
    ABuf b;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    ABuf sig;
    size_t i;
    memset(&b, 0, sizeof(b));
    memset(&sig, 0, sizeof(sig));
    bc_fn_sig_key(ctx->mod, fn, &sig);
    ab_puts(&b, "mono-v1\n");
    ab_fmt(&b, "compiler=%s\nir=%u\nabi=%u\ntarget=%s\nbackend=%s\nconfig=%s\n",
           ctx->compiler_version != NULL ? ctx->compiler_version : "",
           (unsigned)BC_VERSION, (unsigned)AEGIR_RT_ABI_VERSION,
           ctx->target != NULL ? ctx->target : "lp64",
           ctx->backend != NULL ? ctx->backend : "c",
           ctx->config != NULL ? ctx->config : "release");
    ab_fmt(&b, "opt=%d\ncheck_elision=%d\ntrap_frames=%d\n", ctx->opt_level,
           ctx->check_elision ? 1 : 0, ctx->trap_frames ? 1 : 0);
    ab_fmt(&b, "template_hash=%s\n",
           owner_hash != NULL ? owner_hash : "");
    ab_add(&b, (const char *)fn->name, fn->name_len);
    ab_puts(&b, "\n");
    ab_puts(&b, sig.data != NULL ? sig.data : "");
    ab_puts(&b, "\n");
    if (fd != NULL && fd->ntype_args > 0) {
        ab_puts(&b, "args=");
        for (i = 0; i < fd->ntype_args; i++) {
            if (i > 0) ab_puts(&b, ",");
            bc_type_key(ctx->mod, fd->type_arg_ids[i], &b, 0);
        }
        ab_puts(&b, "\n");
    }
    sha256_init(&sh);
    sha256_update(&sh, b.data, b.len);
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    free(sig.data);
    free(b.data);
    return hex;
}

static bool mono_cache_load(const NormCtx *ctx, const char *key, char **out) {
    char path[4096];
    char *data = NULL;
    size_t len = 0;
    if (ctx->artifact_dir == NULL) return false;
    if (snprintf(path, sizeof(path), "%s/mono/%s.mono", ctx->artifact_dir,
                 key) >= (int)sizeof(path)) {
        return false;
    }
    if (!a_read_file(path, &data, &len)) return false;
    if (len > PKG_MONO_MAX_BYTES) {
        free(data);
        return false;
    }
    {
        const char *nl = strchr(data, '\n');
        unsigned long expected_len = 0;
        char stored_key[128];
        char stored_sha[65];
        Sha256 sh;
        uint8_t dig[32];
        char actual_sha[65];
        const char *body;
        size_t body_len;
        int n = nl != NULL ? sscanf(data, "mono %127s %lu %64s",
                                     stored_key, &expected_len, stored_sha) : 0;
        if (nl == NULL || n != 3 || strcmp(stored_key, key) != 0) {
            free(data);
            return false;
        }
        body = nl + 1;
        body_len = len - (size_t)(body - data);
        if (expected_len != (unsigned long)body_len) {
            free(data);
            return false;
        }
        sha256_init(&sh);
        sha256_update(&sh, body, body_len);
        sha256_final(&sh, dig);
        sha256_hex(dig, actual_sha);
        if (strcmp(actual_sha, stored_sha) != 0) {
            free(data);
            return false;
        }
        *out = a_strndup(body, body_len);
        free(data);
        return true;
    }
}

static void mono_cache_store(const NormCtx *ctx, const char *key,
                             const char *text) {
    char dir[4096];
    char path[4096];
    ABuf b;
    Sha256 sh;
    uint8_t dig[32];
    char hex[65];
    size_t tlen = strlen(text);
    if (ctx->artifact_dir == NULL) return;
    if (snprintf(dir, sizeof(dir), "%s/mono", ctx->artifact_dir) >=
        (int)sizeof(dir)) {
        return;
    }
    if (!a_mkdir_p(dir)) return;
    if (snprintf(path, sizeof(path), "%s/%s.mono", dir, key) >=
        (int)sizeof(path)) {
        return;
    }
    sha256_init(&sh);
    sha256_update(&sh, text, tlen);
    sha256_final(&sh, dig);
    sha256_hex(dig, hex);
    memset(&b, 0, sizeof(b));
    ab_fmt(&b, "mono %s %zu %s\n", key, tlen, hex);
    ab_puts(&b, text);
    write_file_if_changed(path, b.data, b.len);
    free(b.data);
}

static void compute_owned_mods(NormCtx *ctx) {
    size_t i;
    ctx->nmods = ctx->compile != NULL ? ctx->compile->map.nmods : 0;
    ctx->owned_mods = (bool *)xcalloc_or_fatal(ctx->nmods == 0 ? 1 : ctx->nmods,
                                               sizeof(bool));
    for (i = 0; i < ctx->nmods; i++) {
        char *rp = realpath(ctx->compile->map.mods[i].path, NULL);
        const char *p = rp != NULL ? rp : ctx->compile->map.mods[i].path;
        size_t pl = strlen(ctx->pkg_canon);
        ctx->owned_mods[i] = strncmp(p, ctx->pkg_canon, pl) == 0 &&
                             (p[pl] == '\0' || p[pl] == '/');
        free(rp);
    }
}

static void normalize_one_function(NormCtx *ctx, size_t fi) {
    const BcFunction *fn = &ctx->mod->funcs[fi];
    const FunctionDecl *fd = NULL;
    ABuf text;
    ABuf key_buf;
    char *mono_key = NULL;
    char *cached = NULL;
    bool owned = true;
    if (ctx->compile != NULL && ctx->compile->prog != NULL &&
        fi < ctx->compile->prog->nfuncs) {
        fd = ctx->compile->prog->funcs[fi];
    }
    if (fd != NULL && fd->is_template) return;
    if (fd != NULL && ctx->compile != NULL &&
        !(fd->is_init || fd->is_fini)) {
        size_t off = fd->name_offset;
        owned = offset_pkg_owned(ctx->compile, off, ctx->owned_mods);
        if (!owned && fd->origin != NULL) {
            owned = offset_pkg_owned(ctx->compile, fd->origin->name_offset,
                                     ctx->owned_mods);
        }
        if (!owned && fd->origin == NULL) return;
    }
    memset(&text, 0, sizeof(text));
    if (fd != NULL && fd->origin != NULL) {
        const char *owner_hash = ctx->pkg_source_hash;
        char template_hash[65];
        size_t line = 0, col = 0;
        const SourceModule *sm = NULL;
        if (template_source_hash(ctx, fd->origin, template_hash)) {
            owner_hash = template_hash;
        } else if (ctx->compile != NULL &&
                   source_map_lookup(&ctx->compile->map,
                                     fd->origin->name_offset, &line, &col,
                                     &sm) && sm != NULL) {
            owner_hash = pkg_source_for_path(ctx, sm->path);
        }
        mono_key = mono_key_for(ctx, fd, fn, owner_hash);
        if (mono_cache_load(ctx, mono_key, &cached)) {
            if (owned) nl_add(ctx->out, mono_key, cached);
            free(cached);
            free(mono_key);
            return;
        }
        if (!owned) {
            normalize_bc_function(ctx->mod, fn, &text);
            mono_cache_store(ctx, mono_key, text.data != NULL ? text.data : "");
            free(text.data);
            free(mono_key);
            return;
        }
    }
    normalize_bc_function(ctx->mod, fn, &text);
    memset(&key_buf, 0, sizeof(key_buf));
    bc_fn_sig_key(ctx->mod, fn, &key_buf);
    if (mono_key != NULL) {
        mono_cache_store(ctx, mono_key, text.data != NULL ? text.data : "");
        nl_add(ctx->out, mono_key, text.data != NULL ? text.data : "");
        free(mono_key);
    } else {
        nl_add(ctx->out, key_buf.data != NULL ? key_buf.data : "",
               text.data != NULL ? text.data : "");
    }
    free(key_buf.data);
    free(text.data);
}

static char *canonical_dir(const char *path) {
    char *rp = realpath(path, NULL);
    return rp != NULL ? rp : adup(path);
}

static bool write_package_artifact(const char *artifact_dir,
                                   const char *pkg_name,
                                   const char *pkg_version, const char *key,
                                   const char *iface_hash,
                                   const char *layout_hash,
                                   const char *source_hash,
                                   const char *deps_desc,
                                   const char *features,
                                   const char *compiler_version,
                                   const char *target, const char *config,
                                   const char *backend, int opt_level,
                                   bool check_elision, bool trap_frames,
                                   NormList *fns, char *err, size_t err_cap) {
    ABuf text;
    ABuf meta;
    char *ir_path = NULL;
    char *meta_path = NULL;
    char pkg_dir[4096];
    char ir_hash[65];
    Sha256 sh;
    uint8_t d[32];
    size_t i;
    size_t unique = 0;
    memset(&text, 0, sizeof(text));
    memset(&meta, 0, sizeof(meta));
    if (fns->count > 1) {
        qsort(fns->items, fns->count, sizeof(NormEntry), cmp_norm);
    }
    for (i = 0; i < fns->count; i++) {
        if (i > 0 && strcmp(fns->items[i].key, fns->items[i - 1].key) == 0 &&
            strcmp(fns->items[i].text, fns->items[i - 1].text) == 0) {
            continue;
        }
        unique++;
    }
    ab_puts(&text, "aegir-pkg-ir 1\n");
    ab_fmt(&text, "package %s\n", pkg_name != NULL ? pkg_name : "");
    ab_fmt(&text, "version %s\n", pkg_version != NULL ? pkg_version : "");
    ab_fmt(&text, "key %s\n", key != NULL ? key : "");
    ab_fmt(&text, "iface %s\n", iface_hash != NULL ? iface_hash : "");
    ab_fmt(&text, "layout %s\n", layout_hash != NULL ? layout_hash : "");
    ab_fmt(&text, "source %s\n", source_hash != NULL ? source_hash : "");
    ab_fmt(&text, "deps %s\n", deps_desc != NULL ? deps_desc : "");
    ab_fmt(&text, "features %s\n", features != NULL ? features : "");
    ab_fmt(&text, "compiler %s\n",
           compiler_version != NULL ? compiler_version : "");
    ab_fmt(&text, "target %s\n", target != NULL ? target : "lp64");
    ab_fmt(&text, "backend %s\n", backend != NULL ? backend : "c");
    ab_fmt(&text, "config %s\n", config != NULL ? config : "release");
    ab_fmt(&text, "opt %d\n", opt_level);
    ab_fmt(&text, "flags check_elision=%d trap_frames=%d\n",
           check_elision ? 1 : 0, trap_frames ? 1 : 0);
    ab_fmt(&text, "ir %u\nabi %u\n", (unsigned)BC_VERSION,
           (unsigned)AEGIR_RT_ABI_VERSION);
    ab_fmt(&text, "funcs %zu\n", unique);
    for (i = 0; i < fns->count; i++) {
        if (i > 0 && strcmp(fns->items[i].key, fns->items[i - 1].key) == 0 &&
            strcmp(fns->items[i].text, fns->items[i - 1].text) == 0) {
            continue;
        }
        ab_puts(&text, fns->items[i].text);
        if (text.len > 0 && text.data[text.len - 1] != '\n') {
            ab_puts(&text, "\n");
        }
    }
    sha256_init(&sh);
    sha256_update(&sh, text.data != NULL ? text.data : "", text.len);
    sha256_final(&sh, d);
    sha256_hex(d, ir_hash);
    if (snprintf(pkg_dir, sizeof(pkg_dir), "%s/packages/%s", artifact_dir,
                 pkg_name) >= (int)sizeof(pkg_dir)) {
        aset_err(err, err_cap, "artifact path too long");
        free(text.data);
        return false;
    }
    if (!a_mkdir_p(pkg_dir)) {
        aset_err(err, err_cap, "cannot create artifact directory");
        free(text.data);
        return false;
    }
    ir_path = pkg_artifact_ir_path(artifact_dir, pkg_name, key);
    meta_path = pkg_artifact_meta_path(artifact_dir, pkg_name, key);
    write_file_if_changed(ir_path, text.data != NULL ? text.data : "",
                          text.len);
    ab_fmt(&meta, "key=%s\n", key != NULL ? key : "");
    ab_fmt(&meta, "package=%s\n", pkg_name != NULL ? pkg_name : "");
    ab_fmt(&meta, "version=%s\n", pkg_version != NULL ? pkg_version : "");
    ab_fmt(&meta, "iface=%s\n", iface_hash != NULL ? iface_hash : "");
    ab_fmt(&meta, "layout=%s\n", layout_hash != NULL ? layout_hash : "");
    ab_fmt(&meta, "source=%s\n", source_hash != NULL ? source_hash : "");
    ab_fmt(&meta, "deps=%s\n", deps_desc != NULL ? deps_desc : "");
    ab_fmt(&meta, "features=%s\n", features != NULL ? features : "");
    ab_fmt(&meta, "compiler=%s\n",
           compiler_version != NULL ? compiler_version : "");
    ab_fmt(&meta, "target=%s\n", target != NULL ? target : "lp64");
    ab_fmt(&meta, "ir=%u\nabi=%u\n", (unsigned)BC_VERSION,
           (unsigned)AEGIR_RT_ABI_VERSION);
    ab_fmt(&meta, "backend=%s\nconfig=%s\nopt=%d\n",
           backend != NULL ? backend : "c",
           config != NULL ? config : "release", opt_level);
    ab_fmt(&meta, "flags=check_elision=%d,trap_frames=%d\n",
           check_elision ? 1 : 0, trap_frames ? 1 : 0);
    ab_fmt(&meta, "ir_sha256=%s\n", ir_hash);
    write_file_if_changed(meta_path, meta.data != NULL ? meta.data : "",
                          meta.len);
    free(meta.data);
    free(ir_path);
    free(meta_path);
    free(text.data);
    return true;
}

bool pkg_record_package_artifact(const char *pkg_dir, const char *pkg_name,
                                 const char *pkg_version,
                                 const AegirCompile *compile,
                                 const BcModule *mod,
                                 const char *artifact_dir, const char *key,
                                 const char *iface_hash,
                                 const char *layout_hash,
                                 const char *source_hash,
                                 const char *deps_desc,
                                 const char *features,
                                 const char *compiler_version,
                                 const char *target, const char *config,
                                 const char *backend, int opt_level,
                                 bool check_elision, bool trap_frames,
                                 const PkgArtifactPkgInfo *pkgs,
                                 size_t npkgs, char *err, size_t err_cap) {
    NormCtx ctx;
    NormList fns;
    char *pkg_canon;
    uint32_t i;
    bool ok;
    bool already_valid = pkg_artifact_valid(artifact_dir, pkg_name, key);
    memset(&ctx, 0, sizeof(ctx));
    memset(&fns, 0, sizeof(fns));
    pkg_canon = canonical_dir(pkg_dir);
    ctx.compile = compile;
    ctx.mod = mod;
    ctx.pkg_canon = pkg_canon;
    ctx.pkg_source_hash = source_hash;
    ctx.artifact_dir = artifact_dir;
    ctx.compiler_version = compiler_version;
    ctx.target = target;
    ctx.config = config;
    ctx.backend = backend;
    ctx.opt_level = opt_level;
    ctx.check_elision = check_elision;
    ctx.trap_frames = trap_frames;
    ctx.pkgs = pkgs;
    ctx.npkgs = npkgs;
    ctx.out = &fns;
    compute_owned_mods(&ctx);
    for (i = 0; i < mod->nfuncs; i++) {
        normalize_one_function(&ctx, i);
    }
    if (already_valid) {
        ok = true;
    } else {
        ok = write_package_artifact(artifact_dir, pkg_name, pkg_version, key,
                                    iface_hash, layout_hash, source_hash,
                                    deps_desc, features, compiler_version,
                                    target, config, backend, opt_level,
                                    check_elision, trap_frames, &fns, err,
                                    err_cap);
    }
    nl_free(&fns);
    free(ctx.owned_mods);
    free(pkg_canon);
    return ok;
}

static void collect_agr_files_sorted(const char *dir, AStrList *out) {
    collect_files_rec(dir, "", true, out);
    if (out->count > 1) {
        qsort(out->items, out->count, sizeof(char *), cmp_strp);
    }
}

bool pkg_compile_package_artifact(const char *pkg_dir, const char *pkg_name,
                                  const char *pkg_version, const char *entry,
                                  const char *const *dep_roots,
                                  size_t ndep_roots, const char *artifact_dir,
                                  const char *key, const char *iface_hash,
                                  const char *layout_hash,
                                  const char *source_hash,
                                  const char *deps_desc,
                                  const char *features,
                                  const char *compiler_version,
                                  const char *target, const char *config,
                                  const char *backend, int opt_level,
                                  bool check_elision, bool trap_frames,
                                  const PkgArtifactPkgInfo *pkgs,
                                  size_t npkgs, char *err, size_t err_cap,
                                  bool *out_had_diag) {
    NormCtx ctx;
    NormList fns;
    AStrList files;
    char *pkg_canon;
    size_t i;
    bool ok = false;
    if (out_had_diag != NULL) *out_had_diag = false;
    memset(&ctx, 0, sizeof(ctx));
    memset(&fns, 0, sizeof(fns));
    memset(&files, 0, sizeof(files));
    pkg_canon = canonical_dir(pkg_dir);
    aegir_set_dependency_roots(dep_roots, ndep_roots);
    if (entry != NULL) {
        sl_add(&files, entry);
    } else {
        collect_agr_files_sorted(pkg_dir, &files);
    }
    ctx.pkg_canon = pkg_canon;
    ctx.pkg_source_hash = source_hash;
    ctx.artifact_dir = artifact_dir;
    ctx.compiler_version = compiler_version;
    ctx.target = target;
    ctx.config = config;
    ctx.backend = backend;
    ctx.opt_level = opt_level;
    ctx.check_elision = check_elision;
    ctx.trap_frames = trap_frames;
    ctx.pkgs = pkgs;
    ctx.npkgs = npkgs;
    ctx.out = &fns;
    for (i = 0; i < files.count; i++) {
        char *path;
        AegirCompile c;
        Diag diag;
        int err_no = 0;
        int rc;
        BcModule *mod = NULL;
        const char *lerr = NULL;
        OptStats stats;
        memset(&diag, 0, sizeof(diag));
        if (entry != NULL) {
            path = adup(entry);
        } else {
            path = a_join(pkg_dir, files.items[i]);
        }
        rc = aegir_compile_load_path(path, &c, &diag, &err_no, true);
        if (rc != 0) {
            if (rc == 1 && out_had_diag != NULL) *out_had_diag = true;
            else aset_err(err, err_cap, "cannot load package source '%s'", path);
            aegir_compile_destroy(&c);
            free(path);
            goto fail;
        }
        if (aegir_compile_check_library(&c, &diag) != 0) {
            if (out_had_diag != NULL) *out_had_diag = true;
            aegir_compile_destroy(&c);
            free(path);
            goto fail;
        }
        if (!ir_lower_program(c.prog, c.vsrc != NULL ? c.vsrc : &c.src, &mod,
                              &lerr)) {
            aset_err(err, err_cap, "package lowering failed: %s",
                     lerr != NULL ? lerr : "internal error");
            aegir_compile_destroy(&c);
            free(path);
            goto fail;
        }
        /* Above -O0 the optimizer verifies its input and its result. */
        if (opt_level <= 0 && !bc_verify_library(mod, &lerr)) {
            aset_err(err, err_cap, "package verification failed: %s",
                     lerr != NULL ? lerr : "invalid IR");
            bc_module_destroy(mod);
            free(mod);
            aegir_compile_destroy(&c);
            free(path);
            goto fail;
        }
        if (!optimize_module_library(mod, opt_level, check_elision, &stats,
                                     &lerr)) {
            aset_err(err, err_cap, "package optimization failed: %s",
                     lerr != NULL ? lerr : "invalid IR");
            bc_module_destroy(mod);
            free(mod);
            aegir_compile_destroy(&c);
            free(path);
            goto fail;
        }
        ctx.compile = &c;
        ctx.mod = mod;
        if (ctx.owned_mods != NULL) {
            free(ctx.owned_mods);
            ctx.owned_mods = NULL;
        }
        compute_owned_mods(&ctx);
        {
            uint32_t fi;
            for (fi = 0; fi < mod->nfuncs; fi++) {
                normalize_one_function(&ctx, fi);
            }
        }
        bc_module_destroy(mod);
        free(mod);
        aegir_compile_destroy(&c);
        free(path);
    }
    ok = write_package_artifact(artifact_dir, pkg_name, pkg_version, key,
                                iface_hash, layout_hash, source_hash, deps_desc,
                                features, compiler_version, target, config,
                                backend, opt_level, check_elision, trap_frames,
                                &fns, err, err_cap);
fail:
    if (ctx.owned_mods != NULL) free(ctx.owned_mods);
    nl_free(&fns);
    sl_free(&files);
    free(pkg_canon);
    return ok;
}
