#include "tools/testcmd.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <regex.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "common/util.h"

#define MAX_OUTPUT_BYTES ((size_t)1024u * 1024u)

static bool parse_long_strict(const char *s, long *out) {
    char *end = NULL;
    long v;
    if (s == NULL) return false;
    while (*s == ' ' || *s == '\t') s++;
    errno = 0;
    v = strtol(s, &end, 10);
    if (end == s || errno != 0) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') end++;
    if (*end != '\0') return false;
    *out = v;
    return true;
}

static bool parse_int_strict(const char *s, int *out) {
    long v;
    if (!parse_long_strict(s, &v) || v < INT_MIN || v > INT_MAX) return false;
    *out = (int)v;
    return true;
}

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_add(StrBuf *b, const char *s, size_t n) {
    if (b->data == NULL || b->len + n + 1u > b->cap) {
        size_t nc = b->cap == 0 ? 256 : b->cap;
        while (nc < b->len + n + 1u) nc *= 2;
        b->data = (char *)xrealloc_or_fatal(b->data, nc);
        b->cap = nc;
    }
    if (n > 0) {
        memcpy(b->data + b->len, s, n);
        b->len += n;
    }
    b->data[b->len] = '\0';
}

static void sb_puts(StrBuf *b, const char *s) {
    sb_add(b, s, strlen(s));
}

typedef struct TestFile {
    char *path;
    char *name;
    char *source;
    size_t source_len;
} TestFile;

typedef struct TestList {
    TestFile *items;
    size_t count;
    size_t cap;
} TestList;

static void testlist_add(TestList *l, const char *path, const char *name,
                         const char *src, size_t len) {
    if (l->count == l->cap) {
        size_t nc = l->cap == 0 ? 32 : l->cap * 2;
        l->items = (TestFile *)xrealloc_or_fatal(l->items,
                                                 nc * sizeof(TestFile));
        l->cap = nc;
    }
    l->items[l->count].path = strdup(path);
    l->items[l->count].name = strdup(name);
    l->items[l->count].source = (char *)malloc(len + 1u);
    memcpy(l->items[l->count].source, src, len);
    l->items[l->count].source[len] = '\0';
    l->items[l->count].source_len = len;
    l->count++;
}

static void testlist_free(TestList *l) {
    size_t i;
    for (i = 0; i < l->count; i++) {
        free(l->items[i].path);
        free(l->items[i].name);
        free(l->items[i].source);
    }
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static int cmp_testfile(const void *a, const void *b) {
    return strcmp(((const TestFile *)a)->name, ((const TestFile *)b)->name);
}

static bool read_file(const char *path, char **out, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    StrBuf b;
    char buf[4096];
    size_t n;
    memset(&b, 0, sizeof(b));
    if (f == NULL) return false;
    for (;;) {
        n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        sb_add(&b, buf, n);
        if (n < sizeof(buf)) break;
    }
    if (ferror(f)) {
        fclose(f);
        free(b.data);
        return false;
    }
    fclose(f);
    if (b.data == NULL) {
        b.data = (char *)xmalloc_or_fatal(1);
        b.data[0] = '\0';
    }
    *out = b.data;
    *out_len = b.len;
    return true;
}

static void collect_files(const char *path, const char *name_prefix,
                          TestList *out, bool docs_mode);

/* Files found in a directory are tests when they say so: a directive comment
   or a `_test.agr` name. The rest are modules and programs. */
static bool is_test_source(const char *name, const char *src) {
    static const char *const directives[] = {
        "// test:", "// expect", "// no_run", "// native-only"
    };
    static const char suffix[] = "_test.agr";
    size_t n = strlen(name);
    if (n >= sizeof(suffix) - 1u &&
        strcmp(name + n - (sizeof(suffix) - 1u), suffix) == 0) {
        return true;
    }
    while (src != NULL) {
        size_t i;
        for (i = 0; i < sizeof(directives) / sizeof(directives[0]); i++) {
            if (strncmp(src, directives[i], strlen(directives[i])) == 0) {
                return true;
            }
        }
        src = strchr(src, '\n');
        if (src != NULL) src++;
    }
    return false;
}

static void collect_dir(const char *dir, const char *name_prefix,
                        TestList *out, bool docs_mode) {
    DIR *d = opendir(dir);
    struct dirent *de;
    if (d == NULL) return;
    while ((de = readdir(d)) != NULL) {
        char p[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        if (snprintf(p, sizeof(p), "%s/%s", dir, de->d_name) >=
            (int)sizeof(p)) {
            continue;
        }
        if (stat(p, &sb) != 0) continue;
        if (S_ISDIR(sb.st_mode)) {
            collect_dir(p, name_prefix, out, docs_mode);
        } else {
            size_t n = strlen(de->d_name);
            if (docs_mode) {
                if (n >= 3 && strcmp(de->d_name + n - 3, ".md") == 0) {
                    collect_files(p, name_prefix, out, true);
                }
            } else if (n >= 4 && strcmp(de->d_name + n - 4, ".agr") == 0) {
                char *src = NULL;
                size_t len = 0;
                if (read_file(p, &src, &len) && is_test_source(p, src)) {
                    testlist_add(out, p, p, src, len);
                }
                free(src);
            }
        }
    }
    closedir(d);
}

static void collect_doc_blocks(const char *path, TestList *out) {
    char *src = NULL;
    size_t len = 0;
    size_t i = 0;
    size_t line_no = 1;
    const char *mark;
    if (!read_file(path, &src, &len)) return;
    while (i < len) {
        size_t ls = i;
        size_t line_len;
        size_t p = 0;
        while (i < len && src[i] != '\n') i++;
        line_len = i - ls;
        while (p < line_len && (src[ls + p] == ' ' || src[ls + p] == '\t')) p++;
        if (line_len - p >= 6 && memcmp(src + ls + p, "```agr", 6) == 0 &&
            (line_len - p == 6 || src[ls + p + 6] == ' ' ||
             src[ls + p + 6] == '\t' || src[ls + p + 6] == '\r')) {
            size_t block_start = line_no + 1;
            StrBuf code;
            memset(&code, 0, sizeof(code));
            if (i < len) i++;
            line_no++;
            while (i < len) {
                size_t s2 = i;
                size_t ll;
                size_t q = 0;
                while (i < len && src[i] != '\n') i++;
                ll = i - s2;
                while (q < ll && (src[s2 + q] == ' ' || src[s2 + q] == '\t')) q++;
                if (ll - q >= 3 && memcmp(src + s2 + q, "```", 3) == 0) {
                    if (i < len) i++;
                    line_no++;
                    break;
                }
                sb_add(&code, src + s2, ll);
                sb_add(&code, "\n", 1);
                if (i < len) i++;
                line_no++;
            }
            if (code.len > 0) {
                char label[4200];
                char modbuf[256];
                const char *mod = NULL;
                bool has_inline_expect = strstr(code.data, "expect:") != NULL ||
                                         strstr(code.data, "no_run") != NULL ||
                                         strstr(code.data, "expect-error:") != NULL ||
                                         strstr(code.data, "expect-exit:") != NULL;
                if (!has_inline_expect && strstr(code.data, "main(") == NULL) {
                    sb_puts(&code, "// no_run: illustrative fragment\n");
                    has_inline_expect = true;
                }
                if (!has_inline_expect) {
                    size_t j = i;
                    size_t look_line = line_no;
                    bool found_output = false;
                    StrBuf outbuf;
                    memset(&outbuf, 0, sizeof(outbuf));
                    /* Skip blank lines, then optional "Expected output:" lines,
                     * then look for a ```text/``` fenced block. */
                    while (j < len) {
                        size_t s3 = j;
                        size_t e3;
                        size_t q = 0;
                        const char *l3;
                        while (j < len && src[j] != '\n') j++;
                        e3 = j;
                        l3 = src + s3;
                        while (q < e3 - s3 && (l3[q] == ' ' || l3[q] == '\t')) q++;
                        if (e3 - s3 == q) {
                            if (j < len) j++;
                            look_line++;
                            continue;
                        }
                        if (strncmp(l3 + q, "Expected output:", 16) == 0) {
                            if (j < len) j++;
                            look_line++;
                            continue;
                        }
                        if (e3 - s3 - q >= 3 &&
                            strncmp(l3 + q, "```", 3) == 0 &&
                            (e3 - s3 - q == 3 ||
                             strncmp(l3 + q + 3, "text", 4) == 0 ||
                             strncmp(l3 + q + 3, "output", 6) == 0)) {
                            if (j < len) j++;
                            look_line++;
                            while (j < len) {
                                size_t s4 = j;
                                size_t e4;
                                size_t q4 = 0;
                                const char *l4;
                                while (j < len && src[j] != '\n') j++;
                                e4 = j;
                                l4 = src + s4;
                                while (q4 < e4 - s4 && (l4[q4] == ' ' || l4[q4] == '\t')) q4++;
                                if (e4 - s4 - q4 >= 3 &&
                                    strncmp(l4 + q4, "```", 3) == 0) {
                                    if (j < len) j++;
                                    look_line++;
                                    break;
                                }
                                sb_puts(&code, "// expect: ");
                                sb_add(&code, l4, e4 - s4);
                                sb_puts(&code, "\n");
                                if (j < len) j++;
                                look_line++;
                            }
                            found_output = true;
                            break;
                        }
                        break;
                    }
                    (void)look_line;
                    free(outbuf.data);
                    (void)found_output;
                }
                mark = strstr(path, "docs/reference/stdlib/");
                if (mark != NULL) {
                    const char *rel = mark + strlen("docs/reference/stdlib/");
                    size_t rl = strlen(rel);
                    size_t k;
                    size_t j = 0;
                    if (rl > 3 && strcmp(rel + rl - 3, ".md") == 0) {
                        rl -= 3;
                        for (k = 0; k < rl && j < sizeof(modbuf) - 3; k++) {
                            if (rel[k] == '/') {
                                modbuf[j++] = ':';
                                modbuf[j++] = ':';
                            } else {
                                modbuf[j++] = rel[k];
                            }
                        }
                        modbuf[j] = '\0';
                        if (strcmp(modbuf, "prelude") != 0 &&
                            strcmp(modbuf, "index") != 0) {
                            mod = modbuf;
                        }
                    }
                }
                {
                    StrBuf full;
                    memset(&full, 0, sizeof(full));
                    if (mod != NULL && strstr(code.data, "import ") == NULL) {
                        sb_puts(&full, "import ");
                        sb_puts(&full, mod);
                        sb_puts(&full, ";\n");
                    }
                    sb_add(&full, code.data, code.len);
                    snprintf(label, sizeof(label), "%s:%zu", path, block_start);
                    testlist_add(out, path, label, full.data, full.len);
                    free(full.data);
                }
            }
            free(code.data);
            continue;
        }
        if (i < len) i++;
        line_no++;
    }
    free(src);
}

static void collect_files(const char *path, const char *name_prefix,
                          TestList *out, bool docs_mode) {
    struct stat sb;
    if (stat(path, &sb) != 0) return;
    if (S_ISDIR(sb.st_mode)) {
        collect_dir(path, name_prefix, out, docs_mode);
        return;
    }
    if (docs_mode) {
        size_t n = strlen(path);
        if (n < 3 || strcmp(path + n - 3, ".md") != 0) return;
        collect_doc_blocks(path, out);
    } else {
        char *src = NULL;
        size_t len = 0;
        if (read_file(path, &src, &len)) {
            testlist_add(out, path, path, src, len);
            free(src);
        }
    }
    (void)name_prefix;
}

static char *self_exe(void) {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (n <= 0) return strdup("/proc/self/exe");
    buf[n] = '\0';
    return strdup(buf);
}

static bool write_text(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return false;
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        return false;
    }
    return fclose(f) == 0;
}

static char *read_limited(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    char *buf;
    size_t n;
    if (f == NULL) return strdup("");
    buf = (char *)malloc(MAX_OUTPUT_BYTES + 1u);
    n = fread(buf, 1, MAX_OUTPUT_BYTES, f);
    fclose(f);
    buf[n] = '\0';
    if (out_len != NULL) *out_len = n;
    return buf;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static int run_cmd(char *const argv[], const char *cwd, const char *out_path,
                   const char *err_path, long timeout_ms, bool *timed_out) {
    pid_t pid = fork();
    int status = 0;
    double start;
    *timed_out = false;
    if (pid < 0) return -1;
    if (pid == 0) {
        int out_fd;
        int err_fd;
        if (cwd != NULL && chdir(cwd) != 0) _exit(126);
        out_fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        err_fd = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (out_fd < 0 || err_fd < 0) _exit(126);
        dup2(out_fd, 1);
        dup2(err_fd, 2);
        close(out_fd);
        close(err_fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    start = now_ms();
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(status)) return WEXITSTATUS(status);
            if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
            return 1;
        }
        if (now_ms() - start > (double)timeout_ms) {
            kill(pid, SIGKILL);
            (void)waitpid(pid, &status, 0);
            *timed_out = true;
            return 124;
        }
        {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 2000000L;
            nanosleep(&ts, NULL);
        }
    }
}

typedef struct Expected {
    StrBuf out;
    StrBuf err;
    int exit_code;
    char *error_code;
    char *error_span;
    char *lint_code;
    bool no_run;
    bool native_only;
} Expected;

static void parse_directive_text(const char *c, size_t cl, Expected *ex) {
    while (cl > 0 && (*c == ' ' || *c == '\t')) { c++; cl--; }
    if (cl >= 12 && memcmp(c, "expect-exit:", 12) == 0) {
        char num[32];
        size_t n = cl - 12 < sizeof(num) - 1u ? cl - 12 : sizeof(num) - 1u;
        memcpy(num, c + 12, n);
        num[n] = '\0';
        {
            int v = 0;
            ex->exit_code = parse_int_strict(num, &v) ? v : 0;
        }
    } else if (cl >= 18 && memcmp(c, "expect-error-span:", 18) == 0) {
        size_t n = cl - 18;
        const char *v = c + 18;
        while (n > 0 && (*v == ' ' || *v == '\t')) { v++; n--; }
        while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' ||
                         v[n - 1] == '\r')) {
            n--;
        }
        free(ex->error_span);
        ex->error_span = (char *)malloc(n + 1u);
        memcpy(ex->error_span, v, n);
        ex->error_span[n] = '\0';
    } else if (cl >= 13 && memcmp(c, "expect-error:", 13) == 0) {
        size_t n = cl - 13;
        const char *v = c + 13;
        while (n > 0 && (*v == ' ' || *v == '\t')) { v++; n--; }
        while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' ||
                         v[n - 1] == '\r')) {
            n--;
        }
        free(ex->error_code);
        ex->error_code = (char *)malloc(n + 1u);
        memcpy(ex->error_code, v, n);
        ex->error_code[n] = '\0';
    } else if (cl >= 14 && memcmp(c, "expect-stderr:", 14) == 0) {
        size_t n = cl - 14;
        const char *v = c + 14;
        while (n > 0 && (*v == ' ' || *v == '\t')) { v++; n--; }
        while (n > 0 && v[n - 1] == '\r') n--;
        sb_add(&ex->err, v, n);
        sb_add(&ex->err, "\n", 1);
    } else if (cl >= 7 && memcmp(c, "expect:", 7) == 0) {
        size_t n = cl - 7;
        const char *v = c + 7;
        /* One separating space; further leading spaces are output. */
        if (n > 0 && *v == ' ') { v++; n--; }
        while (n > 0 && v[n - 1] == '\r') n--;
        sb_add(&ex->out, v, n);
        sb_add(&ex->out, "\n", 1);
    } else if (cl >= 12 && memcmp(c, "expect-lint:", 12) == 0) {
        size_t n = cl - 12;
        const char *v = c + 12;
        while (n > 0 && (*v == ' ' || *v == '\t')) { v++; n--; }
        while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' ||
                         v[n - 1] == '\r')) {
            n--;
        }
        free(ex->lint_code);
        ex->lint_code = (char *)malloc(n + 1u);
        memcpy(ex->lint_code, v, n);
        ex->lint_code[n] = '\0';
    } else if (cl >= 11 && memcmp(c, "native-only", 11) == 0) {
        ex->native_only = true;
    } else if (cl >= 6 && memcmp(c, "no_run", 6) == 0) {
        ex->no_run = true;
    }
}

static void parse_expected(const char *src, size_t len, Expected *ex) {
    size_t i = 0;
    memset(ex, 0, sizeof(*ex));
    ex->exit_code = 0;
    while (i < len) {
        size_t ls = i;
        size_t le;
        const char *line;
        size_t ll;
        size_t k;
        while (i < len && src[i] != '\n') i++;
        le = i;
        if (i < len) i++;
        line = src + ls;
        ll = le - ls;
        /* Find a // comment anywhere on the line (outside strings is not
         * necessary: directive text only appears in comments in tests). */
        for (k = 0; k + 1 < ll; k++) {
            if (line[k] == '/' && line[k + 1] == '/') {
                parse_directive_text(line + k + 2, ll - k - 2, ex);
                break;
            }
            if (line[k] == '"') {
                k++;
                while (k < ll) {
                    if (line[k] == '\\') { k += 2; continue; }
                    if (line[k] == '"') break;
                    k++;
                }
            }
        }
    }
    if (ex->out.data == NULL) ex->out.data = strdup("");
    if (ex->err.data == NULL) ex->err.data = strdup("");
}

static bool str_contains_err_code(const char *stderr_text, const char *code) {
    char pat[64];
    snprintf(pat, sizeof(pat), "error[%s]:", code);
    return strstr(stderr_text, pat) != NULL;
}

static bool check_span(const char *stderr_text, const char *span) {
    const char *marker = strstr(stderr_text, ": error[");
    const char *line_start;
    const char *line_end;
    const char *col_start;
    char *end = NULL;
    long line;
    long col;
    if (span == NULL || span[0] == '\0') return true;
    if (marker == NULL) marker = strstr(stderr_text, ": warning[");
    if (marker == NULL) return false;
    col_start = marker;
    while (col_start > stderr_text && col_start[-1] != ':') col_start--;
    if (col_start == stderr_text) return false;
    line_end = col_start - 1;
    line_start = line_end;
    while (line_start > stderr_text && line_start[-1] != ':') line_start--;
    if (line_start == stderr_text) return false;
    errno = 0;
    line = strtol(line_start, &end, 10);
    if (errno != 0 || end != line_end) return false;
    errno = 0;
    col = strtol(col_start, &end, 10);
    if (errno != 0 || end != marker) return false;
    {
        int want_line = 0;
        int want_col = 0;
        const char *p = span;
        errno = 0;
        want_line = (int)strtol(p, &end, 10);
        if (errno != 0 || end == p || *end != ':') return true;
        p = end + 1;
        errno = 0;
        want_col = (int)strtol(p, &end, 10);
        if (errno != 0 || end == p) return true;
        return line == (long)want_line && col == (long)want_col;
    }
}

static bool stderr_matches(const char *actual, const char *expected,
                           int exit_code) {
    size_t elen = strlen(expected);
    size_t alen = strlen(actual);
    if (exit_code == 101) {
        if (alen < elen) return false;
        if (elen > 0 && memcmp(actual, expected, elen) != 0) return false;
        {
            size_t i = elen;
            while (i < alen) {
                size_t j = i;
                while (j < alen && actual[j] != '\n') j++;
                if (actual[j] == '\n') j++;
                if (j - i >= 5 && memcmp(actual + i, "  at ", 5) == 0) {
                    /* ok */
                } else if (j - i >= 7 && memcmp(actual + i, "  ... ", 6) == 0) {
                    /* ok */
                } else {
                    return false;
                }
                i = j;
            }
        }
        return true;
    }
    return alen == elen && (elen == 0 || memcmp(actual, expected, elen) == 0);
}

static bool remove_dir_recursive(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    if (d == NULL) return false;
    while ((de = readdir(d)) != NULL) {
        char p[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
        if (lstat(p, &sb) == 0 && S_ISDIR(sb.st_mode)) {
            (void)remove_dir_recursive(p);
        } else {
            (void)unlink(p);
        }
    }
    closedir(d);
    return rmdir(dir) == 0;
}

static void json_escape(const char *s) {
    size_t i;
    putchar('"');
    for (i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            putchar('\\');
            putchar((int)c);
        } else if (c == '\n') fputs("\\n", stdout);
        else if (c == '\r') fputs("\\r", stdout);
        else if (c == '\t') fputs("\\t", stdout);
        else if (c < 0x20) printf("\\u%04x", (unsigned)c);
        else putchar((int)c);
    }
    putchar('"');
}

int cmd_test(int argc, char **argv) {
    bool json = false;
    bool docs = false;
    bool native = false;
    const char *pattern = NULL;
    const char *paths[64];
    size_t npaths = 0;
    int i = 2;
    TestList list;
    char *exe;
    long timeout_ms = 20000;
    size_t passed = 0;
    size_t failed = 0;
    size_t skipped = 0;
    size_t idx;
    const char *env_to = getenv("LANG_TEST_TIMEOUT_MS");
    memset(&list, 0, sizeof(list));
    if (env_to != NULL) {
        long parsed = 0;
        if (parse_long_strict(env_to, &parsed)) {
            timeout_ms = parsed;
        }
    }
    if (timeout_ms <= 0) timeout_ms = 20000;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("usage: aegir test [paths...] [-run <regex>] [--docs] "
                   "[--native] [--json]\n");
            return 0;
        }
        if (strcmp(a, "--json") == 0) json = true;
        else if (strcmp(a, "--docs") == 0) docs = true;
        else if (strcmp(a, "--native") == 0) native = true;
        else if ((strcmp(a, "-run") == 0 || strcmp(a, "--run") == 0) && i + 1 < argc) {
            pattern = argv[++i];
        } else if (strncmp(a, "-run=", 5) == 0) pattern = a + 5;
        else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "aegir: error: unknown option '%s'\n", a);
            return 2;
        } else {
            if (npaths >= 64) {
                fprintf(stderr, "aegir: error: too many paths\n");
                return 2;
            }
            paths[npaths++] = a;
        }
    }
    if (docs) {
        collect_files("docs", NULL, &list, true);
        collect_files("README.md", NULL, &list, true);
    } else if (npaths > 0) {
        for (idx = 0; idx < npaths; idx++) {
            collect_files(paths[idx], NULL, &list, false);
        }
    } else {
        collect_files("tests/conformance", NULL, &list, false);
        collect_files("tests/stdlib", NULL, &list, false);
        collect_files("examples", NULL, &list, false);
    }
    if (list.count > 1) {
        qsort(list.items, list.count, sizeof(TestFile), cmp_testfile);
    }
    exe = self_exe();
    if (json) {
        printf("{\"schema_version\":1,\"tests\":[");
    }
    {
        bool first = true;
        regex_t re;
        bool have_re = false;
        if (pattern != NULL) {
            if (regcomp(&re, pattern, REG_EXTENDED | REG_NOSUB) != 0) {
                fprintf(stderr, "aegir: error: invalid -run pattern\n");
                free(exe);
                testlist_free(&list);
                return 2;
            }
            have_re = true;
        }
        for (idx = 0; idx < list.count; idx++) {
            TestFile *tf = &list.items[idx];
            Expected ex;
            char tmpdir[] = "/tmp/aegir-test-XXXXXX";
            char test_path[PATH_MAX];
            bool in_place = true;
            char out_path[4300];
            char err_path[4300];
            char *out_data;
            char *err_data;
            int rc;
            bool timed_out = false;
            const char *status = "pass";
            char reason[512];
            reason[0] = '\0';
            if (have_re && regexec(&re, tf->name, 0, NULL, 0) != 0) {
                continue;
            }
            parse_expected(tf->source, tf->source_len, &ex);
            if (ex.no_run) {
                skipped++;
                status = "skip";
                snprintf(reason, sizeof(reason), "no_run");
                goto report;
            }
            if (ex.native_only && !native) {
                skipped++;
                status = "skip";
                snprintf(reason, sizeof(reason), "native-only");
                goto report;
            }
            if (mkdtemp(tmpdir) == NULL) {
                fprintf(stderr, "aegir: error: cannot create temp dir\n");
                free(ex.out.data);
                free(ex.err.data);
                free(ex.error_code);
                free(ex.error_span);
                free(ex.lint_code);
                break;
            }
            /* A file runs in place, with the temporary directory as working
               directory, so that it can import the modules beside it. Doc
               examples have no file of their own. */
            if (docs || realpath(tf->path, test_path) == NULL) {
                snprintf(test_path, sizeof(test_path), "%s/test.agr", tmpdir);
                in_place = false;
            }
            snprintf(out_path, sizeof(out_path), "%s/out", tmpdir);
            snprintf(err_path, sizeof(err_path), "%s/err", tmpdir);
            if (!in_place &&
                !write_text(test_path, tf->source, tf->source_len)) {
                snprintf(reason, sizeof(reason), "cannot write test file");
                status = "fail";
                failed++;
                (void)remove_dir_recursive(tmpdir);
                goto cleanup_exp;
            }
            if (ex.lint_code != NULL) {
                char *args[5];
                char pat[32];
                args[0] = exe;
                args[1] = (char *)"lint";
                args[2] = test_path;
                args[3] = NULL;
                rc = run_cmd(args, tmpdir, out_path, err_path, timeout_ms,
                             &timed_out);
                out_data = read_limited(out_path, NULL);
                err_data = read_limited(err_path, NULL);
                snprintf(pat, sizeof(pat), "[%s]", ex.lint_code);
                if (timed_out) {
                    snprintf(reason, sizeof(reason), "timeout");
                    status = "fail";
                } else if (rc != 1) {
                    snprintf(reason, sizeof(reason),
                             "lint exit %d, expected 1", rc);
                    status = "fail";
                } else if (strstr(err_data, pat) == NULL) {
                    snprintf(reason, sizeof(reason),
                             "missing lint diagnostic %s", ex.lint_code);
                    status = "fail";
                }
                free(out_data);
                free(err_data);
            } else if (ex.error_code != NULL) {
                char *args[5];
                args[0] = exe;
                args[1] = (char *)"check";
                args[2] = test_path;
                args[3] = NULL;
                rc = run_cmd(args, tmpdir, out_path, err_path, timeout_ms,
                             &timed_out);
                out_data = read_limited(out_path, NULL);
                err_data = read_limited(err_path, NULL);
                if (timed_out) {
                    snprintf(reason, sizeof(reason), "timeout");
                    status = "fail";
                } else if (rc != 1) {
                    snprintf(reason, sizeof(reason), "check exit %d, expected 1", rc);
                    status = "fail";
                } else if (out_data[0] != '\0') {
                    snprintf(reason, sizeof(reason), "check produced stdout on error");
                    status = "fail";
                } else if (!str_contains_err_code(err_data, ex.error_code)) {
                    snprintf(reason, sizeof(reason), "missing diagnostic %s", ex.error_code);
                    status = "fail";
                } else if (!check_span(err_data, ex.error_span)) {
                    snprintf(reason, sizeof(reason), "diagnostic span mismatch (expected %s)", ex.error_span != NULL ? ex.error_span : "");
                    status = "fail";
                }
                free(out_data);
                free(err_data);
            } else if (ex.native_only) {
                char *nargs[6];
                int nn = 0;
                nargs[nn++] = exe;
                nargs[nn++] = (char *)"run";
                nargs[nn++] = (char *)"--release";
                nargs[nn++] = test_path;
                nargs[nn] = NULL;
                rc = run_cmd(nargs, tmpdir, out_path, err_path,
                             timeout_ms, &timed_out);
                out_data = read_limited(out_path, NULL);
                err_data = read_limited(err_path, NULL);
                if (timed_out) {
                    snprintf(reason, sizeof(reason), "native timeout");
                    status = "fail";
                } else if (rc != ex.exit_code) {
                    snprintf(reason, sizeof(reason),
                             "native exit %d, expected %d", rc,
                             ex.exit_code);
                    status = "fail";
                } else if (strlen(out_data) != strlen(ex.out.data) ||
                           memcmp(out_data, ex.out.data,
                                  strlen(ex.out.data)) != 0) {
                    snprintf(reason, sizeof(reason), "native stdout mismatch");
                    status = "fail";
                } else if (!stderr_matches(err_data, ex.err.data,
                                           ex.exit_code)) {
                    snprintf(reason, sizeof(reason), "native stderr mismatch");
                    status = "fail";
                }
                free(out_data);
                free(err_data);
            } else {
                char *args[6];
                int n = 0;
                args[n++] = exe;
                args[n++] = (char *)"run";
                args[n++] = test_path;
                args[n] = NULL;
                rc = run_cmd(args, tmpdir, out_path, err_path, timeout_ms,
                             &timed_out);
                out_data = read_limited(out_path, NULL);
                err_data = read_limited(err_path, NULL);
                if (timed_out) {
                    snprintf(reason, sizeof(reason), "timeout");
                    status = "fail";
                } else if (rc != ex.exit_code) {
                    snprintf(reason, sizeof(reason), "exit %d, expected %d", rc, ex.exit_code);
                    status = "fail";
                } else if (strlen(out_data) != strlen(ex.out.data) ||
                           memcmp(out_data, ex.out.data, strlen(ex.out.data)) != 0) {
                    snprintf(reason, sizeof(reason), "stdout mismatch");
                    status = "fail";
                } else if (!stderr_matches(err_data, ex.err.data, ex.exit_code)) {
                    snprintf(reason, sizeof(reason), "stderr mismatch");
                    status = "fail";
                }
                free(out_data);
                free(err_data);
                if (status[0] == 'p' && native) {
                    char *nargs[6];
                    int nn = 0;
                    int nrc;
                    nargs[nn++] = exe;
                    nargs[nn++] = (char *)"run";
                    nargs[nn++] = (char *)"--release";
                    nargs[nn++] = test_path;
                    nargs[nn] = NULL;
                    nrc = run_cmd(nargs, tmpdir, out_path, err_path,
                                  timeout_ms, &timed_out);
                    out_data = read_limited(out_path, NULL);
                    err_data = read_limited(err_path, NULL);
                    if (timed_out) {
                        snprintf(reason, sizeof(reason), "native timeout");
                        status = "fail";
                    } else if (nrc != rc) {
                        snprintf(reason, sizeof(reason), "native exit %d differs from VM %d", nrc, rc);
                        status = "fail";
                    } else if (strlen(out_data) != strlen(ex.out.data) ||
                               memcmp(out_data, ex.out.data, strlen(ex.out.data)) != 0) {
                        snprintf(reason, sizeof(reason), "native stdout mismatch");
                        status = "fail";
                    } else if (!stderr_matches(err_data, ex.err.data, ex.exit_code)) {
                        snprintf(reason, sizeof(reason), "native stderr mismatch");
                        status = "fail";
                    }
                    free(out_data);
                    free(err_data);
                }
            }
            (void)remove_dir_recursive(tmpdir);
        cleanup_exp:
            if (status[0] == 'p') passed++;
            else {
                failed++;
                if (!json) {
                    printf("FAIL %s: %s\n", tf->name, reason);
                }
            }
        report:
            if (status[0] == 'p' && !json) {
                printf("PASS %s\n", tf->name);
            } else if (status[0] == 's' && !json) {
                printf("SKIP %s: %s\n", tf->name, reason);
            }
            if (json) {
                printf("%s{\"name\":", first ? "" : ",");
                first = false;
                json_escape(tf->name);
                printf(",\"status\":\"%s\"", status);
                if (reason[0] != '\0') {
                    printf(",\"reason\":");
                    json_escape(reason);
                }
                printf("}");
            }
            free(ex.out.data);
            free(ex.err.data);
            free(ex.error_code);
            free(ex.error_span);
            free(ex.lint_code);
        }
        if (have_re) regfree(&re);
    }
    if (json) {
        printf("],\"passed\":%zu,\"failed\":%zu,\"skipped\":%zu,\"ok\":%s}\n",
               passed, failed, skipped, failed == 0 ? "true" : "false");
    } else if (!docs || true) {
        printf("%zu passed, %zu failed, %zu skipped\n", passed, failed, skipped);
    }
    free(exe);
    testlist_free(&list);
    return failed == 0 ? 0 : 1;
}
