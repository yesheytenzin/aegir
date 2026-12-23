#include "common/diag.h"

#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/io.h"
#include "common/source.h"

static int g_diag_color_mode = 0;

void diag_set_color_mode(int mode) {
    g_diag_color_mode = mode;
}

bool diag_color_enabled(int fd) {
    const char *no_color = getenv("NO_COLOR");
    if (g_diag_color_mode == 1) {
        return true;
    }
    if (g_diag_color_mode == 2) {
        return false;
    }
    if (no_color != NULL && no_color[0] != '\0') {
        return false;
    }
    return isatty(fd) == 1;
}

const char *diag_code_str(DiagCode code) {
    switch (code) {
    case DIAG_NONE: return "";
    case E0000: return "E0000";
    case E0101: return "E0101";
    case E0102: return "E0102";
    case E0103: return "E0103";
    case E0104: return "E0104";
    case E0105: return "E0105";
    case E0106: return "E0106";
    case E0107: return "E0107";
    case E0201: return "E0201";
    case E0202: return "E0202";
    case E0203: return "E0203";
    case E0204: return "E0204";
    case E0205: return "E0205";
    case E0301: return "E0301";
    case E0302: return "E0302";
    case E0303: return "E0303";
    case E0304: return "E0304";
    case E0305: return "E0305";
    case E0306: return "E0306";
    case E0307: return "E0307";
    case E0308: return "E0308";
    case E0309: return "E0309";
    case E0310: return "E0310";
    case E0311: return "E0311";
    case E0312: return "E0312";
    case E0313: return "E0313";
    case E0314: return "E0314";
    case E0315: return "E0315";
    case E0316: return "E0316";
    case E0317: return "E0317";
    case E0318: return "E0318";
    case E0319: return "E0319";
    case E0320: return "E0320";
    case E0321: return "E0321";
    case E0322: return "E0322";
    case E0323: return "E0323";
    case E0324: return "E0324";
    case E0325: return "E0325";
    case E0326: return "E0326";
    case E0327: return "E0327";
    case E0328: return "E0328";
    case E0329: return "E0329";
    case E0401: return "E0401";
    case E0402: return "E0402";
    case E0403: return "E0403";
    case E0404: return "E0404";
    case E0405: return "E0405";
    case E0406: return "E0406";
    case E0407: return "E0407";
    case E0408: return "E0408";
    case E0409: return "E0409";
    case E0410: return "E0410";
    case E0411: return "E0411";
    case E0330: return "E0330";
    case E0331: return "E0331";
    case E0332: return "E0332";
    case E0333: return "E0333";
    case E0340: return "E0340";
    case E0341: return "E0341";
    case E0342: return "E0342";
    case E0343: return "E0343";
    case E0344: return "E0344";
    case E0345: return "E0345";
    case E0346: return "E0346";
    case E0347: return "E0347";
    case E0348: return "E0348";
    case E0349: return "E0349";
    case E0350: return "E0350";
    case E0351: return "E0351";
    case E0352: return "E0352";
    case E0353: return "E0353";
    case E0354: return "E0354";
    case E0355: return "E0355";
    case E0356: return "E0356";
    case E0357: return "E0357";
    case E0358: return "E0358";
    case E0359: return "E0359";
    case E0360: return "E0360";
    case E0361: return "E0361";
    case E0362: return "E0362";
    case E0363: return "E0363";
    case E0364: return "E0364";
    case E0365: return "E0365";
    case E0366: return "E0366";
    case E0367: return "E0367";
    case E0368: return "E0368";
    case E0369: return "E0369";
    case E0370: return "E0370";
    case E0371: return "E0371";
    case E0372: return "E0372";
    case E0373: return "E0373";
    case E0419: return "E0419";
    case E0420: return "E0420";
    case E0421: return "E0421";
    case E0422: return "E0422";
    case E0423: return "E0423";
    case E0424: return "E0424";
    case E0439: return "E0439";
    case E0440: return "E0440";
    case E0441: return "E0441";
    }
    return "";
}

const char *diag_base_message(DiagCode code) {
    switch (code) {
    case DIAG_NONE: return "";
    case E0000: return "internal compiler error";
    case E0101: return "invalid character";
    case E0102: return "unterminated string literal";
    case E0103: return "unterminated block comment";
    case E0104: return "invalid escape sequence";
    case E0105: return "identifier exceeds 255 bytes";
    case E0106: return "integer literal out of range";
    case E0107: return "string literal exceeds 65535 bytes";
    case E0201: return "unexpected token";
    case E0202: return "expected token";
    case E0203: return "expected expression";
    case E0204: return "declaration not allowed here";
    case E0205: return "limit exceeded";
    case E0301: return "unknown identifier";
    case E0302: return "duplicate declaration";
    case E0303: return "unknown type";
    case E0304: return "type mismatch in initializer";
    case E0305: return "wrong number of arguments";
    case E0306: return "wrong argument type";
    case E0307: return "condition must have type bool";
    case E0308: return "invalid return";
    case E0309: return "break or continue outside loop";
    case E0310: return "assignment to undeclared variable";
    case E0311: return "assignment type mismatch";
    case E0312: return "missing return";
    case E0313: return "duplicate parameter";
    case E0314: return "invalid operand type for operator";
    case E0315: return "invalid main function";
    case E0316: return "function name cannot be used as a variable";
    case E0317: return "integer literal out of range for type";
    case E0318: return "unknown function";
    case E0319: return "void is only valid as a function return type";
    case E0320: return "unknown field";
    case E0321: return "missing field in struct literal";
    case E0322: return "not a struct";
    case E0323: return "invalid enum variant";
    case E0324: return "invalid cast";
    case E0325: return "non-exhaustive match";
    case E0326: return "invalid match";
    case E0327: return "reference type is only allowed as a parameter, local, or return type";
    case E0328: return "invalid field or payload type";
    case E0329: return "invalid dereference";
    case E0401: return "use of moved value";
    case E0402: return "borrow conflict";
    case E0403: return "assignment to borrowed value";
    case E0404: return "mutation through immutable reference";
    case E0405: return "invalid borrow target";
    case E0406: return "cannot assign to reference";
    case E0407: return "cannot move out of borrowed content";
    case E0408: return "reference may outlive its target";
    case E0409: return "invalid error conversion";
    case E0410: return "invalid function value";
    case E0411: return "invalid lambda expression";
    case E0330: return "invalid extern declaration";
    case E0331: return "invalid spawn or thread operation";
    case E0332: return "value is not Send";
    case E0333: return "invalid contract";
    case E0340: return "cyclic import";
    case E0341: return "module not found";
    case E0342: return "generic argument mismatch";
    case E0343: return "invalid array or aggregate type";
    case E0344: return "invalid index or size";
    case E0345: return "invalid package manifest";
    case E0346: return "package resolution error";
    case E0347: return "removed or changed syntax";
    case E0348: return "invalid error propagation";
    case E0349: return "invalid drop declaration";
    case E0350: return "invalid unchecked boundary";
    case E0351: return "invalid attribute or layout";
    case E0352: return "invalid constant declaration or use";
    case E0353: return "floating-point literal out of range for type";
    case E0354: return "invalid label";
    case E0355: return "contracts are only supported on while and for loops";
    case E0356: return "match arm type mismatch";
    case E0357: return "invalid defer statement";
    case E0358: return "invalid global declaration or use";
    case E0359: return "invalid function prototype";
    case E0360: return "invalid format specifier";
    case E0361: return "invalid goto statement";
    case E0362: return "invalid trait declaration";
    case E0363: return "unsatisfied trait bound";
    case E0364: return "conflicting trait implementation";
    case E0365: return "invalid trait implementation or method";
    case E0366: return "unsupported trait or generic constraint form";
    case E0367: return "recursive trait constraint";
    case E0368: return "operation requires unchecked";
    case E0369: return "invalid exception operation";
    case E0370: return "invalid function type parameter";
    case E0371: return "module-private declaration";
    case E0372: return "invalid select statement";
    case E0373: return "invalid atomic memory ordering";
    case E0419: return "invalid associated type declaration or binding";
    case E0420: return "invalid associated type projection";
    case E0421: return "invalid generic trait declaration or argument";
    case E0422: return "invalid higher-kinded type parameter or application";
    case E0423: return "duplicate or conflicting inherent method";
    case E0424: return "invalid inherent implementation or method";
    case E0439: return "invalid Send/Share trait implementation";
    case E0440: return "conflicting Send/Share trait implementation";
    case E0441: return "invalid thread-local declaration";
    }
    return "";
}

void diag_clear(Diag *diag) {
    diag->code = DIAG_NONE;
    diag->offset = 0;
    diag->detail[0] = '\0';
}

bool diag_set(Diag *diag, DiagCode code, size_t offset, const char *detail) {
    if (diag->code != DIAG_NONE) {
        return false;
    }
    diag->code = code;
    diag->offset = offset;
    if (detail == NULL) {
        diag->detail[0] = '\0';
    } else {
        size_t n = strlen(detail);
        if (n >= sizeof(diag->detail)) {
            n = sizeof(diag->detail) - 1u;
        }
        memcpy(diag->detail, detail, n);
        diag->detail[n] = '\0';
    }
    return true;
}

void diag_render(const char *path, const struct SourceFile *src, const Diag *diag) {
    char numbuf[96];
    size_t line = 1;
    size_t col = 1;
    size_t lstart = 0;
    size_t lend = 0;
    size_t path_len;
    int n;
    size_t i;
    char chunk[1024];
    size_t chunk_len = 0;

    if (diag->code == DIAG_NONE) {
        return;
    }
    source_position(src, diag->offset, &line, &col);
    source_line_bounds(src, line, &lstart, &lend);
    path_len = strlen(path);
    (void)io_write_all(2, path, path_len);
    n = snprintf(numbuf, sizeof(numbuf), ":%zu:%zu: ",
                 line, col);
    if (n > 0) {
        size_t out_len = (size_t)n;
        if (out_len >= sizeof(numbuf)) {
            out_len = sizeof(numbuf) - 1;
        }
        (void)io_write_all(2, numbuf, out_len);
    }
    {
        bool color = diag_color_enabled(2);
        char hdr[96];
        int hn = snprintf(hdr, sizeof(hdr), "error[%s]: ",
                          diag_code_str(diag->code));
        if (color) {
            (void)io_write_all(2, "\x1b[31m", 5);
        }
        if (hn > 0) {
            size_t hlen = (size_t)hn;
            if (hlen >= sizeof(hdr)) {
                hlen = sizeof(hdr) - 1;
            }
            (void)io_write_all(2, hdr, hlen);
        }
        (void)io_write_all(2, diag_base_message(diag->code),
                           strlen(diag_base_message(diag->code)));
        if (diag->detail[0] != '\0') {
            (void)io_write_all(2, ": ", 2);
            (void)io_write_all(2, diag->detail, strlen(diag->detail));
        }
        if (color) {
            (void)io_write_all(2, "\x1b[0m", 4);
        }
    }
    (void)io_write_all(2, "\n", 1);

    (void)io_write_all(2, "  ", 2);
    if (lend > lstart) {
        size_t show = lend - lstart;
        if (show > 512u) {
            show = 512u;
        }
        (void)io_write_all(2, src->data + lstart, show);
        if (lend - lstart > 512u) {
            (void)io_write_all(2, "...", 3);
        }
    }
    (void)io_write_all(2, "\n", 1);

    (void)io_write_all(2, "  ", 2);
    {
        size_t prefix = col > 0 ? col - 1 : 0;
        size_t line_len = lend > lstart ? lend - lstart : 0;
        if (line_len > 512u) {
            line_len = 515u;
        }
        if (prefix > line_len) {
            prefix = line_len;
        }
        for (i = 0; i < prefix; i++) {
            unsigned char b = src->data[lstart + i];
            chunk[chunk_len++] = (b == 0x09) ? (char)0x09 : (char)0x20;
            if (chunk_len == sizeof(chunk)) {
                (void)io_write_all(2, chunk, chunk_len);
                chunk_len = 0;
            }
        }
        if (chunk_len > 0) {
            (void)io_write_all(2, chunk, chunk_len);
        }
    }
    (void)io_write_all(2, "^\n", 2);
}

static char diag_ctx_version[128];
static char diag_ctx_command[1024];
static char diag_ctx_input[1024];

void diag_set_context(const char *version, int argc, char **argv) {
    size_t off = 0;
    int i;
    diag_ctx_version[0] = '\0';
    diag_ctx_command[0] = '\0';
    if (version != NULL) {
        snprintf(diag_ctx_version, sizeof(diag_ctx_version), "%s", version);
    }
    for (i = 0; i < argc && off + 2u < sizeof(diag_ctx_command); i++) {
        const char *a = argv[i] != NULL ? argv[i] : "";
        size_t n = strlen(a);
        size_t room = sizeof(diag_ctx_command) - off - 2u;
        if (i > 0) {
            diag_ctx_command[off++] = ' ';
        }
        if (n > room) {
            n = room;
        }
        memcpy(diag_ctx_command + off, a, n);
        off += n;
        diag_ctx_command[off] = '\0';
    }
}

void diag_set_input_path(const char *path) {
    if (path != NULL) {
        snprintf(diag_ctx_input, sizeof(diag_ctx_input), "%s", path);
    } else {
        diag_ctx_input[0] = '\0';
    }
}

void internal_error_report(const char *detail) {
    const char *msg = (detail != NULL && detail[0] != '\0') ? detail
                                                             : "internal compiler error";
    (void)io_write_all(2, "aegir: internal error[E0000]: ",
                       strlen("aegir: internal error[E0000]: "));
    (void)io_write_all(2, msg, strlen(msg));
    (void)io_write_all(2, "\n", 1);
    if (diag_ctx_version[0] != '\0') {
        (void)io_write_all(2, "  compiler: aegir ", strlen("  compiler: aegir "));
        (void)io_write_all(2, diag_ctx_version, strlen(diag_ctx_version));
        (void)io_write_all(2, "\n", 1);
    }
    if (diag_ctx_input[0] != '\0') {
        (void)io_write_all(2, "  input: ", strlen("  input: "));
        (void)io_write_all(2, diag_ctx_input, strlen(diag_ctx_input));
        (void)io_write_all(2, "\n", 1);
    }
    if (diag_ctx_command[0] != '\0') {
        (void)io_write_all(2, "  command: ", strlen("  command: "));
        (void)io_write_all(2, diag_ctx_command, strlen(diag_ctx_command));
        (void)io_write_all(2, "\n", 1);
    }
}

void internal_error_fatal(const char *detail) {
    internal_error_report(detail);
    exit(1);
}

/* ------------------------------------------------------------------ */
/* Versioned JSON diagnostic rendering (schema_version 1)              */
/* ------------------------------------------------------------------ */

typedef struct JsonBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} JsonBuf;

static void jb_reserve(JsonBuf *b, size_t extra) {
    size_t need;
    size_t new_cap;
    char *tmp;
    if (b->failed) {
        return;
    }
    if (extra > SIZE_MAX - b->len - 1u) {
        b->failed = true;
        return;
    }
    need = b->len + extra + 1u;
    if (need <= b->cap) {
        return;
    }
    new_cap = b->cap == 0 ? 512u : b->cap;
    while (new_cap < need) {
        new_cap *= 2u;
    }
    tmp = (char *)realloc(b->data, new_cap);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = new_cap;
}

static void jb_bytes(JsonBuf *b, const char *s, size_t n) {
    if (b->failed || n == 0) {
        return;
    }
    jb_reserve(b, n);
    if (b->failed) {
        return;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void jb_str(JsonBuf *b, const char *s) {
    jb_bytes(b, s, strlen(s));
}

static void jb_json_string(JsonBuf *b, const char *s) {
    const unsigned char *p;
    jb_str(b, "\"");
    if (s != NULL) {
        p = (const unsigned char *)s;
        while (*p != 0) {
            unsigned char c = *p++;
            if (c == '"' || c == '\\') {
                char esc[2];
                esc[0] = '\\';
                esc[1] = (char)c;
                jb_bytes(b, esc, 2);
            } else if (c == '\n') {
                jb_str(b, "\\n");
            } else if (c == '\r') {
                jb_str(b, "\\r");
            } else if (c == '\t') {
                jb_str(b, "\\t");
            } else if (c < 0x20u) {
                char hex[8];
                snprintf(hex, sizeof(hex), "\\u%04x", (unsigned)c);
                jb_str(b, hex);
            } else {
                jb_bytes(b, (const char *)&c, 1);
            }
        }
    }
    jb_str(b, "\"");
}

void diag_render_json(const char *path, const struct SourceFile *src,
                      const Diag *diag) {
    JsonBuf b;
    char num[64];
    memset(&b, 0, sizeof(b));
    jb_str(&b, "{\"schema_version\":1,\"diagnostics\":[");
    if (diag != NULL && diag->code != DIAG_NONE) {
        size_t line = 1;
        size_t col = 1;
        size_t end_line = 1;
        size_t end_col = 1;
        size_t start = diag->offset;
        size_t end = start + 1u;
        const char *base = diag_base_message(diag->code);
        const char *code = diag_code_str(diag->code);
        size_t base_len = strlen(base);
        size_t det_len = strlen(diag->detail);
        char *msg = (char *)malloc(base_len + (det_len > 0 ? det_len + 2u : 0u) + 1u);
        if (msg == NULL) {
            internal_error_fatal("out of memory rendering JSON diagnostic");
        }
        memcpy(msg, base, base_len);
        if (det_len > 0) {
            msg[base_len] = ':';
            msg[base_len + 1u] = ' ';
            memcpy(msg + base_len + 2u, diag->detail, det_len);
            msg[base_len + 2u + det_len] = '\0';
        } else {
            msg[base_len] = '\0';
        }
        if (src != NULL) {
            if (start > src->len) {
                start = src->len;
            }
            if (end > src->len) {
                end = src->len;
            }
            source_position(src, start, &line, &col);
            source_position(src, end, &end_line, &end_col);
        }
        jb_str(&b, "{\"severity\":\"error\",\"code\":");
        jb_json_string(&b, code);
        jb_str(&b, ",\"message\":");
        jb_json_string(&b, msg);
        jb_str(&b, ",\"spans\":[{\"file\":");
        jb_json_string(&b, path);
        jb_str(&b, ",\"start\":");
        snprintf(num, sizeof(num), "%zu", start);
        jb_str(&b, num);
        jb_str(&b, ",\"end\":");
        snprintf(num, sizeof(num), "%zu", end);
        jb_str(&b, num);
        jb_str(&b, ",\"line\":");
        snprintf(num, sizeof(num), "%zu", line);
        jb_str(&b, num);
        jb_str(&b, ",\"col\":");
        snprintf(num, sizeof(num), "%zu", col);
        jb_str(&b, num);
        jb_str(&b, ",\"endLine\":");
        snprintf(num, sizeof(num), "%zu", end_line);
        jb_str(&b, num);
        jb_str(&b, ",\"endCol\":");
        snprintf(num, sizeof(num), "%zu", end_col);
        jb_str(&b, num);
        jb_str(&b, "}],\"notes\":[],\"help\":");
        {
            char help[128];
            snprintf(help, sizeof(help),
                     "see docs/reference/errors.md#%s", code);
            jb_json_string(&b, help);
        }
        jb_str(&b, "}");
        free(msg);
    }
    jb_str(&b, "]}\n");
    if (!b.failed) {
        (void)io_write_all(1, b.data, b.len);
    }
    free(b.data);
}
