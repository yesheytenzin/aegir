#include "tools/doc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/source.h"
#include "common/util.h"
#include "lexer/lexer.h"
#include "parser/parser.h"

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} StrBuf;

static void sb_reserve(StrBuf *b, size_t extra) {
    size_t need;
    size_t cap;
    char *tmp;
    if (b->failed) return;
    if (util_add_overflow(b->len, extra, &need) ||
        util_add_overflow(need, 1u, &need)) {
        b->failed = true;
        return;
    }
    if (need <= b->cap) return;
    cap = b->cap == 0 ? 1024u : b->cap;
    while (cap < need) {
        if (cap > SIZE_MAX / 2u) { cap = need; break; }
        cap *= 2u;
    }
    tmp = (char *)realloc(b->data, cap);
    if (tmp == NULL) { b->failed = true; return; }
    b->data = tmp;
    b->cap = cap;
}

static void sb_putn(StrBuf *b, const char *s, size_t n) {
    if (n == 0 || s == NULL) return;
    sb_reserve(b, n);
    if (b->failed || b->data == NULL) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_puts(StrBuf *b, const char *s) {
    sb_putn(b, s, strlen(s));
}

static void sb_putc(StrBuf *b, char c) {
    sb_putn(b, &c, 1);
}

static void sb_fmt(StrBuf *b, const char *fmt, ...) AEGIR_PRINTF_FMT(2, 3);
static void sb_fmt(StrBuf *b, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) {
        if ((size_t)n < sizeof(tmp)) {
            sb_putn(b, tmp, (size_t)n);
        } else {
            char *big = (char *)xmalloc_or_fatal((size_t)n + 1u);
            va_start(ap, fmt);
            vsnprintf(big, (size_t)n + 1u, fmt, ap);
            va_end(ap);
            sb_putn(b, big, (size_t)n);
            free(big);
        }
    }
}

static char *xdup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)xmalloc_or_fatal(n);
    memcpy(p, s, n);
    return p;
}

static char *self_dir_doc(void) {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    char *slash;
    if (n <= 0 || (size_t)n >= sizeof(buf) - 1u) return xdup(".");
    buf[n] = '\0';
    slash = strrchr(buf, '/');
    if (slash == NULL) return xdup(".");
    *slash = '\0';
    return xdup(buf[0] == '\0' ? "/" : buf);
}

static char *locate_stdlib_doc(void) {
    const char *env = getenv("AEGIR_STDLIB");
    char *selfd;
    struct stat sb;
    if (env != NULL && env[0] != '\0') {
        if (stat(env, &sb) == 0 && S_ISDIR(sb.st_mode)) return xdup(env);
    }
    selfd = self_dir_doc();
    {
        const char *suffixes[] = {"/../../stdlib", "/../stdlib", "/stdlib"};
        size_t i;
        for (i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
            size_t n = strlen(selfd) + strlen(suffixes[i]) + 1u;
            char *cand = (char *)xmalloc_or_fatal(n);
            snprintf(cand, n, "%s%s", selfd, suffixes[i]);
            if (stat(cand, &sb) == 0 && S_ISDIR(sb.st_mode)) {
                free(selfd);
                return cand;
            }
            free(cand);
        }
    }
    free(selfd);
    return NULL;
}

/* ---------------- file collection ---------------- */

typedef struct FileList {
    char **items;
    size_t count;
    size_t cap;
} FileList;

static void filelist_add(FileList *l, const char *path) {
    if (l->count == l->cap) {
        size_t nc = l->cap == 0 ? 16 : l->cap * 2;
        l->items = (char **)xrealloc_or_fatal(l->items, nc * sizeof(char *));
        l->cap = nc;
    }
    l->items[l->count++] = xdup(path);
}

static int cmp_strp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void collect_agr(const char *dir, FileList *out) {
    DIR *d = opendir(dir);
    struct dirent *de;
    if (d == NULL) return;
    while ((de = readdir(d)) != NULL) {
        char path[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >=
            (int)sizeof(path)) {
            continue;
        }
        if (stat(path, &sb) != 0) continue;
        if (S_ISDIR(sb.st_mode)) {
            collect_agr(path, out);
        } else if (S_ISREG(sb.st_mode)) {
            size_t n = strlen(path);
            if (n >= 4 && strcmp(path + n - 4, ".agr") == 0) {
                filelist_add(out, path);
            }
        }
    }
    closedir(d);
}

static void filelist_free(FileList *l) {
    size_t i;
    for (i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

/* ---------------- doc parsing ---------------- */

typedef struct DocText {
    char *raw;       /* joined doc lines without // prefix */
    size_t line;     /* first doc line */
    bool present;
} DocText;

typedef struct DocTag {
    char *name;
    char *rest;
} DocTag;

typedef struct DocInfo {
    char *summary;
    DocTag *tags;
    size_t ntags;
    size_t tags_cap;
    bool has_example;
    bool example_runnable;
    char *example_error;
} DocInfo;

static void docinfo_free(DocInfo *d) {
    size_t i;
    free(d->summary);
    for (i = 0; i < d->ntags; i++) {
        free(d->tags[i].name);
        free(d->tags[i].rest);
    }
    free(d->tags);
    free(d->example_error);
    memset(d, 0, sizeof(*d));
}

static char *strip_doc_line(const char *line, size_t len) {
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i + 1 >= len || line[i] != '/' || line[i + 1] != '/') {
        return NULL;
    }
    i += 2;
    if (i < len && line[i] == ' ') i++;
    {
        size_t n = len - i;
        char *out = (char *)xmalloc_or_fatal(n + 1u);
        memcpy(out, line + i, n);
        out[n] = '\0';
        while (n > 0 && (out[n - 1] == '\r' || out[n - 1] == ' ' ||
                         out[n - 1] == '\t')) {
            out[--n] = '\0';
        }
        return out;
    }
}

static bool extract_doc_text(const SourceFile *src, size_t decl_line,
                             DocText *out) {
    size_t line = decl_line;
    StrBuf lines[1];
    size_t *nums = NULL;
    size_t count = 0;
    size_t cap = 0;
    memset(out, 0, sizeof(*out));
    memset(lines, 0, sizeof(lines));
    while (line > 1) {
        size_t ls = 0;
        size_t le = 0;
        char *stripped;
        line--;
        source_line_bounds(src, line, &ls, &le);
        stripped = strip_doc_line((const char *)src->data + ls, le - ls);
        if (stripped == NULL) {
            if (le > ls) {
                /* allow blank lines only before the block? stop */
            }
            break;
        }
        if (count == cap) {
            cap = cap == 0 ? 8 : cap * 2;
            nums = (size_t *)xrealloc_or_fatal(nums, cap * sizeof(size_t));
        }
        nums[count++] = line;
        /* We build in reverse below; store string temporarily at end of lines. */
        {
            char sep = '\n';
            size_t sl = strlen(stripped) + 1u;
            StrBuf tmp;
            memset(&tmp, 0, sizeof(tmp));
            sb_putn(&tmp, stripped, sl - 1u);
            if (lines->len > 0) {
                /* defer separator insertion */
            }
            (void)sep;
            /* prepend stripped to existing content */
            sb_putn(&tmp, lines->data != NULL ? lines->data : "", lines->len);
            if (lines->data != NULL && lines->len > 0) {
                /* We want "stripped\nold", currently tmp is stripped+old.
                 * Rebuild correctly. */
            }
            {
                StrBuf nb;
                memset(&nb, 0, sizeof(nb));
                sb_putn(&nb, stripped, strlen(stripped));
                if (lines->len > 0) {
                    sb_putc(&nb, '\n');
                    sb_putn(&nb, lines->data, lines->len);
                }
                free(lines->data);
                *lines = nb;
            }
            free(tmp.data);
        }
        free(stripped);
    }
    if (count > 0) {
        out->present = true;
        out->line = nums[count - 1];
        out->raw = lines->data != NULL ? lines->data : xdup("");
    } else {
        free(lines->data);
    }
    free(nums);
    return out->present;
}

static void docinfo_parse(const char *raw, DocInfo *info) {
    const char *p = raw;
    StrBuf summ;
    bool in_summary = true;
    memset(info, 0, sizeof(*info));
    memset(&summ, 0, sizeof(summ));
    while (*p != '\0') {
        const char *eol = strchr(p, '\n');
        size_t len = eol != NULL ? (size_t)(eol - p) : strlen(p);
        if (len > 0 && p[0] == '@') {
            const char *sp = (const char *)memchr(p, ' ', len);
            char *name;
            char *rest;
            in_summary = false;
            if (sp != NULL) {
                size_t nl = (size_t)(sp - p);
                name = (char *)xmalloc_or_fatal(nl + 1u);
                memcpy(name, p, nl);
                name[nl] = '\0';
                rest = (char *)xmalloc_or_fatal(len - nl + 1u);
                memcpy(rest, sp + 1, len - nl - 1u);
                rest[len - nl - 1u] = '\0';
            } else {
                name = (char *)xmalloc_or_fatal(len + 1u);
                memcpy(name, p, len);
                name[len] = '\0';
                rest = xdup("");
            }
            if (info->ntags == info->tags_cap) {
                size_t nc = info->tags_cap == 0 ? 8 : info->tags_cap * 2;
                info->tags = (DocTag *)xrealloc_or_fatal(info->tags,
                                                        nc * sizeof(DocTag));
                info->tags_cap = nc;
            }
            info->tags[info->ntags].name = name;
            info->tags[info->ntags].rest = rest;
            info->ntags++;
            if (strcmp(name, "@module") == 0) {
                in_summary = true;
            }
        } else if (in_summary) {
            if (summ.len > 0) sb_putc(&summ, '\n');
            sb_putn(&summ, p, len);
        }
        if (eol == NULL) break;
        p = eol + 1;
    }
    info->summary = summ.data != NULL ? summ.data : xdup("");
}

static const char *tag_get(const DocInfo *d, const char *name) {
    size_t i;
    for (i = 0; i < d->ntags; i++) {
        if (strcmp(d->tags[i].name, name) == 0) return d->tags[i].rest;
    }
    return NULL;
}

static bool tag_has_param(const DocInfo *d, const char *pname) {
    size_t i;
    for (i = 0; i < d->ntags; i++) {
        if (strcmp(d->tags[i].name, "@param") == 0) {
            const char *r = d->tags[i].rest;
            size_t n = 0;
            while (r[n] != '\0' && r[n] != ' ' && r[n] != '\t') n++;
            if (strlen(pname) == n && memcmp(r, pname, n) == 0) return true;
        }
    }
    return false;
}

/* ---------------- signatures & generation ---------------- */

static void type_to_str(StrBuf *b, const TypeRef *tr) {
    if (tr->is_ptr) sb_puts(b, tr->ptr_mut ? "*mut " : "*");
    if (tr->is_ref) {
        sb_putc(b, '&');
        if (tr->ref_mut) sb_puts(b, "mut ");
        if (tr->is_slice) sb_putc(b, '[');
    }
    if (tr->is_fn) {
        size_t i;
        sb_puts(b, "fn(");
        for (i = 0; i < tr->nfn_params; i++) {
            if (i > 0) sb_puts(b, ", ");
            type_to_str(b, &tr->fn_params[i]);
        }
        sb_puts(b, ") -> ");
        if (tr->fn_ret != NULL) {
            type_to_str(b, tr->fn_ret);
        }
        return;
    }
    if (tr->is_named) {
        sb_putn(b, tr->name.data, tr->name.len);
    } else {
        static const char *const names[] = {
            "void", "bool", "i32", "i64", "u32", "u64", "f32", "f64", "str",
            "chan", "mutex", "atomic", "Thread", "buf"
        };
        if ((size_t)tr->builtin < sizeof(names) / sizeof(names[0])) {
            sb_puts(b, names[tr->builtin]);
        } else {
            sb_puts(b, "?");
        }
    }
    if (tr->ntype_args > 0) {
        size_t i;
        sb_putc(b, '[');
        for (i = 0; i < tr->ntype_args; i++) {
            if (i > 0) sb_puts(b, ", ");
            type_to_str(b, &tr->type_args[i]);
        }
        sb_putc(b, ']');
    }
    if (tr->is_projection) {
        sb_puts(b, "::");
        sb_putn(b, tr->projection.data, tr->projection.len);
    }
    if (tr->is_slice) sb_putc(b, ']');
    if (tr->is_array) {
        sb_fmt(b, "[%u]", (unsigned)tr->array_len);
    }
}

static void fn_signature(StrBuf *b, const FunctionDecl *fn) {
    size_t i;
    if (fn->is_drop) {
        sb_puts(b, "drop");
        if (fn->ntype_params > 0) {
            sb_putc(b, '[');
            for (i = 0; i < fn->ntype_params; i++) {
                if (i > 0) sb_puts(b, ", ");
                sb_putn(b, fn->type_params[i].name.data,
                        fn->type_params[i].name.len);
            }
            sb_putc(b, ']');
        }
        sb_putc(b, ' ');
        sb_putn(b, fn->drop_type_name.data, fn->drop_type_name.len);
        if (fn->nparams > 0 && fn->params[0].type.ntype_args > 0) {
            sb_putc(b, '[');
            for (i = 0; i < fn->params[0].type.ntype_args; i++) {
                if (i > 0) sb_puts(b, ", ");
                type_to_str(b, &fn->params[0].type.type_args[i]);
            }
            sb_putc(b, ']');
        }
        return;
    }
    type_to_str(b, &fn->ret_type);
    sb_putc(b, ' ');
    sb_putn(b, fn->name.data, fn->name.len);
    if (fn->ntype_params > 0) {
        sb_putc(b, '[');
        for (i = 0; i < fn->ntype_params; i++) {
            if (i > 0) sb_puts(b, ", ");
            sb_putn(b, fn->type_params[i].name.data, fn->type_params[i].name.len);
        }
        sb_putc(b, ']');
    }
    sb_putc(b, '(');
    for (i = 0; i < fn->nparams; i++) {
        if (i > 0) sb_puts(b, ", ");
        type_to_str(b, &fn->params[i].type);
        sb_putc(b, ' ');
        sb_putn(b, fn->params[i].name.data, fn->params[i].name.len);
    }
    sb_putc(b, ')');
}

/* ---------------- module validation ---------------- */

typedef struct DocErr {
    char *path;
    size_t line;
    size_t col;
    char msg[256];
} DocErr;

typedef struct DocErrs {
    DocErr *items;
    size_t count;
    size_t cap;
} DocErrs;

static void docerr_add(DocErrs *e, const char *path, size_t line, size_t col,
                       const char *msg) {
    if (e->count == e->cap) {
        size_t nc = e->cap == 0 ? 16 : e->cap * 2;
        e->items = (DocErr *)xrealloc_or_fatal(e->items,
                                               nc * sizeof(DocErr));
        e->cap = nc;
    }
    if (e->count < e->cap) {
        DocErr *d = &e->items[e->count++];
        memset(d, 0, sizeof(*d));
        d->path = xdup(path);
        d->line = line;
        d->col = col;
        snprintf(d->msg, sizeof(d->msg), "%s", msg);
    }
}

typedef struct RenderCtx {
    const char *path;
    const char *rel_path;
    const SourceFile *src;
    StrBuf *out;
    DocErrs *errs;
    const char *module;
} RenderCtx;

static void render_doc_markdown(StrBuf *b, const DocText *dt,
                                const DocInfo *info) {
    const char *raw = dt->raw != NULL ? dt->raw : "";
    const char *p = raw;
    bool first_para = true;
    (void)first_para;
    while (*p != '\0') {
        const char *eol = strchr(p, '\n');
        size_t len = eol != NULL ? (size_t)(eol - p) : strlen(p);
        if (len > 0 && p[0] == '@') {
            const char *sp = (const char *)memchr(p, ' ', len);
            size_t nl = sp != NULL ? (size_t)(sp - p) : len;
            if (nl == 6 && memcmp(p, "@param", 6) == 0) {
                /* @param name rest */
                const char *rest = sp != NULL ? sp + 1 : p + len;
                size_t rlen = sp != NULL ? len - nl - 1u : 0;
                const char *nm = rest;
                size_t nlen = 0;
                while (nlen < rlen && nm[nlen] != ' ' && nm[nlen] != '\t') nlen++;
                sb_puts(b, "- `");
                sb_putn(b, nm, nlen);
                sb_puts(b, "`: ");
                if (rlen > nlen + 1u) {
                    const char *desc = nm + nlen + 1u;
                    size_t dlen = rlen - nlen - 1u;
                    sb_putn(b, desc, dlen);
                }
                sb_putc(b, '\n');
            } else if (nl == 8 && memcmp(p, "@returns", 8) == 0) {
                sb_puts(b, "Returns: ");
                if (sp != NULL && len > nl + 1u) {
                    sb_putn(b, sp + 1, len - nl - 1u);
                }
                sb_putc(b, '\n');
            } else if (nl == 8 && memcmp(p, "@example", 8) == 0) {
                /* example fence lines follow as normal text */
            } else if (nl == 7 && memcmp(p, "@panics", 7) == 0) {
                sb_puts(b, "Panics: ");
                if (sp != NULL && len > nl + 1u) sb_putn(b, sp + 1, len - nl - 1u);
                sb_putc(b, '\n');
            } else if ((nl == 5 && memcmp(p, "@cost", 5) == 0) ||
                       (nl == 6 && memcmp(p, "@error", 6) == 0) ||
                       (nl == 7 && memcmp(p, "@errors", 7) == 0)) {
                sb_puts(b, "Note: ");
                if (sp != NULL && len > nl + 1u) sb_putn(b, sp + 1, len - nl - 1u);
                sb_putc(b, '\n');
            } else {
                sb_putn(b, p, len);
                sb_putc(b, '\n');
            }
        } else {
            sb_putn(b, p, len);
            sb_putc(b, '\n');
        }
        if (eol == NULL) break;
        p = eol + 1;
    }
    (void)info;
}

static void validate_function_doc(RenderCtx *x, const FunctionDecl *fn,
                                  const DocText *dt, const DocInfo *info) {
    size_t i;
    if (!dt->present || info->summary[0] == '\0') {
        docerr_add(x->errs, x->path, dt->present ? dt->line : 1, 1,
                   "public function missing doc comment summary");
        return;
    }
    if (fn->is_drop) {
        return;
    }
    for (i = 0; i < fn->nparams; i++) {
        char pname[256];
        size_t n = fn->params[i].name.len;
        if (n >= sizeof(pname)) n = sizeof(pname) - 1u;
        memcpy(pname, fn->params[i].name.data, n);
        pname[n] = '\0';
        if (!tag_has_param(info, pname)) {
            char msg[320];
            snprintf(msg, sizeof(msg), "doc comment missing @param %s", pname);
            docerr_add(x->errs, x->path, dt->line, 1, msg);
        }
    }
    if (!fn->ret_type.is_named && fn->ret_type.builtin == TY_VOID) {
        /* no @returns required */
    } else if (fn->ret_type.is_named && fn->ret_type.name.len == 4 &&
               memcmp(fn->ret_type.name.data, "void", 4) == 0) {
        /* named void invalid anyway */
    } else {
        if (tag_get(info, "@returns") == NULL) {
            docerr_add(x->errs, x->path, dt->line, 1,
                       "doc comment missing @returns for non-void function");
        }
    }
    if (tag_get(info, "@example") == NULL) {
        docerr_add(x->errs, x->path, dt->line, 1,
                   "doc comment missing @example block");
    } else {
        const char *raw = dt->raw != NULL ? dt->raw : "";
        bool has_fence = strstr(raw, "```agr") != NULL;
        bool has_expect = strstr(raw, "// expect:") != NULL ||
                          strstr(raw, "// expect-error:") != NULL ||
                          strstr(raw, "// expect-stderr:") != NULL ||
                          strstr(raw, "// no_run") != NULL;
        (void)has_expect;
        if (!has_fence) {
            docerr_add(x->errs, x->path, dt->line, 1,
                       "@example must contain a ```agr fenced example block");
        }
    }
}

static void validate_type_doc(RenderCtx *x, const char *kind,
                              const Ident *name, const DocText *dt,
                              const DocInfo *info) {
    (void)kind;
    (void)name;
    if (!dt->present || info->summary[0] == '\0') {
        docerr_add(x->errs, x->path, dt->present ? dt->line : 1, 1,
                   "public type missing doc comment summary");
        return;
    }
    if (tag_get(info, "@example") == NULL) {
        docerr_add(x->errs, x->path, dt->line, 1,
                   "public type doc comment missing @example block");
    } else if (dt->raw == NULL || strstr(dt->raw, "```agr") == NULL) {
        docerr_add(x->errs, x->path, dt->line, 1,
                   "public type @example must contain a ```agr fence");
    }
}

static char *module_id_from_rel(const char *rel) {
    size_t n = strlen(rel);
    size_t i;
    size_t j = 0;
    char *tmp;
    char *out;
    if (n > 4) n -= 4;
    tmp = (char *)xmalloc_or_fatal(n + 1u);
    memcpy(tmp, rel, n);
    tmp[n] = '\0';
    if (n >= 4 && strcmp(tmp + n - 4, "/mod") == 0) {
        tmp[n - 4] = '\0';
        n -= 4;
    }
    out = (char *)xmalloc_or_fatal(n * 2u + 8u);
    for (i = 0; i < n; i++) {
        if (tmp[i] == '/') {
            out[j++] = ':';
            out[j++] = ':';
        } else {
            out[j++] = tmp[i];
        }
    }
    out[j] = '\0';
    free(tmp);
    return out;
}

static char *module_doc_path(const char *out_root, const char *module) {
    StrBuf b;
    size_t i;
    memset(&b, 0, sizeof(b));
    sb_puts(&b, out_root);
    sb_putc(&b, '/');
    for (i = 0; module[i] != '\0'; i++) {
        if (module[i] == ':' && module[i + 1] == ':') {
            sb_putc(&b, '/');
            i++;
        } else {
            sb_putc(&b, module[i]);
        }
    }
    sb_puts(&b, ".md");
    return b.data;
}

typedef struct ModuleDoc {
    char *module;
    char *markdown;
    size_t markdown_len;
} ModuleDoc;

typedef struct ModuleDocs {
    ModuleDoc *items;
    size_t count;
    size_t cap;
} ModuleDocs;

static void moduledoc_add(ModuleDocs *md, char *module, char *markdown,
                          size_t len) {
    if (md->count == md->cap) {
        size_t nc = md->cap == 0 ? 8 : md->cap * 2;
        md->items = (ModuleDoc *)xrealloc_or_fatal(md->items,
                                                   nc * sizeof(ModuleDoc));
        md->cap = nc;
    }
    md->items[md->count].module = module;
    md->items[md->count].markdown = markdown;
    md->items[md->count].markdown_len = len;
    md->count++;
}

/* Parse one stdlib file, validate doc comments, and render module markdown.
 * Returns false only on allocation/internal failure. */
static bool process_file(RenderCtx *x, StrBuf *out_md) {
    uint8_t *data = NULL;
    size_t len = 0;
    int fd = open(x->path, O_RDONLY);
    SourceFile src;
    Arena arena;
    TokenList tokens;
    Program *prog = NULL;
    Diag diag;
    DocText mod_dt;
    DocInfo mod_info;
    size_t first_code_line = 1;
    size_t i;
    if (fd < 0) return false;
    {
        size_t cap = 8192;
        data = (uint8_t *)malloc(cap);
        if (data == NULL) { close(fd); return false; }
        for (;;) {
            ssize_t n;
            if (len == cap) {
                cap *= 2;
                data = (uint8_t *)xrealloc_or_fatal(data, cap);
            }
            n = read(fd, data + len, cap - len);
            if (n <= 0) break;
            len += (size_t)n;
        }
    }
    close(fd);
    memset(&diag, 0, sizeof(diag));
    source_init_take(&src, data, len);
    arena_init(&arena);
    memset(&tokens, 0, sizeof(tokens));
    if (!lex_source(&src, &arena, &tokens, &diag) ||
        !parse_source(&src, &tokens, &arena, &diag, &prog)) {
        size_t line = 1, col = 1;
        char msg[300];
        source_position(&src, diag.offset, &line, &col);
        snprintf(msg, sizeof(msg), "stdlib source does not parse: %s %s",
                 diag_code_str(diag.code),
                 diag_base_message(diag.code));
        docerr_add(x->errs, x->path, line, col, msg);
        token_list_free(&tokens);
        arena_destroy(&arena);
        source_destroy(&src);
        return true;
    }
    token_list_free(&tokens);
    /* module doc: leading // lines before first non-comment token */
    {
        size_t line;
        for (line = 1; line <= src.line_count; line++) {
            size_t ls = 0, le = 0;
            char *st = NULL;
            source_line_bounds(&src, line, &ls, &le);
            st = strip_doc_line((const char *)src.data + ls, le - ls);
            if (st == NULL) {
                size_t k;
                bool blank = true;
                for (k = ls; k < le; k++) {
                    if (src.data[k] != ' ' && src.data[k] != '\t' &&
                        src.data[k] != '\r') {
                        blank = false;
                        break;
                    }
                }
                if (blank) continue;
                first_code_line = line;
                break;
            }
            free(st);
        }
    }
    memset(&mod_dt, 0, sizeof(mod_dt));
    if (first_code_line > 1) {
        /* collect doc lines from 1..first_code_line-1 */
        StrBuf mb;
        size_t line;
        memset(&mb, 0, sizeof(mb));
        for (line = 1; line < first_code_line; line++) {
            size_t ls = 0, le = 0;
            char *st;
            source_line_bounds(&src, line, &ls, &le);
            st = strip_doc_line((const char *)src.data + ls, le - ls);
            if (st == NULL) continue;
            if (mb.len > 0) sb_putc(&mb, '\n');
            sb_puts(&mb, st);
            free(st);
            mod_dt.present = true;
            mod_dt.line = line;
        }
        mod_dt.raw = mb.data != NULL ? mb.data : xdup("");
    }
    docinfo_parse(mod_dt.raw != NULL ? mod_dt.raw : "", &mod_info);
    {
        const char *mtag = tag_get(&mod_info, "@module");
        char mname[256];
        size_t n = 0;
        if (mtag != NULL) {
            while (mtag[n] != '\0' && mtag[n] != ' ' && mtag[n] != '\t' &&
                   n < sizeof(mname) - 1u) {
                mname[n] = mtag[n];
                n++;
            }
        }
        mname[n] = '\0';
        if (mtag == NULL || strcmp(mname, x->module) != 0) {
            char msg[320];
            snprintf(msg, sizeof(msg),
                     "module doc must start with @module %s", x->module);
            docerr_add(x->errs, x->path, 1, 1, msg);
        }
        if (mod_info.summary[0] == '\0') {
            docerr_add(x->errs, x->path, 1, 1,
                       "module doc missing summary text");
        }
    }
    sb_fmt(out_md, "# `%s`\n\n", x->module);
    sb_puts(out_md, "> Generated by `aegir doc build` from `");
    sb_puts(out_md, x->rel_path != NULL ? x->rel_path : x->path);
    sb_puts(out_md, "`. Do not edit by hand.\n\n");
    if (mod_info.summary[0] != '\0') {
        sb_puts(out_md, mod_info.summary);
        sb_puts(out_md, "\n\n");
    }
    docinfo_free(&mod_info);
    free(mod_dt.raw);

    /* Collect declarations in source order: types and functions. */
    {
        typedef struct DeclEnt {
            size_t offset;
            int kind; /* 0 struct, 1 enum, 2 function */
            void *ptr;
        } DeclEnt;
        DeclEnt *ents = NULL;
        size_t nents = 0;
        size_t cap = 0;
        bool exports = false; /* a module with `pub` items has private ones */
        for (i = 0; i < prog->nstructs; i++) {
            if (prog->structs[i]->is_pub) exports = true;
        }
        for (i = 0; i < prog->nenums; i++) {
            if (prog->enums[i]->is_pub) exports = true;
        }
        for (i = 0; i < prog->nfuncs; i++) {
            if (prog->funcs[i]->is_pub) exports = true;
        }
        for (i = 0; i < prog->nstructs; i++) {
            if (exports && !prog->structs[i]->is_pub) continue;
            if (nents == cap) { cap = cap == 0 ? 16 : cap * 2; ents = (DeclEnt *)xrealloc_or_fatal(ents, cap * sizeof(DeclEnt)); }
            ents[nents].offset = prog->structs[i]->name_offset;
            ents[nents].kind = 0;
            ents[nents].ptr = prog->structs[i];
            nents++;
        }
        for (i = 0; i < prog->nenums; i++) {
            if (exports && !prog->enums[i]->is_pub) continue;
            if (nents == cap) { cap = cap == 0 ? 16 : cap * 2; ents = (DeclEnt *)xrealloc_or_fatal(ents, cap * sizeof(DeclEnt)); }
            ents[nents].offset = prog->enums[i]->name_offset;
            ents[nents].kind = 1;
            ents[nents].ptr = prog->enums[i];
            nents++;
        }
        for (i = 0; i < prog->nfuncs; i++) {
            if (exports && !prog->funcs[i]->is_pub) continue;
            if (nents == cap) { cap = cap == 0 ? 16 : cap * 2; ents = (DeclEnt *)xrealloc_or_fatal(ents, cap * sizeof(DeclEnt)); }
            ents[nents].offset = prog->funcs[i]->name_offset;
            ents[nents].kind = 2;
            ents[nents].ptr = prog->funcs[i];
            nents++;
        }
        {
            size_t a;
            size_t b;
            for (a = 1; a < nents; a++) {
                DeclEnt key = ents[a];
                b = a;
                while (b > 0 && ents[b - 1].offset > key.offset) {
                    ents[b] = ents[b - 1];
                    b--;
                }
                ents[b] = key;
            }
        }
        {
            bool types_header = false;
            bool funcs_header = false;
            for (i = 0; i < nents; i++) {
                DeclEnt *e = &ents[i];
                size_t line = 1, col = 1;
                DocText dt;
                DocInfo info;
                source_position(&src, e->offset, &line, &col);
                extract_doc_text(&src, line, &dt);
                docinfo_parse(dt.raw != NULL ? dt.raw : "", &info);
                if (e->kind == 2) {
                    FunctionDecl *fn = (FunctionDecl *)e->ptr;
                    validate_function_doc(x, fn, &dt, &info);
                    if (!funcs_header) {
                        sb_puts(out_md, "## Functions\n\n");
                        funcs_header = true;
                    }
                    {
                        StrBuf sig;
                        memset(&sig, 0, sizeof(sig));
                        fn_signature(&sig, fn);
                        sb_fmt(out_md, "### `%.*s`\n\n",
                               (int)sig.len, sig.data != NULL ? sig.data : "");
                        free(sig.data);
                    }
                    if (dt.present) {
                        render_doc_markdown(out_md, &dt, &info);
                    }
                    sb_puts(out_md, "\n");
                } else {
                    if (!types_header) {
                        sb_puts(out_md, "## Types\n\n");
                        types_header = true;
                    }
                    if (e->kind == 0) {
                        StructDecl *sd = (StructDecl *)e->ptr;
                        validate_type_doc(x, "struct", &sd->name, &dt, &info);
                        sb_fmt(out_md, "### `struct %.*s",
                               (int)sd->name.len, sd->name.data);
                        if (sd->ntype_params > 0) {
                            size_t k;
                            sb_putc(out_md, '[');
                            for (k = 0; k < sd->ntype_params; k++) {
                                if (k > 0) sb_puts(out_md, ", ");
                                sb_putn(out_md, sd->type_params[k].name.data,
                                        sd->type_params[k].name.len);
                            }
                            sb_putc(out_md, ']');
                        }
                        sb_puts(out_md, "`\n\n");
                    } else {
                        EnumDecl *ed = (EnumDecl *)e->ptr;
                        validate_type_doc(x, "enum", &ed->name, &dt, &info);
                        sb_fmt(out_md, "### `enum %.*s",
                               (int)ed->name.len, ed->name.data);
                        if (ed->ntype_params > 0) {
                            size_t k;
                            sb_putc(out_md, '[');
                            for (k = 0; k < ed->ntype_params; k++) {
                                if (k > 0) sb_puts(out_md, ", ");
                                sb_putn(out_md, ed->type_params[k].name.data,
                                        ed->type_params[k].name.len);
                            }
                            sb_putc(out_md, ']');
                        }
                        sb_puts(out_md, "`\n\n");
                    }
                    if (dt.present) {
                        render_doc_markdown(out_md, &dt, &info);
                    }
                    sb_puts(out_md, "\n");
                }
                docinfo_free(&info);
                free(dt.raw);
            }
        }
        free(ents);
    }
    arena_destroy(&arena);
    source_destroy(&src);
    return true;
}

static bool write_output_file(const char *path, const char *data, size_t len) {
    char *copy = xdup(path);
    char *slash = strrchr(copy, '/');
    if (slash != NULL) {
        char *p;
        *slash = '\0';
        for (p = copy + 1; *p != '\0'; p++) {
            if (*p == '/') {
                *p = '\0';
                (void)mkdir(copy, 0755);
                *p = '/';
            }
        }
        (void)mkdir(copy, 0755);
    }
    free(copy);
    {
        FILE *f = fopen(path, "wb");
        if (f == NULL) return false;
        if (len > 0 && fwrite(data, 1, len, f) != len) {
            fclose(f);
            return false;
        }
        return fclose(f) == 0;
    }
}

int cmd_doc(int argc, char **argv) {
    bool check = true;
    bool json = false;
    int i = 2;
    bool explicit_action = false;
    const char *stdlib;
    char *stdlib_owned = NULL;
    char *root = NULL;
    char *docs_root = NULL;
    FileList files;
    DocErrs errs;
    ModuleDocs mdocs;
    StrBuf index;
    bool ok = true;

    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("usage: aegir doc [check|build] [--check] [--build] "
                   "[--json]\n");
            return 0;
        } else if (strcmp(a, "build") == 0 || strcmp(a, "--build") == 0) {
            check = false;
            explicit_action = true;
        } else if (strcmp(a, "check") == 0 || strcmp(a, "--check") == 0) {
            check = true;
            explicit_action = true;
        } else if (strcmp(a, "--json") == 0) {
            json = true;
        } else {
            fprintf(stderr, "aegir: error: unknown doc argument '%s'\n", a);
            return 2;
        }
    }
    if (!explicit_action) {
        check = true;
    }
    stdlib_owned = locate_stdlib_doc();
    if (stdlib_owned == NULL) {
        fprintf(stderr, "aegir: error: cannot locate stdlib directory (set AEGIR_STDLIB)\n");
        return 1;
    }
    stdlib = stdlib_owned;
    {
        const char *env_docs = getenv("AEGIR_DOCS_DIR");
        if (env_docs != NULL && env_docs[0] != '\0') {
            docs_root = xdup(env_docs);
        } else {
            char *slash;
            root = xdup(stdlib);
            slash = strrchr(root, '/');
            if (slash != NULL) {
                *slash = '\0';
            } else {
                free(root);
                root = xdup(".");
            }
            {
                size_t n = strlen(root) + strlen("/docs/reference/stdlib") + 1u;
                docs_root = (char *)xmalloc_or_fatal(n);
                snprintf(docs_root, n, "%s/docs/reference/stdlib", root);
            }
            free(root);
        }
    }
    memset(&files, 0, sizeof(files));
    memset(&errs, 0, sizeof(errs));
    memset(&mdocs, 0, sizeof(mdocs));
    memset(&index, 0, sizeof(index));
    collect_agr(stdlib, &files);
    if (files.count == 0) {
        fprintf(stderr, "aegir: error: no stdlib sources found in '%s'\n",
                stdlib);
        free(stdlib_owned);
        free(docs_root);
        return 1;
    }
    if (files.count > 1) {
        qsort(files.items, files.count, sizeof(char *), cmp_strp);
    }
    for (i = 0; i < (int)files.count; i++) {
        const char *path = files.items[i];
        const char *rel = path + strlen(stdlib);
        RenderCtx ctx;
        StrBuf md;
        memset(&ctx, 0, sizeof(ctx));
        memset(&md, 0, sizeof(md));
        while (*rel == '/') rel++;
        {
            char *mod = module_id_from_rel(rel);
            ctx.path = path;
            ctx.rel_path = rel;
            ctx.errs = &errs;
            ctx.module = mod;
            if (process_file(&ctx, &md)) {
                if (md.data == NULL) {
                    sb_puts(&md, "");
                }
                moduledoc_add(&mdocs, mod, md.data, md.len);
                mod = NULL;
            } else {
                docerr_add(&errs, path, 1, 1,
                           "failed to process stdlib file");
            }
            free(mod);
        }
    }
    /* Index page */
    sb_puts(&index, "# Aegir standard library reference\n\n");
    sb_puts(&index, "> Generated by `aegir doc build`. Do not edit by hand.\n\n");
    sb_puts(&index, "| Module | Reference |\n|---|---|\n");
    for (i = 0; i < (int)mdocs.count; i++) {
        StrBuf link;
        size_t k;
        memset(&link, 0, sizeof(link));
        for (k = 0; mdocs.items[i].module[k] != '\0'; k++) {
            if (mdocs.items[i].module[k] == ':' &&
                mdocs.items[i].module[k + 1] == ':') {
                sb_putc(&link, '/');
                k++;
            } else {
                sb_putc(&link, mdocs.items[i].module[k]);
            }
        }
        sb_puts(&link, ".md");
        sb_fmt(&index, "| `%s` | [%s](%s) |\n", mdocs.items[i].module,
               mdocs.items[i].module, link.data != NULL ? link.data : "");
        free(link.data);
    }
    /* Write or check generated files. */
    {
        int phase;
        for (phase = 0; phase < (int)mdocs.count + 1; phase++) {
            const char *out_path;
            const char *content;
            size_t clen;
            char *modpath;
            if (phase < (int)mdocs.count) {
                modpath = module_doc_path(docs_root, mdocs.items[phase].module);
                out_path = modpath;
                content = mdocs.items[phase].markdown;
                clen = mdocs.items[phase].markdown_len;
            } else {
                modpath = module_doc_path(docs_root, "index");
                out_path = modpath;
                content = index.data != NULL ? index.data : "";
                clen = index.len;
            }
            if (check) {
                FILE *f = fopen(out_path, "rb");
                bool same = false;
                if (f != NULL) {
                    uint8_t *buf = NULL;
                    size_t blen = 0, cap = 8192;
                    buf = (uint8_t *)malloc(cap);
                    while (buf != NULL) {
                        size_t n;
                        size_t want;
                        if (blen == cap) {
                            uint8_t *tmp;
                            cap *= 2;
                            tmp = (uint8_t *)realloc(buf, cap);
                            if (tmp == NULL) {
                                free(buf);
                                buf = NULL;
                                break;
                            }
                            buf = tmp;
                        }
                        want = cap - blen;
                        n = fread(buf + blen, 1, want, f);
                        if (n == 0) break;
                        blen += n;
                        if (n < want) break;
                    }
                    if (buf != NULL && ferror(f)) {
                        free(buf);
                        buf = NULL;
                    }
                    fclose(f);
                    if (buf != NULL && blen == clen &&
                        memcmp(buf, content, clen) == 0) {
                        same = true;
                    }
                    free(buf);
                }
                if (!same) {
                    ok = false;
                    docerr_add(&errs, out_path, 1, 1,
                               "generated reference is missing or out of date (run aegir doc build)");
                }
            } else {
                if (!write_output_file(out_path, content, clen)) {
                    docerr_add(&errs, out_path, 1, 1,
                               "cannot write generated reference");
                    ok = false;
                }
            }
            free(modpath);
        }
    }
    if (errs.count > 0) ok = false;
    if (json) {
        printf("{\"schema_version\":1,\"ok\":%s,\"modules\":%zu,\"errors\":%zu,\"files\":[",
               ok ? "true" : "false", mdocs.count, errs.count);
        for (i = 0; i < (int)mdocs.count; i++) {
            printf("%s\"%s\"", i == 0 ? "" : ",", mdocs.items[i].module);
        }
        printf("]}\n");
    } else {
        size_t e;
        for (e = 0; e < errs.count; e++) {
            fprintf(stderr, "%s:%zu:%zu: doc error: %s\n",
                    errs.items[e].path, errs.items[e].line,
                    errs.items[e].col, errs.items[e].msg);
        }
        if (ok) {
            printf("doc: OK (%zu modules)\n", mdocs.count);
        } else {
            fprintf(stderr, "doc: %zu error(s)\n", errs.count);
        }
    }
    for (i = 0; i < (int)mdocs.count; i++) {
        free(mdocs.items[i].module);
        free(mdocs.items[i].markdown);
    }
    free(mdocs.items);
    for (i = 0; i < (int)errs.count; i++) {
        free(errs.items[i].path);
    }
    free(errs.items);
    free(index.data);
    filelist_free(&files);
    free(docs_root);
    free(stdlib_owned);
    return ok ? 0 : 1;
}
