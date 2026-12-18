#include "tools/pkg.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/sha256.h"
#include "common/source.h"
#include "common/util.h"
#include "driver/frontend.h"
#include "lexer/lexer.h"
#include "parser/parser.h"

#ifndef AEGIR_VERSION
#define AEGIR_VERSION "0.6.0-m5"
#endif

#define PKG_MAX_DEPS 64
#define PKG_MAX_FEATURES 64
#define PKG_MAX_MANIFEST_SIZE ((size_t)1024u * 1024u)

typedef struct PBuf {
    char *data;
    size_t len;
    size_t cap;
} PBuf;

static void pb_add(PBuf *b, const char *s, size_t n) {
    if (b->data == NULL || b->len + n + 1u > b->cap) {
        size_t nc = b->cap == 0 ? 512 : b->cap;
        while (nc < b->len + n + 1u) nc *= 2;
        b->data = (char *)xrealloc_or_fatal(b->data, nc);
        b->cap = nc;
    }
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void pb_puts(PBuf *b, const char *s) {
    pb_add(b, s, strlen(s));
}

static void pb_fmt(PBuf *b, const char *fmt, ...) AEGIR_PRINTF_FMT(2, 3);
static void pb_fmt(PBuf *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0 && (size_t)n < sizeof(tmp)) pb_add(b, tmp, (size_t)n);
}

static char *xdup_p(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)xmalloc_or_fatal(n);
    memcpy(p, s, n);
    return p;
}

typedef struct PkgErr {
    const char *code;
    char msg[512];
} PkgErr;

static void pkg_err(PkgErr *e, const char *code, const char *fmt, ...)
    AEGIR_PRINTF_FMT(3, 4);
static void pkg_err(PkgErr *e, const char *code, const char *fmt, ...) {
    va_list ap;
    e->code = code;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
}

static void pkg_err_print(const PkgErr *e, bool json) {
    if (json) {
        printf("{\"schema_version\":1,\"ok\":false,\"errors\":[{\"code\":\"%s\",\"message\":\"",
               e->code != NULL ? e->code : "E0346");
        {
            const char *m = e->msg;
            size_t i;
            for (i = 0; m[i] != '\0'; i++) {
                unsigned char c = (unsigned char)m[i];
                if (c == '"' || c == '\\') { putchar('\\'); putchar((int)c); }
                else if (c == '\n') fputs("\\n", stdout);
                else putchar((int)c);
            }
        }
        printf("\"}]}\n");
    } else {
        fprintf(stderr, "lang: error[%s]: %s: %s\n",
                e->code != NULL ? e->code : "E0346",
                (e->code != NULL && strcmp(e->code, "E0345") == 0)
                    ? "invalid package manifest"
                    : "package resolution error",
                e->msg);
    }
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* Filesystem helpers                                                  */
/* ------------------------------------------------------------------ */

static bool p_is_file(const char *path) {
    struct stat sb;
    return stat(path, &sb) == 0 && S_ISREG(sb.st_mode);
}

static bool p_is_dir(const char *path) {
    struct stat sb;
    return stat(path, &sb) == 0 && S_ISDIR(sb.st_mode);
}

static char *p_dirname(const char *path) {
    char *out = xdup_p(path);
    char *slash = strrchr(out, '/');
    if (slash == NULL) {
        free(out);
        return xdup_p(".");
    }
    if (slash == out) {
        slash[1] = '\0';
        return out;
    }
    *slash = '\0';
    return out;
}

static char *p_join(const char *a, const char *b) {
    size_t n = strlen(a) + 1u + strlen(b) + 1u;
    char *out = (char *)xmalloc_or_fatal(n);
    if (b[0] == '/') {
        snprintf(out, n, "%s", b);
    } else if (strcmp(a, ".") == 0 || a[0] == '\0') {
        snprintf(out, n, "%s", b);
    } else {
        snprintf(out, n, "%s/%s", a, b);
    }
    return out;
}

static char *p_canon_dir(const char *path) {
    char *rp = realpath(path, NULL);
    return rp != NULL ? rp : NULL;
}

static bool p_mkdir_p(const char *path) {
    char *copy = xdup_p(path);
    char *p;
    for (p = copy + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(copy, 0755);
            *p = '/';
        }
    }
    (void)mkdir(copy, 0755);
    free(copy);
    return p_is_dir(path);
}

static bool p_read_file(const char *path, char **out, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    PBuf b;
    char buf[8192];
    size_t n;
    memset(&b, 0, sizeof(b));
    if (f == NULL) return false;
    for (;;) {
        n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        pb_add(&b, buf, n);
        if (n < sizeof(buf)) break;
    }
    if (ferror(f)) {
        fclose(f);
        free(b.data);
        return false;
    }
    fclose(f);
    if (b.data == NULL) {
        b.data = xdup_p("");
    }
    *out = b.data;
    if (out_len != NULL) *out_len = b.len;
    return true;
}

static bool p_write_atomic(const char *path, const char *data, size_t len) {
    size_t plen = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(plen + 32u);
    int fd;
    size_t off = 0;
    snprintf(tmp, plen + 32u, "%s.tmp.%ld", path, (long)getpid());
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
    for (;;) {
        n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        sha256_update(sh, buf, n);
        if (n < sizeof(buf)) break;
    }
    if (ferror(f)) {
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

static char *hash_file_hex(const char *path) {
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

typedef struct PathList {
    char **items;
    size_t count;
    size_t cap;
} PathList;

static void plist_add(PathList *l, const char *p) {
    if (l->count == l->cap) {
        size_t nc = l->cap == 0 ? 32 : l->cap * 2;
        l->items = (char **)xrealloc_or_fatal(l->items, nc * sizeof(char *));
        l->cap = nc;
    }
    l->items[l->count++] = xdup_p(p);
}

static int cmp_pstr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void collect_tree_files_rec(const char *dir, const char *rel,
                                   PathList *out, bool only_agr,
                                   bool skip_build_vendor) {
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
        if (skip_build_vendor &&
            (strcmp(de->d_name, "build") == 0 ||
             strcmp(de->d_name, "vendor") == 0 ||
             strcmp(de->d_name, ".git") == 0)) {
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
        if (S_ISLNK(sb.st_mode)) {
            continue; /* symlinks are not followed or hashed */
        }
        if (S_ISDIR(sb.st_mode)) {
            collect_tree_files_rec(full, rel2, out, only_agr, skip_build_vendor);
        } else if (S_ISREG(sb.st_mode)) {
            size_t n = strlen(de->d_name);
            if (only_agr && !(n >= 4 && strcmp(de->d_name + n - 4, ".agr") == 0)) {
                continue;
            }
            plist_add(out, rel2);
        }
    }
    closedir(d);
}

static void plist_free(PathList *l) {
    size_t i;
    for (i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static char *hash_tree(const char *dir) {
    PathList files;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    size_t i;
    memset(&files, 0, sizeof(files));
    collect_tree_files_rec(dir, "", &files, false, true);
    qsort(files.items, files.count, sizeof(char *), cmp_pstr);
    sha256_init(&sh);
    for (i = 0; i < files.count; i++) {
        char *full = p_join(dir, files.items[i]);
        sha256_update(&sh, files.items[i], strlen(files.items[i]));
        sha256_update(&sh, "\0", 1);
        (void)hash_file_into(&sh, full);
        sha256_update(&sh, "\0", 1);
        free(full);
    }
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    plist_free(&files);
    return hex;
}

/* Interface hash: hash of declaration signatures across .agr files. */
static void canon_type_ref(PBuf *b, const TypeRef *tr) {
    if (tr->is_ref) {
        pb_puts(b, "&");
        if (tr->ref_mut) pb_puts(b, "mut ");
    }
    if (!tr->is_named) {
        pb_fmt(b, "b%u", (unsigned)tr->builtin);
    } else {
        pb_add(b, tr->name.data, tr->name.len);
        if (tr->ntype_args > 0) {
            size_t i;
            pb_puts(b, "[");
            for (i = 0; i < tr->ntype_args; i++) {
                if (i > 0) pb_puts(b, ",");
                canon_type_ref(b, &tr->type_args[i]);
            }
            pb_puts(b, "]");
        }
    }
    if (tr->is_array) pb_fmt(b, "[%u]", (unsigned)tr->array_len);
}

static char *interface_hash_tree(const char *dir) {
    PathList files;
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    size_t i;
    memset(&files, 0, sizeof(files));
    collect_tree_files_rec(dir, "", &files, true, true);
    qsort(files.items, files.count, sizeof(char *), cmp_pstr);
    sha256_init(&sh);
    for (i = 0; i < files.count; i++) {
        char *full = p_join(dir, files.items[i]);
        uint8_t *data = NULL;
        size_t len = 0;
        SourceFile src;
        Arena arena;
        TokenList tokens;
        Program *prog = NULL;
        Diag diag;
        if (!p_read_file(full, (char **)&data, &len)) {
            free(full);
            continue;
        }
        source_init_take(&src, data, len);
        arena_init(&arena);
        memset(&tokens, 0, sizeof(tokens));
        memset(&diag, 0, sizeof(diag));
        sha256_update(&sh, files.items[i], strlen(files.items[i]));
        sha256_update(&sh, "\0", 1);
        if (lex_source(&src, &arena, &tokens, &diag) &&
            parse_source(&src, &tokens, &arena, &diag, &prog)) {
            size_t fi;
            PBuf sig;
            memset(&sig, 0, sizeof(sig));
            for (fi = 0; fi < prog->nstructs; fi++) {
                StructDecl *sd = prog->structs[fi];
                size_t k;
                if (sd->origin != NULL) continue;
                pb_puts(&sig, "struct ");
                pb_add(&sig, sd->name.data, sd->name.len);
                for (k = 0; k < sd->ntype_params; k++) {
                    pb_puts(&sig, ",");
                    pb_add(&sig, sd->type_params[k].data, sd->type_params[k].len);
                }
                for (k = 0; k < sd->nfields; k++) {
                    pb_puts(&sig, ";");
                    canon_type_ref(&sig, &sd->fields[k].type);
                    pb_puts(&sig, " ");
                    pb_add(&sig, sd->fields[k].name.data, sd->fields[k].name.len);
                }
                pb_puts(&sig, "\n");
            }
            for (fi = 0; fi < prog->nenums; fi++) {
                EnumDecl *ed = prog->enums[fi];
                size_t k;
                if (ed->origin != NULL) continue;
                pb_puts(&sig, "enum ");
                pb_add(&sig, ed->name.data, ed->name.len);
                for (k = 0; k < ed->ntype_params; k++) {
                    pb_puts(&sig, ",");
                    pb_add(&sig, ed->type_params[k].data, ed->type_params[k].len);
                }
                for (k = 0; k < ed->nvariants; k++) {
                    size_t p;
                    pb_puts(&sig, ";");
                    pb_add(&sig, ed->variants[k].name.data,
                           ed->variants[k].name.len);
                    for (p = 0; p < ed->variants[k].npayload; p++) {
                        pb_puts(&sig, ",");
                        canon_type_ref(&sig, &ed->variants[k].payload[p]);
                    }
                }
                pb_puts(&sig, "\n");
            }
            for (fi = 0; fi < prog->nfuncs; fi++) {
                FunctionDecl *fn = prog->funcs[fi];
                size_t k;
                pb_puts(&sig, "fn ");
                canon_type_ref(&sig, &fn->ret_type);
                pb_puts(&sig, " ");
                pb_add(&sig, fn->name.data, fn->name.len);
                for (k = 0; k < fn->ntype_params; k++) {
                    pb_puts(&sig, ",");
                    pb_add(&sig, fn->type_params[k].data, fn->type_params[k].len);
                }
                for (k = 0; k < fn->nparams; k++) {
                    pb_puts(&sig, ";");
                    canon_type_ref(&sig, &fn->params[k].type);
                    pb_puts(&sig, " ");
                    pb_add(&sig, fn->params[k].name.data, fn->params[k].name.len);
                }
                pb_puts(&sig, "\n");
            }
            sha256_update(&sh, sig.data != NULL ? sig.data : "", sig.len);
            free(sig.data);
        }
        token_list_free(&tokens);
        arena_destroy(&arena);
        source_destroy(&src);
        free(full);
    }
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    plist_free(&files);
    return hex;
}

/* ------------------------------------------------------------------ */
/* Manifest / lock                                                     */
/* ------------------------------------------------------------------ */

typedef struct DepSpec {
    char name[64];
    char path[512];
    char features[256];
} DepSpec;

typedef struct Manifest {
    char *dir;
    char name[64];
    char version[64];
    char *description;
    char entry[512];
    char compiler[128];
    char features[PKG_MAX_FEATURES][64];
    size_t nfeatures;
    DepSpec deps[PKG_MAX_DEPS];
    size_t ndeps;
    DepSpec dev_deps[PKG_MAX_DEPS];
    size_t ndev_deps;
} Manifest;

static void manifest_free(Manifest *m) {
    free(m->dir);
    free(m->description);
    memset(m, 0, sizeof(*m));
}

static void trim_ws(char *s) {
    size_t n = strlen(s);
    size_t start = 0;
    while (start < n && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r')) start++;
    while (n > start && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    memmove(s, s + start, n - start);
    s[n - start] = '\0';
}

static void strip_comment(char *s) {
    bool in_str = false;
    size_t i;
    for (i = 0; s[i] != '\0'; i++) {
        if (s[i] == '"' && (i == 0 || s[i - 1] != '\\')) in_str = !in_str;
        if (!in_str && s[i] == '#') {
            s[i] = '\0';
            break;
        }
    }
}

static bool parse_quoted(const char *s, char *out, size_t out_cap) {
    size_t len = strlen(s);
    size_t j = 0;
    size_t i = 1;
    if (len < 2 || s[0] != '"' || s[len - 1] != '"') return false;
    while (i + 1 < len) {
        char c = s[i++];
        if (c == '\\' && i + 1 < len) {
            char e = s[i++];
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case '\\': c = '\\'; break;
            case '"': c = '"'; break;
            default: return false;
            }
        }
        if (j + 1 >= out_cap) return false;
        out[j++] = c;
    }
    out[j] = '\0';
    return true;
}

static bool parse_string_array(const char *s, char out[][64], size_t max,
                               size_t *count, PkgErr *err) {
    const char *p = s;
    *count = 0;
    while (*p == ' ') p++;
    if (*p != '[') {
        pkg_err(err, "E0345", "expected string array");
        return false;
    }
    p++;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == ']') return true;
        if (*p != '"') {
            pkg_err(err, "E0345", "expected quoted string in array");
            return false;
        }
        {
            const char *q = p + 1;
            char tmp[256];
            size_t tl = 0;
            while (*q != '\0' && *q != '"') {
                if (*q == '\\' && q[1] != '\0') q++;
                if (tl + 1 >= sizeof(tmp)) {
                    pkg_err(err, "E0345", "string in array too long");
                    return false;
                }
                tmp[tl++] = *q++;
            }
            if (*q != '"') {
                pkg_err(err, "E0345", "unterminated string in array");
                return false;
            }
            tmp[tl] = '\0';
            if (*count >= max) {
                pkg_err(err, "E0345", "too many array entries");
                return false;
            }
            if (strlen(tmp) >= 64u) {
                pkg_err(err, "E0345", "feature/dependency name too long");
                return false;
            }
            memcpy(out[*count], tmp, strlen(tmp) + 1u);
            (*count)++;
            p = q + 1;
        }
    }
    pkg_err(err, "E0345", "unterminated array");
    return false;
}

static int levenshtein_c(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    int dp[64][64];
    size_t i, j;
    if (la >= 64 || lb >= 64) return 99;
    for (i = 0; i <= la; i++) dp[i][0] = (int)i;
    for (j = 0; j <= lb; j++) dp[0][j] = (int)j;
    for (i = 1; i <= la; i++) {
        for (j = 1; j <= lb; j++) {
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int v1 = dp[i - 1][j] + 1;
            int v2 = dp[i][j - 1] + 1;
            int v3 = dp[i - 1][j - 1] + cost;
            int m = v1 < v2 ? v1 : v2;
            dp[i][j] = m < v3 ? m : v3;
        }
    }
    return dp[la][lb];
}

static const char *suggest_key(const char *key, const char *const *options,
                               size_t n) {
    size_t i;
    int best = 3;
    const char *best_s = NULL;
    for (i = 0; i < n; i++) {
        int d = levenshtein_c(key, options[i]);
        if (d < best) {
            best = d;
            best_s = options[i];
        }
    }
    return best_s;
}

static bool valid_pkg_name(const char *s) {
    size_t i;
    if (s[0] < 'a' || s[0] > 'z') return false;
    for (i = 0; s[i] != '\0'; i++) {
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
              s[i] == '_')) {
            return false;
        }
    }
    return i > 0;
}

static bool parse_semver_triplet(const char *s, int *a, int *b, int *c,
                                 const char **endp) {
    const char *p = s;
    int *outs[3];
    size_t i;
    outs[0] = a;
    outs[1] = b;
    outs[2] = c;
    for (i = 0; i < 3; i++) {
        char *end = NULL;
        long v;
        if (*p < '0' || *p > '9') {
            return false;
        }
        errno = 0;
        v = strtol(p, &end, 10);
        if (errno != 0 || end == p || v < 0 || v > (long)INT_MAX) {
            return false;
        }
        *outs[i] = (int)v;
        p = end;
        if (i < 2) {
            if (*p != '.') {
                return false;
            }
            p++;
        }
    }
    if (endp != NULL) {
        *endp = p;
    }
    return true;
}

static bool valid_semver(const char *s) {
    int a, b, c;
    const char *end = NULL;
    if (!parse_semver_triplet(s, &a, &b, &c, &end)) return false;
    return *end == '\0' || *end == '-';
}

static void version_nums(const char *v, int *a, int *b, int *c) {
    *a = *b = *c = 0;
    (void)parse_semver_triplet(v, a, b, c, NULL);
}

static bool compiler_constraint_ok(const char *constraint, PkgErr *err) {
    const char *op = ">=";
    const char *v = constraint;
    int ca, cb, cc;
    int va, vb, vc;
    char tmp[64];
    while (*v == ' ') v++;
    if (v[0] == '>') {
        if (v[1] == '=') { op = ">="; v += 2; }
        else { op = ">"; v += 1; }
    } else if (v[0] == '<') {
        if (v[1] == '=') { op = "<="; v += 2; }
        else { op = "<"; v += 1; }
    } else if (v[0] == '=') {
        op = "=";
        v += 1;
    } else if (v[0] == '^') {
        op = "^";
        v += 1;
    }
    while (*v == ' ') v++;
    {
        size_t vlen = strlen(v);
        if (vlen >= sizeof(tmp)) {
            pkg_err(err, "E0345", "compiler constraint too long");
            return false;
        }
        memcpy(tmp, v, vlen + 1u);
    }
    trim_ws(tmp);
    if (!valid_semver(tmp)) {
        pkg_err(err, "E0345", "invalid compiler constraint '%s'", constraint);
        return false;
    }
    version_nums(AEGIR_VERSION, &ca, &cb, &cc);
    version_nums(tmp, &va, &vb, &vc);
    {
        int cmp = ca != va ? (ca < va ? -1 : 1)
                           : cb != vb ? (cb < vb ? -1 : 1)
                                      : (cc < vc ? -1 : (cc > vc ? 1 : 0));
        bool ok;
        if (strcmp(op, ">=") == 0) ok = cmp >= 0;
        else if (strcmp(op, ">") == 0) ok = cmp > 0;
        else if (strcmp(op, "<=") == 0) ok = cmp <= 0;
        else if (strcmp(op, "<") == 0) ok = cmp < 0;
        else if (strcmp(op, "=") == 0) ok = cmp == 0;
        else ok = cmp >= 0; /* ^ same major/minor */
        if (!ok) {
            pkg_err(err, "E0346",
                    "compiler %s does not satisfy constraint '%s'",
                    AEGIR_VERSION, constraint);
            return false;
        }
    }
    return true;
}

static bool parse_dep_inline(const char *name, const char *val, DepSpec *ds,
                             PkgErr *err) {
    const char *p = val;
    memset(ds, 0, sizeof(*ds));
    snprintf(ds->name, sizeof(ds->name), "%s", name);
    if (!valid_pkg_name(name)) {
        pkg_err(err, "E0345", "invalid dependency name '%s'", name);
        return false;
    }
    while (*p == ' ') p++;
    if (*p != '{') {
        pkg_err(err, "E0345",
                "dependency '%s' must be an inline table { path = \"...\" }",
                name);
        return false;
    }
    p++;
    while (*p != '\0') {
        char key[64];
        size_t kl = 0;
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '}') return true;
        while (*p != '\0' && *p != '=' && *p != ' ' && *p != '}') {
            if (kl + 1 < sizeof(key)) key[kl++] = *p;
            p++;
        }
        key[kl] = '\0';
        while (*p == ' ') p++;
        if (*p != '=') {
            pkg_err(err, "E0345", "expected '=' in dependency '%s'", name);
            return false;
        }
        p++;
        while (*p == ' ') p++;
        if (strcmp(key, "path") == 0) {
            const char *q = p;
            char valstr[512];
            while (*q != '\0' && *q != ',' && *q != '}') q++;
            while (q > p && q[-1] == ' ') q--;
            {
                size_t vl = (size_t)(q - p);
                if (vl + 1 >= sizeof(valstr)) {
                    pkg_err(err, "E0345", "path too long");
                    return false;
                }
                memcpy(valstr, p, vl);
                valstr[vl] = '\0';
            }
            if (!parse_quoted(valstr, ds->path, sizeof(ds->path))) {
                pkg_err(err, "E0345", "dependency path must be a string");
                return false;
            }
            p = q;
        } else if (strcmp(key, "features") == 0) {
            const char *q = p;
            char arr[256];
            int depth = 0;
            while (*q != '\0') {
                if (*q == '[') depth++;
                else if (*q == ']') { depth--; if (depth <= 0) { q++; break; } }
                else if (*q == '}' && depth == 0) break;
                q++;
            }
            {
                size_t al = (size_t)(q - p);
                if (al + 1 >= sizeof(arr)) {
                    pkg_err(err, "E0345", "feature list too long");
                    return false;
                }
                memcpy(arr, p, al);
                arr[al] = '\0';
            }
            {
                char tmp[PKG_MAX_FEATURES][64];
                size_t tn = 0;
                if (!parse_string_array(arr, tmp, PKG_MAX_FEATURES, &tn, err)) {
                    return false;
                }
                ds->features[0] = '\0';
                {
                    size_t k;
                    for (k = 0; k < tn; k++) {
                        size_t cur = strlen(ds->features);
                        size_t need = strlen(tmp[k]) + (k > 0 ? 1u : 0u);
                        if (cur + need >= sizeof(ds->features)) {
                            pkg_err(err, "E0345", "dependency features too long");
                            return false;
                        }
                        if (k > 0) ds->features[cur++] = ',';
                        memcpy(ds->features + cur, tmp[k], strlen(tmp[k]) + 1u);
                    }
                }
            }
            p = q;
        } else if (strcmp(key, "git") == 0 || strcmp(key, "registry") == 0 ||
                   strcmp(key, "version") == 0) {
            pkg_err(err, "E0346",
                    "dependency '%s': '%s' sources are deferred beyond M5 (only path dependencies are supported)",
                    name, key);
            return false;
        } else {
            pkg_err(err, "E0345", "unknown dependency field '%s'", key);
            return false;
        }
    }
    pkg_err(err, "E0345", "unterminated dependency table for '%s'", name);
    return false;
}

static bool parse_manifest(const char *dir, Manifest *m, PkgErr *err) {
    char *path = p_join(dir, "lang.toml");
    char *data = NULL;
    size_t len = 0;
    struct stat sb;
    int section = 0; /* 0 top, 1 deps, 2 devdeps, 3 features */
    char *line;
    char *save = NULL;
    memset(m, 0, sizeof(*m));
    if (stat(path, &sb) != 0 || !S_ISREG(sb.st_mode)) {
        pkg_err(err, "E0345", "missing lang.toml in '%s'", dir);
        free(path);
        return false;
    }
    if ((size_t)sb.st_size > PKG_MAX_MANIFEST_SIZE) {
        pkg_err(err, "E0345", "lang.toml exceeds 1 MiB limit");
        free(path);
        return false;
    }
    if (!p_read_file(path, &data, &len)) {
        pkg_err(err, "E0345", "cannot read lang.toml");
        free(path);
        return false;
    }
    free(path);
    if (memchr(data, '\0', len) != NULL) {
        pkg_err(err, "E0345", "lang.toml contains NUL bytes");
        free(data);
        return false;
    }
    m->dir = xdup_p(dir);
    line = strtok_r(data, "\n", &save);
    while (line != NULL) {
        char buf[1024];
        char key[64];
        char val[900];
        const char *eq;
        size_t ll = strlen(line);
        if (ll >= sizeof(buf)) {
            pkg_err(err, "E0345", "manifest line exceeds 1023 bytes");
            manifest_free(m);
            free(data);
            return false;
        }
        memcpy(buf, line, ll + 1u);
        strip_comment(buf);
        trim_ws(buf);
        if (buf[0] == '\0') {
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        if (buf[0] == '[') {
            size_t bl = strlen(buf);
            if (bl < 3 || buf[bl - 1] != ']') {
                pkg_err(err, "E0345", "malformed table header");
                manifest_free(m);
                free(data);
                return false;
            }
            buf[bl - 1] = '\0';
            if (strcmp(buf + 1, "dependencies") == 0) section = 1;
            else if (strcmp(buf + 1, "dev-dependencies") == 0) section = 2;
            else if (strcmp(buf + 1, "features") == 0) section = 3;
            else {
                static const char *const secs[] = {
                    "dependencies", "dev-dependencies", "features"
                };
                const char *sug = suggest_key(buf + 1, secs, 3);
                pkg_err(err, "E0345", "unknown table '[%s]'%s%s%s", buf + 1,
                        sug ? " (did you mean [" : "",
                        sug ? sug : "", sug ? "]?)" : "");
                manifest_free(m);
                free(data);
                return false;
            }
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        eq = strchr(buf, '=');
        if (eq == NULL) {
            pkg_err(err, "E0345", "expected key = value in manifest");
            manifest_free(m);
            free(data);
            return false;
        }
        {
            size_t kl = (size_t)(eq - buf);
            while (kl > 0 && (buf[kl - 1] == ' ' || buf[kl - 1] == '\t')) kl--;
            if (kl == 0 || kl >= sizeof(key)) {
                pkg_err(err, "E0345", "invalid key in manifest");
                manifest_free(m);
                free(data);
                return false;
            }
            memcpy(key, buf, kl);
            key[kl] = '\0';
            snprintf(val, sizeof(val), "%s", eq + 1);
            trim_ws(val);
        }
        if (section == 0) {
            if (strcmp(key, "name") == 0) {
                if (!parse_quoted(val, m->name, sizeof(m->name)) ||
                    !valid_pkg_name(m->name)) {
                    pkg_err(err, "E0345", "invalid or missing package name");
                    manifest_free(m);
                    free(data);
                    return false;
                }
            } else if (strcmp(key, "version") == 0) {
                if (!parse_quoted(val, m->version, sizeof(m->version)) ||
                    !valid_semver(m->version)) {
                    pkg_err(err, "E0345", "invalid package version (expected MAJOR.MINOR.PATCH)");
                    manifest_free(m);
                    free(data);
                    return false;
                }
            } else if (strcmp(key, "description") == 0) {
                char tmp[512];
                if (!parse_quoted(val, tmp, sizeof(tmp))) {
                    pkg_err(err, "E0345", "description must be a string");
                    manifest_free(m);
                    free(data);
                    return false;
                }
                free(m->description);
                m->description = xdup_p(tmp);
            } else if (strcmp(key, "entry") == 0) {
                if (!parse_quoted(val, m->entry, sizeof(m->entry))) {
                    pkg_err(err, "E0345", "entry must be a string");
                    manifest_free(m);
                    free(data);
                    return false;
                }
            } else if (strcmp(key, "compiler") == 0) {
                if (!parse_quoted(val, m->compiler, sizeof(m->compiler))) {
                    pkg_err(err, "E0345", "compiler must be a string");
                    manifest_free(m);
                    free(data);
                    return false;
                }
            } else if (strcmp(key, "features") == 0) {
                if (!parse_string_array(val, m->features, PKG_MAX_FEATURES,
                                        &m->nfeatures, err)) {
                    manifest_free(m);
                    free(data);
                    return false;
                }
            } else if (strcmp(key, "build") == 0) {
                pkg_err(err, "E0345",
                        "build scripts are not allowed in Aegir manifests");
                manifest_free(m);
                free(data);
                return false;
            } else {
                static const char *const keys[] = {
                    "name", "version", "description", "entry", "compiler",
                    "features"
                };
                const char *sug = suggest_key(key, keys, 6);
                pkg_err(err, "E0345", "unknown manifest field '%s'%s%s%s",
                        key, sug ? " (did you mean '" : "", sug ? sug : "",
                        sug ? "'?)" : "");
                manifest_free(m);
                free(data);
                return false;
            }
        } else if (section == 1 || section == 2) {
            DepSpec *arr = section == 1 ? m->deps : m->dev_deps;
            size_t *n = section == 1 ? &m->ndeps : &m->ndev_deps;
            size_t k;
            if (*n >= PKG_MAX_DEPS) {
                pkg_err(err, "E0345", "too many dependencies (max 64)");
                manifest_free(m);
                free(data);
                return false;
            }
            for (k = 0; k < *n; k++) {
                if (strcmp(arr[k].name, key) == 0) {
                    pkg_err(err, "E0345", "duplicate dependency '%s'", key);
                    manifest_free(m);
                    free(data);
                    return false;
                }
            }
            if (!parse_dep_inline(key, val, &arr[*n], err)) {
                manifest_free(m);
                free(data);
                return false;
            }
            (*n)++;
        } else if (section == 3) {
            if (!valid_pkg_name(key)) {
                pkg_err(err, "E0345", "invalid feature name '%s'", key);
                manifest_free(m);
                free(data);
                return false;
            }
            {
                size_t k;
                for (k = 0; k < m->nfeatures; k++) {
                    if (strcmp(m->features[k], key) == 0) break;
                }
                if (k == m->nfeatures) {
                    if (m->nfeatures >= PKG_MAX_FEATURES) {
                        pkg_err(err, "E0345", "too many features");
                        manifest_free(m);
                        free(data);
                        return false;
                    }
                    snprintf(m->features[m->nfeatures++], 64, "%s", key);
                }
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
    if (m->name[0] == '\0') {
        pkg_err(err, "E0345", "manifest missing required field 'name'");
        manifest_free(m);
        return false;
    }
    if (m->version[0] == '\0') {
        snprintf(m->version, sizeof(m->version), "0.0.0");
    }
    if (m->compiler[0] != '\0' && !compiler_constraint_ok(m->compiler, err)) {
        manifest_free(m);
        return false;
    }
    return true;
}

bool pkg_manifest_check_path(const char *dir) {
    Manifest m;
    PkgErr err;
    bool ok;
    memset(&err, 0, sizeof(err));
    ok = parse_manifest(dir, &m, &err);
    if (ok) {
        manifest_free(&m);
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* Resolver                                                            */
/* ------------------------------------------------------------------ */

typedef struct ResDep {
    char name[64];
    char version[64];
    char path[512];      /* path as written in manifest */
    char canon[1024];    /* resolved dir */
    char hash[65];
    char iface[65];
    char features[256];
} ResDep;

typedef struct Resolver {
    ResDep *items;
    size_t count;
    size_t cap;
    const char *vendor_root;
    bool offline;
    const Manifest *root_manifest;
} Resolver;

static ResDep *res_find(Resolver *r, const char *name) {
    size_t i;
    for (i = 0; i < r->count; i++) {
        if (strcmp(r->items[i].name, name) == 0) return &r->items[i];
    }
    return NULL;
}

static bool dir_has_agr(const char *dir) {
    PathList files;
    bool has;
    memset(&files, 0, sizeof(files));
    collect_tree_files_rec(dir, "", &files, true, true);
    has = files.count > 0;
    plist_free(&files);
    return has;
}

static bool res_resolve_one(Resolver *r, const Manifest *owner,
                            const DepSpec *spec, char stack[][1024],
                            size_t depth, PkgErr *err) {
    char *joined;
    char *canon;
    Manifest dm;
    ResDep *existing;
    char *raw_hash;
    char *iface_hash;
    size_t i;
    if (depth >= 32) {
        pkg_err(err, "E0346", "dependency nesting exceeded or cyclic");
        return false;
    }
    existing = res_find(r, spec->name);
    if (existing != NULL) {
        /* verify same canonical source if already resolved */
        char *j = p_join(owner->dir, spec->path);
        char *cand = p_canon_dir(j);
        free(j);
        if (cand != NULL) {
            for (i = 0; i < depth; i++) {
                if (strcmp(stack[i], cand) == 0 &&
                    strcmp(cand, existing->canon) == 0) {
                    pkg_err(err, "E0346",
                            "cyclic dependency involving '%s'", spec->name);
                    free(cand);
                    return false;
                }
            }
        }
        if (cand != NULL && strcmp(cand, existing->canon) != 0) {
            pkg_err(err, "E0346",
                    "dependency name '%s' conflicts: '%s' vs '%s'",
                    spec->name, existing->path, spec->path);
            free(cand);
            return false;
        }
        free(cand);
        return true;
    }
    joined = p_join(owner->dir, spec->path);
    canon = p_canon_dir(joined);
    if (canon == NULL && r->offline && r->vendor_root != NULL) {
        char *vp = p_join(r->vendor_root, spec->name);
        canon = p_canon_dir(vp);
        free(vp);
    } else if (canon != NULL && r->offline && r->vendor_root != NULL) {
        char *vp = p_join(r->vendor_root, spec->name);
        char *manifest_v = p_join(vp, "lang.toml");
        if (p_is_file(manifest_v) && !dir_has_agr(canon)) {
            char *vc = p_canon_dir(vp);
            if (vc != NULL) {
                free(canon);
                canon = vc;
            }
        }
        free(manifest_v);
        free(vp);
    }
    free(joined);
    if (canon == NULL) {
        pkg_err(err, "E0346", "dependency '%s' not found at path '%s'",
                spec->name, spec->path);
        return false;
    }
    for (i = 0; i < depth; i++) {
        if (strcmp(stack[i], canon) == 0) {
            pkg_err(err, "E0346", "cyclic dependency involving '%s'",
                    spec->name);
            free(canon);
            return false;
        }
    }
    if (!parse_manifest(canon, &dm, err)) {
        free(canon);
        return false;
    }
    if (r->count == r->cap) {
        size_t nc = r->cap == 0 ? 8 : r->cap * 2;
        r->items = (ResDep *)xrealloc_or_fatal(r->items,
                                              nc * sizeof(ResDep));
        r->cap = nc;
    }
    raw_hash = hash_tree(canon);
    iface_hash = interface_hash_tree(canon);
    {
        ResDep *rd = &r->items[r->count++];
        memset(rd, 0, sizeof(*rd));
        snprintf(rd->name, sizeof(rd->name), "%s", spec->name);
        snprintf(rd->version, sizeof(rd->version), "%s", dm.version);
        snprintf(rd->path, sizeof(rd->path), "%s", spec->path);
        snprintf(rd->canon, sizeof(rd->canon), "%s", canon);
        snprintf(rd->hash, sizeof(rd->hash), "%s", raw_hash);
        snprintf(rd->iface, sizeof(rd->iface), "%s", iface_hash);
        snprintf(rd->features, sizeof(rd->features), "%s", spec->features);
    }
    free(raw_hash);
    free(iface_hash);
    if (depth < 32) {
        snprintf(stack[depth], 1024, "%s", canon);
    }
    for (i = 0; i < dm.ndeps; i++) {
        if (!res_resolve_one(r, &dm, &dm.deps[i], stack, depth + 1, err)) {
            manifest_free(&dm);
            free(canon);
            return false;
        }
    }
    manifest_free(&dm);
    free(canon);
    return true;
}

static int resdep_cmp(const void *a, const void *b) {
    return strcmp(((const ResDep *)a)->name, ((const ResDep *)b)->name);
}

static bool resolve_all(const Manifest *m, const Manifest *root, bool offline,
                        const char *vendor_root, Resolver *r, PkgErr *err) {
    char stack[32][1024];
    size_t i;
    memset(r, 0, sizeof(*r));
    r->offline = offline;
    r->vendor_root = vendor_root;
    r->root_manifest = root;
    memset(stack, 0, sizeof(stack));
    for (i = 0; i < m->ndeps; i++) {
        if (!res_resolve_one(r, m, &m->deps[i], stack, 0, err)) {
            return false;
        }
    }
    if (r->count > 1) {
        qsort(r->items, r->count, sizeof(ResDep), resdep_cmp);
    }
    return true;
}

static void resolver_free(Resolver *r) {
    free(r->items);
    memset(r, 0, sizeof(*r));
}

static char *lock_text(const Resolver *r) {
    PBuf b;
    size_t i;
    memset(&b, 0, sizeof(b));
    pb_puts(&b, "# Generated by Aegir package manager. Do not edit by hand.\n");
    pb_puts(&b, "version = 1\n");
    for (i = 0; i < r->count; i++) {
        const ResDep *d = &r->items[i];
        pb_puts(&b, "\n[[package]]\n");
        pb_fmt(&b, "name = \"%s\"\n", d->name);
        pb_fmt(&b, "version = \"%s\"\n", d->version);
        pb_puts(&b, "source = \"path\"\n");
        pb_fmt(&b, "path = \"%s\"\n", d->path);
        pb_fmt(&b, "hash = \"%s\"\n", d->hash);
        pb_fmt(&b, "interface = \"%s\"\n", d->iface);
        pb_fmt(&b, "features = \"%s\"\n", d->features);
    }
    if (b.data == NULL) b.data = xdup_p("");
    return b.data;
}

/* ------------------------------------------------------------------ */
/* Context / cache                                                     */
/* ------------------------------------------------------------------ */

void pkg_context_init(PkgContext *ctx) {
    memset(ctx, 0, sizeof(*ctx));
}

void pkg_context_free(PkgContext *ctx) {
    size_t i;
    free(ctx->root);
    free(ctx->manifest_path);
    free(ctx->entry);
    free(ctx->name);
    free(ctx->version);
    free(ctx->features_csv);
    free(ctx->input_hash);
    free(ctx->dep_interface_hash);
    free(ctx->lock_hash);
    free(ctx->cache_dir);
    free(ctx->cache_key);
    for (i = 0; i < ctx->ndep_roots; i++) free(ctx->dep_roots[i]);
    free(ctx->dep_roots);
    for (i = 0; i < ctx->ndeps; i++) {
        free(ctx->dep_names[i]);
        free(ctx->dep_paths[i]);
        free(ctx->dep_versions[i]);
        free(ctx->dep_hashes[i]);
        free(ctx->dep_ifaces[i]);
    }
    free(ctx->dep_names);
    free(ctx->dep_paths);
    free(ctx->dep_versions);
    free(ctx->dep_hashes);
    free(ctx->dep_ifaces);
    memset(ctx, 0, sizeof(*ctx));
}

static void ctx_add_dep_root(PkgContext *ctx, const char *root) {
    if (ctx->ndep_roots == ctx->ndep_roots_cap) {
        size_t nc = ctx->ndep_roots_cap == 0 ? 8 : ctx->ndep_roots_cap * 2;
        ctx->dep_roots = (char **)xrealloc_or_fatal(ctx->dep_roots,
                                                    nc * sizeof(char *));
        ctx->ndep_roots_cap = nc;
    }
    ctx->dep_roots[ctx->ndep_roots++] = xdup_p(root);
}

static bool parse_feature_csv_validate(const Manifest *m, const char *req,
                                       char *out, size_t out_cap, PkgErr *err) {
    char seen[PKG_MAX_FEATURES][64];
    size_t nseen = 0;
    size_t i = 0;
    const char *p = req;
    out[0] = '\0';
    (void)m;
    while (p != NULL && *p != '\0') {
        const char *comma = strchr(p, ',');
        size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        while (len > 0 && (*p == ' ' || *p == '\t')) { p++; len--; }
        while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
        if (len > 0) {
            char name[64];
            size_t k;
            bool ok = false;
            if (len >= sizeof(name)) {
                pkg_err(err, "E0346", "feature name too long");
                return false;
            }
            memcpy(name, p, len);
            name[len] = '\0';
            for (k = 0; k < m->nfeatures; k++) {
                if (strcmp(m->features[k], name) == 0) { ok = true; break; }
            }
            if (!ok) {
                pkg_err(err, "E0346",
                        "unknown feature '%s' (declared in manifest [features] or features = [...])",
                        name);
                return false;
            }
            for (k = 0; k < nseen; k++) {
                if (strcmp(seen[k], name) == 0) break;
            }
            if (k == nseen && nseen < PKG_MAX_FEATURES) {
                snprintf(seen[nseen++], 64, "%s", name);
            }
        }
        if (comma == NULL) break;
        p = comma + 1;
    }
    /* deterministic sorted output */
    {
        size_t j;
        for (i = 1; i < nseen; i++) {
            char key[64];
            memcpy(key, seen[i], 64);
            j = i;
            while (j > 0 && strcmp(seen[j - 1], key) > 0) {
                memcpy(seen[j], seen[j - 1], 64);
                j--;
            }
            memcpy(seen[j], key, 64);
        }
    }
    for (i = 0; i < nseen; i++) {
        if (i > 0) strncat(out, ",", out_cap - strlen(out) - 1u);
        strncat(out, seen[i], out_cap - strlen(out) - 1u);
    }
    return true;
}

int pkg_prepare(const char *input, const PkgOptions *opts, PkgContext *ctx,
                bool require_input_if_no_manifest) {
    PkgErr err;
    Manifest m;
    char *manifest_dir = NULL;
    char *root_canon = NULL;
    char *entry_path = NULL;
    Resolver res;
    char *lock_data = NULL;
    size_t lock_len = 0;
    char *lock_path = NULL;
    char *expected_lock = NULL;
    char features_csv[512];
    char *features_req = NULL;
    bool has_manifest = false;
    int rc = 0;

    memset(&err, 0, sizeof(err));
    pkg_context_init(ctx);
    if (input != NULL) {
        if (p_is_dir(input)) {
            char *mp = p_join(input, "lang.toml");
            if (p_is_file(mp)) {
                manifest_dir = xdup_p(input);
                has_manifest = true;
                input = NULL; /* package directory selected; use manifest entry */
            }
            free(mp);
        } else {
            char *idir = p_dirname(input);
            char *mp = p_join(idir, "lang.toml");
            if (p_is_file(mp)) {
                manifest_dir = xdup_p(idir);
                has_manifest = true;
            }
            free(mp);
            free(idir);
        }
    }
    if (!has_manifest) {
        char *mp = p_join(".", "lang.toml");
        if (p_is_file(mp)) {
            manifest_dir = xdup_p(".");
            has_manifest = true;
        }
        free(mp);
    }
    if (!has_manifest) {
        if (input == NULL) {
            if (require_input_if_no_manifest) {
                pkg_err(&err, "E0345", "no lang.toml found in current directory");
                pkg_err_print(&err, opts != NULL && opts->json);
                return 1;
            }
            return 1;
        }
        /* Single-file zero-setup mode. */
        ctx->active = false;
        ctx->entry = xdup_p(input);
        {
            char *idir = p_dirname(input);
            ctx->root = xdup_p(idir);
            free(idir);
        }
        ctx->features_csv = xdup_p("");
        ctx->input_hash = hash_file_hex(input);
        if (ctx->input_hash == NULL) {
            pkg_err(&err, "E0346", "cannot read input '%s'", input);
            pkg_err_print(&err, opts != NULL && opts->json);
            return 1;
        }
        ctx->dep_interface_hash = xdup_p("");
        ctx->lock_hash = xdup_p("");
        aegir_set_dependency_roots(NULL, 0);
        return 0;
    }
    if (!parse_manifest(manifest_dir, &m, &err)) {
        free(manifest_dir);
        pkg_err_print(&err, opts != NULL && opts->json);
        return 1;
    }
    root_canon = p_canon_dir(manifest_dir);
    if (root_canon == NULL) {
        pkg_err(&err, "E0345", "cannot resolve package root '%s'", manifest_dir);
        manifest_free(&m);
        free(manifest_dir);
        pkg_err_print(&err, opts != NULL && opts->json);
        return 1;
    }
    ctx->active = true;
    ctx->root = xdup_p(root_canon);
    ctx->manifest_path = p_join(root_canon, "lang.toml");
    ctx->name = xdup_p(m.name);
    ctx->version = xdup_p(m.version);
    if (input != NULL) {
        entry_path = xdup_p(input);
    } else if (m.entry[0] != '\0') {
        entry_path = p_join(root_canon, m.entry);
    } else {
        char *c1 = p_join(root_canon, "src/main.agr");
        char *c2 = p_join(root_canon, "main.agr");
        if (p_is_file(c1)) {
            entry_path = c1;
            free(c2);
        } else if (p_is_file(c2)) {
            entry_path = c2;
            free(c1);
        } else {
            entry_path = xdup_p(c1);
            free(c1);
            free(c2);
        }
    }
    if (!p_is_file(entry_path) || !((strlen(entry_path) >= 4 &&
            strcmp(entry_path + strlen(entry_path) - 4, ".agr") == 0))) {
        pkg_err(&err, "E0345", "package entry '%s' does not exist or is not .agr",
                entry_path);
        free(entry_path);
        manifest_free(&m);
        free(root_canon);
        free(manifest_dir);
        pkg_err_print(&err, opts != NULL && opts->json);
        pkg_context_free(ctx);
        return 1;
    }
    ctx->entry = entry_path;
    /* Features: validate requested + manifest declared. */
    if (opts != NULL && opts->features != NULL && opts->features[0] != '\0') {
        features_req = xdup_p(opts->features);
    } else {
        features_req = xdup_p("");
    }
    if (!parse_feature_csv_validate(&m, features_req, features_csv,
                                    sizeof(features_csv), &err)) {
        free(features_req);
        manifest_free(&m);
        free(root_canon);
        free(manifest_dir);
        pkg_err_print(&err, opts != NULL && opts->json);
        pkg_context_free(ctx);
        return 1;
    }
    ctx->features_csv = xdup_p(features_csv);
    free(features_req);
    /* Resolve dependencies (path deps only). */
    {
        char *vendor_root = p_join(root_canon, "vendor");
        bool offline = opts != NULL && opts->offline;
        if (!resolve_all(&m, &m, offline, vendor_root, &res, &err)) {
            free(vendor_root);
            manifest_free(&m);
            free(root_canon);
            free(manifest_dir);
            pkg_err_print(&err, opts != NULL && opts->json);
            pkg_context_free(ctx);
            return 1;
        }
        free(vendor_root);
    }
    expected_lock = lock_text(&res);
    lock_path = p_join(root_canon, "lang.lock");
    if (p_is_file(lock_path)) {
        if (!p_read_file(lock_path, &lock_data, &lock_len)) {
            lock_data = NULL;
        }
    }
    if (opts != NULL && opts->update) {
        if (!p_write_atomic(lock_path, expected_lock, strlen(expected_lock))) {
            pkg_err(&err, "E0346", "cannot write lang.lock");
            rc = 1;
            goto cleanup;
        }
        free(lock_data);
        lock_data = xdup_p(expected_lock);
    } else if (lock_data != NULL) {
        if (strlen(expected_lock) != lock_len ||
            memcmp(lock_data, expected_lock, lock_len) != 0) {
            pkg_err(&err, "E0346",
                    "lang.lock is out of date (run 'lang update' or 'lang add')%s",
                    opts != NULL && opts->locked ? " (--locked)" : "");
            rc = 1;
            goto cleanup;
        }
    } else {
        if (opts != NULL && opts->locked) {
            pkg_err(&err, "E0346", "lang.lock is missing (--locked)");
            rc = 1;
            goto cleanup;
        }
        if (res.count > 0) {
            if (!p_write_atomic(lock_path, expected_lock,
                                strlen(expected_lock))) {
                pkg_err(&err, "E0346", "cannot write lang.lock");
                rc = 1;
                goto cleanup;
            }
        }
    }
    /* Vendor hash verification when offline/vendor tree present. */
    {
        char *vendor_root = p_join(root_canon, "vendor");
        size_t i;
        for (i = 0; i < res.count; i++) {
            char *vp = p_join(vendor_root, res.items[i].name);
            if (p_is_dir(vp)) {
                char *vh = hash_tree(vp);
                if (vh == NULL || strcmp(vh, res.items[i].hash) != 0) {
                    free(vh);
                    free(vp);
                    free(vendor_root);
                    pkg_err(&err, "E0346",
                            "vendored dependency '%s' failed hash verification",
                            res.items[i].name);
                    rc = 1;
                    goto cleanup;
                }
                free(vh);
            } else if (opts != NULL && opts->offline) {
                /* offline path dependency works without vendor when file is
                 * readable; resolver already verified directory exists */
            }
            free(vp);
        }
        free(vendor_root);
    }
    /* Populate context dependency info and module search roots. */
    {
        size_t i;
        ctx->ndeps = res.count;
        if (res.count > 0) {
            ctx->dep_names = (char **)calloc(res.count, sizeof(char *));
            ctx->dep_paths = (char **)calloc(res.count, sizeof(char *));
            ctx->dep_versions = (char **)calloc(res.count, sizeof(char *));
            ctx->dep_hashes = (char **)calloc(res.count, sizeof(char *));
            ctx->dep_ifaces = (char **)calloc(res.count, sizeof(char *));
            for (i = 0; i < res.count; i++) {
                ResDep *d = &res.items[i];
                ctx->dep_names[i] = xdup_p(d->name);
                ctx->dep_paths[i] = xdup_p(d->canon);
                ctx->dep_versions[i] = xdup_p(d->version);
                ctx->dep_hashes[i] = xdup_p(d->hash);
                ctx->dep_ifaces[i] = xdup_p(d->iface);
                ctx_add_dep_root(ctx, d->canon);
            }
        }
        aegir_set_dependency_roots((const char *const *)ctx->dep_roots,
                                   ctx->ndep_roots);
    }
    /* Hashes for cache key. */
    ctx->input_hash = hash_tree(root_canon);
    {
        Sha256 sh;
        uint8_t dig[32];
        PBuf iface;
        size_t i;
        memset(&iface, 0, sizeof(iface));
        for (i = 0; i < res.count; i++) {
            pb_fmt(&iface, "%s=%s\n", res.items[i].name,
                   res.items[i].iface);
        }
        sha256_init(&sh);
        sha256_update(&sh, iface.data != NULL ? iface.data : "", iface.len);
        sha256_final(&sh, dig);
        ctx->dep_interface_hash = (char *)xmalloc_or_fatal(65);
        sha256_hex(dig, ctx->dep_interface_hash);
        free(iface.data);
    }
    {
        Sha256 sh;
        uint8_t dig[32];
        const char *lock_src = lock_data != NULL ? lock_data : expected_lock;
        sha256_init(&sh);
        sha256_update(&sh, lock_src, strlen(lock_src));
        sha256_final(&sh, dig);
        ctx->lock_hash = (char *)xmalloc_or_fatal(65);
        sha256_hex(dig, ctx->lock_hash);
    }

cleanup:
    free(lock_data);
    free(lock_path);
    free(expected_lock);
    resolver_free(&res);
    manifest_free(&m);
    free(root_canon);
    free(manifest_dir);
    if (rc != 0) {
        pkg_err_print(&err, opts != NULL && opts->json);
        pkg_context_free(ctx);
    }
    return rc;
}

bool pkg_compute_cache_key(PkgContext *ctx, const PkgOptions *opts,
                           const char *compiler_version) {
    PBuf b;
    Sha256 sh;
    uint8_t d[32];
    const char *env_cache;
    memset(&b, 0, sizeof(b));
    pb_fmt(&b, "version=%s\nbackend=c\nopt=%d\nnative=%d\ntrap_frames=%d\nconfig=%s\n",
           compiler_version, opts != NULL ? opts->opt_level : 2,
           opts != NULL && opts->native ? 1 : 0,
           opts != NULL && opts->trap_frames ? 1 : 0,
           opts != NULL && opts->config != NULL ? opts->config : "release");
    pb_fmt(&b, "features=%s\ninput=%s\ndeps=%s\nlock=%s\n",
           ctx->features_csv != NULL ? ctx->features_csv : "",
           ctx->input_hash != NULL ? ctx->input_hash : "",
           ctx->dep_interface_hash != NULL ? ctx->dep_interface_hash : "",
           ctx->lock_hash != NULL ? ctx->lock_hash : "");
    sha256_init(&sh);
    sha256_update(&sh, b.data != NULL ? b.data : "", b.len);
    sha256_final(&sh, d);
    free(b.data);
    free(ctx->cache_key);
    ctx->cache_key = (char *)xmalloc_or_fatal(65);
    sha256_hex(d, ctx->cache_key);
    free(ctx->cache_dir);
    env_cache = getenv("LANG_CACHE");
    if (env_cache != NULL && env_cache[0] != '\0') {
        ctx->cache_dir = xdup_p(env_cache);
    } else {
        PBuf c;
        memset(&c, 0, sizeof(c));
        pb_puts(&c, ctx->root != NULL ? ctx->root : ".");
        pb_puts(&c, "/build/");
        pb_puts(&c, opts != NULL && opts->config != NULL ? opts->config
                                                         : "release");
        pb_puts(&c, "/cache");
        ctx->cache_dir = c.data;
    }
    return true;
}

char *pkg_cache_try_load(PkgContext *ctx) {
    PBuf meta_path;
    PBuf bin_path;
    char *meta = NULL;
    size_t mlen = 0;
    char *bin = NULL;
    char *expected = NULL;
    char *line;
    char *save = NULL;
    char *tmp = NULL;
    if (ctx->cache_key == NULL || ctx->cache_dir == NULL) return NULL;
    memset(&meta_path, 0, sizeof(meta_path));
    memset(&bin_path, 0, sizeof(bin_path));
    pb_fmt(&bin_path, "%s/%s.bin", ctx->cache_dir, ctx->cache_key);
    pb_fmt(&meta_path, "%s/%s.meta", ctx->cache_dir, ctx->cache_key);
    if (!p_read_file(meta_path.data, &meta, &mlen)) {
        free(bin_path.data);
        free(meta_path.data);
        return NULL;
    }
    line = strtok_r(meta, "\n", &save);
    while (line != NULL) {
        if (strncmp(line, "sha256=", 7) == 0) {
            expected = xdup_p(line + 7);
            break;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(meta);
    if (expected == NULL) {
        free(bin_path.data);
        free(meta_path.data);
        return NULL;
    }
    tmp = hash_file_hex(bin_path.data);
    if (tmp == NULL || strcmp(tmp, expected) != 0) {
        /* corrupted cache entry: remove and treat as miss */
        (void)unlink(bin_path.data);
        (void)unlink(meta_path.data);
        free(tmp);
        free(expected);
        free(bin_path.data);
        free(meta_path.data);
        return NULL;
    }
    free(tmp);
    free(expected);
    free(meta_path.data);
    bin = xdup_p(bin_path.data);
    free(bin_path.data);
    return bin;
}

bool pkg_cache_store_file(PkgContext *ctx, const char *bin_path) {
    PBuf meta_path;
    PBuf bin_path_cache;
    char *hash;
    PBuf meta;
    if (ctx->cache_key == NULL || ctx->cache_dir == NULL) return false;
    if (!p_mkdir_p(ctx->cache_dir)) return false;
    memset(&meta_path, 0, sizeof(meta_path));
    memset(&bin_path_cache, 0, sizeof(bin_path_cache));
    pb_fmt(&bin_path_cache, "%s/%s.bin", ctx->cache_dir, ctx->cache_key);
    pb_fmt(&meta_path, "%s/%s.meta", ctx->cache_dir, ctx->cache_key);
    hash = hash_file_hex(bin_path);
    if (hash == NULL) {
        free(meta_path.data);
        free(bin_path_cache.data);
        return false;
    }
    {
        char *data = NULL;
        size_t len = 0;
        if (!p_read_file(bin_path, &data, &len)) {
            free(hash);
            free(meta_path.data);
            free(bin_path_cache.data);
            return false;
        }
        if (!p_write_atomic(bin_path_cache.data, data, len)) {
            free(data);
            free(hash);
            free(meta_path.data);
            free(bin_path_cache.data);
            return false;
        }
        free(data);
        (void)chmod(bin_path_cache.data, 0755);
    }
    memset(&meta, 0, sizeof(meta));
    pb_fmt(&meta, "key=%s\nsha256=%s\nfeatures=%s\nlock=%s\n",
           ctx->cache_key, hash,
           ctx->features_csv != NULL ? ctx->features_csv : "",
           ctx->lock_hash != NULL ? ctx->lock_hash : "");
    (void)p_write_atomic(meta_path.data, meta.data != NULL ? meta.data : "",
                         meta.len);
    free(meta.data);
    free(hash);
    free(meta_path.data);
    free(bin_path_cache.data);
    return true;
}

/* ------------------------------------------------------------------ */
/* CLI package commands                                                */
/* ------------------------------------------------------------------ */

static char *manifest_text(const Manifest *m) {
    PBuf b;
    size_t i;
    memset(&b, 0, sizeof(b));
    pb_fmt(&b, "name = \"%s\"\n", m->name);
    pb_fmt(&b, "version = \"%s\"\n", m->version);
    if (m->description != NULL) pb_fmt(&b, "description = \"%s\"\n", m->description);
    if (m->entry[0] != '\0') pb_fmt(&b, "entry = \"%s\"\n", m->entry);
    if (m->compiler[0] != '\0') pb_fmt(&b, "compiler = \"%s\"\n", m->compiler);
    if (m->nfeatures > 0) {
        pb_puts(&b, "features = [");
        for (i = 0; i < m->nfeatures; i++) {
            if (i > 0) pb_puts(&b, ", ");
            pb_fmt(&b, "\"%s\"", m->features[i]);
        }
        pb_puts(&b, "]\n");
    }
    if (m->ndeps > 0) {
        pb_puts(&b, "\n[dependencies]\n");
        for (i = 0; i < m->ndeps; i++) {
            pb_fmt(&b, "%s = { path = \"%s\"", m->deps[i].name,
                   m->deps[i].path);
            if (m->deps[i].features[0] != '\0') {
                pb_fmt(&b, ", features = [\"%s\"]", m->deps[i].features);
            }
            pb_puts(&b, " }\n");
        }
    }
    if (m->ndev_deps > 0) {
        pb_puts(&b, "\n[dev-dependencies]\n");
        for (i = 0; i < m->ndev_deps; i++) {
            pb_fmt(&b, "%s = { path = \"%s\" }\n", m->dev_deps[i].name,
                   m->dev_deps[i].path);
        }
    }
    if (m->nfeatures > 0) {
        pb_puts(&b, "\n[features]\n");
        for (i = 0; i < m->nfeatures; i++) {
            pb_fmt(&b, "%s = []\n", m->features[i]);
        }
    }
    if (b.data == NULL) b.data = xdup_p("");
    return b.data;
}

static bool write_manifest(const char *dir, const Manifest *m) {
    char *text = manifest_text(m);
    char *path = p_join(dir, "lang.toml");
    bool ok = p_write_atomic(path, text, strlen(text));
    free(text);
    free(path);
    return ok;
}

static bool regenerate_lock(const Manifest *m, const char *root, PkgErr *err,
                            char **out_lock_text) {
    Resolver r;
    char *lock_path;
    char *text;
    if (!resolve_all(m, m, false, NULL, &r, err)) {
        return false;
    }
    text = lock_text(&r);
    lock_path = p_join(root, "lang.lock");
    if (!p_write_atomic(lock_path, text, strlen(text))) {
        pkg_err(err, "E0346", "cannot write lang.lock");
        free(lock_path);
        free(text);
        resolver_free(&r);
        return false;
    }
    free(lock_path);
    resolver_free(&r);
    if (out_lock_text != NULL) *out_lock_text = text;
    else free(text);
    return true;
}

static bool copy_tree(const char *src, const char *dst, PkgErr *err) {
    DIR *d = opendir(src);
    struct dirent *de;
    if (d == NULL) {
        pkg_err(err, "E0346", "cannot read directory '%s'", src);
        return false;
    }
    if (!p_mkdir_p(dst)) {
        closedir(d);
        pkg_err(err, "E0346", "cannot create directory '%s'", dst);
        return false;
    }
    while ((de = readdir(d)) != NULL) {
        char sp[4096];
        char dp[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        if (strcmp(de->d_name, "build") == 0 || strcmp(de->d_name, "vendor") == 0 ||
            strcmp(de->d_name, ".git") == 0) {
            continue;
        }
        snprintf(sp, sizeof(sp), "%s/%s", src, de->d_name);
        snprintf(dp, sizeof(dp), "%s/%s", dst, de->d_name);
        if (lstat(sp, &sb) != 0) {
            closedir(d);
            return false;
        }
        if (S_ISLNK(sb.st_mode)) {
            pkg_err(err, "E0346", "refusing to vendor symlink '%s'", sp);
            closedir(d);
            return false;
        }
        if (S_ISDIR(sb.st_mode)) {
            if (!copy_tree(sp, dp, err)) {
                closedir(d);
                return false;
            }
        } else if (S_ISREG(sb.st_mode)) {
            char *data = NULL;
            size_t len = 0;
            if (!p_read_file(sp, &data, &len) ||
                !p_write_atomic(dp, data, len)) {
                free(data);
                pkg_err(err, "E0346", "cannot copy '%s'", sp);
                closedir(d);
                return false;
            }
            free(data);
        }
    }
    closedir(d);
    return true;
}

static void tree_print(Resolver *r, const Manifest *m, int depth) {
    size_t i;
    for (i = 0; i < m->ndeps; i++) {
        ResDep *d = res_find(r, m->deps[i].name);
        int k;
        for (k = 0; k < depth; k++) printf("  ");
        if (d != NULL) {
            printf("%s %s (%s)\n", d->name, d->version, d->path);
            {
                Manifest dm;
                PkgErr e;
                memset(&e, 0, sizeof(e));
                if (parse_manifest(d->canon, &dm, &e)) {
                    tree_print(r, &dm, depth + 1);
                    manifest_free(&dm);
                }
            }
        } else {
            printf("%s ? (%s)\n", m->deps[i].name, m->deps[i].path);
        }
    }
}

static int cmd_pkg_add(int argc, char **argv) {
    const char *name = NULL;
    const char *path = NULL;
    const char *feat = NULL;
    bool json = false;
    int i;
    Manifest m;
    Manifest m2;
    PkgErr err;
    for (i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) json = true;
        else if (strcmp(a, "--path") == 0 && i + 1 < argc) path = argv[++i];
        else if (strncmp(a, "--path=", 7) == 0) path = a + 7;
        else if (strcmp(a, "--features") == 0 && i + 1 < argc) feat = argv[++i];
        else if (strncmp(a, "--features=", 11) == 0) feat = a + 11;
        else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "lang: error: unknown add option '%s'\n", a);
            return 2;
        } else if (name == NULL) name = a;
        else {
            fprintf(stderr, "lang: error: unexpected argument '%s'\n", a);
            return 2;
        }
    }
    memset(&err, 0, sizeof(err));
    if (name == NULL || path == NULL) {
        fprintf(stderr, "lang: error: usage: lang add <name> --path <dir> [--features a,b]\n");
        return 2;
    }
    if (!valid_pkg_name(name)) {
        pkg_err(&err, "E0345", "invalid package name '%s'", name);
        pkg_err_print(&err, json);
        return 1;
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    {
        size_t k;
        char *joined = p_join(".", path);
        char *canon = p_canon_dir(joined);
        free(joined);
        if (canon == NULL) {
            pkg_err(&err, "E0346", "dependency path '%s' does not exist", path);
            manifest_free(&m);
            pkg_err_print(&err, json);
            return 1;
        }
        {
            Manifest dm;
            if (!parse_manifest(canon, &dm, &err)) {
                free(canon);
                manifest_free(&m);
                pkg_err_print(&err, json);
                return 1;
            }
            manifest_free(&dm);
        }
        free(canon);
        for (k = 0; k < m.ndeps; k++) {
            if (strcmp(m.deps[k].name, name) == 0) {
                pkg_err(&err, "E0346", "dependency '%s' already exists", name);
                manifest_free(&m);
                pkg_err_print(&err, json);
                return 1;
            }
        }
    }
    if (m.ndeps >= PKG_MAX_DEPS) {
        pkg_err(&err, "E0345", "too many dependencies");
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    memset(&m.deps[m.ndeps], 0, sizeof(DepSpec));
    snprintf(m.deps[m.ndeps].name, sizeof(m.deps[m.ndeps].name), "%s", name);
    snprintf(m.deps[m.ndeps].path, sizeof(m.deps[m.ndeps].path), "%s", path);
    if (feat != NULL) snprintf(m.deps[m.ndeps].features, sizeof(m.deps[m.ndeps].features), "%s", feat);
    m.ndeps++;
    memcpy(&m2, &m, sizeof(m));
    if (!write_manifest(".", &m)) {
        pkg_err(&err, "E0346", "cannot write lang.toml");
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    {
        char *root = p_canon_dir(".");
        char *lockt = NULL;
        if (root == NULL || !regenerate_lock(&m2, root, &err, &lockt)) {
            free(root);
            manifest_free(&m2);
            pkg_err_print(&err, json);
            return 1;
        }
        if (json) {
            printf("{\"schema_version\":1,\"ok\":true,\"added\":\"%s\"}\n", name);
        } else {
            printf("added dependency %s (%s)\n", name, path);
        }
        free(lockt);
        free(root);
    }
    manifest_free(&m2);
    return 0;
}

static int cmd_pkg_remove(int argc, char **argv) {
    const char *name = NULL;
    bool json = false;
    int i;
    Manifest m;
    PkgErr err;
    memset(&err, 0, sizeof(err));
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = true;
        else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "lang: error: unknown remove option '%s'\n", argv[i]);
            return 2;
        } else if (name == NULL) name = argv[i];
    }
    if (name == NULL) {
        fprintf(stderr, "lang: error: usage: lang remove <name>\n");
        return 2;
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    {
        size_t k;
        bool found = false;
        for (k = 0; k < m.ndeps; k++) {
            if (strcmp(m.deps[k].name, name) == 0) {
                memmove(&m.deps[k], &m.deps[k + 1],
                        (m.ndeps - k - 1) * sizeof(DepSpec));
                m.ndeps--;
                found = true;
                break;
            }
        }
        if (!found) {
            pkg_err(&err, "E0346", "dependency '%s' is not in manifest", name);
            manifest_free(&m);
            pkg_err_print(&err, json);
            return 1;
        }
    }
    if (!write_manifest(".", &m)) {
        pkg_err(&err, "E0346", "cannot write lang.toml");
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    {
        char *root = p_canon_dir(".");
        char *lockt = NULL;
        if (root == NULL || !regenerate_lock(&m, root, &err, &lockt)) {
            free(root);
            manifest_free(&m);
            pkg_err_print(&err, json);
            return 1;
        }
        free(lockt);
        free(root);
    }
    if (json) printf("{\"schema_version\":1,\"ok\":true,\"removed\":\"%s\"}\n", name);
    else printf("removed dependency %s\n", name);
    manifest_free(&m);
    return 0;
}

static int cmd_pkg_update(int argc, char **argv) {
    bool json = false;
    bool offline = false;
    bool locked = false;
    char features[256] = "";
    int i;
    Manifest m;
    PkgErr err;
    char *root;
    char *lockt = NULL;
    memset(&err, 0, sizeof(err));
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = true;
        else if (strcmp(argv[i], "--offline") == 0) offline = true;
        else if (strcmp(argv[i], "--locked") == 0) locked = true;
        else if (strncmp(argv[i], "--features=", 11) == 0) snprintf(features, sizeof(features), "%s", argv[i] + 11);
        else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "lang: error: unknown update option '%s'\n", argv[i]);
            return 2;
        }
    }
    (void)offline;
    (void)locked;
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    root = p_canon_dir(".");
    if (root == NULL) {
        pkg_err(&err, "E0346", "cannot resolve current directory");
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    if (!regenerate_lock(&m, root, &err, &lockt)) {
        free(root);
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    if (json) {
        size_t cnt = 0;
        const char *q = lockt;
        while ((q = strstr(q, "[[package]]")) != NULL) { cnt++; q += 11; }
        printf("{\"schema_version\":1,\"ok\":true,\"packages\":%zu}\n", cnt);
    } else {
        printf("updated lang.lock\n");
    }
    free(lockt);
    free(root);
    manifest_free(&m);
    return 0;
}

static int cmd_pkg_tree(int argc, char **argv) {
    bool json = false;
    bool offline = false;
    int i;
    Manifest m;
    Resolver r;
    PkgErr err;
    memset(&err, 0, sizeof(err));
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = true;
        else if (strcmp(argv[i], "--offline") == 0) offline = true;
        else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "lang: error: unknown tree option '%s'\n", argv[i]);
            return 2;
        }
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    if (!resolve_all(&m, &m, offline, NULL, &r, &err)) {
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    if (json) {
        size_t k;
        printf("{\"schema_version\":1,\"root\":{\"name\":\"%s\",\"version\":\"%s\"},\"packages\":[",
               m.name, m.version);
        for (k = 0; k < r.count; k++) {
            if (k > 0) printf(",");
            printf("{\"name\":\"%s\",\"version\":\"%s\",\"path\":\"%s\"}",
                   r.items[k].name, r.items[k].version, r.items[k].path);
        }
        printf("]}\n");
    } else {
        printf("%s %s\n", m.name, m.version);
        tree_print(&r, &m, 1);
    }
    resolver_free(&r);
    manifest_free(&m);
    return 0;
}

static int cmd_pkg_fetch(int argc, char **argv) {
    bool json = false;
    bool offline = false;
    bool locked = false;
    int i;
    Manifest m;
    Resolver r;
    PkgErr err;
    char *root;
    char *text;
    char *lockpath;
    char *existing = NULL;
    size_t elen = 0;
    memset(&err, 0, sizeof(err));
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = true;
        else if (strcmp(argv[i], "--offline") == 0) offline = true;
        else if (strcmp(argv[i], "--locked") == 0) locked = true;
        else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "lang: error: unknown fetch option '%s'\n", argv[i]);
            return 2;
        }
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    if (!resolve_all(&m, &m, offline, NULL, &r, &err)) {
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    text = lock_text(&r);
    root = p_canon_dir(".");
    if (root == NULL) {
        pkg_err(&err, "E0346", "cannot resolve current directory");
        free(text);
        resolver_free(&r);
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    lockpath = p_join(root, "lang.lock");
    if (p_is_file(lockpath)) {
        if (!p_read_file(lockpath, &existing, &elen)) {
            pkg_err(&err, "E0346", "cannot read lang.lock");
            free(lockpath);
            free(root);
            free(text);
            resolver_free(&r);
            manifest_free(&m);
            pkg_err_print(&err, json);
            return 1;
        }
        if (strcmp(existing, text) != 0) {
            if (locked) {
                pkg_err(&err, "E0346", "lang.lock is out of date (--locked)");
                free(existing);
                free(lockpath);
                free(root);
                free(text);
                resolver_free(&r);
                manifest_free(&m);
                pkg_err_print(&err, json);
                return 1;
            }
            (void)p_write_atomic(lockpath, text, strlen(text));
        }
    } else if (locked) {
        pkg_err(&err, "E0346", "lang.lock is missing (--locked)");
        free(lockpath);
        free(root);
        free(text);
        resolver_free(&r);
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    } else {
        (void)p_write_atomic(lockpath, text, strlen(text));
    }
    free(existing);
    if (json) printf("{\"schema_version\":1,\"ok\":true,\"fetched\":%zu}\n", r.count);
    else printf("fetched %zu dependencies (path sources verified)\n", r.count);
    free(lockpath);
    free(root);
    free(text);
    resolver_free(&r);
    manifest_free(&m);
    return 0;
}

static int cmd_pkg_vendor(int argc, char **argv) {
    bool json = false;
    bool check = false;
    bool offline = false;
    int i;
    Manifest m;
    Resolver r;
    PkgErr err;
    char *root;
    char *vendor_root;
    memset(&err, 0, sizeof(err));
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = true;
        else if (strcmp(argv[i], "--check") == 0) check = true;
        else if (strcmp(argv[i], "--offline") == 0) offline = true;
        else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "lang: error: unknown vendor option '%s'\n", argv[i]);
            return 2;
        }
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    root = p_canon_dir(".");
    if (root == NULL) {
        pkg_err(&err, "E0346", "cannot resolve current directory");
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    vendor_root = p_join(root, "vendor");
    if (!resolve_all(&m, &m, offline, vendor_root, &r, &err)) {
        free(root);
        free(vendor_root);
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    if (check) {
        size_t k;
        for (k = 0; k < r.count; k++) {
            char *vp = p_join(vendor_root, r.items[k].name);
            char *h;
            if (!p_is_dir(vp)) {
                pkg_err(&err, "E0346", "vendored dependency '%s' is missing",
                        r.items[k].name);
                free(vp);
                goto fail;
            }
            h = hash_tree(vp);
            if (h == NULL || strcmp(h, r.items[k].hash) != 0) {
                pkg_err(&err, "E0346",
                        "vendored dependency '%s' failed checksum verification",
                        r.items[k].name);
                free(h);
                free(vp);
                goto fail;
            }
            free(h);
            free(vp);
        }
        if (json) printf("{\"schema_version\":1,\"ok\":true,\"verified\":%zu}\n", r.count);
        else printf("vendor: verified %zu dependencies\n", r.count);
    } else {
        size_t k;
        char *lockpath;
        char *text;
        PBuf sums;
        memset(&sums, 0, sizeof(sums));
        if (!p_mkdir_p(vendor_root)) {
            pkg_err(&err, "E0346", "cannot create vendor directory");
            goto fail;
        }
        for (k = 0; k < r.count; k++) {
            char *vp = p_join(vendor_root, r.items[k].name);
            if (!copy_tree(r.items[k].canon, vp, &err)) {
                free(vp);
                free(sums.data);
                goto fail;
            }
            free(vp);
            pb_fmt(&sums, "%s %s\n", r.items[k].name, r.items[k].hash);
        }
        {
            char *sp = p_join(vendor_root, "checksums.txt");
            (void)p_write_atomic(sp, sums.data != NULL ? sums.data : "",
                                 sums.len);
            free(sp);
        }
        free(sums.data);
        text = lock_text(&r);
        lockpath = p_join(root, "lang.lock");
        (void)p_write_atomic(lockpath, text, strlen(text));
        free(lockpath);
        free(text);
        if (json) printf("{\"schema_version\":1,\"ok\":true,\"vendored\":%zu}\n", r.count);
        else printf("vendor: copied %zu dependencies into vendor/\n", r.count);
    }
    free(vendor_root);
    free(root);
    resolver_free(&r);
    manifest_free(&m);
    return 0;
fail:
    free(vendor_root);
    free(root);
    resolver_free(&r);
    manifest_free(&m);
    pkg_err_print(&err, json);
    return 1;
}

bool pkg_is_command(const char *cmd) {
    return strcmp(cmd, "add") == 0 || strcmp(cmd, "remove") == 0 ||
           strcmp(cmd, "update") == 0 || strcmp(cmd, "tree") == 0 ||
           strcmp(cmd, "fetch") == 0 || strcmp(cmd, "vendor") == 0;
}

int cmd_pkg(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "lang: error: missing package command\n");
        return 2;
    }
    if (strcmp(argv[1], "add") == 0) return cmd_pkg_add(argc, argv);
    if (strcmp(argv[1], "remove") == 0) return cmd_pkg_remove(argc, argv);
    if (strcmp(argv[1], "update") == 0) return cmd_pkg_update(argc, argv);
    if (strcmp(argv[1], "tree") == 0) return cmd_pkg_tree(argc, argv);
    if (strcmp(argv[1], "fetch") == 0) return cmd_pkg_fetch(argc, argv);
    if (strcmp(argv[1], "vendor") == 0) return cmd_pkg_vendor(argc, argv);
    fprintf(stderr, "lang: error: unknown package command '%s'\n", argv[1]);
    return 2;
}
