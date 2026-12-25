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
#include <sys/wait.h>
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
#include "tools/pkg_archive.h"
#include "tools/pkg_artifact.h"
#include "ir/bytecode.h"
#include "runtime/rt.h"
#include "tools/pkg_semver.h"

#ifndef AEGIR_VERSION
#define AEGIR_VERSION "0.6.0-m5"
#endif

#define PKG_MAX_DEPS 64
#define PKG_MAX_FEATURES 64
#define PKG_MAX_MANIFEST_SIZE ((size_t)1024u * 1024u)
#define PKG_CACHE_MAX_META 4096u
#define PKG_CACHE_MAX_BIN (128u * 1024u * 1024u)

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

static void p_copy_str(char *dst, size_t cap, const char *src) {
    size_t n;
    if (dst == NULL || cap == 0) return;
    if (src == NULL) src = "";
    n = strlen(src);
    if (n >= cap) n = cap - 1u;
    if (n > 0) memcpy(dst, src, n);
    dst[n] = '\0';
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

/* Append text to a NUL-terminated buffer; false if it does not fit. */
static bool text_append(char *buf, size_t cap, const char *text) {
    size_t len = strlen(buf);
    size_t n = strlen(text);
    if (n >= cap - len) {
        return false;
    }
    memcpy(buf + len, text, n + 1u);
    return true;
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
        fprintf(stderr, "aegir: error[%s]: %s: %s\n",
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

static bool p_read_file_bounded_nofollow(const char *path, size_t max,
                                         char **out, size_t *out_len) {
    int fd;
    struct stat sb;
    char *buf;
    size_t want;
    size_t off = 0;
    if (path == NULL || out == NULL || out_len == NULL) {
        return false;
    }
    fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return false;
    }
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 ||
        (uint64_t)sb.st_size > (uint64_t)max) {
        (void)close(fd);
        return false;
    }
    want = (size_t)sb.st_size;
    buf = (char *)xmalloc_or_fatal(want + 1u);
    while (off < want) {
        ssize_t n = read(fd, buf + off, want - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0 || off != want) {
        free(buf);
        return false;
    }
    buf[off] = '\0';
    *out = buf;
    *out_len = off;
    return true;
}

static bool p_write_atomic_nofollow(const char *path, const char *data,
                                    size_t len, mode_t mode) {
    size_t plen = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(plen + 48u);
    int fd = -1;
    unsigned attempt;
    size_t off = 0;
    bool ok = false;
    for (attempt = 0; attempt < 16u; attempt++) {
        snprintf(tmp, plen + 48u, "%s.tmp.%ld.%u", path, (long)getpid(),
                 attempt);
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
        if (fd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            free(tmp);
            return false;
        }
    }
    if (fd < 0) {
        free(tmp);
        return false;
    }
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        off += (size_t)n;
    }
    if (off == len && close(fd) == 0) {
        ok = (rename(tmp, path) == 0);
        fd = -1;
    }
    if (fd >= 0) {
        (void)close(fd);
    }
    if (!ok) {
        (void)unlink(tmp);
    }
    free(tmp);
    return ok;
}

static void p_write_file_if_changed(const char *path, const char *data,
                                    size_t len) {
    char *existing = NULL;
    size_t elen = 0;
    if (p_read_file(path, &existing, &elen) && elen == len &&
        (len == 0 || memcmp(existing, data, len) == 0)) {
        free(existing);
        return;
    }
    free(existing);
    (void)p_write_atomic(path, data, len);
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

static char *hash_bytes_hex(const char *data, size_t len) {
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    sha256_init(&sh);
    sha256_update(&sh, data != NULL ? data : "", len);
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
    if (files.count > 1) {
        qsort(files.items, files.count, sizeof(char *), cmp_pstr);
    }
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

/* ------------------------------------------------------------------ */
/* Manifest / lock                                                     */
/* ------------------------------------------------------------------ */

typedef enum DepSourceKind {
    DEP_SRC_PATH = 0,
    DEP_SRC_GIT,
    DEP_SRC_REGISTRY
} DepSourceKind;

typedef struct DepSpec {
    char name[64];
    DepSourceKind kind;
    char path[512];    /* path, git URL, or registry base URL */
    char version[128]; /* semver constraint (registry/path/git optional) */
    char rev[128];     /* git revision (tag/branch/commit) */
    char features[256];
} DepSpec;

typedef struct Manifest {
    char *dir;
    char name[64];
    char version[64];
    char *description;
    char entry[512];
    char compiler[128];
    char registry_key[512];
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

static bool is_build_script_key(const char *key) {
    return strcmp(key, "build") == 0 ||
           strcmp(key, "build_script") == 0 ||
           strcmp(key, "build-script") == 0 ||
           strcmp(key, "buildscript") == 0 ||
           strcmp(key, "scripts") == 0 ||
           strcmp(key, "hooks") == 0 ||
           strcmp(key, "postinstall") == 0 ||
           strcmp(key, "preinstall") == 0;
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
    bool have_source = false;
    bool have_version = false;
    bool have_rev = false;
    bool have_features = false;
    memset(ds, 0, sizeof(*ds));
    ds->kind = DEP_SRC_PATH;
    snprintf(ds->name, sizeof(ds->name), "%s", name);
    if (!valid_pkg_name(name)) {
        pkg_err(err, "E0345", "invalid dependency name '%s'", name);
        return false;
    }
    while (*p == ' ') p++;
    if (*p != '{') {
        pkg_err(err, "E0345",
                "dependency '%s' must be an inline table { ... }", name);
        return false;
    }
    p++;
    for (;;) {
        char key[64];
        size_t kl = 0;
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '\n') p++;
        if (*p == '}') break;
        if (*p == '\0') break;
        while (*p != '\0' && *p != '=' && *p != ' ' && *p != '\t' &&
               *p != '}' && *p != ',') {
            if (kl + 1 < sizeof(key)) key[kl++] = *p;
            p++;
        }
        key[kl] = '\0';
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '=') {
            pkg_err(err, "E0345", "expected '=' in dependency '%s'", name);
            return false;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (strcmp(key, "path") == 0 || strcmp(key, "git") == 0 ||
            strcmp(key, "registry") == 0) {
            const char *q = p;
            char valstr[512];
            size_t vl;
            if (*p != '"') {
                pkg_err(err, "E0345", "dependency '%s': %s must be a string",
                        name, key);
                return false;
            }
            q++;
            while (*q != '\0') {
                if (*q == '\\' && q[1] != '\0') q += 2;
                else if (*q == '"') break;
                else if (*q == '}') break;
                else q++;
            }
            if (*q != '"') {
                pkg_err(err, "E0345", "dependency '%s': unterminated string",
                        name);
                return false;
            }
            q++;
            vl = (size_t)(q - p);
            if (vl + 1 >= sizeof(valstr)) {
                pkg_err(err, "E0345", "dependency '%s': value too long", name);
                return false;
            }
            memcpy(valstr, p, vl);
            valstr[vl] = '\0';
            if (strcmp(key, "path") == 0) {
                if (have_source) {
                    pkg_err(err, "E0345",
                            "dependency '%s' specifies more than one source",
                            name);
                    return false;
                }
                ds->kind = DEP_SRC_PATH;
                have_source = true;
                if (!parse_quoted(valstr, ds->path, sizeof(ds->path))) {
                    pkg_err(err, "E0345", "dependency path must be a string");
                    return false;
                }
            } else if (strcmp(key, "git") == 0) {
                if (have_source) {
                    pkg_err(err, "E0345",
                            "dependency '%s' specifies more than one source",
                            name);
                    return false;
                }
                ds->kind = DEP_SRC_GIT;
                have_source = true;
                if (!parse_quoted(valstr, ds->path, sizeof(ds->path))) {
                    pkg_err(err, "E0345", "dependency git value must be a string");
                    return false;
                }
            } else {
                if (have_source) {
                    pkg_err(err, "E0345",
                            "dependency '%s' specifies more than one source",
                            name);
                    return false;
                }
                ds->kind = DEP_SRC_REGISTRY;
                have_source = true;
                if (!parse_quoted(valstr, ds->path, sizeof(ds->path))) {
                    pkg_err(err, "E0345",
                            "dependency registry value must be a string");
                    return false;
                }
            }
            p = q;
        } else if (strcmp(key, "version") == 0 || strcmp(key, "rev") == 0) {
            const char *q = p;
            char valstr[512];
            size_t vl;
            if (*p != '"') {
                pkg_err(err, "E0345", "dependency '%s': %s must be a string",
                        name, key);
                return false;
            }
            q = strchr(p + 1, '"');
            if (q == NULL) {
                pkg_err(err, "E0345", "dependency '%s': unterminated string",
                        name);
                return false;
            }
            q++;
            vl = (size_t)(q - p);
            if (vl + 1 >= sizeof(valstr)) {
                pkg_err(err, "E0345", "dependency '%s': value too long", name);
                return false;
            }
            memcpy(valstr, p, vl);
            valstr[vl] = '\0';
            if (strcmp(key, "version") == 0) {
                if (have_version) {
                    pkg_err(err, "E0345", "dependency '%s': duplicate version",
                            name);
                    return false;
                }
                have_version = true;
                if (!parse_quoted(valstr, ds->version, sizeof(ds->version)) ||
                    !pkg_semver_constraint_valid(ds->version)) {
                    pkg_err(err, "E0345",
                            "dependency '%s': invalid version constraint",
                            name);
                    return false;
                }
            } else {
                if (have_rev) {
                    pkg_err(err, "E0345", "dependency '%s': duplicate rev", name);
                    return false;
                }
                have_rev = true;
                if (!parse_quoted(valstr, ds->rev, sizeof(ds->rev))) {
                    pkg_err(err, "E0345", "dependency '%s': invalid rev", name);
                    return false;
                }
            }
            p = q;
        } else if (strcmp(key, "features") == 0) {
            const char *q = p;
            char arr[256];
            int depth = 0;
            if (have_features) {
                pkg_err(err, "E0345", "dependency '%s': duplicate features",
                        name);
                return false;
            }
            have_features = true;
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
                size_t k;
                if (!parse_string_array(arr, tmp, PKG_MAX_FEATURES, &tn, err)) {
                    return false;
                }
                ds->features[0] = '\0';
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
            p = q;
        } else if (is_build_script_key(key)) {
            pkg_err(err, "E0345",
                    "build scripts and hooks are not allowed in Aegir manifests");
            return false;
        } else {
            pkg_err(err, "E0345", "unknown dependency field '%s'", key);
            return false;
        }
    }
    if (*p != '}') {
        pkg_err(err, "E0345", "unterminated dependency table for '%s'", name);
        return false;
    }
    if (!have_source) {
        pkg_err(err, "E0345",
                "dependency '%s' must specify path, git, or registry", name);
        return false;
    }
    if (ds->kind == DEP_SRC_GIT) {
        if (!pkg_url_allowed(ds->path, true)) {
            pkg_err(err, "E0346",
                    "dependency '%s': git URL must use https:// or file://",
                    name);
            return false;
        }
        if (have_rev && ds->rev[0] == '\0') {
            pkg_err(err, "E0345", "dependency '%s': empty rev", name);
            return false;
        }
    } else if (ds->kind == DEP_SRC_REGISTRY) {
        if (!pkg_url_allowed(ds->path, true)) {
            pkg_err(err, "E0346",
                    "dependency '%s': registry URL must use https:// or file://",
                    name);
            return false;
        }
        if (!have_version) {
            snprintf(ds->version, sizeof(ds->version), "*");
        }
        if (have_rev) {
            pkg_err(err, "E0345",
                    "dependency '%s': rev is only valid for git sources", name);
            return false;
        }
    } else if (have_rev) {
        pkg_err(err, "E0345",
                "dependency '%s': rev is only valid for git sources", name);
        return false;
    }
    return true;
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
            else if (is_build_script_key(buf + 1)) {
                pkg_err(err, "E0345",
                        "build scripts, hooks, and [build] tables are not allowed in Aegir manifests");
                manifest_free(m);
                free(data);
                return false;
            } else {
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
            } else if (strcmp(key, "registry_key") == 0) {
                if (!parse_quoted(val, m->registry_key,
                                  sizeof(m->registry_key))) {
                    pkg_err(err, "E0345", "registry_key must be a string");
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
            } else if (is_build_script_key(key)) {
                pkg_err(err, "E0345",
                        "build scripts and hooks are not allowed in Aegir manifests");
                manifest_free(m);
                free(data);
                return false;
            } else {
                static const char *const keys[] = {
                    "name", "version", "description", "entry", "compiler",
                    "registry_key", "features"
                };
                const char *sug = suggest_key(key, keys, 7);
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

/* ------------------------------------------------------------------ */
/* Lockfile parsing                                                    */
/* ------------------------------------------------------------------ */

typedef struct LockEntry {
    char name[64];
    char version[64];
    char source[32];
    char path[512];
    char git[512];
    char rev[128];
    char registry[512];
    char checksum[65];
    char signature[513];
    char hash[65];
    char iface[65];
    char features[256];
} LockEntry;

typedef struct LockData {
    LockEntry *items;
    size_t count;
    size_t cap;
} LockData;

static void lock_data_free(LockData *l) {
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static void lock_entry_set(LockEntry *e, const char *key, const char *val) {
    size_t cap = 0;
    char *dst = NULL;
    if (strcmp(key, "name") == 0) { dst = e->name; cap = sizeof(e->name); }
    else if (strcmp(key, "version") == 0) { dst = e->version; cap = sizeof(e->version); }
    else if (strcmp(key, "source") == 0) { dst = e->source; cap = sizeof(e->source); }
    else if (strcmp(key, "path") == 0) { dst = e->path; cap = sizeof(e->path); }
    else if (strcmp(key, "git") == 0) { dst = e->git; cap = sizeof(e->git); }
    else if (strcmp(key, "rev") == 0) { dst = e->rev; cap = sizeof(e->rev); }
    else if (strcmp(key, "registry") == 0) { dst = e->registry; cap = sizeof(e->registry); }
    else if (strcmp(key, "checksum") == 0) { dst = e->checksum; cap = sizeof(e->checksum); }
    else if (strcmp(key, "signature") == 0) { dst = e->signature; cap = sizeof(e->signature); }
    else if (strcmp(key, "hash") == 0) { dst = e->hash; cap = sizeof(e->hash); }
    else if (strcmp(key, "interface") == 0) { dst = e->iface; cap = sizeof(e->iface); }
    else if (strcmp(key, "features") == 0) { dst = e->features; cap = sizeof(e->features); }
    if (dst != NULL && cap > 0) p_copy_str(dst, cap, val);
}

static bool lock_load_file(const char *path, LockData *out) {
    char *data = NULL;
    size_t len = 0;
    char *line;
    char *save = NULL;
    LockEntry *cur = NULL;
    memset(out, 0, sizeof(*out));
    if (!p_is_file(path)) return true;
    if (!p_read_file(path, &data, &len)) return false;
    if (len > PKG_MAX_MANIFEST_SIZE || memchr(data, '\0', len) != NULL) {
        free(data);
        return false;
    }
    line = strtok_r(data, "\n", &save);
    while (line != NULL) {
        char buf[1024];
        size_t ll = strlen(line);
        char key[64];
        char val[900];
        char *eq;
        if (ll >= sizeof(buf)) {
            free(data);
            lock_data_free(out);
            return false;
        }
        memcpy(buf, line, ll + 1u);
        strip_comment(buf);
        trim_ws(buf);
        if (buf[0] == '\0') {
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        if (strcmp(buf, "[[package]]") == 0) {
            if (out->count == out->cap) {
                size_t nc = out->cap == 0 ? 8 : out->cap * 2u;
                out->items = (LockEntry *)xrealloc_or_fatal(
                    out->items, nc * sizeof(LockEntry));
                out->cap = nc;
            }
            cur = &out->items[out->count++];
            memset(cur, 0, sizeof(*cur));
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        if (strcmp(buf, "version = 1") == 0 || strcmp(buf, "version = 2") == 0) {
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        eq = strchr(buf, '=');
        if (eq == NULL || cur == NULL) {
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        {
            size_t kl = (size_t)(eq - buf);
            while (kl > 0 && (buf[kl - 1] == ' ' || buf[kl - 1] == '\t')) kl--;
            if (kl == 0 || kl >= sizeof(key)) {
                line = strtok_r(NULL, "\n", &save);
                continue;
            }
            memcpy(key, buf, kl);
            key[kl] = '\0';
            {
                char *rv = eq + 1;
                while (*rv == ' ' || *rv == '\t') rv++;
                if (!parse_quoted(rv, val, sizeof(val))) {
                    line = strtok_r(NULL, "\n", &save);
                    continue;
                }
            }
            lock_entry_set(cur, key, val);
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
    return true;
}

static const LockEntry *lock_find(const LockData *l, const char *name) {
    size_t i;
    if (l == NULL) return NULL;
    for (i = 0; i < l->count; i++) {
        if (strcmp(l->items[i].name, name) == 0) return &l->items[i];
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Registry index and fetching                                         */
/* ------------------------------------------------------------------ */

typedef struct RegVersion {
    char version[64];
    char url[512];
    char sha256[65];
    char signature[513];
    bool yanked;
    PkgSemVer sem;
} RegVersion;

typedef struct RegIndex {
    RegVersion *items;
    size_t count;
    size_t cap;
} RegIndex;

static void reg_index_free(RegIndex *idx) {
    free(idx->items);
    memset(idx, 0, sizeof(*idx));
}

static int cmp_reg_version(const void *a, const void *b) {
    const RegVersion *x = (const RegVersion *)a;
    const RegVersion *y = (const RegVersion *)b;
    return pkg_semver_compare(&x->sem, &y->sem);
}

static bool valid_rel_url(const char *rel) {
    const char *p = rel;
    if (rel[0] == '\0') return false;
    if (rel[0] == '/') return false;
    if (strstr(rel, "://") != NULL) {
        return pkg_url_allowed(rel, true);
    }
    while (*p != '\0') {
        const char *slash = strchr(p, '/');
        size_t seg = slash != NULL ? (size_t)(slash - p) : strlen(p);
        if (seg == 0 || (seg == 2 && p[0] == '.' && p[1] == '.')) return false;
        if (slash == NULL) break;
        p = slash + 1;
    }
    return true;
}

static bool registry_url_join(const char *base, const char *rel, char *out,
                              size_t cap) {
    if (strstr(rel, "://") != NULL) {
        if (!pkg_url_allowed(rel, true)) return false;
        if (strlen(rel) >= cap) return false;
        snprintf(out, cap, "%s", rel);
        return true;
    }
    if (base[0] == '\0' || (!pkg_url_allowed(base, true))) return false;
    if (!valid_rel_url(rel)) return false;
    if (strncmp(base, "file://", 7) != 0) {
        if (strchr(base, '?') != NULL || strchr(base, '#') != NULL) return false;
    }
    {
        size_t bl = strlen(base);
        size_t rl = strlen(rel);
        bool slash = bl > 0 && base[bl - 1] == '/';
        size_t pos = 0;
        if (bl + (slash ? 0u : 1u) + rl + 1u > cap) return false;
        memcpy(out, base, bl);
        pos = bl;
        if (!slash) out[pos++] = '/';
        memcpy(out + pos, rel, rl);
        out[pos + rl] = '\0';
        return true;
    }
}

static char *url_hash_hex(const char *url) {
    Sha256 sh;
    uint8_t d[32];
    char *hex = (char *)xmalloc_or_fatal(65);
    sha256_init(&sh);
    sha256_update(&sh, url, strlen(url));
    sha256_final(&sh, d);
    sha256_hex(d, hex);
    return hex;
}

static char *registry_rel_cache_path(const char *cache_root,
                                     const char *registry_url,
                                     const char *kind, const char *rel) {
    char *uh = url_hash_hex(registry_url);
    char *rh = url_hash_hex(rel);
    size_t n = strlen(cache_root) + strlen("/registry/") + 16u + 1u +
               strlen(kind) + 1u + 64u + 1u;
    char *out = (char *)xmalloc_or_fatal(n);
    snprintf(out, n, "%s/registry/%.16s/%s/%s", cache_root, uh, kind, rh);
    free(uh);
    free(rh);
    return out;
}

static bool is_lower_hex_n(const char *s, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return s[n] == '\0';
}

static bool is_hex_str(const char *s, size_t want_len) {
    size_t i;
    if (strlen(s) != want_len) return false;
    for (i = 0; i < want_len; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

static bool registry_cache_sidecar_ok(const char *path) {
    char sidecar[4200];
    char *data = NULL;
    size_t len = 0;
    char *hash;
    bool ok = false;
    if (snprintf(sidecar, sizeof(sidecar), "%s.sha256", path) >=
        (int)sizeof(sidecar)) {
        return false;
    }
    if (!p_read_file(sidecar, &data, &len)) {
        return false;
    }
    trim_ws(data);
    hash = hash_file_hex(path);
    if (hash != NULL && strlen(data) == 64 && strcmp(hash, data) == 0) {
        ok = true;
    }
    free(hash);
    free(data);
    return ok;
}

static bool registry_write_sidecar(const char *path) {
    char sidecar[4200];
    char *hash;
    bool ok;
    if (snprintf(sidecar, sizeof(sidecar), "%s.sha256", path) >=
        (int)sizeof(sidecar)) {
        return false;
    }
    hash = hash_file_hex(path);
    if (hash == NULL) return false;
    ok = p_write_atomic(sidecar, hash, strlen(hash));
    free(hash);
    return ok;
}

static bool registry_get_file(const char *registry_url, const char *rel,
                              const char *cache_root, bool offline,
                              bool refresh, bool binary, char **out_path,
                              char *err, size_t err_cap) {
    char url[1024];
    char *cached;
    struct stat sb;
    if (!registry_url_join(registry_url, rel, url, sizeof(url))) {
        snprintf(err, err_cap, "invalid registry URL or relative path");
        return false;
    }
    cached = registry_rel_cache_path(cache_root, registry_url,
                                     binary ? "files" : "index", rel);
    if (stat(cached, &sb) == 0 && S_ISREG(sb.st_mode)) {
        if (!refresh && registry_cache_sidecar_ok(cached)) {
            *out_path = cached;
            return true;
        }
        if (offline) {
            (void)unlink(cached);
            {
                char sc[4200];
                if (snprintf(sc, sizeof(sc), "%s.sha256", cached) <
                    (int)sizeof(sc)) {
                    (void)unlink(sc);
                }
            }
            free(cached);
            snprintf(err, err_cap,
                     "registry file not cached offline or failed integrity: %s",
                     rel);
            return false;
        }
        /* Online refresh/recovery: refetch below; existing cache stays until
         * the replacement is atomically installed. */
    } else if (offline) {
        free(cached);
        snprintf(err, err_cap, "registry file not cached offline: %s", rel);
        return false;
    }
    {
        char *slash = strrchr(cached, '/');
        if (slash != NULL) {
            *slash = '\0';
            if (!p_mkdir_p(cached)) {
                free(cached);
                snprintf(err, err_cap, "cannot create registry cache directory");
                return false;
            }
            *slash = '/';
        }
    }
    if (!pkg_fetch_url(url, cached, err, err_cap)) {
        free(cached);
        return false;
    }
    {
        struct stat sb2;
        if (stat(cached, &sb2) != 0 || !S_ISREG(sb2.st_mode)) {
            (void)unlink(cached);
            free(cached);
            snprintf(err, err_cap, "registry fetch produced no file");
            return false;
        }
    }
    if (!registry_write_sidecar(cached)) {
        (void)unlink(cached);
        free(cached);
        snprintf(err, err_cap, "cannot write registry cache checksum");
        return false;
    }
    *out_path = cached;
    return true;
}

#define PKG_MAX_REG_VERSIONS 1024u

static bool registry_index_load(const char *registry_url, const char *pkg_name,
                                const char *cache_root, bool offline,
                                bool refresh, RegIndex *out, char *err,
                                size_t err_cap) {
    char rel[256];
    char *path = NULL;
    char *data = NULL;
    size_t len = 0;
    char *line;
    char *save = NULL;
    RegVersion *cur = NULL;
    bool seen_header = false;
    bool seen_schema = false;
    bool seen_name = false;
    unsigned cur_fields = 0;
    memset(out, 0, sizeof(*out));
    if (snprintf(rel, sizeof(rel), "index/%s.toml", pkg_name) >=
        (int)sizeof(rel)) {
        snprintf(err, err_cap, "registry package name too long");
        return false;
    }
    if (!registry_get_file(registry_url, rel, cache_root, offline, refresh,
                           false, &path, err, err_cap)) {
        return false;
    }
    if (!p_read_file(path, &data, &len) || len > PKG_MAX_MANIFEST_SIZE ||
        memchr(data, '\0', len) != NULL) {
        free(path);
        free(data);
        snprintf(err, err_cap, "invalid registry index for '%s'", pkg_name);
        return false;
    }
    free(path);
    line = strtok_r(data, "\n", &save);
    while (line != NULL) {
        char buf[1024];
        size_t ll = strlen(line);
        char *eq;
        char key[64];
        char val[900];
        size_t kl;
        if (ll >= sizeof(buf)) {
            free(data);
            reg_index_free(out);
            snprintf(err, err_cap, "registry index line too long");
            return false;
        }
        memcpy(buf, line, ll + 1u);
        strip_comment(buf);
        trim_ws(buf);
        if (buf[0] == '\0') {
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        if (strcmp(buf, "[[version]]") == 0) {
            if (out->count >= PKG_MAX_REG_VERSIONS) {
                free(data);
                reg_index_free(out);
                snprintf(err, err_cap, "too many registry versions for '%s'",
                         pkg_name);
                return false;
            }
            if (out->count == out->cap) {
                size_t nc = out->cap == 0 ? 8 : out->cap * 2u;
                out->items = (RegVersion *)xrealloc_or_fatal(
                    out->items, nc * sizeof(RegVersion));
                out->cap = nc;
            }
            cur = &out->items[out->count++];
            memset(cur, 0, sizeof(*cur));
            seen_header = true;
            cur_fields = 0;
            line = strtok_r(NULL, "\n", &save);
            continue;
        }
        if (buf[0] == '[') {
            free(data);
            reg_index_free(out);
            snprintf(err, err_cap, "malformed registry index table for '%s'",
                     pkg_name);
            return false;
        }
        eq = strchr(buf, '=');
        if (eq == NULL) {
            free(data);
            reg_index_free(out);
            snprintf(err, err_cap, "malformed registry index line for '%s'",
                     pkg_name);
            return false;
        }
        kl = (size_t)(eq - buf);
        while (kl > 0 && (buf[kl - 1] == ' ' || buf[kl - 1] == '\t')) kl--;
        if (kl == 0 || kl >= sizeof(key)) {
            free(data);
            reg_index_free(out);
            snprintf(err, err_cap, "invalid registry index key for '%s'",
                     pkg_name);
            return false;
        }
        memcpy(key, buf, kl);
        key[kl] = '\0';
        snprintf(val, sizeof(val), "%s", eq + 1);
        trim_ws(val);
        if (cur == NULL) {
            if (strcmp(key, "schema") == 0) {
                if (seen_schema || strcmp(val, "1") != 0) {
                    free(data);
                    reg_index_free(out);
                    snprintf(err, err_cap,
                             "unsupported registry index schema for '%s'",
                             pkg_name);
                    return false;
                }
                seen_schema = true;
            } else if (strcmp(key, "name") == 0) {
                char nm[64];
                if (seen_name || !parse_quoted(val, nm, sizeof(nm)) ||
                    !valid_pkg_name(nm) || strcmp(nm, pkg_name) != 0) {
                    free(data);
                    reg_index_free(out);
                    snprintf(err, err_cap,
                             "registry index package name mismatch for '%s'",
                             pkg_name);
                    return false;
                }
                seen_name = true;
            } else {
                free(data);
                reg_index_free(out);
                snprintf(err, err_cap, "unknown registry index field '%s'",
                         key);
                return false;
            }
        } else {
            unsigned bit = 0;
            if (strcmp(key, "version") == 0) bit = 1u;
            else if (strcmp(key, "url") == 0) bit = 2u;
            else if (strcmp(key, "sha256") == 0) bit = 4u;
            else if (strcmp(key, "signature") == 0) bit = 8u;
            else if (strcmp(key, "yanked") == 0) bit = 16u;
            else {
                free(data);
                reg_index_free(out);
                snprintf(err, err_cap,
                         "unknown registry version field '%s'", key);
                return false;
            }
            if (cur_fields & bit) {
                free(data);
                reg_index_free(out);
                snprintf(err, err_cap,
                         "duplicate registry version field '%s'", key);
                return false;
            }
            cur_fields |= bit;
            if (bit == 16u) {
                if (strcmp(val, "true") == 0) {
                    cur->yanked = true;
                } else if (strcmp(val, "false") == 0) {
                    cur->yanked = false;
                } else {
                    free(data);
                    reg_index_free(out);
                    snprintf(err, err_cap, "invalid yanked flag in registry index");
                    return false;
                }
            } else {
                char tmp[900];
                if (!parse_quoted(val, tmp, sizeof(tmp))) {
                    free(data);
                    reg_index_free(out);
                    snprintf(err, err_cap,
                             "registry version field '%s' must be a string",
                             key);
                    return false;
                }
                if (bit == 1u) p_copy_str(cur->version, sizeof(cur->version), tmp);
                else if (bit == 2u) p_copy_str(cur->url, sizeof(cur->url), tmp);
                else if (bit == 4u) p_copy_str(cur->sha256, sizeof(cur->sha256), tmp);
                else p_copy_str(cur->signature, sizeof(cur->signature), tmp);
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
    if (!seen_header || out->count == 0) {
        reg_index_free(out);
        snprintf(err, err_cap, "registry index for '%s' has no versions", pkg_name);
        return false;
    }
    {
        size_t i, j;
        for (i = 0; i < out->count; i++) {
            RegVersion *v = &out->items[i];
            if (!pkg_semver_parse(v->version, &v->sem) ||
                v->url[0] == '\0' || !valid_rel_url(v->url) ||
                !is_lower_hex_n(v->sha256, 64) ||
                (v->signature[0] != '\0' && !is_hex_str(v->signature, 128))) {
                reg_index_free(out);
                snprintf(err, err_cap, "invalid registry index entry for '%s'", pkg_name);
                return false;
            }
            for (j = 0; j < i; j++) {
                if (strcmp(out->items[j].version, v->version) == 0) {
                    reg_index_free(out);
                    snprintf(err, err_cap, "duplicate version in registry index");
                    return false;
                }
            }
        }
        if (out->count > 1) {
            qsort(out->items, out->count, sizeof(RegVersion), cmp_reg_version);
        }
    }
    return true;
}

static const RegVersion *registry_pick(const RegIndex *idx,
                                       const char *constraint, char *err,
                                       size_t err_cap) {
    size_t i = idx->count;
    while (i > 0) {
        const RegVersion *v = &idx->items[i - 1];
        bool syn = false;
        i--;
        if (v->yanked) continue;
        if (pkg_semver_satisfies(&v->sem, constraint, &syn) && !syn) {
            return v;
        }
    }
    snprintf(err, err_cap, "no registry version satisfies '%s'", constraint);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Resolver                                                            */
/* ------------------------------------------------------------------ */

typedef struct RegConstraint {
    char name[64];
    char registry[512];
    char constraint[256];
} RegConstraint;

typedef struct RegPick {
    char name[64];
    char version[64];
} RegPick;

typedef struct ResDep {
    char name[64];
    char version[64];
    char source[16];      /* path | git | registry */
    char path[512];       /* path as written or git/registry URL */
    char canon[1024];     /* resolved source directory */
    char hash[65];
    char iface[65];
    char layout[65];
    char features[256];
    char commit[80];
    char checksum[65];
    char signature[513];
    char version_req[128];
    char entry[1024];
    char direct_deps[PKG_MAX_DEPS][64];
    size_t ndirect_deps;
} ResDep;

typedef struct Resolver {
    ResDep *items;
    size_t count;
    size_t cap;
    const char *vendor_root;
    const char *cache_root;
    const char *root_dir;
    const char *iface_cache_dir;
    bool offline;
    bool refresh;
    const Manifest *root_manifest;
    const LockData *lock;
    char registry_key_path[4096];
    bool have_registry_key;
    RegConstraint constraints[PKG_MAX_DEPS * 4];
    size_t nconstraints;
    RegPick picks[PKG_MAX_DEPS * 4];
    size_t npicks;
    bool retry;
    bool saw_change;
    char retry_name[64];
    char retry_registry[512];
    char retry_constraint[256];
} Resolver;

static ResDep *res_find(Resolver *r, const char *name) {
    size_t i;
    for (i = 0; i < r->count; i++) {
        if (strcmp(r->items[i].name, name) == 0) return &r->items[i];
    }
    return NULL;
}

static const RegPick *pick_find(const Resolver *r, const char *name) {
    size_t i;
    for (i = 0; i < r->npicks; i++) {
        if (strcmp(r->picks[i].name, name) == 0) return &r->picks[i];
    }
    return NULL;
}

static void pick_set(Resolver *r, const char *name, const char *version) {
    size_t i;
    for (i = 0; i < r->npicks; i++) {
        if (strcmp(r->picks[i].name, name) == 0) {
            if (strcmp(r->picks[i].version, version) != 0) r->saw_change = true;
            snprintf(r->picks[i].version, sizeof(r->picks[i].version), "%s",
                     version);
            return;
        }
    }
    if (r->npicks < sizeof(r->picks) / sizeof(r->picks[0])) {
        snprintf(r->picks[r->npicks].name, 64, "%s", name);
        snprintf(r->picks[r->npicks].version, 64, "%s", version);
        r->npicks++;
        r->saw_change = true;
    }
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

static void resdep_manifest_entry(const Manifest *dm, const char *canon,
                                  char *out, size_t cap) {
    char *cand = NULL;
    out[0] = '\0';
    if (dm->entry[0] != '\0') {
        cand = p_join(canon, dm->entry);
        if (p_is_file(cand)) {
            snprintf(out, cap, "%s", cand);
            free(cand);
            return;
        }
        free(cand);
    }
    cand = p_join(canon, "src/main.agr");
    if (p_is_file(cand)) {
        snprintf(out, cap, "%s", cand);
        free(cand);
        return;
    }
    free(cand);
    cand = p_join(canon, "main.agr");
    if (p_is_file(cand)) {
        snprintf(out, cap, "%s", cand);
        free(cand);
        return;
    }
    free(cand);
}

static bool res_fill_interface(Resolver *r, ResDep *rd, const char *name,
                               const char *version, const char *canon,
                               PkgErr *err) {
    char *text = NULL;
    char *ihash = NULL;
    char *layout = NULL;
    char *shash = NULL;
    char desc_err[256] = "";
    if (!pkg_interface_describe(canon, name, version, r->iface_cache_dir,
                                r->iface_cache_dir != NULL, &text, &ihash,
                                &layout, &shash, desc_err, sizeof(desc_err))) {
        pkg_err(err, "E0346", "cannot compute interface for '%s': %s", name,
                desc_err);
        return false;
    }
    snprintf(rd->iface, sizeof(rd->iface), "%s", ihash);
    snprintf(rd->layout, sizeof(rd->layout), "%s", layout);
    snprintf(rd->hash, sizeof(rd->hash), "%s", shash);
    if (r->iface_cache_dir != NULL) {
        char dir[4096];
        char path[4096];
        if (snprintf(dir, sizeof(dir), "%s/interfaces", r->iface_cache_dir) <
                (int)sizeof(dir) && p_mkdir_p(dir) &&
            snprintf(path, sizeof(path), "%s/%s.iface", dir, ihash) <
                (int)sizeof(path)) {
            p_write_file_if_changed(path, text, strlen(text));
        }
    }
    free(text);
    free(ihash);
    free(layout);
    free(shash);
    return true;
}

/* Add each comma-separated requirement of `extra` that `list` does not already
 * contain; false if the result does not fit. */
static bool constraint_merge(char *list, size_t cap, const char *extra) {
    const char *p = extra;
    while (*p != '\0') {
        char item[256];
        size_t len = strcspn(p, ",");
        const char *next = p[len] == ',' ? p + len + 1u : p + len;
        const char *q = list;
        bool found = false;
        while (len > 0 && (*p == ' ' || *p == '\t')) {
            p++;
            len--;
        }
        while (len > 0 && (p[len - 1u] == ' ' || p[len - 1u] == '\t')) {
            len--;
        }
        if (len >= sizeof(item)) {
            return false;
        }
        memcpy(item, p, len);
        item[len] = '\0';
        p = next;
        while (len > 0 && !found && *q != '\0') {
            size_t n = strcspn(q, ",");
            found = n == len && memcmp(q, item, len) == 0;
            q += n;
            q += strspn(q, ", ");
        }
        if (len > 0 && !found &&
            ((list[0] != '\0' && !text_append(list, cap, ", ")) ||
             !text_append(list, cap, item))) {
            return false;
        }
    }
    return true;
}

/* Record a dependent's requirement. Each registry package has one entry that
 * holds every distinct requirement seen so far. */
static bool res_note_constraint(Resolver *r, const char *name,
                                const char *registry, const char *constraint,
                                PkgErr *err) {
    size_t i;
    for (i = 0; i < r->nconstraints; i++) {
        if (strcmp(r->constraints[i].name, name) == 0) {
            if (strcmp(r->constraints[i].registry, registry) != 0) {
                pkg_err(err, "E0346",
                        "dependency name '%s' conflicts between registries",
                        name);
                return false;
            }
            break;
        }
    }
    if (i == r->nconstraints) {
        if (i == sizeof(r->constraints) / sizeof(r->constraints[0])) {
            pkg_err(err, "E0346", "too many registry dependencies");
            return false;
        }
        snprintf(r->constraints[i].name, 64, "%s", name);
        snprintf(r->constraints[i].registry, 512, "%s", registry);
        r->constraints[i].constraint[0] = '\0';
        r->nconstraints++;
    }
    if (!constraint_merge(r->constraints[i].constraint,
                          sizeof(r->constraints[i].constraint),
                          constraint[0] != '\0' ? constraint : "*")) {
        pkg_err(err, "E0346", "version constraints too long for '%s'", name);
        return false;
    }
    return true;
}

static bool res_resolve_spec(Resolver *r, const Manifest *owner,
                             const DepSpec *spec, char stack[][1024],
                             size_t depth, PkgErr *err) {
    char *canon = NULL;
    Manifest dm;
    ResDep *existing;
    size_t i;
    char entry_path[1024];
    char constraint[256];
    if (depth >= 32) {
        pkg_err(err, "E0346", "dependency nesting exceeded or cyclic");
        return false;
    }
    existing = res_find(r, spec->name);
    if (existing != NULL) {
        const char *kind = spec->kind == DEP_SRC_PATH ? "path" :
                           spec->kind == DEP_SRC_GIT ? "git" : "registry";
        if (strcmp(existing->source, kind) != 0) {
            pkg_err(err, "E0346",
                    "dependency name '%s' conflicts between sources", spec->name);
            return false;
        }
        if (spec->kind == DEP_SRC_GIT) {
            if (strcmp(existing->path, spec->path) != 0) {
                pkg_err(err, "E0346",
                        "dependency name '%s' conflicts between git sources",
                        spec->name);
                return false;
            }
        } else if (spec->kind == DEP_SRC_REGISTRY) {
            if (strcmp(existing->path, spec->path) != 0) {
                pkg_err(err, "E0346",
                        "dependency name '%s' conflicts between registries",
                        spec->name);
                return false;
            }
        } else {
            char *j = p_join(owner->dir, spec->path);
            char *cand = p_canon_dir(j);
            free(j);
            if (cand != NULL && strcmp(cand, existing->canon) != 0) {
                pkg_err(err, "E0346",
                        "dependency name '%s' conflicts: '%s' vs '%s'",
                        spec->name, existing->path, spec->path);
                free(cand);
                return false;
            }
            free(cand);
        }
        {
            const char *ecanon = existing->canon;
            for (i = 0; i < depth; i++) {
                if (stack[i][0] != '\0' && strcmp(stack[i], ecanon) == 0) {
                    pkg_err(err, "E0346",
                            "cyclic dependency involving '%s'", spec->name);
                    return false;
                }
            }
        }
        if (spec->kind == DEP_SRC_REGISTRY) {
            snprintf(constraint, sizeof(constraint), "%s",
                     spec->version[0] != '\0' ? spec->version : "*");
            if (!res_note_constraint(r, spec->name, spec->path, constraint, err)) {
                return false;
            }
            {
                PkgSemVer v, c;
                bool syn = false;
                if (pkg_semver_parse(existing->version, &v)) {
                    const RegConstraint *last = NULL;
                    for (i = r->nconstraints; i > 0; i--) {
                        if (strcmp(r->constraints[i - 1].name, spec->name) == 0 &&
                            strcmp(r->constraints[i - 1].registry, spec->path) == 0) {
                            last = &r->constraints[i - 1];
                            break;
                        }
                    }
                    if (last != NULL && !pkg_semver_satisfies(&v, last->constraint, &syn)) {
                        (void)c;
                        if (r->offline) {
                            pkg_err(err, "E0346", "version conflict for '%s': locked %s does not satisfy '%s'",
                                    spec->name, existing->version,
                                    last->constraint);
                            return false;
                        }
                        r->retry = true;
                        snprintf(r->retry_name, sizeof(r->retry_name), "%s",
                                 spec->name);
                        snprintf(r->retry_registry, sizeof(r->retry_registry),
                                 "%s", spec->path);
                        snprintf(r->retry_constraint,
                                 sizeof(r->retry_constraint), "%s",
                                 last->constraint);
                        return false;
                    }
                }
            }
        } else if (spec->version[0] != '\0') {
            PkgSemVer v;
            bool syn = false;
            if (!pkg_semver_parse(existing->version, &v) ||
                !pkg_semver_satisfies(&v, spec->version, &syn) || syn) {
                pkg_err(err, "E0346",
                        "dependency '%s' version %s does not satisfy '%s'",
                        spec->name, existing->version, spec->version);
                return false;
            }
        }
        return true;
    }
    if (spec->kind == DEP_SRC_PATH) {
        char *joined = p_join(owner->dir, spec->path);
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
    } else if (spec->kind == DEP_SRC_GIT) {
        const LockEntry *le = lock_find(r->lock, spec->name);
        char *dir = NULL;
        char *commit = NULL;
        char ge[512];
        if (r->offline && r->vendor_root != NULL) {
            char *vp = p_join(r->vendor_root, spec->name);
            if (p_is_dir(vp)) {
                canon = p_canon_dir(vp);
                free(vp);
                if (canon != NULL && le != NULL) {
                    char *vh = hash_tree(canon);
                    if (vh == NULL || strcmp(vh, le->hash) != 0) {
                        free(vh);
                        pkg_err(err, "E0346",
                                "vendored dependency '%s' failed hash verification",
                                spec->name);
                        free(canon);
                        return false;
                    }
                    free(vh);
                }
                if (le != NULL) {
                    if (strcmp(le->source, "git") != 0 ||
                        strcmp(le->git, spec->path) != 0) {
                        pkg_err(err, "E0346",
                                "lang.lock source for '%s' differs from manifest",
                                spec->name);
                        free(canon);
                        return false;
                    }
                    entry_path[0] = '\0';
                    {
                        ResDep *rd;
                        char direct[PKG_MAX_DEPS][64];
                        size_t ndirect = 0;
                        Manifest vdm;
                        PkgErr derr;
                        memset(&derr, 0, sizeof(derr));
                        if (!parse_manifest(canon, &vdm, &derr)) {
                            pkg_err(err, "E0346", "invalid vendored manifest for '%s'",
                                    spec->name);
                            free(canon);
                            return false;
                        }
                        if (r->count == r->cap) {
                            size_t nc = r->cap == 0 ? 8 : r->cap * 2u;
                            r->items = (ResDep *)xrealloc_or_fatal(
                                r->items, nc * sizeof(ResDep));
                            r->cap = nc;
                        }
                        rd = &r->items[r->count++];
                        memset(rd, 0, sizeof(*rd));
                        snprintf(rd->name, sizeof(rd->name), "%s", spec->name);
                        snprintf(rd->version, sizeof(rd->version), "%s", vdm.version);
                        snprintf(rd->source, sizeof(rd->source), "git");
                        snprintf(rd->path, sizeof(rd->path), "%s", spec->path);
                        snprintf(rd->canon, sizeof(rd->canon), "%s", canon);
                        snprintf(rd->features, sizeof(rd->features), "%s", spec->features);
                        p_copy_str(rd->commit, sizeof(rd->commit), le->rev);
                        rd->ndirect_deps = ndirect;
                        for (i = 0; i < vdm.ndeps && i < PKG_MAX_DEPS; i++) {
                            snprintf(rd->direct_deps[i], 64, "%s", vdm.deps[i].name);
                            rd->ndirect_deps = i + 1;
                        }
                        if (!res_fill_interface(r, rd, rd->name, rd->version,
                                                canon, err)) {
                            manifest_free(&vdm);
                            free(canon);
                            return false;
                        }
                        if (spec->version[0] != '\0') {
                            PkgSemVer v;
                            bool syn = false;
                            if (!pkg_semver_parse(rd->version, &v) ||
                                !pkg_semver_satisfies(&v, spec->version, &syn) || syn) {
                                pkg_err(err, "E0346",
                                        "dependency '%s' version %s does not satisfy '%s'",
                                        spec->name, rd->version, spec->version);
                                manifest_free(&vdm);
                                free(canon);
                                return false;
                            }
                        }
                        snprintf(stack[depth], 1024, "%s", canon);
                        for (i = 0; i < vdm.ndeps; i++) {
                            if (!res_resolve_spec(r, &vdm, &vdm.deps[i], stack,
                                                  depth + 1, err)) {
                                manifest_free(&vdm);
                                free(canon);
                                return false;
                            }
                        }
                        (void)direct;
                        manifest_free(&vdm);
                        free(canon);
                        return true;
                    }
                }
            } else {
                free(vp);
            }
        }
        if (r->offline && le != NULL && strcmp(le->source, "git") == 0 &&
            strcmp(le->git, spec->path) == 0) {
            if (!pkg_git_materialize(spec->path, le->rev, true, r->cache_root,
                                     &dir, &commit, ge, sizeof(ge))) {
                pkg_err(err, "E0346", "git dependency '%s': %s", spec->name, ge);
                return false;
            }
            canon = p_canon_dir(dir);
            free(dir);
            if (canon == NULL) {
                free(commit);
                pkg_err(err, "E0346", "git dependency '%s' checkout missing",
                        spec->name);
                return false;
            }
        } else if (r->offline) {
            pkg_err(err, "E0346",
                    "git dependency '%s' is not available offline (no vendor tree or lang.lock)",
                    spec->name);
            return false;
        } else {
            if (!pkg_git_materialize(spec->path, spec->rev, false,
                                     r->cache_root, &dir, &commit, ge,
                                     sizeof(ge))) {
                pkg_err(err, "E0346", "git dependency '%s': %s", spec->name, ge);
                return false;
            }
            canon = p_canon_dir(dir);
            free(dir);
            if (canon == NULL) {
                free(commit);
                pkg_err(err, "E0346", "git dependency '%s' checkout missing",
                        spec->name);
                return false;
            }
        }
        if (!parse_manifest(canon, &dm, err)) {
            free(canon);
            free(commit);
            return false;
        }
        if (le != NULL && strcmp(le->source, "git") == 0 &&
            strcmp(le->git, spec->path) == 0 &&
            strcmp(le->rev, commit != NULL ? commit : "") != 0) {
            pkg_err(err, "E0346",
                    "git dependency '%s' resolves to %s but lang.lock pins %s",
                    spec->name, commit != NULL ? commit : "?", le->rev);
            manifest_free(&dm);
            free(canon);
            free(commit);
            return false;
        }
        if (spec->version[0] != '\0') {
            PkgSemVer v;
            bool syn = false;
            if (!pkg_semver_parse(dm.version, &v) ||
                !pkg_semver_satisfies(&v, spec->version, &syn) || syn) {
                pkg_err(err, "E0346",
                        "dependency '%s' version %s does not satisfy '%s'",
                        spec->name, dm.version, spec->version);
                manifest_free(&dm);
                free(canon);
                free(commit);
                return false;
            }
        }
        entry_path[0] = '\0';
        resdep_manifest_entry(&dm, canon, entry_path, sizeof(entry_path));
        for (i = 0; i < depth; i++) {
            if (strcmp(stack[i], canon) == 0) {
                pkg_err(err, "E0346", "cyclic dependency involving '%s'",
                        spec->name);
                manifest_free(&dm);
                free(canon);
                free(commit);
                return false;
            }
        }
        if (r->count == r->cap) {
            size_t nc = r->cap == 0 ? 8 : r->cap * 2u;
            r->items = (ResDep *)xrealloc_or_fatal(r->items, nc * sizeof(ResDep));
            r->cap = nc;
        }
        {
            ResDep *rd = &r->items[r->count++];
            memset(rd, 0, sizeof(*rd));
            snprintf(rd->name, sizeof(rd->name), "%s", spec->name);
            snprintf(rd->version, sizeof(rd->version), "%s", dm.version);
            snprintf(rd->source, sizeof(rd->source), "git");
            snprintf(rd->path, sizeof(rd->path), "%s", spec->path);
            snprintf(rd->canon, sizeof(rd->canon), "%s", canon);
            snprintf(rd->features, sizeof(rd->features), "%s", spec->features);
            snprintf(rd->commit, sizeof(rd->commit), "%s",
                     commit != NULL ? commit : "");
            snprintf(rd->entry, sizeof(rd->entry), "%s", entry_path);
            for (i = 0; i < dm.ndeps && i < PKG_MAX_DEPS; i++) {
                snprintf(rd->direct_deps[i], 64, "%s", dm.deps[i].name);
                rd->ndirect_deps = i + 1;
            }
            if (!res_fill_interface(r, rd, rd->name, rd->version, canon, err)) {
                manifest_free(&dm);
                free(canon);
                free(commit);
                return false;
            }
            snprintf(stack[depth], 1024, "%s", canon);
            for (i = 0; i < dm.ndeps; i++) {
                if (!res_resolve_spec(r, &dm, &dm.deps[i], stack, depth + 1, err)) {
                    manifest_free(&dm);
                    free(canon);
                    free(commit);
                    return false;
                }
            }
        }
        manifest_free(&dm);
        free(canon);
        free(commit);
        return true;
    } else {
        /* Registry source. */
        const LockEntry *le = lock_find(r->lock, spec->name);
        RegIndex idx;
        const RegVersion *ver = NULL;
        const RegPick *forced;
        char constraint_buf[256];
        char ge[512];
        char *archive_path = NULL;
        char *src_dir = NULL;
        snprintf(constraint_buf, sizeof(constraint_buf), "%s",
                 spec->version[0] != '\0' ? spec->version : "*");
        if (!res_note_constraint(r, spec->name, spec->path, constraint_buf, err)) {
            return false;
        }
        if (r->offline) {
            if (le == NULL || strcmp(le->source, "registry") != 0 ||
                strcmp(le->registry, spec->path) != 0) {
                pkg_err(err, "E0346",
                        "registry dependency '%s' is not available offline (no matching lang.lock entry)",
                        spec->name);
                return false;
            }
            if (r->vendor_root != NULL) {
                char *vp = p_join(r->vendor_root, spec->name);
                if (p_is_dir(vp)) {
                    canon = p_canon_dir(vp);
                    free(vp);
                    if (canon != NULL) {
                        char *vh = hash_tree(canon);
                        if (vh == NULL || strcmp(vh, le->hash) != 0) {
                            free(vh);
                            pkg_err(err, "E0346",
                                    "vendored dependency '%s' failed hash verification",
                                    spec->name);
                            free(canon);
                            return false;
                        }
                        free(vh);
                    }
                } else {
                    free(vp);
                }
            }
            if (canon == NULL) {
                char *uh = url_hash_hex(spec->path);
                size_t n = strlen(r->cache_root) + 64u + strlen(spec->name) +
                           strlen(le->version) + 64u;
                src_dir = (char *)xmalloc_or_fatal(n);
                snprintf(src_dir, n, "%s/registry/%.16s/src/%s-%s-%.16s",
                         r->cache_root, uh, spec->name, le->version,
                         le->checksum);
                free(uh);
                canon = p_canon_dir(src_dir);
                if (canon == NULL) {
                    pkg_err(err, "E0346",
                            "registry source for '%s' is not cached offline",
                            spec->name);
                    free(src_dir);
                    return false;
                }
                free(src_dir);
            }
            {
                char *vh = hash_tree(canon);
                if (vh == NULL || strcmp(vh, le->hash) != 0) {
                    free(vh);
                    pkg_err(err, "E0346",
                            "registry source for '%s' failed hash verification",
                            spec->name);
                    free(canon);
                    return false;
                }
                free(vh);
            }
            if (!parse_manifest(canon, &dm, err)) {
                free(canon);
                return false;
            }
            if (strcmp(dm.version, le->version) != 0) {
                pkg_err(err, "E0346",
                        "registry dependency '%s' version %s differs from lang.lock %s",
                        spec->name, dm.version, le->version);
                manifest_free(&dm);
                free(canon);
                return false;
            }
            if (spec->version[0] != '\0') {
                PkgSemVer v;
                bool syn = false;
                if (!pkg_semver_parse(dm.version, &v) ||
                    !pkg_semver_satisfies(&v, spec->version, &syn) || syn) {
                    pkg_err(err, "E0346",
                            "dependency '%s' version %s does not satisfy '%s'",
                            spec->name, dm.version, spec->version);
                    manifest_free(&dm);
                    free(canon);
                    return false;
                }
            }
            entry_path[0] = '\0';
            resdep_manifest_entry(&dm, canon, entry_path, sizeof(entry_path));
            if (r->count == r->cap) {
                size_t nc = r->cap == 0 ? 8 : r->cap * 2u;
                r->items = (ResDep *)xrealloc_or_fatal(r->items,
                                                       nc * sizeof(ResDep));
                r->cap = nc;
            }
            {
                ResDep *rd = &r->items[r->count++];
                memset(rd, 0, sizeof(*rd));
                snprintf(rd->name, sizeof(rd->name), "%s", spec->name);
                snprintf(rd->version, sizeof(rd->version), "%s", dm.version);
                snprintf(rd->source, sizeof(rd->source), "registry");
                snprintf(rd->path, sizeof(rd->path), "%s", spec->path);
                snprintf(rd->canon, sizeof(rd->canon), "%s", canon);
                snprintf(rd->features, sizeof(rd->features), "%s", spec->features);
                snprintf(rd->checksum, sizeof(rd->checksum), "%s", le->checksum);
                snprintf(rd->signature, sizeof(rd->signature), "%s", le->signature);
                snprintf(rd->entry, sizeof(rd->entry), "%s", entry_path);
                for (i = 0; i < dm.ndeps && i < PKG_MAX_DEPS; i++) {
                    snprintf(rd->direct_deps[i], 64, "%s", dm.deps[i].name);
                    rd->ndirect_deps = i + 1;
                }
                if (!res_fill_interface(r, rd, rd->name, rd->version, canon, err)) {
                    manifest_free(&dm);
                    free(canon);
                    return false;
                }
                snprintf(stack[depth], 1024, "%s", canon);
                for (i = 0; i < dm.ndeps; i++) {
                    if (!res_resolve_spec(r, &dm, &dm.deps[i], stack, depth + 1,
                                          err)) {
                        manifest_free(&dm);
                        free(canon);
                        return false;
                    }
                }
            }
            manifest_free(&dm);
            free(canon);
            return true;
        }
        /* Online registry resolution from cached/fetched index. */
        if (!registry_index_load(spec->path, spec->name, r->cache_root, false,
                                 r->refresh, &idx, ge, sizeof(ge))) {
            pkg_err(err, "E0346", "dependency '%s': %s", spec->name, ge);
            return false;
        }
        forced = pick_find(r, spec->name);
        if (forced != NULL) {
            size_t k;
            ver = NULL;
            for (k = 0; k < idx.count; k++) {
                bool syn = false;
                if (strcmp(idx.items[k].version, forced->version) == 0) {
                    if (!pkg_semver_satisfies(&idx.items[k].sem, constraint_buf, &syn) ||
                        syn) {
                        r->retry = true;
                        snprintf(r->retry_name, sizeof(r->retry_name), "%s",
                                 spec->name);
                        snprintf(r->retry_registry, sizeof(r->retry_registry),
                                 "%s", spec->path);
                        snprintf(r->retry_constraint,
                                 sizeof(r->retry_constraint), "%s",
                                 constraint_buf);
                        reg_index_free(&idx);
                        return false;
                    }
                    ver = &idx.items[k];
                    break;
                }
            }
            if (ver == NULL) {
                r->retry = true;
                snprintf(r->retry_name, sizeof(r->retry_name), "%s",
                         spec->name);
                snprintf(r->retry_registry, sizeof(r->retry_registry), "%s",
                         spec->path);
                snprintf(r->retry_constraint, sizeof(r->retry_constraint),
                         "%s", constraint_buf);
                reg_index_free(&idx);
                return false;
            }
        } else {
            ver = registry_pick(&idx, constraint_buf, ge, sizeof(ge));
            if (ver == NULL) {
                reg_index_free(&idx);
                pkg_err(err, "E0346", "dependency '%s': %s", spec->name, ge);
                return false;
            }
            pick_set(r, spec->name, ver->version);
        }
        {
            char archive_url[1024];
            char *uh = url_hash_hex(spec->path);
            size_t n = strlen(r->cache_root) + 64u + strlen(spec->name) +
                       strlen(ver->version) + 16u;
            archive_path = (char *)xmalloc_or_fatal(n);
            snprintf(archive_path, n, "%s/registry/%.16s/download/%s-%s.archive",
                     r->cache_root, uh, spec->name, ver->version);
            free(uh);
            {
                char *slash = strrchr(archive_path, '/');
                if (slash != NULL) {
                    *slash = '\0';
                    (void)p_mkdir_p(archive_path);
                    *slash = '/';
                }
            }
            {
                char *existing_hash = hash_file_hex(archive_path);
                bool match = existing_hash != NULL &&
                             strcmp(existing_hash, ver->sha256) == 0;
                free(existing_hash);
                if (!match) {
                    if (!registry_url_join(spec->path, ver->url, archive_url,
                                           sizeof(archive_url))) {
                        pkg_err(err, "E0346", "invalid registry archive URL");
                        free(archive_path);
                        reg_index_free(&idx);
                        return false;
                    }
                    if (!pkg_fetch_url(archive_url, archive_path, ge, sizeof(ge))) {
                        pkg_err(err, "E0346", "dependency '%s': %s", spec->name, ge);
                        free(archive_path);
                        reg_index_free(&idx);
                        return false;
                    }
                    existing_hash = hash_file_hex(archive_path);
                    if (existing_hash == NULL ||
                        strcmp(existing_hash, ver->sha256) != 0) {
                        pkg_err(err, "E0346",
                                "checksum mismatch for '%s' %s",
                                spec->name, ver->version);
                        free(existing_hash);
                        unlink(archive_path);
                        free(archive_path);
                        reg_index_free(&idx);
                        return false;
                    }
                    free(existing_hash);
                }
            }
            if (r->have_registry_key) {
                if (ver->signature[0] == '\0') {
                    pkg_err(err, "E0346",
                            "missing signature for '%s' %s (registry_key configured)",
                            spec->name, ver->version);
                    free(archive_path);
                    reg_index_free(&idx);
                    return false;
                }
                if (!pkg_verify_signature(archive_path, ver->signature,
                                          r->registry_key_path, ge, sizeof(ge))) {
                    pkg_err(err, "E0346",
                            "signature verification failed for '%s' %s: %s",
                            spec->name, ver->version, ge);
                    free(archive_path);
                    reg_index_free(&idx);
                    return false;
                }
            }
            {
                char *uh2 = url_hash_hex(spec->path);
                size_t n2 = strlen(r->cache_root) + 64u + strlen(spec->name) +
                            strlen(ver->version) + 16u;
                src_dir = (char *)xmalloc_or_fatal(n2);
                snprintf(src_dir, n2, "%s/registry/%.16s/src/%s-%s-%.16s",
                         r->cache_root, uh2, spec->name, ver->version,
                         ver->sha256);
                free(uh2);
                if (!p_is_dir(src_dir)) {
                    char ext[4200];
                    char *root = NULL;
                    char *slash;
                    snprintf(ext, sizeof(ext), "%s.extract.%ld", src_dir,
                             (long)getpid());
                    if (!pkg_extract_archive(archive_path, ext, &root, ge,
                                             sizeof(ge))) {
                        pkg_err(err, "E0346", "archive extraction failed for '%s': %s",
                                spec->name, ge);
                        free(src_dir);
                        free(archive_path);
                        reg_index_free(&idx);
                        return false;
                    }
                    slash = strrchr(src_dir, '/');
                    if (slash != NULL) {
                        *slash = '\0';
                        (void)p_mkdir_p(src_dir);
                        *slash = '/';
                    }
                    if (rename(root, src_dir) != 0) {
                        pkg_err(err, "E0346", "cannot install extracted package '%s'",
                                spec->name);
                        free(root);
                        free(src_dir);
                        free(archive_path);
                        reg_index_free(&idx);
                        return false;
                    }
                    free(root);
                    (void)rmdir(ext);
                }
                canon = p_canon_dir(src_dir);
                free(src_dir);
                if (canon == NULL) {
                    pkg_err(err, "E0346", "extracted package '%s' missing",
                            spec->name);
                    free(archive_path);
                    reg_index_free(&idx);
                    return false;
                }
            }
            free(archive_path);
        }
        if (!parse_manifest(canon, &dm, err)) {
            free(canon);
            reg_index_free(&idx);
            return false;
        }
        if (strcmp(dm.version, ver->version) != 0) {
            pkg_err(err, "E0346",
                    "registry package '%s' manifest version %s does not match index %s",
                    spec->name, dm.version, ver->version);
            manifest_free(&dm);
            free(canon);
            reg_index_free(&idx);
            return false;
        }
        if (le != NULL && strcmp(le->source, "registry") == 0 &&
            strcmp(le->registry, spec->path) == 0 &&
            strcmp(le->version, ver->version) == 0 &&
            strcmp(le->checksum, ver->sha256) != 0) {
            pkg_err(err, "E0346",
                    "registry checksum for '%s' %s differs from lang.lock",
                    spec->name, ver->version);
            manifest_free(&dm);
            free(canon);
            reg_index_free(&idx);
            return false;
        }
        entry_path[0] = '\0';
        resdep_manifest_entry(&dm, canon, entry_path, sizeof(entry_path));
        if (r->count == r->cap) {
            size_t nc = r->cap == 0 ? 8 : r->cap * 2u;
            r->items = (ResDep *)xrealloc_or_fatal(r->items, nc * sizeof(ResDep));
            r->cap = nc;
        }
        {
            ResDep *rd = &r->items[r->count++];
            memset(rd, 0, sizeof(*rd));
            snprintf(rd->name, sizeof(rd->name), "%s", spec->name);
            snprintf(rd->version, sizeof(rd->version), "%s", dm.version);
            snprintf(rd->source, sizeof(rd->source), "registry");
            snprintf(rd->path, sizeof(rd->path), "%s", spec->path);
            snprintf(rd->canon, sizeof(rd->canon), "%s", canon);
            snprintf(rd->features, sizeof(rd->features), "%s", spec->features);
            snprintf(rd->checksum, sizeof(rd->checksum), "%s", ver->sha256);
            snprintf(rd->signature, sizeof(rd->signature), "%s", ver->signature);
            snprintf(rd->entry, sizeof(rd->entry), "%s", entry_path);
            for (i = 0; i < dm.ndeps && i < PKG_MAX_DEPS; i++) {
                snprintf(rd->direct_deps[i], 64, "%s", dm.deps[i].name);
                rd->ndirect_deps = i + 1;
            }
            if (!res_fill_interface(r, rd, rd->name, rd->version, canon, err)) {
                manifest_free(&dm);
                free(canon);
                reg_index_free(&idx);
                return false;
            }
            snprintf(stack[depth], 1024, "%s", canon);
            for (i = 0; i < dm.ndeps; i++) {
                if (!res_resolve_spec(r, &dm, &dm.deps[i], stack, depth + 1, err)) {
                    manifest_free(&dm);
                    free(canon);
                    reg_index_free(&idx);
                    return false;
                }
            }
        }
        manifest_free(&dm);
        free(canon);
        reg_index_free(&idx);
        return true;
    }
    /* Path source tail. */
    if (!parse_manifest(canon, &dm, err)) {
        free(canon);
        return false;
    }
    if (spec->version[0] != '\0') {
        PkgSemVer v;
        bool syn = false;
        if (!pkg_semver_parse(dm.version, &v) ||
            !pkg_semver_satisfies(&v, spec->version, &syn) || syn) {
            pkg_err(err, "E0346",
                    "dependency '%s' version %s does not satisfy '%s'",
                    spec->name, dm.version, spec->version);
            manifest_free(&dm);
            free(canon);
            return false;
        }
    }
    for (i = 0; i < depth; i++) {
        if (strcmp(stack[i], canon) == 0) {
            pkg_err(err, "E0346", "cyclic dependency involving '%s'", spec->name);
            manifest_free(&dm);
            free(canon);
            return false;
        }
    }
    {
        char *raw_hash = hash_tree(canon);
        char *iface_hash = NULL;
        char *layout_hash = NULL;
        char *source_hash = NULL;
        char *text = NULL;
        char desc_err[256] = "";
        if (!pkg_interface_describe(canon, spec->name, dm.version,
                                    r->iface_cache_dir,
                                    r->iface_cache_dir != NULL, &text,
                                    &iface_hash, &layout_hash, &source_hash,
                                    desc_err, sizeof(desc_err))) {
            pkg_err(err, "E0346", "cannot compute interface for '%s': %s",
                    spec->name, desc_err);
            free(raw_hash);
            manifest_free(&dm);
            free(canon);
            return false;
        }
        free(text);
        free(source_hash);
        if (r->count == r->cap) {
            size_t nc = r->cap == 0 ? 8 : r->cap * 2u;
            r->items = (ResDep *)xrealloc_or_fatal(r->items, nc * sizeof(ResDep));
            r->cap = nc;
        }
        {
            ResDep *rd = &r->items[r->count++];
            memset(rd, 0, sizeof(*rd));
            snprintf(rd->name, sizeof(rd->name), "%s", spec->name);
            snprintf(rd->version, sizeof(rd->version), "%s", dm.version);
            snprintf(rd->source, sizeof(rd->source), "path");
            snprintf(rd->path, sizeof(rd->path), "%s", spec->path);
            snprintf(rd->canon, sizeof(rd->canon), "%s", canon);
            snprintf(rd->hash, sizeof(rd->hash), "%s", raw_hash);
            snprintf(rd->iface, sizeof(rd->iface), "%s", iface_hash);
            snprintf(rd->layout, sizeof(rd->layout), "%s", layout_hash);
            snprintf(rd->features, sizeof(rd->features), "%s", spec->features);
            snprintf(rd->version_req, sizeof(rd->version_req), "%s", spec->version);
            resdep_manifest_entry(&dm, canon, rd->entry, sizeof(rd->entry));
            for (i = 0; i < dm.ndeps && i < PKG_MAX_DEPS; i++) {
                snprintf(rd->direct_deps[i], 64, "%s", dm.deps[i].name);
                rd->ndirect_deps = i + 1;
            }
            free(raw_hash);
            free(iface_hash);
            free(layout_hash);
            snprintf(stack[depth], 1024, "%s", canon);
            for (i = 0; i < dm.ndeps; i++) {
                if (!res_resolve_spec(r, &dm, &dm.deps[i], stack, depth + 1,
                                      err)) {
                    manifest_free(&dm);
                    free(canon);
                    return false;
                }
            }
        }
    }
    manifest_free(&dm);
    free(canon);
    return true;
}

static int resdep_cmp(const void *a, const void *b) {
    return strcmp(((const ResDep *)a)->name, ((const ResDep *)b)->name);
}

static void resolver_free(Resolver *r);

static bool resolve_all_impl(const Manifest *m, bool offline, bool refresh,
                             const char *vendor_root, const char *root_dir,
                             const char *cache_root, const char *iface_cache_dir,
                             bool have_registry_key,
                             const char *registry_key_path,
                             const LockData *lock, const RegPick *picks,
                             size_t npicks, Resolver *out, PkgErr *err) {
    char stack[32][1024];
    size_t i;
    memset(out, 0, sizeof(*out));
    out->offline = offline;
    out->refresh = refresh;
    out->vendor_root = vendor_root;
    out->cache_root = cache_root;
    out->root_dir = root_dir;
    out->iface_cache_dir = iface_cache_dir;
    out->root_manifest = m;
    out->lock = lock;
    out->have_registry_key = have_registry_key;
    if (registry_key_path != NULL) {
        snprintf(out->registry_key_path, sizeof(out->registry_key_path), "%s",
                 registry_key_path);
    }
    for (i = 0; i < npicks && i < sizeof(out->picks) / sizeof(out->picks[0]); i++) {
        out->picks[i] = picks[i];
        out->npicks++;
    }
    memset(stack, 0, sizeof(stack));
    for (i = 0; i < m->ndeps; i++) {
        if (!res_resolve_spec(out, m, &m->deps[i], stack, 0, err)) {
            return false;
        }
    }
    if (out->count > 1) {
        qsort(out->items, out->count, sizeof(ResDep), resdep_cmp);
    }
    return true;
}

static bool resolve_all(const Manifest *m, bool offline, bool refresh,
                        const char *vendor_root, const char *root_dir,
                        const char *cache_root, const char *iface_cache_dir,
                        const char *compiler_version, Resolver *out,
                        PkgErr *err) {
    char lock_path[4096];
    LockData lock;
    RegPick picks[PKG_MAX_DEPS * 4];
    RegConstraint pcon[PKG_MAX_DEPS * 4];
    size_t npicks = 0;
    size_t npcon = 0;
    Resolver r;
    bool have_key = false;
    char key_path[4096] = "";
    int iter;
    const char *env_key = getenv("AEGIR_REGISTRY_KEY");
    (void)compiler_version;
    memset(out, 0, sizeof(*out)); /* callers free it on failure too */
    memset(&lock, 0, sizeof(lock));
    memset(&r, 0, sizeof(r));
    memset(pcon, 0, sizeof(pcon));
    if (root_dir != NULL) {
        snprintf(lock_path, sizeof(lock_path), "%s/lang.lock", root_dir);
        if (p_is_file(lock_path) && !lock_load_file(lock_path, &lock)) {
            pkg_err(err, "E0346", "cannot parse lang.lock");
            return false;
        }
    }
    if (env_key != NULL && env_key[0] != '\0') {
        snprintf(key_path, sizeof(key_path), "%s", env_key);
        have_key = true;
    } else if (m->registry_key[0] != '\0') {
        char *joined = p_join(root_dir != NULL ? root_dir : m->dir,
                              m->registry_key);
        if (p_is_file(joined)) {
            snprintf(key_path, sizeof(key_path), "%s", joined);
            have_key = true;
        } else if (p_is_file(m->registry_key)) {
            snprintf(key_path, sizeof(key_path), "%s", m->registry_key);
            have_key = true;
        }
        free(joined);
        if (!have_key) {
            pkg_err(err, "E0346", "registry_key file '%s' not found",
                    m->registry_key);
            lock_data_free(&lock);
            return false;
        }
    }
    for (iter = 0; iter < 16; iter++) {
        resolver_free(&r);
        if (!resolve_all_impl(m, offline, refresh, vendor_root, root_dir,
                              cache_root, iface_cache_dir, have_key, key_path,
                              &lock, picks, npicks, &r, err)) {
            if (r.retry) {
                RegIndex idx;
                const RegVersion *ver;
                char ge[512];
                char retry_name[64], retry_reg[512], retry_con[256];
                const RegPick *old;
                size_t i;
                snprintf(retry_name, sizeof(retry_name), "%s", r.retry_name);
                snprintf(retry_reg, sizeof(retry_reg), "%s", r.retry_registry);
                snprintf(retry_con, sizeof(retry_con), "%s", r.retry_constraint);
                old = pick_find(&r, retry_name);
                /* Merge every constraint observed in this pass into the
                 * persistent constraint map so restarts converge on a choice
                 * satisfying all dependents (simple deterministic solver). */
                for (i = 0; i < r.nconstraints; i++) {
                    size_t k;
                    for (k = 0; k < npcon; k++) {
                        if (strcmp(pcon[k].name, r.constraints[i].name) == 0 &&
                            strcmp(pcon[k].registry, r.constraints[i].registry) == 0) {
                            break;
                        }
                    }
                    if (k == npcon && npcon < sizeof(pcon) / sizeof(pcon[0])) {
                        pcon[npcon] = r.constraints[i];
                        npcon++;
                    } else if (k < npcon &&
                               !constraint_merge(pcon[k].constraint,
                                                 sizeof(pcon[k].constraint),
                                                 r.constraints[i].constraint)) {
                        pkg_err(err, "E0346",
                                "version constraints too long for '%s'",
                                pcon[k].name);
                        resolver_free(&r);
                        lock_data_free(&lock);
                        return false;
                    }
                }
                for (i = 0; i < npcon; i++) {
                    if (strcmp(pcon[i].name, retry_name) == 0 &&
                        strcmp(pcon[i].registry, retry_reg) == 0) {
                        p_copy_str(retry_con, sizeof(retry_con), pcon[i].constraint);
                        break;
                    }
                }
                resolver_free(&r);
                if (!registry_index_load(retry_reg, retry_name, cache_root,
                                         offline, refresh, &idx, ge,
                                         sizeof(ge))) {
                    pkg_err(err, "E0346", "dependency '%s': %s", retry_name, ge);
                    lock_data_free(&lock);
                    return false;
                }
                ver = registry_pick(&idx, retry_con, ge, sizeof(ge));
                if (ver == NULL) {
                    pkg_err(err, "E0346", "version conflict for '%s': %s",
                            retry_name, ge);
                    reg_index_free(&idx);
                    lock_data_free(&lock);
                    return false;
                }
                if (old != NULL && strcmp(old->version, ver->version) == 0) {
                    pkg_err(err, "E0346", "version conflict for '%s'", retry_name);
                    reg_index_free(&idx);
                    lock_data_free(&lock);
                    return false;
                }
                for (i = 0; i < npicks; i++) {
                    if (strcmp(picks[i].name, retry_name) == 0) {
                        snprintf(picks[i].version, sizeof(picks[i].version),
                                 "%s", ver->version);
                        break;
                    }
                }
                if (i == npicks && npicks < sizeof(picks) / sizeof(picks[0])) {
                    snprintf(picks[npicks].name, 64, "%s", retry_name);
                    snprintf(picks[npicks].version, 64, "%s", ver->version);
                    npicks++;
                }
                reg_index_free(&idx);
                continue;
            }
            resolver_free(&r);
            lock_data_free(&lock);
            return false;
        }
        *out = r;
        lock_data_free(&lock);
        return true;
    }
    resolver_free(&r);
    lock_data_free(&lock);
    pkg_err(err, "E0346", "package version resolution did not converge");
    return false;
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
        if (strcmp(d->source, "git") == 0) {
            pb_puts(&b, "source = \"git\"\n");
            pb_fmt(&b, "git = \"%s\"\n", d->path);
            pb_fmt(&b, "rev = \"%s\"\n", d->commit);
        } else if (strcmp(d->source, "registry") == 0) {
            pb_puts(&b, "source = \"registry\"\n");
            pb_fmt(&b, "registry = \"%s\"\n", d->path);
            pb_fmt(&b, "checksum = \"%s\"\n", d->checksum);
            if (d->signature[0] != '\0') {
                pb_fmt(&b, "signature = \"%s\"\n", d->signature);
            }
        } else {
            pb_puts(&b, "source = \"path\"\n");
            pb_fmt(&b, "path = \"%s\"\n", d->path);
        }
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
    free(ctx->artifact_dir);
    free(ctx->iface_hash);
    free(ctx->layout_hash);
    free(ctx->source_hash);
    free(ctx->artifact_key);
    free(ctx->deps_desc);
    free(ctx->artifact_config);
    free(ctx->artifact_backend);
    for (i = 0; i < ctx->npkgs; i++) {
        free(ctx->pkg_names[i]);
        free(ctx->pkg_versions[i]);
        free(ctx->pkg_dirs[i]);
        free(ctx->pkg_sources[i]);
        free(ctx->pkg_source_hashes[i]);
        free(ctx->pkg_ifaces[i]);
        free(ctx->pkg_layouts[i]);
        free(ctx->pkg_keys[i]);
        free(ctx->pkg_entries[i]);
        free(ctx->pkg_features[i]);
        free(ctx->pkg_deps_desc[i]);
        free(ctx->pkg_dep_edges[i]);
    }
    free(ctx->pkg_names);
    free(ctx->pkg_versions);
    free(ctx->pkg_dirs);
    free(ctx->pkg_sources);
    free(ctx->pkg_source_hashes);
    free(ctx->pkg_ifaces);
    free(ctx->pkg_layouts);
    free(ctx->pkg_keys);
    free(ctx->pkg_entries);
    free(ctx->pkg_features);
    free(ctx->pkg_deps_desc);
    free(ctx->pkg_dep_edges);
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
        if ((i > 0 && !text_append(out, out_cap, ",")) ||
            !text_append(out, out_cap, seen[i])) {
            pkg_err(err, "E0346", "feature list too long");
            return false;
        }
    }
    return true;
}

static const char *pkg_target_name(void) {
#if defined(__x86_64__) && defined(__linux__)
    return "x86_64-linux";
#elif defined(__aarch64__) && defined(__linux__)
    return "aarch64-linux";
#else
    return "lp64-unknown";
#endif
}

static int ctx_pkg_index(const PkgContext *ctx, const char *name) {
    size_t i;
    for (i = 0; i < ctx->npkgs; i++) {
        if (strcmp(ctx->pkg_names[i], name) == 0) return (int)i;
    }
    return -1;
}

static char *join_depspec_names(const DepSpec *deps, size_t count) {
    PBuf b;
    size_t i;
    memset(&b, 0, sizeof(b));
    for (i = 0; i < count; i++) {
        if (i > 0) pb_puts(&b, ",");
        pb_puts(&b, deps[i].name);
    }
    return b.data != NULL ? b.data : xdup_p("");
}

static char *join_resdep_names(ResDep *d) {
    PBuf b;
    size_t i;
    memset(&b, 0, sizeof(b));
    for (i = 0; i < d->ndirect_deps; i++) {
        if (i > 0) pb_puts(&b, ",");
        pb_puts(&b, d->direct_deps[i]);
    }
    return b.data != NULL ? b.data : xdup_p("");
}

static void ctx_compute_deps_desc(PkgContext *ctx, size_t idx) {
    char *visited[PKG_MAX_DEPS * 4];
    size_t nvisited = 0;
    size_t queue[PKG_MAX_DEPS * 4];
    size_t qhead = 0, qtail = 0;
    char *edges = ctx->pkg_dep_edges[idx];
    char *copy = xdup_p(edges != NULL ? edges : "");
    char *tok;
    char *save = NULL;
    size_t i;
    PBuf out;
    memset(&out, 0, sizeof(out));
    if (copy[0] != '\0') {
        tok = strtok_r(copy, ",", &save);
        while (tok != NULL) {
            int j = ctx_pkg_index(ctx, tok);
            if (j >= 0 && (size_t)j != idx) {
                size_t k;
                bool seen = false;
                for (k = 0; k < nvisited; k++) {
                    if (strcmp(visited[k], tok) == 0) { seen = true; break; }
                }
                if (!seen && nvisited < sizeof(visited) / sizeof(visited[0])) {
                    visited[nvisited++] = xdup_p(tok);
                    queue[qtail++] = (size_t)j;
                }
            }
            tok = strtok_r(NULL, ",", &save);
        }
    }
    while (qhead < qtail) {
        size_t j = queue[qhead++];
        char *e2 = xdup_p(ctx->pkg_dep_edges[j] != NULL
                              ? ctx->pkg_dep_edges[j] : "");
        char *save2 = NULL;
        char *t2 = strtok_r(e2, ",", &save2);
        while (t2 != NULL) {
            int k = ctx_pkg_index(ctx, t2);
            if (k >= 0 && (size_t)k != idx) {
                size_t m;
                bool seen = false;
                for (m = 0; m < nvisited; m++) {
                    if (strcmp(visited[m], t2) == 0) { seen = true; break; }
                }
                if (!seen && nvisited < sizeof(visited) / sizeof(visited[0])) {
                    visited[nvisited++] = xdup_p(t2);
                    queue[qtail++] = (size_t)k;
                }
            }
            t2 = strtok_r(NULL, ",", &save2);
        }
        free(e2);
    }
    free(copy);
    if (nvisited > 1) {
        qsort(visited, nvisited, sizeof(char *), cmp_pstr);
    }
    for (i = 0; i < nvisited; i++) {
        int j = ctx_pkg_index(ctx, visited[i]);
        if (j >= 0) {
            if (out.len > 0) pb_puts(&out, ",");
            pb_fmt(&out, "%s=%s", visited[i], ctx->pkg_ifaces[j]);
        }
        free(visited[i]);
    }
    free(ctx->pkg_deps_desc[idx]);
    ctx->pkg_deps_desc[idx] = out.data != NULL ? out.data : xdup_p("");
}

static bool pkg_fill_graph(PkgContext *ctx, const PkgOptions *opts,
                           const Manifest *m, Resolver *res,
                           const char *root_iface_text,
                           const char *root_iface_hash,
                           const char *root_layout,
                           const char *root_source_hash,
                           const char *config,
                           PkgErr *err) {
    size_t n = 1 + res->count;
    size_t i;
    bool check_elision = opts != NULL ? opts->check_elision : true;
    int opt_level = opts != NULL ? opts->opt_level : 2;
    bool trap_frames = opts != NULL && opts->trap_frames;
    const char *features = ctx->features_csv != NULL ? ctx->features_csv : "";
    const char *target = pkg_target_name();
    ctx->npkgs = n;
    ctx->pkg_names = (char **)calloc(n, sizeof(char *));
    ctx->pkg_versions = (char **)calloc(n, sizeof(char *));
    ctx->pkg_dirs = (char **)calloc(n, sizeof(char *));
    ctx->pkg_sources = (char **)calloc(n, sizeof(char *));
    ctx->pkg_source_hashes = (char **)calloc(n, sizeof(char *));
    ctx->pkg_ifaces = (char **)calloc(n, sizeof(char *));
    ctx->pkg_layouts = (char **)calloc(n, sizeof(char *));
    ctx->pkg_keys = (char **)calloc(n, sizeof(char *));
    ctx->pkg_entries = (char **)calloc(n, sizeof(char *));
    ctx->pkg_features = (char **)calloc(n, sizeof(char *));
    ctx->pkg_deps_desc = (char **)calloc(n, sizeof(char *));
    ctx->pkg_dep_edges = (char **)calloc(n, sizeof(char *));
    ctx->pkg_names[0] = xdup_p(m->name);
    ctx->pkg_versions[0] = xdup_p(m->version);
    ctx->pkg_dirs[0] = xdup_p(ctx->root);
    ctx->pkg_sources[0] = xdup_p("path");
    ctx->pkg_source_hashes[0] = xdup_p(root_source_hash);
    ctx->pkg_ifaces[0] = xdup_p(root_iface_hash);
    ctx->pkg_layouts[0] = xdup_p(root_layout != NULL ? root_layout : "");
    ctx->pkg_entries[0] = xdup_p(ctx->entry);
    ctx->pkg_features[0] = xdup_p(features);
    ctx->pkg_dep_edges[0] = join_depspec_names(m->deps, m->ndeps);
    for (i = 0; i < res->count; i++) {
        ResDep *d = &res->items[i];
        ctx->pkg_names[i + 1] = xdup_p(d->name);
        ctx->pkg_versions[i + 1] = xdup_p(d->version);
        ctx->pkg_dirs[i + 1] = xdup_p(d->canon);
        ctx->pkg_sources[i + 1] = xdup_p(d->source);
        ctx->pkg_source_hashes[i + 1] = xdup_p(d->hash);
        ctx->pkg_ifaces[i + 1] = xdup_p(d->iface);
        ctx->pkg_layouts[i + 1] = xdup_p(d->layout);
        ctx->pkg_entries[i + 1] = xdup_p(d->entry);
        ctx->pkg_features[i + 1] = xdup_p(d->features);
        ctx->pkg_dep_edges[i + 1] = join_resdep_names(d);
    }
    for (i = 0; i < n; i++) {
        ctx_compute_deps_desc(ctx, i);
        ctx->pkg_keys[i] = pkg_artifact_key(
            AEGIR_VERSION, target, opt_level, check_elision, trap_frames,
            opts != NULL && opts->backend != NULL ? opts->backend : "c",
            config, ctx->pkg_features[i], ctx->pkg_source_hashes[i],
            ctx->pkg_deps_desc[i]);
    }
    ctx->source_hash = xdup_p(root_source_hash);
    ctx->iface_hash = xdup_p(root_iface_hash);
    ctx->layout_hash = xdup_p(root_layout != NULL ? root_layout : "");
    ctx->deps_desc = xdup_p(ctx->pkg_deps_desc[0]);
    ctx->artifact_key = xdup_p(ctx->pkg_keys[0]);
    ctx->artifact_opt_level = opt_level;
    ctx->artifact_check_elision = check_elision;
    ctx->artifact_trap_frames = trap_frames;
    free(ctx->artifact_config);
    ctx->artifact_config = xdup_p(config != NULL ? config : "release");
    free(ctx->artifact_backend);
    ctx->artifact_backend = xdup_p(
        opts != NULL && opts->backend != NULL ? opts->backend : "c");
    if (opts != NULL && opts->artifacts && !opts->no_cache &&
        ctx->artifact_dir != NULL) {
        char dir[4096];
        char path[4096];
        if (snprintf(dir, sizeof(dir), "%s/interfaces",
                     ctx->artifact_dir) < (int)sizeof(dir) &&
            p_mkdir_p(dir)) {
            if (root_iface_text != NULL &&
                snprintf(path, sizeof(path), "%s/%s.iface", dir,
                         root_iface_hash) < (int)sizeof(path)) {
                p_write_file_if_changed(path, root_iface_text,
                                        strlen(root_iface_text));
            }
            for (i = 1; i < n; i++) {
                if (snprintf(path, sizeof(path), "%s/%s.iface", dir,
                             ctx->pkg_ifaces[i]) < (int)sizeof(path) &&
                    !p_is_file(path)) {
                    /* Interface file was written during resolution when cache
                     * was enabled; with --no-cache this branch is skipped. */
                }
            }
        }
    }
    (void)err;
    return true;
}

static bool pkg_build_dep_artifacts(PkgContext *ctx, const PkgOptions *opts) {
    size_t n;
    bool *done = NULL;
    bool *started = NULL;
    pid_t *pids = NULL;
    size_t active = 0;
    size_t remaining = 0;
    int jobs = opts != NULL && opts->jobs > 0 ? opts->jobs : 1;
    PkgArtifactPkgInfo *infos = NULL;
    const char *config = opts != NULL && opts->config != NULL ? opts->config
                                                               : "release";
    bool check_elision = opts != NULL ? opts->check_elision : true;
    int opt_level = opts != NULL ? opts->opt_level : 2;
    bool trap_frames = opts != NULL && opts->trap_frames;
    const char *target = pkg_target_name();
    const char *backend = opts != NULL && opts->backend != NULL
                              ? opts->backend : "c";
    size_t i;
    bool ok = true;
    if (ctx == NULL || opts == NULL || !opts->artifacts || opts->no_cache ||
        ctx->artifact_dir == NULL || ctx->npkgs == 0) {
        return true;
    }
    n = ctx->npkgs;
    infos = (PkgArtifactPkgInfo *)calloc(n, sizeof(PkgArtifactPkgInfo));
    done = (bool *)calloc(n, sizeof(bool));
    started = (bool *)calloc(n, sizeof(bool));
    pids = (pid_t *)calloc(n, sizeof(pid_t));
    for (i = 0; i < n; i++) {
        infos[i].dir = ctx->pkg_dirs[i];
        infos[i].source_hash = ctx->pkg_source_hashes[i];
    }
    for (i = 1; i < n; i++) {
        if (pkg_artifact_valid(ctx->artifact_dir, ctx->pkg_names[i],
                               ctx->pkg_keys[i])) {
            done[i] = true;
        } else {
            remaining++;
        }
    }
    while (remaining > 0) {
        bool spawned = false;
        for (i = 1; i < n && active < (size_t)jobs; i++) {
            if (done[i] || started[i]) continue;
            {
                char *edges = xdup_p(ctx->pkg_dep_edges[i] != NULL
                                         ? ctx->pkg_dep_edges[i] : "");
                char *save = NULL;
                char *tok = strtok_r(edges, ",", &save);
                bool ready = true;
                while (tok != NULL) {
                    int j = ctx_pkg_index(ctx, tok);
                    if (j >= 0 && (size_t)j != i && !done[(size_t)j]) {
                        ready = false;
                        break;
                    }
                    tok = strtok_r(NULL, ",", &save);
                }
                free(edges);
                if (!ready) continue;
            }
            {
                pid_t pid = fork();
                if (pid < 0) {
                    ok = false;
                    break;
                }
                if (pid == 0) {
                    char errbuf[512];
                    bool had_diag = false;
                    int devnull = open("/dev/null", O_WRONLY);
                    const char *entry = ctx->pkg_entries[i] != NULL &&
                                        ctx->pkg_entries[i][0] != '\0'
                                            ? ctx->pkg_entries[i] : NULL;
                    if (devnull >= 0) {
                        (void)dup2(devnull, 1);
                        if (!getenv("AEGIR_PKG_DEBUG")) (void)dup2(devnull, 2);
                        close(devnull);
                    }
                    memset(errbuf, 0, sizeof(errbuf));
                    bool art_ok = pkg_compile_package_artifact(
                            ctx->pkg_dirs[i], ctx->pkg_names[i],
                            ctx->pkg_versions[i], entry,
                            (const char *const *)ctx->dep_roots,
                            ctx->ndep_roots, ctx->artifact_dir,
                            ctx->pkg_keys[i], ctx->pkg_ifaces[i],
                            ctx->pkg_layouts[i], ctx->pkg_source_hashes[i],
                            ctx->pkg_deps_desc[i], ctx->pkg_features[i],
                            AEGIR_VERSION, target, config, backend, opt_level,
                            check_elision, trap_frames, infos, n, errbuf,
                            sizeof(errbuf), &had_diag);
                    if (art_ok) {
                        _exit(0);
                    }
                    if (had_diag) _exit(0);
                    if (getenv("AEGIR_PKG_DEBUG")) fprintf(stderr, "DBG failed %s: %s\n", ctx->pkg_names[i], errbuf);
                    if (errbuf[0] != '\0') {
                        size_t el = strlen(errbuf);
                        ssize_t wr = write(2, errbuf, el);
                        (void)wr;
                    }
                    _exit(2);
                }
                started[i] = true;
                active++;
                pids[i] = pid;
                spawned = true;
            }
        }
        if (!ok) break;
        if (active == 0) {
            if (!spawned) {
                ok = false;
                break;
            }
            continue;
        }
        {
            int status = 0;
            pid_t rid;
            for (;;) {
                rid = waitpid(-1, &status, 0);
                if (rid < 0 && errno == EINTR) continue;
                break;
            }
            if (rid <= 0) {
                ok = false;
                break;
            }
            for (i = 1; i < n; i++) {
                if (started[i] && pids[i] == rid) {
                    started[i] = false;
                    active--;
                    pids[i] = 0;
                    done[i] = true;
                    remaining--;
                    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                        ok = false;
                    }
                    break;
                }
            }
            if (!ok) break;
        }
    }
    if (!ok) {
        /* Reap any still-running children. */
        for (i = 1; i < n; i++) {
            if (started[i] && pids[i] > 0) {
                int st = 0;
                (void)waitpid(pids[i], &st, 0);
            }
        }
    }
    free(infos);
    free(done);
    free(started);
    free(pids);
    return ok;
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
    char *artifact_dir = NULL;
    char *cache_root = NULL;
    char *root_iface_text = NULL;
    char *root_iface_hash = NULL;
    char *root_layout = NULL;
    char *root_source_hash = NULL;
    const char *config = opts != NULL && opts->config != NULL ? opts->config
                                                             : "release";
    bool write_artifacts = opts != NULL && opts->artifacts && !opts->no_cache;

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
    /* Resolve dependencies (path, git, and registry sources). */
    {
        PBuf adir;
        char *vendor_root = p_join(root_canon, "vendor");
        bool offline = opts != NULL && opts->offline;
        memset(&adir, 0, sizeof(adir));
        pb_puts(&adir, root_canon);
        pb_puts(&adir, "/build/");
        pb_puts(&adir, config);
        pb_puts(&adir, "/artifacts");
        artifact_dir = adir.data;
        ctx->artifact_dir = xdup_p(artifact_dir);
        cache_root = p_join(root_canon, "build/deps");
        bool refresh = !offline && opts != NULL && opts->update;
        if (!resolve_all(&m, offline, refresh, vendor_root, root_canon,
                         cache_root, write_artifacts ? artifact_dir : NULL,
                         AEGIR_VERSION, &res, &err)) {
            free(vendor_root);
            rc = 1;
            goto cleanup;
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
                    "lang.lock is out of date (run 'aegir update' or 'aegir add')%s",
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
            }
            free(vp);
        }
        free(vendor_root);
    }
    /* Root package interface descriptor and source hash. */
    {
        char desc_err[256] = "";
        if (!pkg_interface_describe(root_canon, m.name, m.version,
                                    artifact_dir, write_artifacts,
                                    &root_iface_text, &root_iface_hash,
                                    &root_layout, &root_source_hash, desc_err,
                                    sizeof(desc_err))) {
            pkg_err(&err, "E0346", "cannot compute root package interface: %s",
                    desc_err);
            rc = 1;
            goto cleanup;
        }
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
    ctx->input_hash = xdup_p(root_source_hash);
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
    /* Per-package interface/IR artifact graph and dependency artifact builds. */
    if (!pkg_fill_graph(ctx, opts, &m, &res, root_iface_text, root_iface_hash,
                        root_layout, root_source_hash, config, &err)) {
        rc = 1;
        goto cleanup;
    }
    if (write_artifacts && !pkg_build_dep_artifacts(ctx, opts)) {
        pkg_err(&err, "E0346", "failed to build package artifacts");
        rc = 1;
        goto cleanup;
    }

cleanup:
    free(root_iface_text);
    free(root_iface_hash);
    free(root_layout);
    free(root_source_hash);
    free(artifact_dir);
    free(cache_root);
    free(lock_data);
    free(lock_path);
    free(expected_lock);
    if (res.items != NULL) resolver_free(&res);
    manifest_free(&m);
    free(root_canon);
    free(manifest_dir);
    if (rc != 0) {
        pkg_err_print(&err, opts != NULL && opts->json);
        pkg_context_free(ctx);
    }
    return rc;
}

/* The path of the entry file below the package root, or NULL if the entry is
   outside the root and so not part of the hashed source tree. */
static char *entry_in_root(const PkgContext *ctx) {
    char *entry = ctx->entry != NULL ? realpath(ctx->entry, NULL) : NULL;
    char *root = ctx->root != NULL ? realpath(ctx->root, NULL) : NULL;
    char *inside = NULL;
    if (entry != NULL && root != NULL) {
        size_t n = strlen(root);
        while (n > 0 && root[n - 1] == '/') {
            n--;
        }
        if (strncmp(entry, root, n) == 0 && entry[n] == '/') {
            inside = xdup_p(entry + n + 1u);
        }
    }
    free(entry);
    free(root);
    return inside;
}

bool pkg_compute_cache_key(PkgContext *ctx, const PkgOptions *opts,
                           const char *compiler_version) {
    PBuf b;
    Sha256 sh;
    uint8_t d[32];
    const char *env_cache;
    char *entry = entry_in_root(ctx);
    free(ctx->cache_key);
    ctx->cache_key = NULL;
    if (entry == NULL) {
        return true;
    }
    memset(&b, 0, sizeof(b));
    pb_fmt(&b, "version=%s\nir=%u\nabi=%u\ntarget=%s\nbackend=%s\nlto=%d\npgo_generate=%s\npgo_use=%s\npgo_id=%s\nopt=%d\nnative=%d\ncheck_elision=%d\ntrap_frames=%d\nconfig=%s\n",
           compiler_version, (unsigned)BC_VERSION,
           (unsigned)AEGIR_RT_ABI_VERSION, pkg_target_name(),
           opts != NULL && opts->backend != NULL ? opts->backend : "c",
           opts != NULL && opts->lto ? 1 : 0,
           opts != NULL && opts->pgo_generate != NULL
               ? opts->pgo_generate : "",
           opts != NULL && opts->pgo_use != NULL ? opts->pgo_use : "",
           opts != NULL ? opts->pgo_identity : "",
           opts != NULL ? opts->opt_level : 2,
           opts != NULL && opts->native ? 1 : 0,
           opts != NULL && opts->check_elision ? 1 : 0,
           opts != NULL && opts->trap_frames ? 1 : 0,
           opts != NULL && opts->config != NULL ? opts->config : "release");
    pb_fmt(&b, "compiler_id=%s\ncc_id=%s\nrt_h=%s\n",
           (opts != NULL && opts->compiler_identity[0] != '\0')
               ? opts->compiler_identity : "",
           (opts != NULL && opts->cc_identity[0] != '\0')
               ? opts->cc_identity : "",
           (opts != NULL && opts->rt_header_identity[0] != '\0')
               ? opts->rt_header_identity : "");
    pb_fmt(&b, "entry=%s\nfeatures=%s\ninput=%s\ndeps=%s\nlock=%s\n",
           entry, ctx->features_csv != NULL ? ctx->features_csv : "",
           ctx->input_hash != NULL ? ctx->input_hash : "",
           ctx->dep_interface_hash != NULL ? ctx->dep_interface_hash : "",
           ctx->lock_hash != NULL ? ctx->lock_hash : "");
    sha256_init(&sh);
    sha256_update(&sh, b.data != NULL ? b.data : "", b.len);
    sha256_final(&sh, d);
    free(b.data);
    free(entry);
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
    char *line;
    char *save = NULL;
    char expect_hex[65];
    bool saw_schema = false;
    bool saw_key = false;
    bool saw_sha = false;
    bool bad = false;
    if (ctx->cache_key == NULL || ctx->cache_dir == NULL) return NULL;
    memset(&meta_path, 0, sizeof(meta_path));
    memset(&bin_path, 0, sizeof(bin_path));
    pb_fmt(&bin_path, "%s/%s.bin", ctx->cache_dir, ctx->cache_key);
    pb_fmt(&meta_path, "%s/%s.meta", ctx->cache_dir, ctx->cache_key);
    if (!p_read_file_bounded_nofollow(meta_path.data, PKG_CACHE_MAX_META,
                                      &meta, &mlen) ||
        memchr(meta, '\0', mlen) != NULL) {
        free(meta);
        free(bin_path.data);
        free(meta_path.data);
        return NULL;
    }
    memset(expect_hex, 0, sizeof(expect_hex));
    line = strtok_r(meta, "\n", &save);
    while (line != NULL && !bad) {
        if (strncmp(line, "schema=", 7) == 0) {
            if (saw_schema || strcmp(line + 7, "1") != 0) bad = true;
            saw_schema = true;
        } else if (strncmp(line, "key=", 4) == 0) {
            if (saw_key || strcmp(line + 4, ctx->cache_key) != 0) bad = true;
            saw_key = true;
        } else if (strncmp(line, "sha256=", 7) == 0) {
            if (saw_sha || strlen(line + 7) != 64u) {
                bad = true;
            } else {
                memcpy(expect_hex, line + 7, 65u);
            }
            saw_sha = true;
        } else {
            bad = true;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(meta);
    if (bad || !saw_schema || !saw_key || !saw_sha) {
        (void)unlink(bin_path.data);
        (void)unlink(meta_path.data);
        free(bin_path.data);
        free(meta_path.data);
        return NULL;
    }
    {
        char *bdata = NULL;
        size_t blen = 0;
        char *tmp;
        if (!p_read_file_bounded_nofollow(bin_path.data, PKG_CACHE_MAX_BIN,
                                          &bdata, &blen)) {
            (void)unlink(bin_path.data);
            (void)unlink(meta_path.data);
            free(bin_path.data);
            free(meta_path.data);
            return NULL;
        }
        tmp = hash_bytes_hex(bdata, blen);
        free(bdata);
        if (tmp == NULL || strcmp(tmp, expect_hex) != 0) {
            (void)unlink(bin_path.data);
            (void)unlink(meta_path.data);
            free(tmp);
            free(bin_path.data);
            free(meta_path.data);
            return NULL;
        }
        free(tmp);
    }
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
    char *data = NULL;
    size_t len = 0;
    bool ok = false;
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
    if (p_read_file_bounded_nofollow(bin_path, PKG_CACHE_MAX_BIN,
                                     &data, &len) &&
        p_write_atomic_nofollow(bin_path_cache.data, data, len, 0755)) {
        memset(&meta, 0, sizeof(meta));
        pb_fmt(&meta, "schema=1\nkey=%s\nsha256=%s\n",
               ctx->cache_key, hash);
        ok = p_write_atomic_nofollow(meta_path.data,
                                     meta.data != NULL ? meta.data : "",
                                     meta.len, 0644);
        free(meta.data);
    }
    free(data);
    free(hash);
    free(meta_path.data);
    free(bin_path_cache.data);
    return ok;
}

bool pkg_root_artifact_valid(const PkgContext *ctx) {
    if (ctx == NULL || !ctx->active || ctx->artifact_key == NULL ||
        ctx->artifact_dir == NULL) {
        return true;
    }
    return pkg_artifact_valid(ctx->artifact_dir, ctx->name,
                              ctx->artifact_key);
}

bool pkg_record_root_artifact(PkgContext *ctx, const void *compile,
                              const void *mod) {
    PkgArtifactPkgInfo *infos;
    size_t i;
    char errbuf[512];
    bool ok;
    if (ctx == NULL || !ctx->active || ctx->artifact_key == NULL ||
        ctx->artifact_dir == NULL || ctx->npkgs == 0) {
        return true;
    }
    infos = (PkgArtifactPkgInfo *)calloc(ctx->npkgs, sizeof(PkgArtifactPkgInfo));
    for (i = 0; i < ctx->npkgs; i++) {
        infos[i].dir = ctx->pkg_dirs[i];
        infos[i].source_hash = ctx->pkg_source_hashes[i];
    }
    memset(errbuf, 0, sizeof(errbuf));
    ok = pkg_record_package_artifact(
        ctx->root, ctx->name, ctx->version, (const AegirCompile *)compile,
        (const BcModule *)mod, ctx->artifact_dir, ctx->artifact_key,
        ctx->iface_hash, ctx->layout_hash, ctx->source_hash, ctx->deps_desc,
        ctx->features_csv, AEGIR_VERSION, pkg_target_name(),
        ctx->artifact_config != NULL ? ctx->artifact_config : "release",
        ctx->artifact_backend != NULL ? ctx->artifact_backend : "c",
        ctx->artifact_opt_level, ctx->artifact_check_elision,
        ctx->artifact_trap_frames, infos, ctx->npkgs, errbuf, sizeof(errbuf));
    free(infos);
    return ok;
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
    if (m->registry_key[0] != '\0') {
        pb_fmt(&b, "registry_key = \"%s\"\n", m->registry_key);
    }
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
            const DepSpec *d = &m->deps[i];
            if (d->kind == DEP_SRC_GIT) {
                pb_fmt(&b, "%s = { git = \"%s\"", d->name, d->path);
            } else if (d->kind == DEP_SRC_REGISTRY) {
                pb_fmt(&b, "%s = { registry = \"%s\", version = \"%s\"",
                       d->name, d->path, d->version);
            } else {
                pb_fmt(&b, "%s = { path = \"%s\"", d->name, d->path);
            }
            if (d->kind == DEP_SRC_PATH && d->version[0] != '\0') {
                pb_fmt(&b, ", version = \"%s\"", d->version);
            }
            if (d->rev[0] != '\0') {
                pb_fmt(&b, ", rev = \"%s\"", d->rev);
            }
            if (d->features[0] != '\0') {
                pb_fmt(&b, ", features = [\"%s\"]", d->features);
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

static bool resolve_at_root(const Manifest *m, const char *root, bool offline,
                            bool refresh, Resolver *r, PkgErr *err) {
    char *vendor = p_join(root, "vendor");
    char *cache = p_join(root, "build/deps");
    bool ok = resolve_all(m, offline, refresh, vendor, root, cache, NULL,
                          AEGIR_VERSION, r, err);
    free(vendor);
    free(cache);
    return ok;
}

static bool regenerate_lock(const Manifest *m, const char *root, bool refresh,
                            PkgErr *err, char **out_lock_text) {
    Resolver r;
    char *lock_path;
    char *text;
    if (!resolve_at_root(m, root, false, refresh, &r, err)) {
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
    const char *git_url = NULL;
    const char *reg_url = NULL;
    const char *rev = NULL;
    const char *ver = NULL;
    const char *feat = NULL;
    bool json = false;
    int i;
    Manifest m;
    Manifest m2;
    PkgErr err;
    int nsrc = 0;
    for (i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) json = true;
        else if (strcmp(a, "--path") == 0 && i + 1 < argc) path = argv[++i];
        else if (strncmp(a, "--path=", 7) == 0) path = a + 7;
        else if (strcmp(a, "--git") == 0 && i + 1 < argc) git_url = argv[++i];
        else if (strncmp(a, "--git=", 6) == 0) git_url = a + 6;
        else if (strcmp(a, "--registry") == 0 && i + 1 < argc) reg_url = argv[++i];
        else if (strncmp(a, "--registry=", 11) == 0) reg_url = a + 11;
        else if (strcmp(a, "--rev") == 0 && i + 1 < argc) rev = argv[++i];
        else if (strncmp(a, "--rev=", 6) == 0) rev = a + 6;
        else if (strcmp(a, "--version") == 0 && i + 1 < argc) ver = argv[++i];
        else if (strncmp(a, "--version=", 10) == 0) ver = a + 10;
        else if (strcmp(a, "--features") == 0 && i + 1 < argc) feat = argv[++i];
        else if (strncmp(a, "--features=", 11) == 0) feat = a + 11;
        else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "aegir: error: unknown add option '%s'\n", a);
            return 2;
        } else if (name == NULL) name = a;
        else {
            fprintf(stderr, "aegir: error: unexpected argument '%s'\n", a);
            return 2;
        }
    }
    memset(&err, 0, sizeof(err));
    if (path != NULL) nsrc++;
    if (git_url != NULL) nsrc++;
    if (reg_url != NULL) nsrc++;
    if (name == NULL || nsrc != 1) {
        fprintf(stderr, "aegir: error: usage: aegir add <name> --path <dir> | --git <url> [--rev r] | --registry <url> [--version v] [--features a,b]\n");
        return 2;
    }
    if (rev != NULL && git_url == NULL) {
        pkg_err(&err, "E0345", "--rev requires --git");
        pkg_err_print(&err, json);
        return 1;
    }
    if (ver != NULL && path == NULL && git_url == NULL && reg_url == NULL) {
        pkg_err(&err, "E0345", "--version requires a dependency source");
        pkg_err_print(&err, json);
        return 1;
    }
    if (!valid_pkg_name(name)) {
        pkg_err(&err, "E0345", "invalid package name '%s'", name);
        pkg_err_print(&err, json);
        return 1;
    }
    if (git_url != NULL && !pkg_url_allowed(git_url, true)) {
        pkg_err(&err, "E0346", "git URL must use https:// or file://");
        pkg_err_print(&err, json);
        return 1;
    }
    if (reg_url != NULL && !pkg_url_allowed(reg_url, true)) {
        pkg_err(&err, "E0346", "registry URL must use https:// or file://");
        pkg_err_print(&err, json);
        return 1;
    }
    if (ver != NULL && !pkg_semver_constraint_valid(ver)) {
        pkg_err(&err, "E0345", "invalid version constraint '%s'", ver);
        pkg_err_print(&err, json);
        return 1;
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    if (path != NULL) {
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
    } else {
        size_t k;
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
    if (git_url != NULL) {
        m.deps[m.ndeps].kind = DEP_SRC_GIT;
        snprintf(m.deps[m.ndeps].path, sizeof(m.deps[m.ndeps].path), "%s", git_url);
        if (rev != NULL) snprintf(m.deps[m.ndeps].rev, sizeof(m.deps[m.ndeps].rev), "%s", rev);
    } else if (reg_url != NULL) {
        m.deps[m.ndeps].kind = DEP_SRC_REGISTRY;
        snprintf(m.deps[m.ndeps].path, sizeof(m.deps[m.ndeps].path), "%s", reg_url);
        snprintf(m.deps[m.ndeps].version, sizeof(m.deps[m.ndeps].version), "%s",
                 ver != NULL ? ver : "*");
    } else {
        m.deps[m.ndeps].kind = DEP_SRC_PATH;
        snprintf(m.deps[m.ndeps].path, sizeof(m.deps[m.ndeps].path), "%s", path);
        if (ver != NULL) snprintf(m.deps[m.ndeps].version, sizeof(m.deps[m.ndeps].version), "%s", ver);
    }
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
        if (root == NULL || !regenerate_lock(&m2, root, true, &err, &lockt)) {
            free(root);
            manifest_free(&m2);
            pkg_err_print(&err, json);
            return 1;
        }
        if (json) {
            printf("{\"schema_version\":1,\"ok\":true,\"added\":\"%s\"}\n", name);
        } else if (git_url != NULL) {
            printf("added dependency %s (git %s)\n", name, git_url);
        } else if (reg_url != NULL) {
            printf("added dependency %s (registry %s)\n", name, reg_url);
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
            fprintf(stderr, "aegir: error: unknown remove option '%s'\n", argv[i]);
            return 2;
        } else if (name == NULL) name = argv[i];
    }
    if (name == NULL) {
        fprintf(stderr, "aegir: error: usage: aegir remove <name>\n");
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
        if (root == NULL || !regenerate_lock(&m, root, true, &err, &lockt)) {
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
            fprintf(stderr, "aegir: error: unknown update option '%s'\n", argv[i]);
            return 2;
        }
    }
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
    if (offline) {
        Resolver rr;
        if (!resolve_at_root(&m, root, true, false, &rr, &err)) {
            free(root);
            manifest_free(&m);
            pkg_err_print(&err, json);
            return 1;
        }
        lockt = lock_text(&rr);
        resolver_free(&rr);
        {
            char *lp = p_join(root, "lang.lock");
            if (!p_write_atomic(lp, lockt, strlen(lockt))) {
                pkg_err(&err, "E0346", "cannot write lang.lock");
                free(lp);
                free(lockt);
                free(root);
                manifest_free(&m);
                pkg_err_print(&err, json);
                return 1;
            }
            free(lp);
        }
    } else if (!regenerate_lock(&m, root, true, &err, &lockt)) {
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
            fprintf(stderr, "aegir: error: unknown tree option '%s'\n", argv[i]);
            return 2;
        }
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    if (!resolve_at_root(&m, ".", offline, false, &r, &err)) {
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
            fprintf(stderr, "aegir: error: unknown fetch option '%s'\n", argv[i]);
            return 2;
        }
    }
    if (!parse_manifest(".", &m, &err)) {
        pkg_err_print(&err, json);
        return 1;
    }
    if (!resolve_at_root(&m, ".", offline, !offline, &r, &err)) {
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
            fprintf(stderr, "aegir: error: unknown vendor option '%s'\n", argv[i]);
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
    if (!resolve_at_root(&m, root, offline, !offline, &r, &err)) {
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
            char *vpc = p_canon_dir(vp);
            bool same = vpc != NULL && strcmp(vpc, r.items[k].canon) == 0;
            free(vpc);
            if (!same && !copy_tree(r.items[k].canon, vp, &err)) {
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

static bool dir_has_symlink_rec(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    if (d == NULL) return true;
    while ((de = readdir(d)) != NULL) {
        char full[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        if (snprintf(full, sizeof(full), "%s/%s", dir, de->d_name) >=
            (int)sizeof(full)) {
            closedir(d);
            return true;
        }
        if (lstat(full, &sb) != 0) {
            closedir(d);
            return true;
        }
        if (S_ISLNK(sb.st_mode)) {
            closedir(d);
            return true;
        }
        if (S_ISDIR(sb.st_mode) && dir_has_symlink_rec(full)) {
            closedir(d);
            return true;
        }
    }
    closedir(d);
    return false;
}

static int cmd_pkg_audit(int argc, char **argv) {
    bool json = false;
    bool offline = false;
    int i;
    Manifest m;
    Resolver r;
    PkgErr err;
    char *root = NULL;
    char *lock_path = NULL;
    char *expected = NULL;
    char *existing = NULL;
    size_t elen = 0;
    bool have_vendor = false;
    memset(&err, 0, sizeof(err));
    memset(&r, 0, sizeof(r));
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = true;
        else if (strcmp(argv[i], "--offline") == 0) offline = true;
        else if (strcmp(argv[i], "--locked") == 0) {
            /* audit always verifies the lock */
        }
        else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "aegir: error: unknown audit option '%s'\n", argv[i]);
            return 2;
        } else {
            fprintf(stderr, "aegir: error: unexpected argument '%s'\n", argv[i]);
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
    if (!resolve_at_root(&m, root, offline, false, &r, &err)) {
        free(root);
        manifest_free(&m);
        pkg_err_print(&err, json);
        return 1;
    }
    expected = lock_text(&r);
    lock_path = p_join(root, "lang.lock");
    if (!p_is_file(lock_path)) {
        pkg_err(&err, "E0346", "lang.lock is missing");
        goto fail;
    }
    if (!p_read_file(lock_path, &existing, &elen) ||
        strcmp(existing, expected) != 0) {
        pkg_err(&err, "E0346", "lang.lock is out of date");
        goto fail;
    }
    {
        char *vendor_root = p_join(root, "vendor");
        if (p_is_dir(vendor_root)) {
            have_vendor = true;
            if (dir_has_symlink_rec(vendor_root)) {
                free(vendor_root);
                pkg_err(&err, "E0346", "audit: vendor tree contains a symlink");
                goto fail;
            }
            {
                char *sums = p_join(vendor_root, "checksums.txt");
                if (p_is_file(sums)) {
                    char *data = NULL;
                    size_t len = 0;
                    char *line;
                    char *save = NULL;
                    if (!p_read_file(sums, &data, &len)) {
                        free(sums);
                        free(vendor_root);
                        pkg_err(&err, "E0346", "audit: cannot read vendor checksums");
                        goto fail;
                    }
                    line = strtok_r(data, "\n", &save);
                    while (line != NULL) {
                        char name[64];
                        char hash[96];
                        if (sscanf(line, "%63s %95s", name, hash) == 2) {
                            char *vp = p_join(vendor_root, name);
                            char *vh = hash_tree(vp);
                            if (vh == NULL || strcmp(vh, hash) != 0) {
                                free(vh);
                                free(vp);
                                free(data);
                                free(sums);
                                free(vendor_root);
                                pkg_err(&err, "E0346",
                                        "audit: vendor checksum mismatch for '%s'",
                                        name);
                                goto fail;
                            }
                            free(vh);
                            free(vp);
                        }
                        line = strtok_r(NULL, "\n", &save);
                    }
                    free(data);
                }
                free(sums);
            }
            for (i = 0; i < (int)r.count; i++) {
                char *vp = p_join(vendor_root, r.items[i].name);
                if (p_is_dir(vp)) {
                    char *vh = hash_tree(vp);
                    if (vh == NULL || strcmp(vh, r.items[i].hash) != 0) {
                        free(vh);
                        free(vp);
                        free(vendor_root);
                        pkg_err(&err, "E0346",
                                "audit: vendored dependency '%s' hash mismatch",
                                r.items[i].name);
                        goto fail;
                    }
                    free(vh);
                }
                free(vp);
            }
        }
        free(vendor_root);
    }
    if (json) {
        printf("{\"schema_version\":1,\"ok\":true,\"checked\":%zu,\"lock\":true,\"vendor\":%s}\n",
               r.count, have_vendor ? "true" : "false");
    } else {
        printf("audit: OK (%zu dependencies, lock verified%s)\n", r.count,
               have_vendor ? ", vendor verified" : "");
    }
    free(existing);
    free(lock_path);
    free(expected);
    free(root);
    resolver_free(&r);
    manifest_free(&m);
    return 0;
fail:
    free(existing);
    free(lock_path);
    free(expected);
    free(root);
    resolver_free(&r);
    manifest_free(&m);
    pkg_err_print(&err, json);
    return 1;
}

bool pkg_is_command(const char *cmd) {
    return strcmp(cmd, "add") == 0 || strcmp(cmd, "remove") == 0 ||
           strcmp(cmd, "update") == 0 || strcmp(cmd, "tree") == 0 ||
           strcmp(cmd, "fetch") == 0 || strcmp(cmd, "vendor") == 0 ||
           strcmp(cmd, "audit") == 0;
}

int cmd_pkg(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "aegir: error: missing package command\n");
        return 2;
    }
    if (strcmp(argv[1], "add") == 0) return cmd_pkg_add(argc, argv);
    if (strcmp(argv[1], "remove") == 0) return cmd_pkg_remove(argc, argv);
    if (strcmp(argv[1], "update") == 0) return cmd_pkg_update(argc, argv);
    if (strcmp(argv[1], "tree") == 0) return cmd_pkg_tree(argc, argv);
    if (strcmp(argv[1], "fetch") == 0) return cmd_pkg_fetch(argc, argv);
    if (strcmp(argv[1], "vendor") == 0) return cmd_pkg_vendor(argc, argv);
    if (strcmp(argv[1], "audit") == 0) return cmd_pkg_audit(argc, argv);
    fprintf(stderr, "aegir: error: unknown package command '%s'\n", argv[1]);
    return 2;
}
