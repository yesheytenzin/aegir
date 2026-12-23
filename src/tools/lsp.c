#include "tools/lsp.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/diag.h"
#include "common/io.h"
#include "common/util.h"
#include "driver/frontend.h"
#include "sema/sema.h"
#include "tools/fmt.h"
#include "tools/lint.h"

#define LSP_MAX_MESSAGE ((size_t)8u * 1024u * 1024u)
#define LSP_MAX_JSON_DEPTH 128u

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_add(StrBuf *b, const char *s, size_t n) {
    if (b->len + n + 1u > b->cap) {
        size_t nc = b->cap == 0 ? 256 : b->cap;
        while (nc < b->len + n + 1u) nc *= 2;
        b->data = (char *)xrealloc_or_fatal(b->data, nc);
        b->cap = nc;
    }
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

/* ------------------------------------------------------------------ */
/* JSON                                                                */
/* ------------------------------------------------------------------ */

typedef enum JKind {
    J_NULL = 0,
    J_BOOL,
    J_NUM,
    J_STR,
    J_ARR,
    J_OBJ
} JKind;

typedef struct JVal JVal;

struct JVal {
    JKind kind;
    bool b;
    double num;
    char *str;
    size_t str_len;
    JVal **items;
    char **keys;
    size_t n;
};

static void jval_free(JVal *v) {
    size_t i;
    if (v == NULL) return;
    free(v->str);
    for (i = 0; i < v->n; i++) {
        jval_free(v->items[i]);
        if (v->keys != NULL) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v);
}

typedef struct JParser {
    const char *s;
    size_t len;
    size_t pos;
    size_t depth;
    bool error;
} JParser;

static void jp_ws(JParser *p) {
    while (p->pos < p->len && (p->s[p->pos] == ' ' || p->s[p->pos] == '\t' ||
                               p->s[p->pos] == '\r' || p->s[p->pos] == '\n')) {
        p->pos++;
    }
}

static int jp_hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void sb_put_utf8(StrBuf *b, uint32_t cp);

static char *jp_string(JParser *p, size_t *out_len) {
    StrBuf b;
    memset(&b, 0, sizeof(b));
    if (p->pos >= p->len || p->s[p->pos] != '"') {
        p->error = true;
        return NULL;
    }
    p->pos++;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];
        if (c == '"') {
            if (b.data == NULL) b.data = strdup("");
            if (out_len != NULL) *out_len = b.len;
            return b.data;
        }
        if (c == '\\') {
            if (p->pos >= p->len) { p->error = true; free(b.data); return NULL; }
            c = (unsigned char)p->s[p->pos++];
            switch (c) {
            case '"': sb_add(&b, "\"", 1); break;
            case '\\': sb_add(&b, "\\", 1); break;
            case '/': sb_add(&b, "/", 1); break;
            case 'b': sb_add(&b, "\b", 1); break;
            case 'f': sb_add(&b, "\f", 1); break;
            case 'n': sb_add(&b, "\n", 1); break;
            case 'r': sb_add(&b, "\r", 1); break;
            case 't': sb_add(&b, "\t", 1); break;
            case 'u': {
                uint32_t cp = 0;
                int k;
                if (p->pos + 4 > p->len) { p->error = true; free(b.data); return NULL; }
                for (k = 0; k < 4; k++) {
                    int h = jp_hex(p->s[p->pos + (size_t)k]);
                    if (h < 0) { p->error = true; free(b.data); return NULL; }
                    cp = (cp << 4) | (uint32_t)h;
                }
                p->pos += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && p->pos + 6 <= p->len &&
                    p->s[p->pos] == '\\' && p->s[p->pos + 1] == 'u') {
                    uint32_t lo = 0;
                    for (k = 0; k < 4; k++) {
                        int h = jp_hex(p->s[p->pos + 2 + (size_t)k]);
                        if (h < 0) { lo = 0; break; }
                        lo = (lo << 4) | (uint32_t)h;
                    }
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                        p->pos += 6;
                    }
                }
                sb_put_utf8(&b, cp);
                break;
            }
            default:
                p->error = true;
                free(b.data);
                return NULL;
            }
        } else if (c < 0x20) {
            p->error = true;
            free(b.data);
            return NULL;
        } else {
            sb_add(&b, (const char *)&c, 1);
        }
    }
    p->error = true;
    free(b.data);
    return NULL;
}

static JVal *jp_value(JParser *p);

static JVal *jp_new(JKind k) {
    JVal *v = (JVal *)calloc(1, sizeof(JVal));
    if (v != NULL) v->kind = k;
    return v;
}

static JVal *jp_value(JParser *p) {
    if (p->depth > LSP_MAX_JSON_DEPTH) {
        p->error = true;
        return NULL;
    }
    jp_ws(p);
    if (p->pos >= p->len) {
        p->error = true;
        return NULL;
    }
    switch (p->s[p->pos]) {
    case 'n':
        if (p->len - p->pos >= 4 && memcmp(p->s + p->pos, "null", 4) == 0) {
            p->pos += 4;
            return jp_new(J_NULL);
        }
        p->error = true;
        return NULL;
    case 't':
        if (p->len - p->pos >= 4 && memcmp(p->s + p->pos, "true", 4) == 0) {
            JVal *v = jp_new(J_BOOL);
            p->pos += 4;
            if (v != NULL) v->b = true;
            return v;
        }
        p->error = true;
        return NULL;
    case 'f':
        if (p->len - p->pos >= 5 && memcmp(p->s + p->pos, "false", 5) == 0) {
            JVal *v = jp_new(J_BOOL);
            p->pos += 5;
            if (v != NULL) v->b = false;
            return v;
        }
        p->error = true;
        return NULL;
    case '"': {
        JVal *v = jp_new(J_STR);
        if (v == NULL) return NULL;
        v->str = jp_string(p, &v->str_len);
        if (p->error) { jval_free(v); return NULL; }
        return v;
    }
    case '[': {
        JVal *v = jp_new(J_ARR);
        size_t cap = 0;
        if (v == NULL) return NULL;
        p->pos++;
        p->depth++;
        jp_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ']') {
            p->pos++;
            p->depth--;
            return v;
        }
        for (;;) {
            JVal *item;
            if (v->n == cap) {
                size_t nc = cap == 0 ? 8 : cap * 2;
                v->items = (JVal **)xrealloc_or_fatal(v->items,
                                                      nc * sizeof(JVal *));
                cap = nc;
            }
            item = jp_value(p);
            if (item == NULL) { jval_free(v); return NULL; }
            v->items[v->n++] = item;
            jp_ws(p);
            if (p->pos >= p->len) { p->error = true; jval_free(v); return NULL; }
            if (p->s[p->pos] == ',') { p->pos++; continue; }
            if (p->s[p->pos] == ']') { p->pos++; p->depth--; return v; }
            p->error = true;
            jval_free(v);
            return NULL;
        }
    }
    case '{': {
        JVal *v = jp_new(J_OBJ);
        size_t cap = 0;
        if (v == NULL) return NULL;
        p->pos++;
        p->depth++;
        jp_ws(p);
        if (p->pos < p->len && p->s[p->pos] == '}') {
            p->pos++;
            p->depth--;
            return v;
        }
        for (;;) {
            char *key;
            size_t klen = 0;
            JVal *val;
            jp_ws(p);
            key = jp_string(p, &klen);
            if (p->error) { free(key); jval_free(v); return NULL; }
            jp_ws(p);
            if (p->pos >= p->len || p->s[p->pos] != ':') {
                p->error = true;
                free(key);
                jval_free(v);
                return NULL;
            }
            p->pos++;
            val = jp_value(p);
            if (val == NULL) { free(key); jval_free(v); return NULL; }
            if (v->n == cap) {
                size_t nc = cap == 0 ? 8 : cap * 2;
                v->items = (JVal **)xrealloc_or_fatal(v->items,
                                                      nc * sizeof(JVal *));
                v->keys = (char **)xrealloc_or_fatal(v->keys,
                                                     nc * sizeof(char *));
                cap = nc;
            }
            v->keys[v->n] = key;
            v->items[v->n] = val;
            v->n++;
            jp_ws(p);
            if (p->pos >= p->len) { p->error = true; jval_free(v); return NULL; }
            if (p->s[p->pos] == ',') { p->pos++; continue; }
            if (p->s[p->pos] == '}') { p->pos++; p->depth--; return v; }
            p->error = true;
            jval_free(v);
            return NULL;
        }
    }
    default: {
        size_t start = p->pos;
        char tmp[64];
        size_t n;
        JVal *v;
        if (p->s[p->pos] == '-') p->pos++;
        while (p->pos < p->len &&
               (isdigit((unsigned char)p->s[p->pos]) ||
                p->s[p->pos] == '.' || p->s[p->pos] == 'e' ||
                p->s[p->pos] == 'E' || p->s[p->pos] == '+' ||
                p->s[p->pos] == '-')) {
            p->pos++;
        }
        n = p->pos - start;
        if (n == 0 || n >= sizeof(tmp)) {
            p->error = true;
            return NULL;
        }
        memcpy(tmp, p->s + start, n);
        tmp[n] = '\0';
        v = jp_new(J_NUM);
        if (v != NULL) v->num = strtod(tmp, NULL);
        return v;
    }
    }
}

static JVal *json_parse(const char *s, size_t len) {
    JParser p;
    JVal *v;
    memset(&p, 0, sizeof(p));
    p.s = s;
    p.len = len;
    v = jp_value(&p);
    if (v == NULL || p.error) {
        jval_free(v);
        return NULL;
    }
    jp_ws(&p);
    if (p.pos != p.len) {
        jval_free(v);
        return NULL;
    }
    return v;
}

static JVal *jget(const JVal *obj, const char *key) {
    size_t i;
    if (obj == NULL || obj->kind != J_OBJ) return NULL;
    for (i = 0; i < obj->n; i++) {
        if (strcmp(obj->keys[i], key) == 0) return obj->items[i];
    }
    return NULL;
}

static const char *jstr(const JVal *v, size_t *len) {
    if (v == NULL || v->kind != J_STR) return NULL;
    if (len != NULL) *len = v->str_len;
    return v->str;
}

static int jint(const JVal *v, int def) {
    if (v == NULL || v->kind != J_NUM) return def;
    return (int)v->num;
}

static void jw_string(StrBuf *b, const char *s) {
    size_t i;
    sb_add(b, "\"", 1);
    for (i = 0; s != NULL && s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': sb_add(b, "\\\"", 2); break;
        case '\\': sb_add(b, "\\\\", 2); break;
        case '\n': sb_add(b, "\\n", 2); break;
        case '\r': sb_add(b, "\\r", 2); break;
        case '\t': sb_add(b, "\\t", 2); break;
        default:
            if (c < 0x20) {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
                sb_add(b, esc, 6);
            } else {
                sb_add(b, (const char *)&c, 1);
            }
        }
    }
    sb_add(b, "\"", 1);
}

static void jw_int(StrBuf *b, long long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%lld", v);
    sb_add(b, tmp, strlen(tmp));
}

/* ------------------------------------------------------------------ */
/* UTF-8 / UTF-16 positions                                            */
/* ------------------------------------------------------------------ */

static size_t utf8_decode(const uint8_t *s, size_t len, uint32_t *cp) {
    unsigned char b0;
    if (len == 0) { *cp = 0; return 0; }
    b0 = s[0];
    if (b0 < 0x80) { *cp = b0; return 1; }
    if (b0 >= 0xC2 && b0 <= 0xDF && len >= 2 && (s[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b0 & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        return 2;
    }
    if (b0 >= 0xE0 && b0 <= 0xEF && len >= 3 &&
        (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b0 & 0x0F) << 12) |
              ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
        return 3;
    }
    if (b0 >= 0xF0 && b0 <= 0xF4 && len >= 4 &&
        (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
        (s[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b0 & 0x07) << 18) |
              ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

static void sb_put_utf8(StrBuf *b, uint32_t cp) {
    char tmp[4];
    size_t n = 0;
    if (cp < 0x80) {
        tmp[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        tmp[0] = (char)(0xC0 | (cp >> 6));
        tmp[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        tmp[0] = (char)(0xE0 | (cp >> 12));
        tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        tmp[0] = (char)(0xF0 | (cp >> 18));
        tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    sb_add(b, tmp, n);
}

static size_t pos_to_offset(const uint8_t *text, size_t len, int line,
                            int character) {
    size_t i = 0;
    int cur_line = 0;
    int units = 0;
    if (line < 0) line = 0;
    if (character < 0) character = 0;
    while (i < len && cur_line < line) {
        if (text[i] == '\n') cur_line++;
        i++;
    }
    while (i < len && text[i] != '\n') {
        uint32_t cp;
        size_t n;
        int u;
        if (units >= character) break;
        n = utf8_decode(text + i, len - i, &cp);
        if (n == 0) break;
        u = (cp >= 0x10000) ? 2 : 1;
        if (units + u > character) break;
        units += u;
        i += n;
    }
    return i;
}

static void offset_to_pos(const uint8_t *text, size_t len, size_t offset,
                          int *out_line, int *out_char) {
    size_t i = 0;
    int line = 0;
    int units = 0;
    if (offset > len) offset = len;
    while (i < offset) {
        uint32_t cp;
        size_t n;
        if (text[i] == '\n') {
            line++;
            units = 0;
            i++;
            continue;
        }
        n = utf8_decode(text + i, offset - i, &cp);
        if (n == 0) break;
        units += (cp >= 0x10000) ? 2 : 1;
        i += n;
    }
    *out_line = line;
    *out_char = units;
}

/* ------------------------------------------------------------------ */
/* Document store                                                      */
/* ------------------------------------------------------------------ */

typedef struct Doc {
    char *uri;
    char *path;
    uint8_t *text;
    size_t len;
    int version;
    AegirCompile comp;
    bool have_comp;
    Diag diag;
    bool has_diag;
    struct Doc *next;
} Doc;

typedef struct Lsp {
    Doc *docs;
    int log_fd;
    bool shutdown;
    bool exit_requested;
    bool exit_ok;
    char *root_uri;
} Lsp;

static FILE *g_log = NULL;

static void lsp_log(const char *fmt, ...) AEGIR_PRINTF_FMT(1, 2);
static void lsp_log(const char *fmt, ...) {
    va_list ap;
    if (g_log == NULL) return;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static char *uri_to_path(const char *uri) {
    if (strncmp(uri, "file://", 7) != 0) {
        return strdup(uri);
    }
    {
        const char *p = uri + 7;
        StrBuf b;
        memset(&b, 0, sizeof(b));
        /* skip authority if present */
        if (*p == '/') {
            /* file:///path */
        } else {
            const char *slash = strchr(p, '/');
            if (slash != NULL) p = slash;
        }
        while (*p != '\0') {
            if (p[0] == '%' && isxdigit((unsigned char)p[1]) &&
                isxdigit((unsigned char)p[2])) {
                int hi = jp_hex(p[1]);
                int lo = jp_hex(p[2]);
                char c = (char)((hi << 4) | lo);
                sb_add(&b, &c, 1);
                p += 3;
            } else {
                sb_add(&b, p, 1);
                p++;
            }
        }
        if (b.data == NULL) b.data = strdup("");
        return b.data;
    }
}

static char *path_to_uri(const char *path) {
    StrBuf b;
    size_t i;
    memset(&b, 0, sizeof(b));
    sb_add(&b, "file://", 7);
    for (i = 0; path[i] != '\0'; i++) {
        unsigned char c = (unsigned char)path[i];
        if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            sb_add(&b, (const char *)&c, 1);
        } else {
            char esc[4];
            snprintf(esc, sizeof(esc), "%%%02X", (unsigned)c);
            sb_add(&b, esc, 3);
        }
    }
    if (b.data == NULL) b.data = strdup("file://");
    return b.data;
}

static Doc *doc_find(Lsp *l, const char *uri) {
    Doc *d;
    for (d = l->docs; d != NULL; d = d->next) {
        if (strcmp(d->uri, uri) == 0) return d;
    }
    return NULL;
}

static void doc_clear_comp(Doc *d) {
    if (d->have_comp) {
        aegir_compile_destroy(&d->comp);
        d->have_comp = false;
    }
}

static Doc *doc_open(Lsp *l, const char *uri, const char *text, size_t len,
                     int version) {
    Doc *d = doc_find(l, uri);
    if (d == NULL) {
        d = (Doc *)calloc(1, sizeof(Doc));
        d->uri = strdup(uri);
        d->path = uri_to_path(uri);
        d->next = l->docs;
        l->docs = d;
    }
    free(d->text);
    d->text = (uint8_t *)malloc(len + 1u);
    if (len > 0) memcpy(d->text, text, len);
    d->text[len] = '\0';
    d->len = len;
    d->version = version;
    doc_clear_comp(d);
    return d;
}

static void doc_remove(Lsp *l, const char *uri) {
    Doc **pp = &l->docs;
    while (*pp != NULL) {
        Doc *d = *pp;
        if (strcmp(d->uri, uri) == 0) {
            *pp = d->next;
            doc_clear_comp(d);
            free(d->uri);
            free(d->path);
            free(d->text);
            free(d);
            return;
        }
        pp = &d->next;
    }
}

static void doc_analyze(Doc *d) {
    int err_no = 0;
    doc_clear_comp(d);
    memset(&d->diag, 0, sizeof(d->diag));
    d->has_diag = false;
    {
        int rc = aegir_compile_load_text(d->path, d->text, d->len, &d->comp,
                                         &d->diag, &err_no, true);
        if (rc == 0) {
            d->have_comp = true;
            /* An open file may be a library: only building needs `main`. */
            if (aegir_compile_check_library(&d->comp, &d->diag) != 0) {
                d->has_diag = true;
            }
        } else if (rc == 1) {
            d->has_diag = true;
            d->have_comp = false;
            aegir_compile_destroy(&d->comp);
        } else {
            lsp_log("analysis failed to load %s (errno=%d)", d->path, err_no);
            aegir_compile_destroy(&d->comp);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Protocol output                                                     */
/* ------------------------------------------------------------------ */

static void write_message(const char *body, size_t len) {
    char hdr[64];
    int n = snprintf(hdr, sizeof(hdr), "Content-Length: %zu\r\n\r\n", len);
    (void)io_write_all(1, hdr, (size_t)n);
    if (len > 0) (void)io_write_all(1, body, len);
}

static void send_error(const JVal *id, int code, const char *msg) {
    StrBuf b;
    memset(&b, 0, sizeof(b));
    sb_add(&b, "{\"jsonrpc\":\"2.0\",\"id\":", 22);
    if (id == NULL) {
        sb_add(&b, "null", 4);
    } else if (id->kind == J_NUM) {
        jw_int(&b, (long long)id->num);
    } else if (id->kind == J_STR) {
        jw_string(&b, id->str);
    } else {
        sb_add(&b, "null", 4);
    }
    sb_add(&b, ",\"error\":{\"code\":", 17);
    jw_int(&b, code);
    sb_add(&b, ",\"message\":", 11);
    jw_string(&b, msg);
    sb_add(&b, "}}", 2);
    write_message(b.data, b.len);
    free(b.data);
}

static void send_result_raw(const JVal *id, const char *result_json,
                            size_t result_len) {
    StrBuf b;
    memset(&b, 0, sizeof(b));
    sb_add(&b, "{\"jsonrpc\":\"2.0\",\"id\":", 22);
    if (id == NULL) {
        sb_add(&b, "null", 4);
    } else if (id->kind == J_NUM) {
        jw_int(&b, (long long)id->num);
    } else if (id->kind == J_STR) {
        jw_string(&b, id->str);
    } else {
        sb_add(&b, "null", 4);
    }
    sb_add(&b, ",\"result\":", 10);
    sb_add(&b, result_json, result_len);
    sb_add(&b, "}", 1);
    write_message(b.data, b.len);
    free(b.data);
}

static void send_notification(const char *method, const char *params_json,
                              size_t params_len) {
    StrBuf b;
    memset(&b, 0, sizeof(b));
    sb_add(&b, "{\"jsonrpc\":\"2.0\",\"method\":", 26);
    jw_string(&b, method);
    sb_add(&b, ",\"params\":", 10);
    sb_add(&b, params_json, params_len);
    sb_add(&b, "}", 1);
    write_message(b.data, b.len);
    free(b.data);
}

/* ------------------------------------------------------------------ */
/* Analysis helpers                                                    */
/* ------------------------------------------------------------------ */

static const char *type_name(const AegirCompile *c, TypeId t) {
    static char bufs[16][256];
    static unsigned next_buf = 0;
    char *buf = bufs[next_buf++ % 16u];
    const TypeDef *td;
    if (t == TID_INVALID || (size_t)t >= c->prog->ntypes) return "?";
    td = &c->prog->types[t];
    switch (td->kind) {
    case TY_VOID: return "void";
    case TY_BOOL: return "bool";
    case TY_I32: return "i32";
    case TY_I64: return "i64";
    case TY_U32: return "u32";
    case TY_U64: return "u64";
    case TY_F32: return "f32";
    case TY_F64: return "f64";
    case TY_STR: return "str";
    case TY_CHAN:
        if (td->base == 0) return "chan";
        snprintf(buf, 256, "chan[%s]", type_name(c, td->base));
        return buf;
    case TY_MUTEX:
        if (td->base == 0) return "mutex";
        snprintf(buf, 256, "mutex[%s]", type_name(c, td->base));
        return buf;
    case TY_ATOMIC:
        if (td->base == 0) return "atomic";
        snprintf(buf, 256, "atomic[%s]", type_name(c, td->base));
        return buf;
    case TY_THREAD: return "Thread";
    case TY_BUF: return "buf";
    case TY_STRUCT:
        if (td->st != NULL) {
            const StructDecl *sd = td->st;
            if (sd->origin != NULL && sd->ntype_args > 0 &&
                sd->type_arg_ids != NULL) {
                size_t off;
                uint32_t i;
                off = (size_t)snprintf(buf, 256, "%.*s[",
                                       (int)sd->name.len,
                                       (const char *)sd->name.data);
                for (i = 0; i < sd->ntype_args && off < 255u; i++) {
                    const char *arg = type_name(c, sd->type_arg_ids[i]);
                    off += (size_t)snprintf(buf + off, 256u - off, "%s%s",
                                            i > 0 ? ", " : "", arg);
                    if (off >= 255u) break;
                }
                if (off < 255u) {
                    (void)snprintf(buf + off, 256u - off, "]");
                }
                buf[255] = '\0';
                return buf;
            }
            snprintf(buf, 256, "%.*s", (int)sd->name.len,
                     (const char *)sd->name.data);
            return buf;
        }
        return "struct";
    case TY_ENUM:
        if (td->en != NULL) {
            const EnumDecl *ed = td->en;
            if (ed->origin != NULL && ed->ntype_args > 0 &&
                ed->type_arg_ids != NULL) {
                size_t off;
                uint32_t i;
                off = (size_t)snprintf(buf, 256, "%.*s[",
                                       (int)ed->name.len,
                                       (const char *)ed->name.data);
                for (i = 0; i < ed->ntype_args && off < 255u; i++) {
                    const char *arg = type_name(c, ed->type_arg_ids[i]);
                    off += (size_t)snprintf(buf + off, 256u - off, "%s%s",
                                            i > 0 ? ", " : "", arg);
                    if (off >= 255u) break;
                }
                if (off < 255u) {
                    (void)snprintf(buf + off, 256u - off, "]");
                }
                buf[255] = '\0';
                return buf;
            }
            snprintf(buf, 256, "%.*s", (int)ed->name.len,
                     (const char *)ed->name.data);
            return buf;
        }
        return "enum";
    case TY_ARRAY:
        snprintf(buf, 256, "%s[%u]", type_name(c, td->base),
                 td->array_len);
        return buf;
    case TY_REF_SHARED:
        snprintf(buf, 256, "&%s", type_name(c, td->base));
        return buf;
    case TY_REF_MUT:
        snprintf(buf, 256, "&mut %s", type_name(c, td->base));
        return buf;
    case TY_SLICE_SHARED:
        snprintf(buf, 256, "&[%s]", type_name(c, td->base));
        return buf;
    case TY_SLICE_MUT:
        snprintf(buf, 256, "&mut [%s]", type_name(c, td->base));
        return buf;
    case TY_PTR:
        snprintf(buf, 256, "*%s", type_name(c, td->base));
        return buf;
    case TY_PTR_MUT:
        snprintf(buf, 256, "*mut %s", type_name(c, td->base));
        return buf;
    case TY_CTOR:
        if (td->ctor_name.data != NULL) {
            snprintf(buf, 256, "%.*s<ctor>", (int)td->ctor_name.len,
                     (const char *)td->ctor_name.data);
            return buf;
        }
        return "<ctor>";
    case TY_FN_PTR:
    case TY_FN: {
        size_t off;
        uint32_t i;
        off = (size_t)snprintf(buf, 256, "fn(");
        for (i = 0; i < td->nfn_params && off < 255u; i++) {
            const char *arg = type_name(c, td->fn_params[i]);
            off += (size_t)snprintf(buf + off, 256u - off, "%s%s",
                                    i > 0 ? ", " : "", arg);
            if (off >= 255u) break;
        }
        if (off < 255u) {
            off += (size_t)snprintf(buf + off, 256u - off, ") -> ");
        }
        if (off < 255u) {
            TypeId rt = td->kind == (uint32_t)TY_FN &&
                                td->fn_ret != TID_INVALID
                            ? td->fn_ret : td->base;
            (void)snprintf(buf + off, 256u - off, "%s", type_name(c, rt));
        }
        buf[255] = '\0';
        return buf;
    }
    }
    return "?";
}

static void decl_type_str(StrBuf *b, const TypeRef *tr) {
    if (tr->is_ptr) {
        sb_add(b, tr->ptr_mut ? "*mut " : "*",
               tr->ptr_mut ? 5 : 1);
    }
    if (tr->is_ref) {
        sb_add(b, "&", 1);
        if (tr->ref_mut) sb_add(b, "mut ", 4);
        if (tr->is_slice) sb_add(b, "[", 1);
    }
    if (tr->is_fn) {
        size_t i;
        sb_add(b, "fn(", 3);
        for (i = 0; i < tr->nfn_params; i++) {
            if (i > 0) sb_add(b, ", ", 2);
            decl_type_str(b, &tr->fn_params[i]);
        }
        sb_add(b, ") -> ", 5);
        if (tr->fn_ret != NULL) {
            decl_type_str(b, tr->fn_ret);
        }
        return;
    }
    if (tr->is_named) {
        sb_add(b, tr->name.data, tr->name.len);
        if (tr->ntype_args > 0) {
            size_t i;
            sb_add(b, "[", 1);
            for (i = 0; i < tr->ntype_args; i++) {
                if (i > 0) sb_add(b, ", ", 2);
                decl_type_str(b, &tr->type_args[i]);
            }
            sb_add(b, "]", 1);
        }
    } else {
        static const char *const names[] = {
            "void", "bool", "i32", "i64", "u32", "u64", "f32", "f64", "str",
            "chan", "mutex", "atomic", "Thread", "buf"
        };
        if ((size_t)tr->builtin < sizeof(names) / sizeof(names[0])) {
            sb_add(b, names[tr->builtin], strlen(names[tr->builtin]));
        }
    }
    if (tr->is_projection) {
        sb_add(b, "::", 2);
        sb_add(b, tr->projection.data, tr->projection.len);
    }
    if (tr->is_slice) {
        sb_add(b, "]", 1);
    }
    if (tr->is_array) {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "[%u]", (unsigned)tr->array_len);
        sb_add(b, tmp, strlen(tmp));
    }
}

static void fn_sig_str(StrBuf *b, const FunctionDecl *fn) {
    size_t i;
    if (fn->is_pub) {
        sb_add(b, "pub ", 4);
    }
    decl_type_str(b, &fn->ret_type);
    sb_add(b, " ", 1);
    sb_add(b, fn->name.data, fn->name.len);
    if (fn->ntype_params > 0) {
        sb_add(b, "[", 1);
        for (i = 0; i < fn->ntype_params; i++) {
            if (i > 0) sb_add(b, ", ", 2);
            sb_add(b, fn->type_params[i].name.data, fn->type_params[i].name.len);
        }
        sb_add(b, "]", 1);
    }
    sb_add(b, "(", 1);
    for (i = 0; i < fn->nparams; i++) {
        if (i > 0) sb_add(b, ", ", 2);
        decl_type_str(b, &fn->params[i].type);
        sb_add(b, " ", 1);
        sb_add(b, fn->params[i].name.data, fn->params[i].name.len);
    }
    sb_add(b, ")", 1);
}

static FunctionDecl *find_fn_decl(const AegirCompile *c, const char *name,
                                  size_t len) {
    size_t i;
    for (i = 0; i < c->prog->nfuncs; i++) {
        FunctionDecl *fn = c->prog->funcs[i];
        if (fn->origin != NULL) continue;
        if (fn->name.len == len && memcmp(fn->name.data, name, len) == 0) {
            return fn;
        }
    }
    return NULL;
}

static ConstDecl *find_const_decl(const AegirCompile *c, const char *name,
                                  size_t len) {
    size_t i;
    for (i = 0; i < c->prog->nconsts; i++) {
        ConstDecl *cd = c->prog->consts[i];
        if (cd->name.len == len && memcmp(cd->name.data, name, len) == 0) {
            return cd;
        }
    }
    return NULL;
}

static GlobalDecl *find_global_decl(const AegirCompile *c, const char *name,
                                    size_t len) {
    size_t i;
    for (i = 0; i < c->prog->nglobals; i++) {
        GlobalDecl *gd = c->prog->globals[i];
        if (gd->name.len == len && memcmp(gd->name.data, name, len) == 0) {
            return gd;
        }
    }
    return NULL;
}

static void global_value_str(StrBuf *b, const GlobalDecl *gd) {
    char num[32];
    int n;
    if (gd->value_kind == CONST_BOOL) {
        if (gd->bool_value) {
            sb_add(b, "true", 4);
        } else {
            sb_add(b, "false", 5);
        }
    } else if (gd->value_kind == CONST_INT) {
        if (gd->int_neg) {
            sb_add(b, "-", 1);
        }
        n = snprintf(num, sizeof(num), "%llu",
                     (unsigned long long)gd->int_mag);
        if (n > 0) {
            sb_add(b, num, (size_t)n);
        }
    }
}

static void global_init_text(const AegirCompile *c, const GlobalDecl *gd,
                             StrBuf *b) {
    const SourceModule *mod = NULL;
    size_t off;
    size_t len;
    size_t i;
    if (c == NULL || c->prog == NULL || c->prog->srcmap == NULL ||
        gd->init == NULL ||
        !source_map_lookup(c->prog->srcmap, gd->init->span.offset,
                           NULL, NULL, &mod) ||
        mod == NULL || mod->src == NULL) {
        return;
    }
    off = gd->init->span.offset - mod->base;
    len = gd->init->span.len;
    if (off > mod->src->len || len > mod->src->len - off) {
        return;
    }
    for (i = 0; i < len; i++) {
        uint8_t ch = mod->src->data[off + i];
        if (ch == '\n' || ch == '\r' || ch == '\t') {
            ch = ' ';
        }
        sb_add(b, (const char *)&ch, 1);
    }
}

static void global_sig_str(StrBuf *b, const AegirCompile *c,
                           const GlobalDecl *gd) {
    sb_add(b, "global ", 7);
    sb_add(b, gd->name.data, gd->name.len);
    sb_add(b, ": ", 2);
    sb_add(b, type_name(c, gd->type_id),
           strlen(type_name(c, gd->type_id)));
    sb_add(b, " = ", 3);
    if (gd->is_runtime_init) {
        global_init_text(c, gd, b);
    } else {
        global_value_str(b, gd);
    }
}

static void global_hover_str(StrBuf *b, const AegirCompile *c,
                             const GlobalDecl *gd) {
    sb_add(b, "global `", 8);
    sb_add(b, gd->name.data, gd->name.len);
    sb_add(b, "`: `", 4);
    sb_add(b, type_name(c, gd->type_id),
           strlen(type_name(c, gd->type_id)));
    sb_add(b, "` = `", 5);
    if (gd->is_runtime_init) {
        global_init_text(c, gd, b);
    } else {
        global_value_str(b, gd);
    }
    sb_add(b, "`", 1);
}

static void const_value_str(StrBuf *b, const ConstDecl *cd) {
    char num[32];
    int n;
    if (cd->eval_state != 2) {
        return;
    }
    if (cd->value_kind == CONST_BOOL) {
        if (cd->bool_value) {
            sb_add(b, "true", 4);
        } else {
            sb_add(b, "false", 5);
        }
    } else if (cd->value_kind == CONST_INT) {
        if (cd->int_neg) {
            sb_add(b, "-", 1);
        }
        n = snprintf(num, sizeof(num), "%llu",
                     (unsigned long long)cd->int_mag);
        if (n > 0) {
            sb_add(b, num, (size_t)n);
        }
    } else {
        size_t i;
        sb_add(b, "\"", 1);
        for (i = 0; i < cd->str_len && i < 64u; i++) {
            unsigned char ch = cd->str_data[i];
            if (ch == '"' || ch == '\\') {
                sb_add(b, "\\", 1);
                sb_add(b, (const char *)&ch, 1);
            } else if (ch >= 0x20 && ch < 0x7f) {
                sb_add(b, (const char *)&ch, 1);
            } else {
                sb_add(b, "?", 1);
            }
        }
        sb_add(b, "\"", 1);
    }
}

static void const_sig_str(StrBuf *b, const AegirCompile *c,
                          const ConstDecl *cd) {
    sb_add(b, "const ", 6);
    sb_add(b, cd->name.data, cd->name.len);
    sb_add(b, ": ", 2);
    sb_add(b, type_name(c, cd->type_id), strlen(type_name(c, cd->type_id)));
    if (cd->eval_state != 2) {
        return;
    }
    sb_add(b, " = ", 3);
    const_value_str(b, cd);
}

static void const_hover_str(StrBuf *b, const AegirCompile *c,
                            const ConstDecl *cd) {
    sb_add(b, "const `", 7);
    sb_add(b, cd->name.data, cd->name.len);
    sb_add(b, "`: `", 4);
    sb_add(b, type_name(c, cd->type_id), strlen(type_name(c, cd->type_id)));
    sb_add(b, "`", 1);
    if (cd->eval_state != 2) {
        return;
    }
    sb_add(b, " = `", 4);
    const_value_str(b, cd);
    sb_add(b, "`", 1);
}

static const char *find_module_text(const AegirCompile *c, const char *path,
                                    size_t *out_len) {
    size_t i;
    for (i = 0; i < c->map.nmods; i++) {
        if (strcmp(c->map.mods[i].path, path) == 0) {
            if (out_len != NULL) *out_len = c->map.mods[i].src->len;
            return (const char *)c->map.mods[i].src->data;
        }
    }
    return NULL;
}

static void doc_comment_for_offset(const AegirCompile *c, size_t offset,
                                   StrBuf *out) {
    const char *path = NULL;
    size_t line = 0, col = 0, local = 0;
    const char *text;
    size_t tlen = 0;
    if (!aegir_compile_locate(c, offset, &path, &line, &col, &local)) return;
    text = find_module_text(c, path, &tlen);
    if (text == NULL || line <= 1) return;
    {
        /* find line start offsets and walk upward */
        const char *lines[64];
        size_t lens[64];
        size_t count = 0;
        size_t cur;
        size_t start_line = 0;
        /* compute byte offset of start of declaration line */
        {
            size_t l = 1;
            size_t i = 0;
            while (i < tlen && l < line) {
                if (text[i] == '\n') l++;
                i++;
            }
            start_line = i;
        }
        cur = start_line;
        while (cur > 0 && count < 64) {
            size_t ls;
            size_t le;
            size_t p;
            if (cur == 0) break;
            ls = cur - 1;
            while (ls > 0 && text[ls - 1] != '\n') ls--;
            le = cur - 1;
            /* previous line is [ls, le); if text[cur-1]=='\n' then cur-1 is newline, so previous line ends at cur-1 */
            p = ls;
            while (p < le && (text[p] == ' ' || text[p] == '\t')) p++;
            if (le - p < 2 || text[p] != '/' || text[p + 1] != '/') {
                break;
            }
            lines[count] = text + p + 2;
            lens[count] = le - (p + 2);
            count++;
            cur = ls;
        }
        {
            size_t i;
            for (i = count; i > 0; i--) {
                const char *l = lines[i - 1];
                size_t ll = lens[i - 1];
                if (ll > 0 && l[0] == ' ') { l++; ll--; }
                if (ll > 0 && l[ll - 1] == '\r') ll--;
                sb_add(out, l, ll);
                sb_add(out, "\n", 1);
            }
        }
    }
    (void)doc_comment_for_offset;
}

/* Walk expressions to find deepest node at offset. */
typedef struct HoverInfo {
    const AegirCompile *c;
    FunctionDecl *fn;
} HoverInfo;

typedef struct HoverResult {
    bool found;
    size_t span_len;
    StrBuf text;
} HoverResult;

static void hover_set(HoverResult *hr, size_t span_len, const char *s,
                      size_t n) {
    if (!hr->found || span_len <= hr->span_len) {
        hr->found = true;
        hr->span_len = span_len;
        hr->text.len = 0;
        if (hr->text.data != NULL) hr->text.data[0] = '\0';
        sb_add(&hr->text, s, n);
    }
}

static void hover_check_expr(const AegirCompile *c, FunctionDecl *fn, Expr *e,
                             size_t pos, HoverResult *hr) {
    size_t i;
    if (e == NULL) return;
    if (pos >= e->span.offset && pos < e->span.offset + e->span.len) {
        if (e->kind == EX_VAR) {
            if (e->is_const) {
                ConstDecl *cd = e->const_ref;
                if (cd == NULL) {
                    cd = find_const_decl(c, e->u.var.name.data,
                                         e->u.var.name.len);
                }
                if (cd != NULL) {
                    StrBuf cb;
                    memset(&cb, 0, sizeof(cb));
                    const_hover_str(&cb, c, cd);
                    hover_set(hr, e->span.len,
                              cb.data != NULL ? cb.data : "", cb.len);
                    free(cb.data);
                }
            } else if (e->is_global) {
                GlobalDecl *gd = find_global_decl(c, e->u.var.name.data,
                                                  e->u.var.name.len);
                if (gd != NULL) {
                    StrBuf gb;
                    memset(&gb, 0, sizeof(gb));
                    global_hover_str(&gb, c, gd);
                    hover_set(hr, e->span.len,
                              gb.data != NULL ? gb.data : "", gb.len);
                    free(gb.data);
                } else {
                    char tmp[256];
                    const char *tn = type_name(c, e->resolved_type);
                    int n = snprintf(tmp, sizeof(tmp),
                                     "global `%.*s`: `%s`",
                                     (int)e->u.var.name.len,
                                     e->u.var.name.data, tn);
                    hover_set(hr, e->span.len, tmp, (size_t)n);
                }
            } else {
                char tmp[256];
                TypeId t = e->resolved_type;
                int n;
                const char *tn = type_name(c, t);
                n = snprintf(tmp, sizeof(tmp), "local `%.*s`: `%s`",
                             (int)e->u.var.name.len, e->u.var.name.data, tn);
                hover_set(hr, e->span.len, tmp, (size_t)n);
            }
        } else if (e->kind == EX_INT || e->kind == EX_FLOAT ||
                   e->kind == EX_BOOL || e->kind == EX_STR) {
            char tmp[128];
            const char *tn = type_name(c, e->resolved_type);
            int n = snprintf(tmp, sizeof(tmp), "`%s`", tn);
            hover_set(hr, e->span.len, tmp, (size_t)n);
        } else if (e->kind == EX_CALL) {
            FunctionDecl *callee = find_fn_decl(c, e->u.call.callee.data,
                                                e->u.call.callee.len);
            if (callee != NULL) {
                StrBuf b;
                memset(&b, 0, sizeof(b));
                sb_add(&b, "```agr\n", 7);
                fn_sig_str(&b, callee);
                sb_add(&b, "\n```\n", 5);
                {
                    StrBuf docs;
                    size_t dl = 0;
                    const char *pt;
                    memset(&docs, 0, sizeof(docs));
                    doc_comment_for_offset(c, callee->name_offset, &docs);
                    pt = docs.data != NULL ? docs.data : "";
                    dl = docs.len;
                    if (dl > 0) {
                        sb_add(&b, pt, dl);
                        (void)pt;
                    }
                    free(docs.data);
                }
                hover_set(hr, e->span.len, b.data != NULL ? b.data : "",
                          b.len);
                free(b.data);
            } else if (e->call_is_builtin) {
                char tmp[256];
                int n = snprintf(tmp, sizeof(tmp),
                                 "builtin `%.*s` -> `%s`",
                                 (int)e->u.call.callee.len,
                                 e->u.call.callee.data,
                                 type_name(c, e->resolved_type));
                hover_set(hr, e->span.len, tmp, (size_t)n);
            }
        } else if (e->kind == EX_FIELD) {
            char tmp[256];
            int n = snprintf(tmp, sizeof(tmp), "field `%.*s`: `%s`",
                             (int)e->u.field.field.len,
                             e->u.field.field.data,
                             type_name(c, e->resolved_type));
            hover_set(hr, e->span.len, tmp, (size_t)n);
        } else if (e->kind == EX_METHOD_CALL) {
            if (pos >= e->u.method_call.method_offset &&
                pos < e->u.method_call.method_offset +
                          e->u.method_call.method.len) {
                if (e->call_target < c->prog->nfuncs) {
                    FunctionDecl *mfn = c->prog->funcs[e->call_target];
                    char tmp[256];
                    int n = snprintf(tmp, sizeof(tmp),
                                     "%s method `%.*s` -> `%s`",
                                     (mfn->impl_decl != NULL &&
                                      mfn->impl_decl->is_inherent)
                                         ? "inherent" : "trait",
                                     (int)e->u.method_call.method.len,
                                     e->u.method_call.method.data,
                                     type_name(c, mfn->ret_type_id));
                    hover_set(hr,
                              e->u.method_call.method_offset -
                                  e->span.offset +
                                  e->u.method_call.method.len,
                              tmp, (size_t)n);
                }
            }
        } else {
            char tmp[128];
            int n = snprintf(tmp, sizeof(tmp), "`%s`",
                             type_name(c, e->resolved_type));
            hover_set(hr, e->span.len, tmp, (size_t)n);
        }
    }
    switch (e->kind) {
    case EX_METHOD_CALL:
        hover_check_expr(c, fn, e->u.method_call.receiver, pos, hr);
        for (i = 0; i < e->u.method_call.nargs; i++)
            hover_check_expr(c, fn, e->u.method_call.args[i], pos, hr);
        break;
    case EX_CALL:
        for (i = 0; i < e->u.call.nargs; i++)
            hover_check_expr(c, fn, e->u.call.args[i], pos, hr);
        break;
    case EX_UNARY:
        hover_check_expr(c, fn, e->u.unary.operand, pos, hr);
        break;
    case EX_CHAIN:
        hover_check_expr(c, fn, e->u.chain.first, pos, hr);
        for (i = 0; i < e->u.chain.count; i++)
            hover_check_expr(c, fn, e->u.chain.rest[i], pos, hr);
        break;
    case EX_GROUP:
        hover_check_expr(c, fn, e->u.group.inner, pos, hr);
        break;
    case EX_FIELD:
        hover_check_expr(c, fn, e->u.field.base, pos, hr);
        break;
    case EX_BORROW:
        hover_check_expr(c, fn, e->u.borrow.operand, pos, hr);
        break;
    case EX_CAST:
        hover_check_expr(c, fn, e->u.cast.operand, pos, hr);
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++)
            hover_check_expr(c, fn, e->u.struct_lit.fields[i].value, pos, hr);
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++)
            hover_check_expr(c, fn, e->u.variant.args[i], pos, hr);
        break;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++)
            hover_check_expr(c, fn, e->u.spawn.args[i], pos, hr);
        break;
    case EX_INDEX:
        hover_check_expr(c, fn, e->u.index.base, pos, hr);
        hover_check_expr(c, fn, e->u.index.index, pos, hr);
        break;
    case EX_SLICE:
        hover_check_expr(c, fn, e->u.slice.base, pos, hr);
        hover_check_expr(c, fn, e->u.slice.lo, pos, hr);
        hover_check_expr(c, fn, e->u.slice.hi, pos, hr);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++)
            hover_check_expr(c, fn, e->u.array_lit.items[i], pos, hr);
        break;
    case EX_TRY:
        hover_check_expr(c, fn, e->u.try_expr.operand, pos, hr);
        break;
    case EX_MATCH:
        hover_check_expr(c, fn, e->u.match_e.scrutinee, pos, hr);
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            if (arm->guard != NULL)
                hover_check_expr(c, fn, arm->guard, pos, hr);
            hover_check_expr(c, fn, arm->value, pos, hr);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr)
                hover_check_expr(c, fn, e->u.interp.parts[i].expr, pos, hr);
        }
        break;
    default:
        break;
    }
}

static void hover_check_stmt(const AegirCompile *c, FunctionDecl *fn,
                             Stmt *st, size_t pos, HoverResult *hr) {
    size_t i;
    if (st == NULL) return;
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++)
            hover_check_stmt(c, fn, st->u.block.items[i], pos, hr);
        break;
    case ST_LOCAL:
        if (pos >= st->u.local.name.offset &&
            pos < st->u.local.name.offset + st->u.local.name.len) {
            char tmp[256];
            TypeId t = (st->u.local.slot < fn->local_count)
                           ? fn->local_types[st->u.local.slot] : TID_INVALID;
            int n = snprintf(tmp, sizeof(tmp), "local `%.*s`: `%s`",
                             (int)st->u.local.name.len,
                             st->u.local.name.data, type_name(c, t));
            hover_set(hr, st->u.local.name.len + 4, tmp, (size_t)n);
        }
        hover_check_expr(c, fn, st->u.local.init, pos, hr);
        break;
    case ST_CONST: {
        ConstDecl *cd = st->u.const_stmt.decl;
        if (cd != NULL) {
            if (pos >= cd->kw_offset &&
                pos < cd->span.offset + cd->span.len) {
                StrBuf cb;
                memset(&cb, 0, sizeof(cb));
                const_hover_str(&cb, c, cd);
                hover_set(hr, cd->name.len,
                          cb.data != NULL ? cb.data : "", cb.len);
                free(cb.data);
            }
            hover_check_expr(c, fn, cd->init, pos, hr);
        }
        break;
    }
    case ST_IF:
        hover_check_expr(c, fn, st->u.if_s.cond, pos, hr);
        hover_check_stmt(c, fn, st->u.if_s.then_stmt, pos, hr);
        hover_check_stmt(c, fn, st->u.if_s.else_stmt, pos, hr);
        break;
    case ST_WHILE:
        hover_check_expr(c, fn, st->u.while_s.cond, pos, hr);
        for (i = 0; i < st->u.while_s.nclauses; i++)
            hover_check_expr(c, fn, st->u.while_s.clauses[i].expr, pos, hr);
        hover_check_stmt(c, fn, st->u.while_s.body, pos, hr);
        break;
    case ST_FOR:
        hover_check_stmt(c, fn, st->u.for_s.init, pos, hr);
        for (i = 0; i < st->u.for_s.nclauses; i++)
            hover_check_expr(c, fn, st->u.for_s.clauses[i].expr, pos, hr);
        hover_check_expr(c, fn, st->u.for_s.cond, pos, hr);
        hover_check_stmt(c, fn, st->u.for_s.body, pos, hr);
        hover_check_stmt(c, fn, st->u.for_s.step, pos, hr);
        break;
    case ST_SCOPE:
        hover_check_stmt(c, fn, st->u.scope_s.body, pos, hr);
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            hover_check_expr(c, fn, arm->action, pos, hr);
            hover_check_stmt(c, fn, arm->body, pos, hr);
        }
        break;
    case ST_DEFER:
        hover_check_stmt(c, fn, st->u.defer_s.body, pos, hr);
        break;
    case ST_THROW:
        hover_check_expr(c, fn, st->u.throw_s.value, pos, hr);
        break;
    case ST_TRY:
        if (pos >= st->u.try_s.catch_name.offset &&
            pos < st->u.try_s.catch_name.offset +
                      st->u.try_s.catch_name.len) {
            TypeId t = (st->u.try_s.catch_slot < fn->local_count)
                           ? fn->local_types[st->u.try_s.catch_slot]
                           : TID_INVALID;
            char tmp[256];
            int n = snprintf(tmp, sizeof(tmp), "catch `%.*s`: `%s`",
                             (int)st->u.try_s.catch_name.len,
                             st->u.try_s.catch_name.data,
                             type_name(c, t));
            hover_set(hr, st->u.try_s.catch_name.len + 7, tmp, (size_t)n);
        }
        hover_check_stmt(c, fn, st->u.try_s.body, pos, hr);
        hover_check_stmt(c, fn, st->u.try_s.catch_body, pos, hr);
        break;
    case ST_LOOP:
        hover_check_stmt(c, fn, st->u.loop_s.body, pos, hr);
        break;
    case ST_DO_WHILE:
        hover_check_stmt(c, fn, st->u.do_s.body, pos, hr);
        hover_check_expr(c, fn, st->u.do_s.cond, pos, hr);
        break;
    case ST_LABEL: {
        Ident lbl = st->u.label_s.label;
        if (pos >= lbl.offset && pos < lbl.offset + lbl.len) {
            char tmp[256];
            int n = snprintf(tmp, sizeof(tmp), "label `%.*s`",
                             (int)lbl.len, lbl.data);
            hover_set(hr, lbl.len + 4, tmp, (size_t)n);
        }
        hover_check_stmt(c, fn, st->u.label_s.body, pos, hr);
        break;
    }
    case ST_GOTO: {
        Ident lbl = st->u.goto_s.label;
        if (pos >= lbl.offset && pos < lbl.offset + lbl.len) {
            char tmp[256];
            int n = snprintf(tmp, sizeof(tmp), "label `%.*s`",
                             (int)lbl.len, lbl.data);
            hover_set(hr, lbl.len + 4, tmp, (size_t)n);
        }
        break;
    }
    case ST_RETURN:
        hover_check_expr(c, fn, st->u.return_s.value, pos, hr);
        break;
    case ST_ASSIGN:
        hover_check_expr(c, fn, st->u.assign.target, pos, hr);
        hover_check_expr(c, fn, st->u.assign.value, pos, hr);
        break;
    case ST_EXPR:
        hover_check_expr(c, fn, st->u.expr_s.expr, pos, hr);
        break;
    case ST_UNCHECKED:
        hover_check_stmt(c, fn, st->u.unchecked_s.body, pos, hr);
        break;
    case ST_MATCH:
        hover_check_expr(c, fn, st->u.match_s.scrutinee, pos, hr);
        for (i = 0; i < st->u.match_s.narms; i++) {
            MatchArm *arm = &st->u.match_s.arms[i];
            if (arm->guard != NULL)
                hover_check_expr(c, fn, arm->guard, pos, hr);
            hover_check_stmt(c, fn, arm->body, pos, hr);
        }
        break;
    default:
        break;
    }
}

static void find_match_binds_expr(FunctionDecl *fn, const Expr *e,
                                  const char *name, size_t len, size_t before,
                                  size_t *out_off, size_t *out_len,
                                  TypeId *out_type, bool *found, size_t *best);

static void find_match_binds_stmt(FunctionDecl *fn, const Stmt *st,
                                  const char *name, size_t len, size_t before,
                                  size_t *out_off, size_t *out_len,
                                  TypeId *out_type, bool *found, size_t *best) {
    size_t i;
    if (st == NULL) return;
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++)
            find_match_binds_stmt(fn, st->u.block.items[i], name, len, before,
                                  out_off, out_len, out_type, found, best);
        break;
    case ST_LOCAL:
        find_match_binds_expr(fn, st->u.local.init, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_IF:
        find_match_binds_expr(fn, st->u.if_s.cond, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_stmt(fn, st->u.if_s.then_stmt, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_stmt(fn, st->u.if_s.else_stmt, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_WHILE:
        find_match_binds_expr(fn, st->u.while_s.cond, name, len, before,
                              out_off, out_len, out_type, found, best);
        for (i = 0; i < st->u.while_s.nclauses; i++)
            find_match_binds_expr(fn, st->u.while_s.clauses[i].expr, name,
                                  len, before, out_off, out_len, out_type,
                                  found, best);
        find_match_binds_stmt(fn, st->u.while_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_FOR:
        find_match_binds_stmt(fn, st->u.for_s.init, name, len, before,
                              out_off, out_len, out_type, found, best);
        for (i = 0; i < st->u.for_s.nclauses; i++)
            find_match_binds_expr(fn, st->u.for_s.clauses[i].expr, name,
                                  len, before, out_off, out_len, out_type,
                                  found, best);
        find_match_binds_expr(fn, st->u.for_s.cond, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_stmt(fn, st->u.for_s.step, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_stmt(fn, st->u.for_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_SCOPE:
        find_match_binds_stmt(fn, st->u.scope_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            find_match_binds_expr(fn, arm->action, name, len, before,
                                  out_off, out_len, out_type, found, best);
            find_match_binds_stmt(fn, arm->body, name, len, before,
                                  out_off, out_len, out_type, found, best);
        }
        break;
    case ST_DEFER:
        find_match_binds_stmt(fn, st->u.defer_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_LABEL:
        find_match_binds_stmt(fn, st->u.label_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_GOTO:
        break;
    case ST_THROW:
        find_match_binds_expr(fn, st->u.throw_s.value, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_TRY:
        find_match_binds_stmt(fn, st->u.try_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_stmt(fn, st->u.try_s.catch_body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_RETURN:
        find_match_binds_expr(fn, st->u.return_s.value, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_ASSIGN:
        find_match_binds_expr(fn, st->u.assign.target, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_expr(fn, st->u.assign.value, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_EXPR:
        find_match_binds_expr(fn, st->u.expr_s.expr, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case ST_MATCH:
        find_match_binds_expr(fn, st->u.match_s.scrutinee, name, len, before,
                              out_off, out_len, out_type, found, best);
        for (i = 0; i < st->u.match_s.narms; i++) {
            find_match_binds_expr(fn, st->u.match_s.arms[i].guard, name, len,
                                  before, out_off, out_len, out_type, found,
                                  best);
            find_match_binds_stmt(fn, st->u.match_s.arms[i].body, name, len,
                                  before, out_off, out_len, out_type, found,
                                  best);
        }
        break;
    case ST_UNCHECKED:
        find_match_binds_stmt(fn, st->u.unchecked_s.body, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    default:
        break;
    }
}

static void find_match_binds_expr(FunctionDecl *fn, const Expr *e,
                                  const char *name, size_t len, size_t before,
                                  size_t *out_off, size_t *out_len,
                                  TypeId *out_type, bool *found, size_t *best) {
    size_t i;
    if (e == NULL) return;
    switch (e->kind) {
    case EX_METHOD_CALL:
        find_match_binds_expr(fn, e->u.method_call.receiver, name, len,
                              before, out_off, out_len, out_type, found,
                              best);
        for (i = 0; i < e->u.method_call.nargs; i++)
            find_match_binds_expr(fn, e->u.method_call.args[i], name, len,
                                  before, out_off, out_len, out_type, found,
                                  best);
        break;
    case EX_CALL:
        for (i = 0; i < e->u.call.nargs; i++)
            find_match_binds_expr(fn, e->u.call.args[i], name, len, before,
                                  out_off, out_len, out_type, found, best);
        break;
    case EX_UNARY:
        find_match_binds_expr(fn, e->u.unary.operand, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_CHAIN:
        find_match_binds_expr(fn, e->u.chain.first, name, len, before,
                              out_off, out_len, out_type, found, best);
        for (i = 0; i < e->u.chain.count; i++)
            find_match_binds_expr(fn, e->u.chain.rest[i], name, len, before,
                                  out_off, out_len, out_type, found, best);
        break;
    case EX_GROUP:
        find_match_binds_expr(fn, e->u.group.inner, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_FIELD:
        find_match_binds_expr(fn, e->u.field.base, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_BORROW:
        find_match_binds_expr(fn, e->u.borrow.operand, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_CAST:
        find_match_binds_expr(fn, e->u.cast.operand, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++)
            find_match_binds_expr(fn, e->u.struct_lit.fields[i].value, name,
                                  len, before, out_off, out_len, out_type,
                                  found, best);
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++)
            find_match_binds_expr(fn, e->u.variant.args[i], name, len, before,
                                  out_off, out_len, out_type, found, best);
        break;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++)
            find_match_binds_expr(fn, e->u.spawn.args[i], name, len, before,
                                  out_off, out_len, out_type, found, best);
        break;
    case EX_INDEX:
        find_match_binds_expr(fn, e->u.index.base, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_expr(fn, e->u.index.index, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_SLICE:
        find_match_binds_expr(fn, e->u.slice.base, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_expr(fn, e->u.slice.lo, name, len, before,
                              out_off, out_len, out_type, found, best);
        find_match_binds_expr(fn, e->u.slice.hi, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++)
            find_match_binds_expr(fn, e->u.array_lit.items[i], name, len,
                                  before, out_off, out_len, out_type, found,
                                  best);
        break;
    case EX_TRY:
        find_match_binds_expr(fn, e->u.try_expr.operand, name, len, before,
                              out_off, out_len, out_type, found, best);
        break;
    case EX_MATCH:
        find_match_binds_expr(fn, e->u.match_e.scrutinee, name, len, before,
                              out_off, out_len, out_type, found, best);
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            size_t b;
            for (b = 0; b < arm->nbinds; b++) {
                if (arm->binds[b].len == len &&
                    memcmp(arm->binds[b].data, name, len) == 0 &&
                    arm->binds[b].offset <= before &&
                    (!*found || arm->binds[b].offset >= *best)) {
                    *out_off = arm->binds[b].offset;
                    *out_len = arm->binds[b].len;
                    *out_type = (arm->bind_slots != NULL)
                                    ? fn->local_types[arm->bind_slots[b]]
                                    : TID_INVALID;
                    *best = arm->binds[b].offset;
                    *found = true;
                }
            }
            find_match_binds_expr(fn, arm->guard, name, len, before,
                                  out_off, out_len, out_type, found, best);
            find_match_binds_expr(fn, arm->value, name, len, before,
                                  out_off, out_len, out_type, found, best);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr)
                find_match_binds_expr(fn, e->u.interp.parts[i].expr, name,
                                      len, before, out_off, out_len, out_type,
                                      found, best);
        }
        break;
    default:
        break;
    }
}

/* Find declaration offset & length for a local name within function. */
static bool find_local_decl(FunctionDecl *fn, const char *name, size_t len,
                            size_t before, size_t *out_off, size_t *out_len,
                            TypeId *out_type) {
    size_t i;
    bool found = false;
    size_t best = 0;
    for (i = 0; i < fn->nparams; i++) {
        if (fn->params[i].name.len == len &&
            memcmp(fn->params[i].name.data, name, len) == 0) {
            *out_off = fn->params[i].name.offset;
            *out_len = fn->params[i].name.len;
            *out_type = fn->params[i].type.resolved;
            best = fn->params[i].name.offset;
            found = true;
        }
    }
    find_match_binds_stmt(fn, fn->body, name, len, before, out_off, out_len,
                          out_type, &found, &best);
    /* recursive search statements for local decls and match binds */
    {
        Stmt *stack[512];
        size_t sp = 0;
        if (fn->body != NULL) stack[sp++] = fn->body;
        while (sp > 0) {
            Stmt *st = stack[--sp];
            size_t k;
            if (st == NULL) continue;
            switch (st->kind) {
            case ST_BLOCK:
                for (k = 0; k < st->u.block.count && sp < 512; k++)
                    stack[sp++] = st->u.block.items[k];
                break;
            case ST_LOCAL:
                if (st->u.local.name.len == len &&
                    memcmp(st->u.local.name.data, name, len) == 0 &&
                    st->u.local.name.offset <= before &&
                    (!found || st->u.local.name.offset >= best)) {
                    *out_off = st->u.local.name.offset;
                    *out_len = st->u.local.name.len;
                    *out_type = (st->u.local.slot < fn->local_count)
                                    ? fn->local_types[st->u.local.slot]
                                    : TID_INVALID;
                    best = st->u.local.name.offset;
                    found = true;
                }
                break;
            case ST_CONST:
                break;
            case ST_IF:
                if (st->u.if_s.then_stmt != NULL && sp < 512)
                    stack[sp++] = st->u.if_s.then_stmt;
                if (st->u.if_s.else_stmt != NULL && sp < 512)
                    stack[sp++] = st->u.if_s.else_stmt;
                break;
            case ST_WHILE:
                if (st->u.while_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.while_s.body;
                break;
            case ST_FOR:
                if (st->u.for_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.for_s.body;
                if (st->u.for_s.step != NULL && sp < 512)
                    stack[sp++] = st->u.for_s.step;
                break;
            case ST_LOOP:
                if (st->u.loop_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.loop_s.body;
                break;
            case ST_DO_WHILE:
                if (st->u.do_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.do_s.body;
                break;
            case ST_SCOPE:
                if (st->u.scope_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.scope_s.body;
                break;
            case ST_SELECT:
                for (k = 0; k < st->u.select_s.narms && sp < 512; k++)
                    stack[sp++] = st->u.select_s.arms[k].body;
                break;
            case ST_DEFER:
                if (st->u.defer_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.defer_s.body;
                break;
            case ST_LABEL:
                if (st->u.label_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.label_s.body;
                break;
            case ST_GOTO:
                break;
            case ST_TRY:
                if (st->u.try_s.catch_name.len == len &&
                    memcmp(st->u.try_s.catch_name.data, name, len) == 0 &&
                    st->u.try_s.catch_name.offset <= before &&
                    (!found ||
                     st->u.try_s.catch_name.offset >= best)) {
                    *out_off = st->u.try_s.catch_name.offset;
                    *out_len = st->u.try_s.catch_name.len;
                    *out_type =
                        (st->u.try_s.catch_slot < fn->local_count)
                            ? fn->local_types[st->u.try_s.catch_slot]
                            : TID_INVALID;
                    best = st->u.try_s.catch_name.offset;
                    found = true;
                }
                if (st->u.try_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.try_s.body;
                if (st->u.try_s.catch_body != NULL && sp < 512)
                    stack[sp++] = st->u.try_s.catch_body;
                break;
            case ST_UNCHECKED:
                if (st->u.unchecked_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.unchecked_s.body;
                break;
            case ST_MATCH:
                for (k = 0; k < st->u.match_s.narms && sp < 512; k++) {
                    MatchArm *arm = &st->u.match_s.arms[k];
                    size_t b;
                    for (b = 0; b < arm->nbinds; b++) {
                        if (arm->binds[b].len == len &&
                            memcmp(arm->binds[b].data, name, len) == 0 &&
                            arm->binds[b].offset <= before &&
                            (!found || arm->binds[b].offset >= best)) {
                            *out_off = arm->binds[b].offset;
                            *out_len = arm->binds[b].len;
                            *out_type = (arm->bind_slots != NULL)
                                            ? fn->local_types[arm->bind_slots[b]]
                                            : TID_INVALID;
                            best = arm->binds[b].offset;
                            found = true;
                        }
                    }
                    if (arm->body != NULL) stack[sp++] = arm->body;
                }
                break;
            default:
                break;
            }
        }
    }
    return found;
}

/* Find call/type/field identifier at position for definition. */
typedef struct DefResult {
    bool found;
    size_t offset;
    size_t len;
    bool is_local;
    char *path;
} DefResult;

static void def_check_expr(const AegirCompile *c, FunctionDecl *fn, Expr *e,
                           size_t pos, DefResult *dr) {
    size_t i;
    if (e == NULL) return;
    if (pos >= e->span.offset && pos < e->span.offset + e->span.len) {
        if (e->kind == EX_VAR) {
            size_t off = 0, len = 0;
            TypeId t = TID_INVALID;
            if (e->is_const) {
                ConstDecl *cd = e->const_ref;
                if (cd == NULL) {
                    cd = find_const_decl(c, e->u.var.name.data,
                                         e->u.var.name.len);
                }
                if (cd != NULL) {
                    dr->found = true;
                    dr->offset = cd->name_offset;
                    dr->len = cd->name.len;
                    dr->is_local = false;
                    return;
                }
            }
            if (e->is_global) {
                GlobalDecl *gd = find_global_decl(c, e->u.var.name.data,
                                                  e->u.var.name.len);
                if (gd != NULL) {
                    dr->found = true;
                    dr->offset = gd->name_offset;
                    dr->len = gd->name.len;
                    dr->is_local = false;
                    return;
                }
            }
            if (find_local_decl(fn, e->u.var.name.data, e->u.var.name.len,
                                pos, &off, &len, &t)) {
                dr->found = true;
                dr->offset = off;
                dr->len = len;
                dr->is_local = true;
                return;
            }
            {
                ConstDecl *cd = find_const_decl(c, e->u.var.name.data,
                                                e->u.var.name.len);
                if (cd != NULL) {
                    dr->found = true;
                    dr->offset = cd->name_offset;
                    dr->len = cd->name.len;
                    dr->is_local = false;
                    return;
                }
            }
            {
                GlobalDecl *gd = find_global_decl(c, e->u.var.name.data,
                                                  e->u.var.name.len);
                if (gd != NULL) {
                    dr->found = true;
                    dr->offset = gd->name_offset;
                    dr->len = gd->name.len;
                    dr->is_local = false;
                    return;
                }
            }
        } else if (e->kind == EX_METHOD_CALL) {
            if (pos >= e->u.method_call.method_offset &&
                pos < e->u.method_call.method_offset +
                          e->u.method_call.method.len &&
                e->call_target < c->prog->nfuncs) {
                FunctionDecl *mfn = c->prog->funcs[e->call_target];
                size_t mlen = e->u.method_call.method.len;
                if (mfn->trait_method != NULL) {
                    mlen = mfn->trait_method->name.len;
                }
                dr->found = true;
                dr->offset = mfn->name_offset;
                dr->len = mlen;
                dr->is_local = false;
                return;
            }
        } else if (e->kind == EX_CALL) {
            if (pos >= e->u.call.callee.offset &&
                pos < e->u.call.callee.offset + e->u.call.callee.len) {
                FunctionDecl *callee = find_fn_decl(c, e->u.call.callee.data,
                                                    e->u.call.callee.len);
                if (callee != NULL) {
                    dr->found = true;
                    dr->offset = callee->name_offset;
                    dr->len = callee->name.len;
                    dr->is_local = false;
                    return;
                }
            }
        } else if (e->kind == EX_FIELD) {
            TypeId bt = e->u.field.base->resolved_type;
            const StructDecl *sd = NULL;
            if ((size_t)bt < c->prog->ntypes) {
                const TypeDef *td = &c->prog->types[bt];
                if (td->kind == TY_REF_SHARED || td->kind == TY_REF_MUT) {
                    td = ((size_t)td->base < c->prog->ntypes)
                             ? &c->prog->types[td->base] : NULL;
                }
                if (td != NULL && td->kind == TY_STRUCT) sd = td->st;
            }
            if (sd != NULL) {
                for (i = 0; i < sd->nfields; i++) {
                    if (sd->fields[i].name.len == e->u.field.field.len &&
                        memcmp(sd->fields[i].name.data,
                               e->u.field.field.data,
                               e->u.field.field.len) == 0 &&
                        pos >= e->u.field.field.offset &&
                        pos < e->u.field.field.offset +
                                  e->u.field.field.len) {
                        dr->found = true;
                        dr->offset = sd->fields[i].name.offset;
                        dr->len = sd->fields[i].name.len;
                        dr->is_local = false;
                        return;
                    }
                }
            }
        } else if (e->kind == EX_STRUCT_LIT) {
            if (pos >= e->u.struct_lit.name_offset &&
                pos < e->u.struct_lit.name_offset +
                          e->u.struct_lit.type_name.len) {
                size_t k;
                for (k = 0; k < c->prog->nstructs; k++) {
                    StructDecl *sd = c->prog->structs[k];
                    if (sd->origin == NULL &&
                        sd->name.len == e->u.struct_lit.type_name.len &&
                        memcmp(sd->name.data,
                               e->u.struct_lit.type_name.data,
                               sd->name.len) == 0) {
                        dr->found = true;
                        dr->offset = sd->name_offset;
                        dr->len = sd->name.len;
                        dr->is_local = false;
                        return;
                    }
                }
            }
        } else if (e->kind == EX_VARIANT) {
            if (pos >= e->u.variant.name_offset &&
                pos < e->u.variant.name_offset +
                          e->u.variant.type_name.len) {
                size_t k;
                for (k = 0; k < c->prog->nenums; k++) {
                    EnumDecl *ed = c->prog->enums[k];
                    if (ed->origin == NULL &&
                        ed->name.len == e->u.variant.type_name.len &&
                        memcmp(ed->name.data,
                               e->u.variant.type_name.data,
                               ed->name.len) == 0) {
                        dr->found = true;
                        dr->offset = ed->name_offset;
                        dr->len = ed->name.len;
                        dr->is_local = false;
                        return;
                    }
                }
            }
        }
    }
    switch (e->kind) {
    case EX_METHOD_CALL:
        def_check_expr(c, fn, e->u.method_call.receiver, pos, dr);
        for (i = 0; i < e->u.method_call.nargs; i++)
            def_check_expr(c, fn, e->u.method_call.args[i], pos, dr);
        break;
    case EX_CALL:
        for (i = 0; i < e->u.call.nargs; i++)
            def_check_expr(c, fn, e->u.call.args[i], pos, dr);
        break;
    case EX_UNARY:
        def_check_expr(c, fn, e->u.unary.operand, pos, dr);
        break;
    case EX_CHAIN:
        def_check_expr(c, fn, e->u.chain.first, pos, dr);
        for (i = 0; i < e->u.chain.count; i++)
            def_check_expr(c, fn, e->u.chain.rest[i], pos, dr);
        break;
    case EX_GROUP:
        def_check_expr(c, fn, e->u.group.inner, pos, dr);
        break;
    case EX_FIELD:
        def_check_expr(c, fn, e->u.field.base, pos, dr);
        break;
    case EX_BORROW:
        def_check_expr(c, fn, e->u.borrow.operand, pos, dr);
        break;
    case EX_CAST:
        def_check_expr(c, fn, e->u.cast.operand, pos, dr);
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++)
            def_check_expr(c, fn, e->u.struct_lit.fields[i].value, pos, dr);
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++)
            def_check_expr(c, fn, e->u.variant.args[i], pos, dr);
        break;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++)
            def_check_expr(c, fn, e->u.spawn.args[i], pos, dr);
        break;
    case EX_INDEX:
        def_check_expr(c, fn, e->u.index.base, pos, dr);
        def_check_expr(c, fn, e->u.index.index, pos, dr);
        break;
    case EX_SLICE:
        def_check_expr(c, fn, e->u.slice.base, pos, dr);
        def_check_expr(c, fn, e->u.slice.lo, pos, dr);
        def_check_expr(c, fn, e->u.slice.hi, pos, dr);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++)
            def_check_expr(c, fn, e->u.array_lit.items[i], pos, dr);
        break;
    case EX_TRY:
        def_check_expr(c, fn, e->u.try_expr.operand, pos, dr);
        break;
    case EX_MATCH:
        def_check_expr(c, fn, e->u.match_e.scrutinee, pos, dr);
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            if (arm->guard != NULL)
                def_check_expr(c, fn, arm->guard, pos, dr);
            def_check_expr(c, fn, arm->value, pos, dr);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr)
                def_check_expr(c, fn, e->u.interp.parts[i].expr, pos, dr);
        }
        break;
    default:
        break;
    }
}

static bool find_label_def_stmt(const Stmt *st, const char *name, size_t len,
                                size_t *out_off, size_t *out_len) {
    size_t i;
    if (st == NULL) {
        return false;
    }
    if (st->kind == ST_LABEL &&
        st->u.label_s.label.len == len &&
        memcmp(st->u.label_s.label.data, name, len) == 0) {
        *out_off = st->u.label_s.label.offset;
        *out_len = st->u.label_s.label.len;
        return true;
    }
    if (st->kind == ST_WHILE && st->u.while_s.has_label &&
        st->u.while_s.label.len == len &&
        memcmp(st->u.while_s.label.data, name, len) == 0) {
        *out_off = st->u.while_s.label.offset;
        *out_len = st->u.while_s.label.len;
        return true;
    }
    if (st->kind == ST_FOR && st->u.for_s.has_label &&
        st->u.for_s.label.len == len &&
        memcmp(st->u.for_s.label.data, name, len) == 0) {
        *out_off = st->u.for_s.label.offset;
        *out_len = st->u.for_s.label.len;
        return true;
    }
    if (st->kind == ST_LOOP && st->u.loop_s.has_label &&
        st->u.loop_s.label.len == len &&
        memcmp(st->u.loop_s.label.data, name, len) == 0) {
        *out_off = st->u.loop_s.label.offset;
        *out_len = st->u.loop_s.label.len;
        return true;
    }
    if (st->kind == ST_DO_WHILE && st->u.do_s.has_label &&
        st->u.do_s.label.len == len &&
        memcmp(st->u.do_s.label.data, name, len) == 0) {
        *out_off = st->u.do_s.label.offset;
        *out_len = st->u.do_s.label.len;
        return true;
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            if (find_label_def_stmt(st->u.block.items[i], name, len,
                                    out_off, out_len)) {
                return true;
            }
        }
        return false;
    case ST_IF:
        return find_label_def_stmt(st->u.if_s.then_stmt, name, len,
                                   out_off, out_len) ||
               find_label_def_stmt(st->u.if_s.else_stmt, name, len,
                                   out_off, out_len);
    case ST_WHILE:
        return find_label_def_stmt(st->u.while_s.body, name, len,
                                   out_off, out_len);
    case ST_FOR:
        return find_label_def_stmt(st->u.for_s.init, name, len,
                                   out_off, out_len) ||
               find_label_def_stmt(st->u.for_s.body, name, len,
                                   out_off, out_len) ||
               find_label_def_stmt(st->u.for_s.step, name, len,
                                   out_off, out_len);
    case ST_LOOP:
        return find_label_def_stmt(st->u.loop_s.body, name, len,
                                   out_off, out_len);
    case ST_DO_WHILE:
        return find_label_def_stmt(st->u.do_s.body, name, len,
                                   out_off, out_len);
    case ST_MATCH:
        for (i = 0; i < st->u.match_s.narms; i++) {
            if (find_label_def_stmt(st->u.match_s.arms[i].body, name, len,
                                    out_off, out_len)) {
                return true;
            }
        }
        return false;
    case ST_UNCHECKED:
        return find_label_def_stmt(st->u.unchecked_s.body, name, len,
                                   out_off, out_len);
    case ST_DEFER:
        return find_label_def_stmt(st->u.defer_s.body, name, len,
                                   out_off, out_len);
    case ST_LABEL:
        return find_label_def_stmt(st->u.label_s.body, name, len,
                                   out_off, out_len);
    default:
        return false;
    }
}

static void def_check_stmt(const AegirCompile *c, FunctionDecl *fn, Stmt *st,
                           size_t pos, DefResult *dr) {
    size_t i;
    if (st == NULL || dr->found) return;
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count && !dr->found; i++)
            def_check_stmt(c, fn, st->u.block.items[i], pos, dr);
        break;
    case ST_LOCAL:
        def_check_expr(c, fn, st->u.local.init, pos, dr);
        break;
    case ST_CONST: {
        ConstDecl *cd = st->u.const_stmt.decl;
        if (cd != NULL) {
            if (pos >= cd->name_offset &&
                pos < cd->name_offset + cd->name.len) {
                dr->found = true;
                dr->offset = cd->name_offset;
                dr->len = cd->name.len;
                dr->is_local = true;
                return;
            }
            def_check_expr(c, fn, cd->init, pos, dr);
        }
        break;
    }
    case ST_IF:
        def_check_expr(c, fn, st->u.if_s.cond, pos, dr);
        def_check_stmt(c, fn, st->u.if_s.then_stmt, pos, dr);
        def_check_stmt(c, fn, st->u.if_s.else_stmt, pos, dr);
        break;
    case ST_WHILE:
        def_check_expr(c, fn, st->u.while_s.cond, pos, dr);
        for (i = 0; i < st->u.while_s.nclauses; i++)
            def_check_expr(c, fn, st->u.while_s.clauses[i].expr, pos, dr);
        def_check_stmt(c, fn, st->u.while_s.body, pos, dr);
        break;
    case ST_FOR:
        def_check_stmt(c, fn, st->u.for_s.init, pos, dr);
        for (i = 0; i < st->u.for_s.nclauses; i++)
            def_check_expr(c, fn, st->u.for_s.clauses[i].expr, pos, dr);
        def_check_expr(c, fn, st->u.for_s.cond, pos, dr);
        def_check_stmt(c, fn, st->u.for_s.body, pos, dr);
        def_check_stmt(c, fn, st->u.for_s.step, pos, dr);
        break;
    case ST_SCOPE:
        def_check_stmt(c, fn, st->u.scope_s.body, pos, dr);
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            def_check_expr(c, fn, arm->action, pos, dr);
            def_check_stmt(c, fn, arm->body, pos, dr);
        }
        break;
    case ST_DEFER:
        def_check_stmt(c, fn, st->u.defer_s.body, pos, dr);
        break;
    case ST_THROW:
        def_check_expr(c, fn, st->u.throw_s.value, pos, dr);
        break;
    case ST_TRY:
        if (pos >= st->u.try_s.catch_name.offset &&
            pos < st->u.try_s.catch_name.offset +
                      st->u.try_s.catch_name.len) {
            dr->found = true;
            dr->offset = st->u.try_s.catch_name.offset;
            dr->len = st->u.try_s.catch_name.len;
            dr->is_local = true;
            return;
        }
        def_check_stmt(c, fn, st->u.try_s.body, pos, dr);
        def_check_stmt(c, fn, st->u.try_s.catch_body, pos, dr);
        break;
    case ST_LOOP:
        def_check_stmt(c, fn, st->u.loop_s.body, pos, dr);
        break;
    case ST_DO_WHILE:
        def_check_stmt(c, fn, st->u.do_s.body, pos, dr);
        def_check_expr(c, fn, st->u.do_s.cond, pos, dr);
        break;
    case ST_LABEL:
        def_check_stmt(c, fn, st->u.label_s.body, pos, dr);
        break;
    case ST_GOTO: {
        Ident lbl = st->u.goto_s.label;
        if (pos >= lbl.offset && pos < lbl.offset + lbl.len) {
            size_t off = 0;
            size_t len = 0;
            if (find_label_def_stmt(fn->body, lbl.data, lbl.len, &off, &len)) {
                dr->found = true;
                dr->offset = off;
                dr->len = len;
                dr->is_local = true;
            }
        }
        break;
    }
    case ST_RETURN:
        def_check_expr(c, fn, st->u.return_s.value, pos, dr);
        break;
    case ST_ASSIGN:
        def_check_expr(c, fn, st->u.assign.target, pos, dr);
        def_check_expr(c, fn, st->u.assign.value, pos, dr);
        break;
    case ST_EXPR:
        def_check_expr(c, fn, st->u.expr_s.expr, pos, dr);
        break;
    case ST_UNCHECKED:
        def_check_stmt(c, fn, st->u.unchecked_s.body, pos, dr);
        break;
    case ST_MATCH:
        def_check_expr(c, fn, st->u.match_s.scrutinee, pos, dr);
        for (i = 0; i < st->u.match_s.narms && !dr->found; i++) {
            MatchArm *arm = &st->u.match_s.arms[i];
            if (arm->guard != NULL)
                def_check_expr(c, fn, arm->guard, pos, dr);
            def_check_stmt(c, fn, arm->body, pos, dr);
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Diagnostics publishing                                              */
/* ------------------------------------------------------------------ */

typedef struct DiagJson {
    StrBuf arr;
    size_t count;
} DiagJson;

static void append_diag_for_module(const AegirCompile *c, const Diag *diag,
                                   const char *mod_path, const SourceFile *src,
                                   StrBuf *arr, size_t *count) {
    size_t line = 1, col = 1;
    size_t local = 0;
    char *uri;
    const char *path = NULL;
    int l0, c0, l1, c1;
    if (!aegir_compile_locate(c, diag->offset, &path, &line, &col, &local) ||
        path == NULL) {
        path = mod_path;
        local = diag->offset;
    }
    if (strcmp(path, mod_path) != 0) return;
    (void)line; (void)col;
    offset_to_pos(src->data, src->len, local, &l0, &c0);
    offset_to_pos(src->data, src->len,
                  local + 1u <= src->len ? local + 1u : src->len, &l1, &c1);
    uri = path_to_uri(path);
    if (*count > 0) sb_add(arr, ",", 1);
    sb_add(arr, "{\"range\":{\"start\":{\"line\":", 26);
    jw_int(arr, l0);
    sb_add(arr, ",\"character\":", 13);
    jw_int(arr, c0);
    sb_add(arr, "},\"end\":{\"line\":", 16);
    jw_int(arr, l1);
    sb_add(arr, ",\"character\":", 13);
    jw_int(arr, c1);
    sb_add(arr, "}},\"severity\":1,\"code\":", 23);
    jw_string(arr, diag_code_str(diag->code));
    sb_add(arr, ",\"source\":\"aegir\",\"message\":", 28);
    {
        StrBuf msg;
        memset(&msg, 0, sizeof(msg));
        sb_add(&msg, diag_base_message(diag->code),
               strlen(diag_base_message(diag->code)));
        if (diag->detail[0] != '\0') {
            sb_add(&msg, ": ", 2);
            sb_add(&msg, diag->detail, strlen(diag->detail));
        }
        jw_string(arr, msg.data != NULL ? msg.data : "");
        free(msg.data);
    }
    sb_add(arr, "}", 1);
    (*count)++;
    free(uri);
}

static void publish_diagnostics(Lsp *l, Doc *d) {
    StrBuf params;
    StrBuf diags;
    size_t count = 0;
    memset(&params, 0, sizeof(params));
    memset(&diags, 0, sizeof(diags));
    if (d->has_diag && d->have_comp && d->comp.map.nmods > 0) {
        append_diag_for_module(&d->comp, &d->diag,
                               d->comp.map.mods[0].path,
                               d->comp.map.mods[0].src, &diags, &count);
    }
    sb_add(&params, "{\"uri\":", 7);
    jw_string(&params, d->uri);
    sb_add(&params, ",\"version\":", 11);
    jw_int(&params, d->version);
    sb_add(&params, ",\"diagnostics\":[", 16);
    if (count > 0) sb_add(&params, diags.data, diags.len);
    sb_add(&params, "]}", 2);
    send_notification("textDocument/publishDiagnostics", params.data,
                      params.len);
    free(params.data);
    free(diags.data);
    (void)l;
}

/* ------------------------------------------------------------------ */
/* Request handlers                                                    */
/* ------------------------------------------------------------------ */

static void loc_json(StrBuf *b, const AegirCompile *c, size_t offset,
                     size_t len) {
    const char *path = NULL;
    size_t local = 0;
    char *uri;
    const char *text;
    size_t tlen = 0;
    int l0, c0, l1, c1;
    if (!aegir_compile_locate(c, offset, &path, NULL, NULL, &local) ||
        path == NULL) {
        sb_add(b, "null", 4);
        return;
    }
    uri = path_to_uri(path);
    text = find_module_text(c, path, &tlen);
    if (text == NULL) {
        text = (const char *)c->src.data;
        tlen = c->src.len;
        local = offset;
    }
    offset_to_pos((const uint8_t *)text, tlen, local, &l0, &c0);
    offset_to_pos((const uint8_t *)text, tlen,
                  local + len <= tlen ? local + len : tlen, &l1, &c1);
    sb_add(b, "{\"uri\":", 7);
    jw_string(b, uri);
    sb_add(b, ",\"range\":{\"start\":{\"line\":", 26);
    jw_int(b, l0);
    sb_add(b, ",\"character\":", 13);
    jw_int(b, c0);
    sb_add(b, "},\"end\":{\"line\":", 16);
    jw_int(b, l1);
    sb_add(b, ",\"character\":", 13);
    jw_int(b, c1);
    sb_add(b, "}}}", 3);
    free(uri);
}

static void handle_hover(Lsp *l, const JVal *id, const JVal *params) {
    const char *uri = NULL;
    Doc *d;
    int line, character;
    size_t pos;
    size_t local_pos;
    HoverResult hr;
    StrBuf res;
    const JVal *td = jget(params, "textDocument");
    const JVal *p = jget(params, "position");
    (void)l;
    if (td == NULL || p == NULL) {
        send_error(id, -32602, "missing params");
        return;
    }
    uri = jstr(jget(td, "uri"), NULL);
    if (uri == NULL) { send_error(id, -32602, "missing uri"); return; }
    d = doc_find(l, uri);
    if (d == NULL || !d->have_comp) {
        send_result_raw(id, "null", 4);
        return;
    }
    line = jint(jget(p, "line"), 0);
    character = jint(jget(p, "character"), 0);
    pos = pos_to_offset(d->text, d->len, line, character);
    memset(&hr, 0, sizeof(hr));
    {
        size_t ci_scan;
        for (ci_scan = 0; ci_scan < d->comp.prog->nconsts; ci_scan++) {
            ConstDecl *cd = d->comp.prog->consts[ci_scan];
            if (pos >= cd->kw_offset && pos < cd->kw_offset + cd->span.len) {
                StrBuf cb;
                memset(&cb, 0, sizeof(cb));
                const_hover_str(&cb, &d->comp, cd);
                hover_set(&hr, cd->name.len,
                          cb.data != NULL ? cb.data : "", cb.len);
                free(cb.data);
                break;
            }
        }
        for (ci_scan = 0; ci_scan < d->comp.prog->nglobals; ci_scan++) {
            GlobalDecl *gd = d->comp.prog->globals[ci_scan];
            if (pos >= gd->kw_offset && pos < gd->span.offset + gd->span.len) {
                StrBuf gb;
                memset(&gb, 0, sizeof(gb));
                global_hover_str(&gb, &d->comp, gd);
                hover_set(&hr, gd->name.len,
                          gb.data != NULL ? gb.data : "", gb.len);
                free(gb.data);
                break;
            }
        }
        for (ci_scan = 0; ci_scan < d->comp.prog->nprotos; ci_scan++) {
            FunctionDecl *pf = d->comp.prog->protos[ci_scan];
            if (pos >= pf->name_offset &&
                pos < pf->name_offset + pf->name.len) {
                StrBuf pb;
                memset(&pb, 0, sizeof(pb));
                sb_add(&pb, "prototype ", 10);
                fn_sig_str(&pb, pf);
                sb_add(&pb, ";", 1);
                hover_set(&hr, pf->name.len,
                          pb.data != NULL ? pb.data : "", pb.len);
                free(pb.data);
                break;
            }
        }
    }
    {
        size_t fi;
        for (fi = 0; fi < d->comp.prog->nfuncs; fi++) {
            FunctionDecl *fn = d->comp.prog->funcs[fi];
            size_t ci;
            if (fn->is_extern || fn->is_template) continue;
            for (ci = 0; ci < fn->nclauses; ci++)
                hover_check_expr(&d->comp, fn, fn->clauses[ci].expr, pos, &hr);
            hover_check_stmt(&d->comp, fn, fn->body, pos, &hr);
        }
    }
    if (!hr.found) {
        free(hr.text.data);
        send_result_raw(id, "null", 4);
        return;
    }
    memset(&res, 0, sizeof(res));
    sb_add(&res, "{\"contents\":{\"kind\":\"markdown\",\"value\":", 39);
    jw_string(&res, hr.text.data != NULL ? hr.text.data : "");
    sb_add(&res, "},\"range\":{\"start\":{\"line\":", 27);
    {
        int l0, c0;
        offset_to_pos(d->text, d->len, pos, &l0, &c0);
        jw_int(&res, l0);
        sb_add(&res, ",\"character\":", 13);
        jw_int(&res, c0);
        sb_add(&res, "}}}", 3);
    }
    send_result_raw(id, res.data, res.len);
    free(res.data);
    free(hr.text.data);
    (void)local_pos;
}

static void handle_definition(Lsp *l, const JVal *id, const JVal *params,
                              bool declaration) {
    const char *uri = NULL;
    Doc *d;
    int line, character;
    size_t pos;
    DefResult dr;
    StrBuf res;
    const JVal *td = jget(params, "textDocument");
    const JVal *p = jget(params, "position");
    (void)declaration;
    if (td == NULL || p == NULL) {
        send_error(id, -32602, "missing params");
        return;
    }
    uri = jstr(jget(td, "uri"), NULL);
    if (uri == NULL) { send_error(id, -32602, "missing uri"); return; }
    d = doc_find(l, uri);
    if (d == NULL || !d->have_comp) {
        send_result_raw(id, "null", 4);
        return;
    }
    line = jint(jget(p, "line"), 0);
    character = jint(jget(p, "character"), 0);
    pos = pos_to_offset(d->text, d->len, line, character);
    memset(&dr, 0, sizeof(dr));
    {
        size_t ci_scan;
        for (ci_scan = 0; ci_scan < d->comp.prog->nconsts; ci_scan++) {
            ConstDecl *cd = d->comp.prog->consts[ci_scan];
            if (pos >= cd->name_offset &&
                pos < cd->name_offset + cd->name.len) {
                dr.found = true;
                dr.offset = cd->name_offset;
                dr.len = cd->name.len;
                dr.is_local = false;
                break;
            }
        }
        for (ci_scan = 0; ci_scan < d->comp.prog->nglobals; ci_scan++) {
            GlobalDecl *gd = d->comp.prog->globals[ci_scan];
            if (pos >= gd->name_offset &&
                pos < gd->name_offset + gd->name.len) {
                dr.found = true;
                dr.offset = gd->name_offset;
                dr.len = gd->name.len;
                dr.is_local = false;
                break;
            }
        }
        for (ci_scan = 0; ci_scan < d->comp.prog->nprotos; ci_scan++) {
            FunctionDecl *pf = d->comp.prog->protos[ci_scan];
            if (pos >= pf->name_offset &&
                pos < pf->name_offset + pf->name.len) {
                dr.found = true;
                dr.offset = pf->name_offset;
                dr.len = pf->name.len;
                dr.is_local = false;
                break;
            }
        }
    }
    {
        size_t fi;
        for (fi = 0; fi < d->comp.prog->nfuncs && !dr.found; fi++) {
            FunctionDecl *fn = d->comp.prog->funcs[fi];
            if (fn->is_extern || fn->is_template) continue;
            def_check_stmt(&d->comp, fn, fn->body, pos, &dr);
        }
    }
    if (!dr.found) {
        send_result_raw(id, "null", 4);
        return;
    }
    memset(&res, 0, sizeof(res));
    loc_json(&res, &d->comp, dr.offset, dr.len);
    send_result_raw(id, res.data, res.len);
    free(res.data);
    free(dr.path);
}

static void add_completion(StrBuf *items, bool *first, const char *label,
                           const char *kind, const char *detail, int rank) {
    if (!*first) sb_add(items, ",", 1);
    *first = false;
    sb_add(items, "{\"label\":", 9);
    jw_string(items, label);
    sb_add(items, ",\"kind\":", 8);
    sb_add(items, kind, strlen(kind));
    sb_add(items, ",\"detail\":", 10);
    jw_string(items, detail != NULL ? detail : "");
    sb_add(items, ",\"sortText\":", 12);
    {
        char sbuf[16];
        snprintf(sbuf, sizeof(sbuf), "\"%d_%s\"", rank, label);
        jw_string(items, sbuf);
    }
    sb_add(items, "}", 1);
}

static void add_match_binds_expr_completion(const AegirCompile *c,
                                            FunctionDecl *fn,
                                            const Expr *e, size_t pos,
                                            StrBuf *items, bool *first);

static void add_match_binds_stmt_completion(const AegirCompile *c,
                                            FunctionDecl *fn,
                                            const Stmt *st, size_t pos,
                                            StrBuf *items, bool *first) {
    size_t i;
    if (st == NULL) return;
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++)
            add_match_binds_stmt_completion(c, fn, st->u.block.items[i], pos,
                                            items, first);
        break;
    case ST_LOCAL:
        add_match_binds_expr_completion(c, fn, st->u.local.init, pos, items,
                                        first);
        break;
    case ST_IF:
        add_match_binds_expr_completion(c, fn, st->u.if_s.cond, pos, items,
                                        first);
        add_match_binds_stmt_completion(c, fn, st->u.if_s.then_stmt, pos,
                                        items, first);
        add_match_binds_stmt_completion(c, fn, st->u.if_s.else_stmt, pos,
                                        items, first);
        break;
    case ST_WHILE:
        add_match_binds_expr_completion(c, fn, st->u.while_s.cond, pos,
                                        items, first);
        for (i = 0; i < st->u.while_s.nclauses; i++)
            add_match_binds_expr_completion(
                c, fn, st->u.while_s.clauses[i].expr, pos, items, first);
        add_match_binds_stmt_completion(c, fn, st->u.while_s.body, pos, items,
                                        first);
        break;
    case ST_FOR:
        add_match_binds_stmt_completion(c, fn, st->u.for_s.init, pos, items,
                                        first);
        for (i = 0; i < st->u.for_s.nclauses; i++)
            add_match_binds_expr_completion(
                c, fn, st->u.for_s.clauses[i].expr, pos, items, first);
        add_match_binds_expr_completion(c, fn, st->u.for_s.cond, pos, items,
                                        first);
        add_match_binds_stmt_completion(c, fn, st->u.for_s.step, pos, items,
                                        first);
        add_match_binds_stmt_completion(c, fn, st->u.for_s.body, pos, items,
                                        first);
        break;
    case ST_SCOPE:
        add_match_binds_stmt_completion(c, fn, st->u.scope_s.body, pos,
                                        items, first);
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            add_match_binds_expr_completion(c, fn, arm->action, pos, items,
                                            first);
            add_match_binds_stmt_completion(c, fn, arm->body, pos, items,
                                            first);
        }
        break;
    case ST_DEFER:
        add_match_binds_stmt_completion(c, fn, st->u.defer_s.body, pos,
                                        items, first);
        break;
    case ST_LABEL:
        add_match_binds_stmt_completion(c, fn, st->u.label_s.body, pos,
                                        items, first);
        break;
    case ST_GOTO:
        break;
    case ST_THROW:
        add_match_binds_expr_completion(c, fn, st->u.throw_s.value, pos,
                                        items, first);
        break;
    case ST_TRY:
        if (st->u.try_s.catch_name.offset <= pos &&
            st->u.try_s.catch_name.len < 255) {
            char nm[256];
            TypeId t = (st->u.try_s.catch_slot < fn->local_count)
                           ? fn->local_types[st->u.try_s.catch_slot]
                           : TID_INVALID;
            memcpy(nm, st->u.try_s.catch_name.data,
                   st->u.try_s.catch_name.len);
            nm[st->u.try_s.catch_name.len] = '\0';
            add_completion(items, first, nm, "6", type_name(c, t), 1);
        }
        add_match_binds_stmt_completion(c, fn, st->u.try_s.body, pos, items,
                                        first);
        add_match_binds_stmt_completion(c, fn, st->u.try_s.catch_body, pos,
                                        items, first);
        break;
    case ST_RETURN:
        add_match_binds_expr_completion(c, fn, st->u.return_s.value, pos,
                                        items, first);
        break;
    case ST_ASSIGN:
        add_match_binds_expr_completion(c, fn, st->u.assign.target, pos,
                                        items, first);
        add_match_binds_expr_completion(c, fn, st->u.assign.value, pos,
                                        items, first);
        break;
    case ST_EXPR:
        add_match_binds_expr_completion(c, fn, st->u.expr_s.expr, pos, items,
                                        first);
        break;
    case ST_MATCH:
        add_match_binds_expr_completion(c, fn, st->u.match_s.scrutinee, pos,
                                        items, first);
        for (i = 0; i < st->u.match_s.narms; i++) {
            add_match_binds_expr_completion(c, fn,
                                            st->u.match_s.arms[i].guard, pos,
                                            items, first);
            add_match_binds_stmt_completion(c, fn,
                                            st->u.match_s.arms[i].body, pos,
                                            items, first);
        }
        break;
    case ST_UNCHECKED:
        add_match_binds_stmt_completion(c, fn, st->u.unchecked_s.body, pos,
                                        items, first);
        break;
    default:
        break;
    }
}

static void add_match_binds_expr_completion(const AegirCompile *c,
                                            FunctionDecl *fn,
                                            const Expr *e, size_t pos,
                                            StrBuf *items, bool *first) {
    size_t i;
    if (e == NULL) return;
    switch (e->kind) {
    case EX_METHOD_CALL:
        add_match_binds_expr_completion(c, fn, e->u.method_call.receiver,
                                        pos, items, first);
        for (i = 0; i < e->u.method_call.nargs; i++)
            add_match_binds_expr_completion(c, fn, e->u.method_call.args[i],
                                            pos, items, first);
        break;
    case EX_CALL:
        for (i = 0; i < e->u.call.nargs; i++)
            add_match_binds_expr_completion(c, fn, e->u.call.args[i], pos,
                                            items, first);
        break;
    case EX_UNARY:
        add_match_binds_expr_completion(c, fn, e->u.unary.operand, pos, items,
                                        first);
        break;
    case EX_CHAIN:
        add_match_binds_expr_completion(c, fn, e->u.chain.first, pos, items,
                                        first);
        for (i = 0; i < e->u.chain.count; i++)
            add_match_binds_expr_completion(c, fn, e->u.chain.rest[i], pos,
                                            items, first);
        break;
    case EX_GROUP:
        add_match_binds_expr_completion(c, fn, e->u.group.inner, pos, items,
                                        first);
        break;
    case EX_FIELD:
        add_match_binds_expr_completion(c, fn, e->u.field.base, pos, items,
                                        first);
        break;
    case EX_BORROW:
        add_match_binds_expr_completion(c, fn, e->u.borrow.operand, pos,
                                        items, first);
        break;
    case EX_CAST:
        add_match_binds_expr_completion(c, fn, e->u.cast.operand, pos, items,
                                        first);
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++)
            add_match_binds_expr_completion(c, fn,
                                            e->u.struct_lit.fields[i].value,
                                            pos, items, first);
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++)
            add_match_binds_expr_completion(c, fn, e->u.variant.args[i], pos,
                                            items, first);
        break;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++)
            add_match_binds_expr_completion(c, fn, e->u.spawn.args[i], pos,
                                            items, first);
        break;
    case EX_INDEX:
        add_match_binds_expr_completion(c, fn, e->u.index.base, pos, items,
                                        first);
        add_match_binds_expr_completion(c, fn, e->u.index.index, pos, items,
                                        first);
        break;
    case EX_SLICE:
        add_match_binds_expr_completion(c, fn, e->u.slice.base, pos, items,
                                        first);
        add_match_binds_expr_completion(c, fn, e->u.slice.lo, pos, items,
                                        first);
        add_match_binds_expr_completion(c, fn, e->u.slice.hi, pos, items,
                                        first);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++)
            add_match_binds_expr_completion(c, fn, e->u.array_lit.items[i],
                                            pos, items, first);
        break;
    case EX_TRY:
        add_match_binds_expr_completion(c, fn, e->u.try_expr.operand, pos,
                                        items, first);
        break;
    case EX_MATCH:
        add_match_binds_expr_completion(c, fn, e->u.match_e.scrutinee, pos,
                                        items, first);
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            size_t b;
            for (b = 0; b < arm->nbinds; b++) {
                if (arm->binds[b].offset <= pos) {
                    char nm[256];
                    size_t l = arm->binds[b].len < sizeof(nm) - 1u
                                   ? arm->binds[b].len : sizeof(nm) - 1u;
                    TypeId t = (arm->bind_slots != NULL)
                                   ? fn->local_types[arm->bind_slots[b]]
                                   : TID_INVALID;
                    memcpy(nm, arm->binds[b].data, l);
                    nm[l] = '\0';
                    add_completion(items, first, nm, "6", type_name(c, t), 1);
                }
            }
            add_match_binds_expr_completion(c, fn, arm->guard, pos, items,
                                            first);
            add_match_binds_expr_completion(c, fn, arm->value, pos, items,
                                            first);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr)
                add_match_binds_expr_completion(c, fn,
                                                e->u.interp.parts[i].expr,
                                                pos, items, first);
        }
        break;
    default:
        break;
    }
}

static void collect_locals_completion(const AegirCompile *c, FunctionDecl *fn,
                                      size_t pos, StrBuf *items, bool *first,
                                      bool *seen) {
    size_t i;
    if (fn == NULL || fn->body == NULL) return;
    for (i = 0; i < fn->nparams; i++) {
        if (fn->params[i].name.offset > pos) continue;
        if (fn->params[i].name.len < 256 &&
            !seen[(unsigned char)fn->params[i].name.data[0]]) {
            /* dedupe by simple name compare below; just add unique via linear check omitted */
        }
        (void)seen;
        {
            char nm[256];
            size_t l = fn->params[i].name.len < sizeof(nm) - 1u
                           ? fn->params[i].name.len : sizeof(nm) - 1u;
            memcpy(nm, fn->params[i].name.data, l);
            nm[l] = '\0';
            add_completion(items, first, nm, "6",
                           type_name(c, fn->params[i].type.resolved), 1);
        }
    }
    add_match_binds_stmt_completion(c, fn, fn->body, pos, items, first);
    {
        Stmt *stack[512];
        size_t sp = 0;
        stack[sp++] = fn->body;
        while (sp > 0) {
            Stmt *st = stack[--sp];
            size_t k;
            if (st == NULL) continue;
            switch (st->kind) {
            case ST_BLOCK:
                for (k = 0; k < st->u.block.count && sp < 512; k++)
                    stack[sp++] = st->u.block.items[k];
                break;
            case ST_LOCAL:
                if (st->u.local.name.offset <= pos) {
                    char nm[256];
                    size_t l = st->u.local.name.len < sizeof(nm) - 1u
                                   ? st->u.local.name.len : sizeof(nm) - 1u;
                    TypeId t = (st->u.local.slot < fn->local_count)
                                   ? fn->local_types[st->u.local.slot]
                                   : TID_INVALID;
                    memcpy(nm, st->u.local.name.data, l);
                    nm[l] = '\0';
                    add_completion(items, first, nm, "6", type_name(c, t), 1);
                }
                break;
            case ST_CONST: {
                ConstDecl *cd = st->u.const_stmt.decl;
                if (cd != NULL && cd->name_offset <= pos &&
                    cd->name.len < 255) {
                    char nm[256];
                    StrBuf csig;
                    memcpy(nm, cd->name.data, cd->name.len);
                    nm[cd->name.len] = '\0';
                    memset(&csig, 0, sizeof(csig));
                    const_sig_str(&csig, c, cd);
                    add_completion(items, first, nm, "21",
                                   csig.data != NULL ? csig.data : "", 1);
                    free(csig.data);
                }
                break;
            }
            case ST_IF:
                if (st->u.if_s.then_stmt != NULL && sp < 512)
                    stack[sp++] = st->u.if_s.then_stmt;
                if (st->u.if_s.else_stmt != NULL && sp < 512)
                    stack[sp++] = st->u.if_s.else_stmt;
                break;
            case ST_WHILE:
                if (st->u.while_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.while_s.body;
                break;
            case ST_FOR:
                if (st->u.for_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.for_s.body;
                if (st->u.for_s.step != NULL && sp < 512)
                    stack[sp++] = st->u.for_s.step;
                break;
            case ST_LOOP:
                if (st->u.loop_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.loop_s.body;
                break;
            case ST_DO_WHILE:
                if (st->u.do_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.do_s.body;
                break;
            case ST_SCOPE:
                if (st->u.scope_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.scope_s.body;
                break;
            case ST_SELECT:
                for (k = 0; k < st->u.select_s.narms && sp < 512; k++)
                    stack[sp++] = st->u.select_s.arms[k].body;
                break;
            case ST_DEFER:
                if (st->u.defer_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.defer_s.body;
                break;
            case ST_LABEL:
                if (st->u.label_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.label_s.body;
                break;
            case ST_GOTO:
                break;
            case ST_TRY:
                if (st->u.try_s.catch_name.offset <= pos &&
                    st->u.try_s.catch_name.len < 255) {
                    char nm[256];
                    TypeId t = (st->u.try_s.catch_slot < fn->local_count)
                                   ? fn->local_types[st->u.try_s.catch_slot]
                                   : TID_INVALID;
                    size_t l = st->u.try_s.catch_name.len;
                    memcpy(nm, st->u.try_s.catch_name.data, l);
                    nm[l] = '\0';
                    add_completion(items, first, nm, "6", type_name(c, t), 1);
                }
                if (st->u.try_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.try_s.body;
                if (st->u.try_s.catch_body != NULL && sp < 512)
                    stack[sp++] = st->u.try_s.catch_body;
                break;
            case ST_UNCHECKED:
                if (st->u.unchecked_s.body != NULL && sp < 512)
                    stack[sp++] = st->u.unchecked_s.body;
                break;
            case ST_MATCH:
                for (k = 0; k < st->u.match_s.narms && sp < 512; k++) {
                    MatchArm *arm = &st->u.match_s.arms[k];
                    size_t b;
                    for (b = 0; b < arm->nbinds; b++) {
                        char nm[256];
                        size_t l = arm->binds[b].len < sizeof(nm) - 1u
                                       ? arm->binds[b].len : sizeof(nm) - 1u;
                        TypeId t = (arm->bind_slots != NULL)
                                       ? fn->local_types[arm->bind_slots[b]]
                                       : TID_INVALID;
                        memcpy(nm, arm->binds[b].data, l);
                        nm[l] = '\0';
                        add_completion(items, first, nm, "6", type_name(c, t), 1);
                    }
                    if (arm->body != NULL) stack[sp++] = arm->body;
                }
                break;
            default:
                break;
            }
        }
    }
}

static void handle_completion(Lsp *l, const JVal *id, const JVal *params) {
    const char *uri = NULL;
    Doc *d;
    int line, character;
    size_t pos;
    StrBuf items;
    bool first = true;
    const JVal *td = jget(params, "textDocument");
    const JVal *p = jget(params, "position");
    if (td == NULL || p == NULL) {
        send_error(id, -32602, "missing params");
        return;
    }
    uri = jstr(jget(td, "uri"), NULL);
    if (uri == NULL) { send_error(id, -32602, "missing uri"); return; }
    d = doc_find(l, uri);
    memset(&items, 0, sizeof(items));
    if (d != NULL && d->have_comp) {
        FunctionDecl *cur_fn = NULL;
        size_t fi, wi;
        line = jint(jget(p, "line"), 0);
        character = jint(jget(p, "character"), 0);
        pos = pos_to_offset(d->text, d->len, line, character);
        for (fi = 0; fi < d->comp.prog->nfuncs; fi++) {
            FunctionDecl *fn = d->comp.prog->funcs[fi];
            if (fn->is_extern || fn->is_template || fn->body == NULL) continue;
            if (pos >= fn->body->span.offset &&
                pos <= fn->body->span.offset + fn->body->span.len) {
                cur_fn = fn;
                break;
            }
        }
        if (cur_fn != NULL) {
            bool seen[256];
            memset(seen, 0, sizeof(seen));
            collect_locals_completion(&d->comp, cur_fn, pos, &items, &first,
                                      seen);
        }
        for (fi = 0; fi < d->comp.prog->nfuncs; fi++) {
            FunctionDecl *fn = d->comp.prog->funcs[fi];
            if (fn->origin != NULL) continue;
            if (fn->name.len < 255) {
                char nm[256];
                memcpy(nm, fn->name.data, fn->name.len);
                nm[fn->name.len] = '\0';
                {
                    StrBuf sig;
                    memset(&sig, 0, sizeof(sig));
                    fn_sig_str(&sig, fn);
                    add_completion(&items, &first, nm, "3",
                                   sig.data != NULL ? sig.data : "", 2);
                    free(sig.data);
                }
            }
        }
        for (fi = 0; fi < d->comp.prog->nconsts; fi++) {
            ConstDecl *cd = d->comp.prog->consts[fi];
            if (cd->name.len < 255) {
                char nm[256];
                StrBuf csig;
                memcpy(nm, cd->name.data, cd->name.len);
                nm[cd->name.len] = '\0';
                memset(&csig, 0, sizeof(csig));
                const_sig_str(&csig, &d->comp, cd);
                add_completion(&items, &first, nm, "21",
                               csig.data != NULL ? csig.data : "", 2);
                free(csig.data);
            }
        }
        for (fi = 0; fi < d->comp.prog->nglobals; fi++) {
            GlobalDecl *gd = d->comp.prog->globals[fi];
            if (gd->name.len < 255) {
                char nm[256];
                StrBuf gsig;
                memcpy(nm, gd->name.data, gd->name.len);
                nm[gd->name.len] = '\0';
                memset(&gsig, 0, sizeof(gsig));
                global_sig_str(&gsig, &d->comp, gd);
                add_completion(&items, &first, nm, "6",
                               gsig.data != NULL ? gsig.data : "", 2);
                free(gsig.data);
            }
        }
        for (fi = 0; fi < d->comp.prog->nstructs; fi++) {
            StructDecl *sd = d->comp.prog->structs[fi];
            if (sd->origin != NULL || sd->name.len >= 255) continue;
            {
                char nm[256];
                memcpy(nm, sd->name.data, sd->name.len);
                nm[sd->name.len] = '\0';
                add_completion(&items, &first, nm, "22", "struct", 2);
            }
        }
        for (fi = 0; fi < d->comp.prog->nenums; fi++) {
            EnumDecl *ed = d->comp.prog->enums[fi];
            if (ed->origin != NULL || ed->name.len >= 255) continue;
            {
                char nm[256];
                memcpy(nm, ed->name.data, ed->name.len);
                nm[ed->name.len] = '\0';
                add_completion(&items, &first, nm, "13", "enum", 2);
            }
        }
        for (fi = 0; fi < d->comp.prog->ntraits; fi++) {
            TraitDecl *tdecl = d->comp.prog->traits[fi];
            if (tdecl->name.len >= 255) continue;
            {
                char nm[256];
                memcpy(nm, tdecl->name.data, tdecl->name.len);
                nm[tdecl->name.len] = '\0';
                add_completion(&items, &first, nm, "8", "trait", 2);
            }
        }
        {
            static const char *const kws[] = {
                "if", "else", "while", "for", "loop", "do", "defer",
                "return", "break", "continue", "struct", "enum", "match",
                "true", "false", "spawn", "as", "mut", "extern", "requires",
                "ensures", "invariant", "decreases", "drop", "unchecked",
                "i32", "i64", "u32", "u64", "f32", "f64", "bool", "str",
                "void", "import", "const", "global", "goto", "trait", "impl",
                "fn", "throw", "try", "catch", "pub", "select", "scope",
                "async"
            };
            for (wi = 0; wi < sizeof(kws) / sizeof(kws[0]); wi++) {
                add_completion(&items, &first, kws[wi], "14", "keyword", 3);
            }
        }
    }
    {
        StrBuf res;
        memset(&res, 0, sizeof(res));
        sb_add(&res, "{\"isIncomplete\":false,\"items\":[", 31);
        if (items.len > 0) sb_add(&res, items.data, items.len);
        sb_add(&res, "]}", 2);
        send_result_raw(id, res.data, res.len);
        free(res.data);
    }
    free(items.data);
}

static void symbol_emit(StrBuf *arr, bool *first, const char *name,
                        size_t name_len, int kind, const AegirCompile *c,
                        size_t offset, size_t end_offset) {
    const char *path = NULL;
    size_t local = 0;
    const char *text;
    size_t tlen = 0;
    int l0, c0, l1, c1;
    if (!aegir_compile_locate(c, offset, &path, NULL, NULL, &local) ||
        path == NULL) {
        return;
    }
    text = find_module_text(c, path, &tlen);
    if (text == NULL) {
        text = (const char *)c->src.data;
        tlen = c->src.len;
        local = offset;
    }
    offset_to_pos((const uint8_t *)text, tlen, local, &l0, &c0);
    {
        size_t local_end = end_offset;
        if (!aegir_compile_locate(c, end_offset, &path, NULL, NULL,
                                  &local_end)) {
            local_end = tlen;
        }
        offset_to_pos((const uint8_t *)text, tlen,
                      local_end <= tlen ? local_end : tlen, &l1, &c1);
    }
    if (!*first) sb_add(arr, ",", 1);
    *first = false;
    sb_add(arr, "{\"name\":", 8);
    {
        char nm[256];
        size_t l = name_len < sizeof(nm) - 1u ? name_len : sizeof(nm) - 1u;
        memcpy(nm, name, l);
        nm[l] = '\0';
        jw_string(arr, nm);
    }
    sb_add(arr, ",\"kind\":", 8);
    jw_int(arr, kind);
    sb_add(arr, ",\"range\":{\"start\":{\"line\":", 26);
    jw_int(arr, l0);
    sb_add(arr, ",\"character\":", 13);
    jw_int(arr, c0);
    sb_add(arr, "},\"end\":{\"line\":", 16);
    jw_int(arr, l1);
    sb_add(arr, ",\"character\":", 13);
    jw_int(arr, c1);
    sb_add(arr, "}},\"selectionRange\":{\"start\":{\"line\":", 37);
    jw_int(arr, l0);
    sb_add(arr, ",\"character\":", 13);
    jw_int(arr, c0);
    sb_add(arr, "},\"end\":{\"line\":", 16);
    jw_int(arr, l0);
    sb_add(arr, ",\"character\":", 13);
    jw_int(arr, c0 + (int)name_len);
    sb_add(arr, "}}}", 3);
}

static size_t fn_end_offset(const FunctionDecl *fn) {
    if (fn->body != NULL) return fn->body->span.offset + fn->body->span.len;
    return fn->name_offset + fn->name.len;
}

static size_t struct_end_offset(const StructDecl *sd) {
    size_t end = sd->name_offset + sd->name.len;
    size_t i;
    for (i = 0; i < sd->nfields; i++) {
        size_t e = sd->fields[i].type.span.offset + sd->fields[i].type.span.len;
        if (e > end) end = e;
        e = sd->fields[i].name.offset + sd->fields[i].name.len;
        if (e > end) end = e;
    }
    return end + 2u;
}

static size_t enum_end_offset(const EnumDecl *ed) {
    size_t end = ed->name_offset + ed->name.len;
    size_t i;
    for (i = 0; i < ed->nvariants; i++) {
        size_t e = ed->variants[i].name.offset + ed->variants[i].name.len;
        size_t p;
        if (e > end) end = e;
        for (p = 0; p < ed->variants[i].npayload; p++) {
            e = ed->variants[i].payload[p].span.offset +
                ed->variants[i].payload[p].span.len;
            if (e > end) end = e;
        }
    }
    return end + 2u;
}

static bool offset_in_entry(const AegirCompile *c, size_t offset,
                            const char *doc_path) {
    const char *path = NULL;
    if (!aegir_compile_locate(c, offset, &path, NULL, NULL, NULL)) return false;
    return path != NULL && strcmp(path, doc_path) == 0;
}

static void handle_document_symbol(Lsp *l, const JVal *id,
                                   const JVal *params) {
    const JVal *td = jget(params, "textDocument");
    const char *uri;
    Doc *d;
    StrBuf res;
    bool first = true;
    size_t i;
    if (td == NULL) { send_error(id, -32602, "missing params"); return; }
    uri = jstr(jget(td, "uri"), NULL);
    if (uri == NULL) { send_error(id, -32602, "missing uri"); return; }
    d = doc_find(l, uri);
    memset(&res, 0, sizeof(res));
    sb_add(&res, "[", 1);
    if (d != NULL && d->have_comp) {
        for (i = 0; i < d->comp.prog->nfuncs; i++) {
            FunctionDecl *fn = d->comp.prog->funcs[i];
            if (fn->origin != NULL || fn->is_template) continue;
            if (!offset_in_entry(&d->comp, fn->name_offset, d->path)) continue;
            symbol_emit(&res, &first, fn->name.data, fn->name.len, 12,
                        &d->comp, fn->name_offset, fn_end_offset(fn));
        }
        for (i = 0; i < d->comp.prog->nconsts; i++) {
            ConstDecl *cd = d->comp.prog->consts[i];
            if (!offset_in_entry(&d->comp, cd->name_offset, d->path)) continue;
            symbol_emit(&res, &first, cd->name.data, cd->name.len, 14,
                        &d->comp, cd->name_offset,
                        cd->span.offset + cd->span.len);
        }
        for (i = 0; i < d->comp.prog->nglobals; i++) {
            GlobalDecl *gd = d->comp.prog->globals[i];
            if (!offset_in_entry(&d->comp, gd->name_offset, d->path)) continue;
            symbol_emit(&res, &first, gd->name.data, gd->name.len, 13,
                        &d->comp, gd->name_offset,
                        gd->span.offset + gd->span.len);
        }
        for (i = 0; i < d->comp.prog->nstructs; i++) {
            StructDecl *sd = d->comp.prog->structs[i];
            if (sd->origin != NULL) continue;
            if (!offset_in_entry(&d->comp, sd->name_offset, d->path)) continue;
            symbol_emit(&res, &first, sd->name.data, sd->name.len, 23,
                        &d->comp, sd->name_offset, struct_end_offset(sd));
        }
        for (i = 0; i < d->comp.prog->nenums; i++) {
            EnumDecl *ed = d->comp.prog->enums[i];
            if (ed->origin != NULL) continue;
            if (!offset_in_entry(&d->comp, ed->name_offset, d->path)) continue;
            symbol_emit(&res, &first, ed->name.data, ed->name.len, 10,
                        &d->comp, ed->name_offset, enum_end_offset(ed));
        }
        for (i = 0; i < d->comp.prog->ntraits; i++) {
            TraitDecl *tdecl = d->comp.prog->traits[i];
            if (!offset_in_entry(&d->comp, tdecl->name_offset, d->path)) continue;
            symbol_emit(&res, &first, tdecl->name.data, tdecl->name.len, 11,
                        &d->comp, tdecl->name_offset,
                        tdecl->span.offset + tdecl->span.len);
        }
    }
    sb_add(&res, "]", 1);
    send_result_raw(id, res.data, res.len);
    free(res.data);
}

static void handle_workspace_symbol(Lsp *l, const JVal *id,
                                    const JVal *params) {
    const char *query = jstr(jget(params, "query"), NULL);
    StrBuf res;
    bool first = true;
    size_t i;
    Doc *d;
    if (query == NULL) query = "";
    memset(&res, 0, sizeof(res));
    sb_add(&res, "[", 1);
    for (d = l->docs; d != NULL; d = d->next) {
        if (!d->have_comp) continue;
        for (i = 0; i < d->comp.prog->nfuncs && i < 200; i++) {
            FunctionDecl *fn = d->comp.prog->funcs[i];
            if (fn->origin != NULL || fn->is_template) continue;
            if (query[0] != '\0' &&
                !strstr((const char *)fn->name.data, query)) {
                /* fn->name.data not NUL terminated; use bounded compare */
                size_t ql = strlen(query);
                bool match = false;
                if (fn->name.len >= ql) {
                    size_t k;
                    for (k = 0; k + ql <= fn->name.len; k++) {
                        if (memcmp(fn->name.data + k, query, ql) == 0) {
                            match = true;
                            break;
                        }
                    }
                }
                if (!match) continue;
            }
            symbol_emit(&res, &first, fn->name.data, fn->name.len, 12,
                        &d->comp, fn->name_offset, fn_end_offset(fn));
        }
        for (i = 0; i < d->comp.prog->nconsts && i < 200; i++) {
            ConstDecl *cd = d->comp.prog->consts[i];
            size_t ql = strlen(query);
            bool match = ql == 0;
            size_t k;
            if (!match && cd->name.len >= ql) {
                for (k = 0; k + ql <= cd->name.len; k++) {
                    if (memcmp(cd->name.data + k, query, ql) == 0) {
                        match = true;
                        break;
                    }
                }
            }
            if (!match) continue;
            symbol_emit(&res, &first, cd->name.data, cd->name.len, 14,
                        &d->comp, cd->name_offset,
                        cd->span.offset + cd->span.len);
        }
        for (i = 0; i < d->comp.prog->nglobals && i < 200; i++) {
            GlobalDecl *gd = d->comp.prog->globals[i];
            size_t ql = strlen(query);
            bool match = ql == 0;
            size_t k;
            if (!match && gd->name.len >= ql) {
                for (k = 0; k + ql <= gd->name.len; k++) {
                    if (memcmp(gd->name.data + k, query, ql) == 0) {
                        match = true;
                        break;
                    }
                }
            }
            if (!match) continue;
            symbol_emit(&res, &first, gd->name.data, gd->name.len, 13,
                        &d->comp, gd->name_offset,
                        gd->span.offset + gd->span.len);
        }
        break;
    }
    sb_add(&res, "]", 1);
    send_result_raw(id, res.data, res.len);
    free(res.data);
}

static void handle_formatting(Lsp *l, const JVal *id, const JVal *params) {
    const JVal *td = jget(params, "textDocument");
    const char *uri;
    Doc *d;
    char *formatted = NULL;
    size_t flen = 0;
    int width = AEGIR_FMT_DEFAULT_WIDTH;
    char errbuf[256];
    StrBuf res;
    if (td == NULL) { send_error(id, -32602, "missing params"); return; }
    uri = jstr(jget(td, "uri"), NULL);
    if (uri == NULL) { send_error(id, -32602, "missing uri"); return; }
    d = doc_find(l, uri);
    if (d == NULL) { send_result_raw(id, "[]", 2); return; }
    if (d->has_diag) { send_result_raw(id, "[]", 2); return; }
    if (!aegir_fmt_resolve_width(d->path, NULL, false, 0, &width, errbuf,
                                 sizeof(errbuf))) {
        lsp_log("formatting config error for %s: %s", d->uri, errbuf);
        send_result_raw(id, "[]", 2);
        return;
    }
    if (!aegir_format_buffer((const char *)d->text, d->len, width, &formatted,
                             &flen)) {
        send_result_raw(id, "[]", 2);
        return;
    }
    memset(&res, 0, sizeof(res));
    if (flen == d->len && memcmp(formatted, d->text, d->len) == 0) {
        free(formatted);
        send_result_raw(id, "[]", 2);
        return;
    }
    {
        size_t prefix = 0;
        size_t suffix = 0;
        size_t min_len = flen < d->len ? flen : d->len;
        int l0, c0, l1, c1;
        while (prefix < min_len && d->text[prefix] == (uint8_t)formatted[prefix]) {
            prefix++;
        }
        while (suffix < min_len - prefix &&
               d->text[d->len - 1u - suffix] ==
                   (uint8_t)formatted[flen - 1u - suffix]) {
            suffix++;
        }
        offset_to_pos(d->text, d->len, prefix, &l0, &c0);
        offset_to_pos(d->text, d->len, d->len - suffix, &l1, &c1);
        sb_add(&res, "[{\"range\":{\"start\":{\"line\":", 27);
        jw_int(&res, l0);
        sb_add(&res, ",\"character\":", 13);
        jw_int(&res, c0);
        sb_add(&res, "},\"end\":{\"line\":", 16);
        jw_int(&res, l1);
        sb_add(&res, ",\"character\":", 13);
        jw_int(&res, c1);
        sb_add(&res, "}},\"newText\":", 13);
        {
            size_t nlen = flen - suffix - prefix;
            char *nt = (char *)malloc(nlen + 1u);
            memcpy(nt, formatted + prefix, nlen);
            nt[nlen] = '\0';
            jw_string(&res, nt);
            free(nt);
        }
        sb_add(&res, "}]", 2);
    }
    free(formatted);
    send_result_raw(id, res.data, res.len);
    free(res.data);
}

static void handle_code_action(Lsp *l, const JVal *id, const JVal *params) {
    const JVal *td = jget(params, "textDocument");
    const char *uri;
    Doc *d;
    StrBuf res;
    bool first = true;
    if (td == NULL) { send_error(id, -32602, "missing params"); return; }
    uri = jstr(jget(td, "uri"), NULL);
    if (uri == NULL) { send_error(id, -32602, "missing uri"); return; }
    d = doc_find(l, uri);
    memset(&res, 0, sizeof(res));
    sb_add(&res, "[", 1);
    if (d != NULL && d->have_comp) {
        LintResult lr;
        size_t i;
        lint_result_init(&lr);
        if (aegir_lint_analyze(&d->comp, &lr)) {
            for (i = 0; i < lr.count; i++) {
                LintIssue *it = &lr.items[i];
                if (!it->has_fix) continue;
                {
                    int l0, c0, l1, c1;
                    size_t local_s = it->fix_start;
                    size_t local_e = it->fix_end;
                    if (local_s > d->len || local_e > d->len ||
                        local_e < local_s) continue;
                    offset_to_pos(d->text, d->len, local_s, &l0, &c0);
                    offset_to_pos(d->text, d->len, local_e, &l1, &c1);
                    if (!first) sb_add(&res, ",", 1);
                    first = false;
                    sb_add(&res, "{\"title\":", 9);
                    {
                        char title[256];
                        snprintf(title, sizeof(title), "Fix %s: %s", it->code,
                                 it->message);
                        jw_string(&res, title);
                    }
                    sb_add(&res, ",\"kind\":\"quickfix\",\"edit\":{\"changes\":{", 38);
                    jw_string(&res, d->uri);
                    sb_add(&res, ":[{\"range\":{\"start\":{\"line\":", 28);
                    jw_int(&res, l0);
                    sb_add(&res, ",\"character\":", 13);
                    jw_int(&res, c0);
                    sb_add(&res, "},\"end\":{\"line\":", 16);
                    jw_int(&res, l1);
                    sb_add(&res, ",\"character\":", 13);
                    jw_int(&res, c1);
                    sb_add(&res, "}},\"newText\":", 13);
                    jw_string(&res, it->fix_text != NULL ? it->fix_text : "");
                    sb_add(&res, "}]}}}", 5);
                }
            }
            lint_result_destroy(&lr);
        }
    }
    sb_add(&res, "]", 1);
    send_result_raw(id, res.data, res.len);
    free(res.data);
}

static void apply_did_change(Doc *d, const JVal *changes) {
    size_t i;
    if (changes == NULL || changes->kind != J_ARR) return;
    for (i = 0; i < changes->n; i++) {
        JVal *ch = changes->items[i];
        const char *text = jstr(jget(ch, "text"), NULL);
        size_t tlen = 0;
        const JVal *range;
        size_t start = 0;
        size_t end = d->len;
        if (text == NULL) continue;
        (void)jstr(jget(ch, "text"), &tlen);
        range = jget(ch, "range");
        if (range != NULL && range->kind == J_OBJ) {
            const JVal *st = jget(range, "start");
            const JVal *en = jget(range, "end");
            if (st != NULL && en != NULL) {
                start = pos_to_offset(d->text, d->len,
                                      jint(jget(st, "line"), 0),
                                      jint(jget(st, "character"), 0));
                end = pos_to_offset(d->text, d->len,
                                    jint(jget(en, "line"), 0),
                                    jint(jget(en, "character"), 0));
                if (end < start) end = start;
            }
        }
        {
            size_t new_len = d->len - (end - start) + tlen;
            uint8_t *buf = (uint8_t *)malloc(new_len + 1u);
            memcpy(buf, d->text, start);
            memcpy(buf + start, text, tlen);
            memcpy(buf + start + tlen, d->text + end, d->len - end);
            buf[new_len] = '\0';
            free(d->text);
            d->text = buf;
            d->len = new_len;
        }
    }
}

static void handle_notification(Lsp *l, const char *method,
                                const JVal *params) {
    if (strcmp(method, "initialized") == 0) {
        return;
    }
    if (strcmp(method, "exit") == 0) {
        l->exit_requested = true;
        l->exit_ok = l->shutdown;
        return;
    }
    if (strcmp(method, "$/cancelRequest") == 0) {
        return;
    }
    if (strncmp(method, "textDocument/", 13) == 0) {
        const JVal *td = jget(params, "textDocument");
        const char *uri = td != NULL ? jstr(jget(td, "uri"), NULL) : NULL;
        if (uri == NULL) return;
        if (strcmp(method, "textDocument/didOpen") == 0) {
            const JVal *item = jget(params, "textDocument");
            const char *text = jstr(jget(item, "text"), NULL);
            size_t tlen = 0;
            int version = jint(jget(item, "version"), 0);
            (void)jstr(jget(item, "text"), &tlen);
            if (text != NULL) {
                Doc *d = doc_open(l, uri, text, tlen, version);
                doc_analyze(d);
                publish_diagnostics(l, d);
            }
        } else if (strcmp(method, "textDocument/didChange") == 0) {
            Doc *d = doc_find(l, uri);
            if (d != NULL) {
                d->version = jint(jget(params, "textDocument.version"), d->version);
                apply_did_change(d, jget(params, "contentChanges"));
                doc_clear_comp(d);
                doc_analyze(d);
                publish_diagnostics(l, d);
            }
        } else if (strcmp(method, "textDocument/didClose") == 0) {
            doc_remove(l, uri);
            {
                StrBuf p;
                memset(&p, 0, sizeof(p));
                sb_add(&p, "{\"uri\":", 7);
                jw_string(&p, uri);
                sb_add(&p, ",\"diagnostics\":[]}", 18);
                send_notification("textDocument/publishDiagnostics", p.data,
                                  p.len);
                free(p.data);
            }
        } else if (strcmp(method, "textDocument/didSave") == 0) {
            Doc *d = doc_find(l, uri);
            if (d != NULL) {
                const JVal *textv = jget(params, "text");
                const char *text = jstr(textv, NULL);
                if (text != NULL) {
                    size_t tlen = 0;
                    (void)jstr(textv, &tlen);
                    doc_open(l, uri, text, tlen, d->version);
                    d = doc_find(l, uri);
                }
                doc_analyze(d);
                publish_diagnostics(l, d);
            }
        }
    }
}

static void handle_request(Lsp *l, const JVal *id, const char *method,
                           const JVal *params) {
    if (strcmp(method, "initialize") == 0) {
        const char *caps =
            "{\"capabilities\":{"
            "\"textDocumentSync\":{\"openClose\":true,\"change\":2,"
            "\"save\":{\"includeText\":false}},"
            "\"hoverProvider\":true,"
            "\"definitionProvider\":true,"
            "\"declarationProvider\":true,"
            "\"completionProvider\":{\"triggerCharacters\":[\".\",\"[\",\"::\"]},"
            "\"documentSymbolProvider\":true,"
            "\"workspaceSymbolProvider\":true,"
            "\"documentFormattingProvider\":true,"
            "\"codeActionProvider\":true},"
            "\"serverInfo\":{\"name\":\"aegir-lang\",\"version\":\"0.6.0-m5\"}}";
        const JVal *root = jget(params, "rootUri");
        const char *ruri = jstr(root, NULL);
        if (ruri != NULL) {
            free(l->root_uri);
            l->root_uri = strdup(ruri);
        }
        send_result_raw(id, caps, strlen(caps));
    } else if (strcmp(method, "shutdown") == 0) {
        l->shutdown = true;
        send_result_raw(id, "null", 4);
    } else if (strcmp(method, "textDocument/hover") == 0) {
        handle_hover(l, id, params);
    } else if (strcmp(method, "textDocument/definition") == 0) {
        handle_definition(l, id, params, false);
    } else if (strcmp(method, "textDocument/declaration") == 0) {
        handle_definition(l, id, params, true);
    } else if (strcmp(method, "textDocument/completion") == 0) {
        handle_completion(l, id, params);
    } else if (strcmp(method, "textDocument/documentSymbol") == 0) {
        handle_document_symbol(l, id, params);
    } else if (strcmp(method, "workspace/symbol") == 0) {
        handle_workspace_symbol(l, id, params);
    } else if (strcmp(method, "textDocument/formatting") == 0) {
        handle_formatting(l, id, params);
    } else if (strcmp(method, "textDocument/codeAction") == 0) {
        handle_code_action(l, id, params);
    } else {
        send_error(id, -32601, "method not found");
    }
}

static bool read_message(char **out, size_t *out_len) {
    char line[512];
    size_t content_len = 0;
    bool have_len = false;
    for (;;) {
        size_t i = 0;
        int c;
        for (;;) {
            c = fgetc(stdin);
            if (c == EOF) {
                if (i == 0) return false;
                break;
            }
            if (c == '\n') break;
            if (i + 1 < sizeof(line)) line[i++] = (char)c;
        }
        line[i] = '\0';
        if (i == 0 || (i == 1 && line[0] == '\r')) break;
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            content_len = (size_t)strtoul(line + 15, NULL, 10);
            have_len = true;
        }
    }
    if (!have_len || content_len > LSP_MAX_MESSAGE) {
        return false;
    }
    *out = (char *)malloc(content_len + 1u);
    if (*out == NULL) return false;
    if (content_len > 0 && fread(*out, 1, content_len, stdin) != content_len) {
        free(*out);
        return false;
    }
    (*out)[content_len] = '\0';
    *out_len = content_len;
    return true;
}

int cmd_lsp(int argc, char **argv) {
    Lsp l;
    int i = 2;
    const char *logpath = getenv("LANG_LSP_LOG");
    (void)argv;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: aegir lsp [--stdio] -- JSON-RPC 2.0 language server "
                   "over stdio\n");
            return 0;
        }
        if (strcmp(argv[i], "--stdio") == 0) continue;
        fprintf(stderr, "aegir: error: unknown lsp option '%s'\n", argv[i]);
        return 2;
    }
    memset(&l, 0, sizeof(l));
    l.log_fd = -1;
    if (logpath != NULL && logpath[0] != '\0') {
        g_log = fopen(logpath, "a");
    }
    lsp_log("aegir lsp start");
    for (;;) {
        char *body = NULL;
        size_t blen = 0;
        JVal *msg;
        if (!read_message(&body, &blen)) {
            lsp_log("transport closed");
            break;
        }
        msg = json_parse(body, blen);
        if (msg == NULL || msg->kind != J_OBJ) {
            send_error(NULL, -32700, "parse error");
            jval_free(msg);
            free(body);
            continue;
        }
        {
            JVal *idv = jget(msg, "id");
            const char *method = jstr(jget(msg, "method"), NULL);
            JVal *params = jget(msg, "params");
            if (method == NULL) {
                send_error(idv, -32600, "invalid request");
            } else if (idv == NULL || idv->kind == J_NULL) {
                handle_notification(&l, method,
                                    params != NULL ? params : NULL);
            } else {
                handle_request(&l, idv, method, params);
            }
        }
        jval_free(msg);
        free(body);
        if (l.exit_requested) {
            break;
        }
    }
    {
        Doc *d = l.docs;
        while (d != NULL) {
            Doc *next = d->next;
            doc_clear_comp(d);
            free(d->uri);
            free(d->path);
            free(d->text);
            free(d);
            d = next;
        }
    }
    free(l.root_uri);
    if (g_log != NULL) {
        lsp_log("aegir lsp stop");
        fclose(g_log);
        g_log = NULL;
    }
    return l.exit_requested ? (l.exit_ok ? 0 : 1) : (l.shutdown ? 0 : 1);
}
