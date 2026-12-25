#include "tools/fmt.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/source.h"
#include "common/util.h"
#include "driver/frontend.h"
#include "lexer/lexer.h"
#include "parser/parser.h"

typedef enum FKind {
    FK_WORD = 0,
    FK_NUM,
    FK_STR,
    FK_PUNCT,
    FK_LINE_COMMENT,
    FK_BLOCK_COMMENT
} FKind;

typedef struct FTok {
    FKind kind;
    const char *s;
    size_t len;
    size_t line;
    size_t end_line;
} FTok;

typedef struct FTokVec {
    FTok *items;
    size_t len;
    size_t cap;
} FTokVec;

typedef struct SBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} SBuf;

static void sb_reserve(SBuf *b, size_t extra) {
    size_t need;
    size_t cap;
    char *tmp;
    if (b->failed) {
        return;
    }
    if (util_add_overflow(b->len, extra, &need) ||
        util_add_overflow(need, 1u, &need)) {
        b->failed = true;
        return;
    }
    if (need <= b->cap) {
        return;
    }
    cap = b->cap == 0 ? 4096u : b->cap;
    while (cap < need) {
        if (cap > SIZE_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    tmp = (char *)realloc(b->data, cap);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = cap;
}

static void sb_putn(SBuf *b, const char *s, size_t n) {
    if (n == 0 || s == NULL) {
        return;
    }
    sb_reserve(b, n);
    if (b->failed || b->data == NULL) {
        return;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_putc(SBuf *b, char c) {
    sb_putn(b, &c, 1);
}

static bool is_word_start(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static bool is_word_cont(unsigned char c) {
    return is_word_start(c) || (c >= '0' && c <= '9');
}

static bool is_digit_c(unsigned char c) {
    return c >= '0' && c <= '9';
}

static bool ftok_push(FTokVec *v, FTok t) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 128 : v->cap * 2;
        FTok *tmp = (FTok *)realloc(v->items, new_cap * sizeof(FTok));
        if (tmp == NULL) {
            return false;
        }
        v->items = tmp;
        v->cap = new_cap;
    }
    v->items[v->len++] = t;
    return true;
}

/* Advance past an interpolated string literal starting at src[*pos] == '$'.
 * Updates *line for raw newlines inside interpolation expressions. */
static bool skip_interp_literal(const char *src, size_t len, size_t *pos,
                                size_t *line) {
    size_t p = *pos + 2;
    bool in_expr = false;
    size_t brace_depth = 0;
    while (p < len) {
        char c = src[p];
        if (!in_expr) {
            if (c == '"') {
                *pos = p + 1;
                return true;
            }
            if (c == '\n' || c == '\r') {
                return false;
            }
            if (c == '\\') {
                if (p + 1 >= len) {
                    return false;
                }
                if (src[p + 1] == '\n' || src[p + 1] == '\r') {
                    return false;
                }
                p += 2;
                continue;
            }
            if (c == '{') {
                if (p + 1 < len && src[p + 1] == '{') {
                    p += 2;
                    continue;
                }
                in_expr = true;
                brace_depth = 1;
                p++;
                continue;
            }
            if (c == '}') {
                if (p + 1 < len && src[p + 1] == '}') {
                    p += 2;
                    continue;
                }
                return false;
            }
            if ((unsigned char)c < 0x20u || c == 0x7F) {
                return false;
            }
            p++;
            continue;
        }
        if (c == '\n') {
            (*line)++;
            p++;
            continue;
        }
        if (c == '\r') {
            p++;
            continue;
        }
        if (c == '/' && p + 1 < len && src[p + 1] == '/') {
            p += 2;
            while (p < len && src[p] != '\n') {
                p++;
            }
            continue;
        }
        if (c == '/' && p + 1 < len && src[p + 1] == '*') {
            p += 2;
            while (p + 1 < len && !(src[p] == '*' && src[p + 1] == '/')) {
                if (src[p] == '\n') {
                    (*line)++;
                }
                p++;
            }
            if (p + 1 >= len) {
                return false;
            }
            p += 2;
            continue;
        }
        if (c == '"') {
            p++;
            while (p < len) {
                if (src[p] == '\\') {
                    p += 2;
                    continue;
                }
                if (src[p] == '"') {
                    p++;
                    break;
                }
                if (src[p] == '\n' || src[p] == '\r') {
                    return false;
                }
                p++;
            }
            continue;
        }
        if (c == '$' && p + 1 < len && src[p + 1] == '"') {
            if (!skip_interp_literal(src, len, &p, line)) {
                return false;
            }
            continue;
        }
        if (c == '{') {
            brace_depth++;
            p++;
            continue;
        }
        if (c == '}') {
            brace_depth--;
            p++;
            if (brace_depth == 0) {
                in_expr = false;
            }
            continue;
        }
        p++;
    }
    return false;
}

/* Scan raw source into tokens plus comments. Input is expected to be
 * lexically valid; still returns false on a malformed literal/comment so the
 * formatter never emits output for unparseable buffers. */
static bool scan_tokens(const char *src, size_t len, FTokVec *out) {
    size_t i = 0;
    size_t line = 1;
    memset(out, 0, sizeof(*out));
    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        size_t start = i;
        size_t start_line = line;
        if (c == ' ' || c == '\t' || c == '\r') {
            i++;
            continue;
        }
        if (c == '\n') {
            line++;
            i++;
            continue;
        }
        if (c == '/' && i + 1 < len && src[i + 1] == '/') {
            i += 2;
            while (i < len && src[i] != '\n' && src[i] != '\r') {
                i++;
            }
            if (!ftok_push(out, (FTok){FK_LINE_COMMENT, src + start, i - start,
                                       start_line, line})) {
                return false;
            }
            continue;
        }
        if (c == '/' && i + 1 < len && src[i + 1] == '*') {
            i += 2;
            for (;;) {
                if (i + 1 >= len) {
                    return false;
                }
                if (src[i] == '*' && src[i + 1] == '/') {
                    i += 2;
                    break;
                }
                if (src[i] == '\n') {
                    line++;
                }
                i++;
            }
            if (!ftok_push(out, (FTok){FK_BLOCK_COMMENT, src + start,
                                       i - start, start_line, line})) {
                return false;
            }
            continue;
        }
        if (c == '$' && i + 1 < len && src[i + 1] == '"') {
            if (!skip_interp_literal(src, len, &i, &line)) {
                return false;
            }
            if (!ftok_push(out, (FTok){FK_STR, src + start, i - start,
                                       start_line, line})) {
                return false;
            }
            continue;
        }
        if (c == '"') {
            i++;
            while (i < len) {
                if (src[i] == '\\') {
                    i += 2;
                    continue;
                }
                if (src[i] == '"') {
                    i++;
                    break;
                }
                if (src[i] == '\n' || src[i] == '\r') {
                    return false;
                }
                i++;
            }
            if (i > len || src[i - 1] != '"') {
                return false;
            }
            if (!ftok_push(out, (FTok){FK_STR, src + start, i - start,
                                       start_line, line})) {
                return false;
            }
            continue;
        }
        if (is_word_start(c)) {
            i++;
            while (i < len && is_word_cont((unsigned char)src[i])) {
                i++;
            }
            if (!ftok_push(out, (FTok){FK_WORD, src + start, i - start,
                                       start_line, line})) {
                return false;
            }
            continue;
        }
        if (is_digit_c(c)) {
            i++;
            while (i < len &&
                   (is_digit_c((unsigned char)src[i]) || src[i] == '_')) {
                i++;
            }
            if (i + 1 < len && src[i] == '.' &&
                is_digit_c((unsigned char)src[i + 1])) {
                i++;
                while (i < len &&
                       (is_digit_c((unsigned char)src[i]) ||
                        src[i] == '_')) {
                    i++;
                }
            }
            if (i < len && (src[i] == 'e' || src[i] == 'E')) {
                size_t q = i + 1;
                if (q < len && (src[q] == '+' || src[q] == '-')) {
                    q++;
                }
                if (q < len && is_digit_c((unsigned char)src[q])) {
                    i = q + 1;
                    while (i < len &&
                           (is_digit_c((unsigned char)src[i]) ||
                            src[i] == '_')) {
                        i++;
                    }
                }
            }
            if (!ftok_push(out, (FTok){FK_NUM, src + start, i - start,
                                       start_line, line})) {
                return false;
            }
            continue;
        }
        {
            size_t tlen = 1;
            if (i + 2 < len) {
                char a = src[i];
                char b = src[i + 1];
                char c2 = src[i + 2];
                if ((a == '<' && b == '<' && c2 == '=') ||
                    (a == '>' && b == '>' && c2 == '=')) {
                    tlen = 3;
                }
            }
            if (tlen == 1 && i + 1 < len) {
                char a = src[i];
                char b = src[i + 1];
                if ((a == '=' && (b == '=' || b == '>')) ||
                    (a == '-' && b == '>') ||
                    (a == '!' && b == '=') ||
                    (a == '<' && (b == '=' || b == '<')) ||
                    (a == '>' && (b == '=' || b == '>')) ||
                    (a == '&' && (b == '&' || b == '=')) ||
                    (a == '|' && (b == '|' || b == '=')) ||
                    (a == '^' && b == '=') ||
                    (a == ':' && b == ':') ||
                    (a == '.' && b == '.') ||
                    ((a == '+' || a == '-' || a == '*' || a == '/' ||
                      a == '%') && b == '=')) {
                    tlen = 2;
                }
            }
            i += tlen;
            if (!ftok_push(out, (FTok){FK_PUNCT, src + start, tlen,
                                       start_line, line})) {
                return false;
            }
            continue;
        }
    }
    return true;
}

static bool tok_text_is(const FTok *t, const char *s) {
    size_t n = strlen(s);
    return t->len == n && memcmp(t->s, s, n) == 0;
}

/* `prev` is the token before the operator, in an array that starts at `first`.
   Comments between the operator and the token before them do not count. */
static bool is_unary_context(const FTok *first, const FTok *prev) {
    while (prev != NULL && (prev->kind == FK_LINE_COMMENT ||
                            prev->kind == FK_BLOCK_COMMENT)) {
        prev = prev == first ? NULL : prev - 1;
    }
    if (prev == NULL) {
        return true;
    }
    if (prev->kind == FK_PUNCT) {
        if (tok_text_is(prev, ")") || tok_text_is(prev, "]")) {
            return false;
        }
        return true;
    }
    if (prev->kind == FK_WORD && (tok_text_is(prev, "return") ||
                                  tok_text_is(prev, "case") ||
                                  tok_text_is(prev, "pub") ||
                                  tok_text_is(prev, "as"))) {
        return true;
    }
    return false;
}

typedef struct OTok {
    const char *s;
    size_t len;
    bool sep;
} OTok;

typedef struct OLine {
    OTok *toks;
    size_t n;
    size_t cap;
} OLine;

static void oline_clear(OLine *l) {
    l->n = 0;
}

static void oline_push(OLine *l, const char *s, size_t len, bool sep) {
    if (l->n == l->cap) {
        size_t new_cap = l->cap == 0 ? 32 : l->cap * 2;
        OTok *tmp = (OTok *)realloc(l->toks, new_cap * sizeof(OTok));
        if (tmp == NULL) {
            internal_error_fatal("out of memory formatting");
        }
        l->toks = tmp;
        l->cap = new_cap;
    }
    l->toks[l->n].s = s;
    l->toks[l->n].len = len;
    l->toks[l->n].sep = sep;
    l->n++;
}

static bool fmt_is_binary_op(const FTok *t) {
    if (t == NULL || t->kind != FK_PUNCT) {
        return false;
    }
    return tok_text_is(t, "=") || tok_text_is(t, "==") ||
           tok_text_is(t, "!=") || tok_text_is(t, "<") ||
           tok_text_is(t, "<=") || tok_text_is(t, ">") ||
           tok_text_is(t, ">=") || tok_text_is(t, "+") ||
           tok_text_is(t, "-") || tok_text_is(t, "*") ||
           tok_text_is(t, "/") || tok_text_is(t, "%") ||
           tok_text_is(t, "|") || tok_text_is(t, "^") ||
           tok_text_is(t, "&") || tok_text_is(t, "<<") ||
           tok_text_is(t, ">>") ||
           tok_text_is(t, "+=") || tok_text_is(t, "-=") ||
           tok_text_is(t, "*=") || tok_text_is(t, "/=") ||
           tok_text_is(t, "%=") || tok_text_is(t, "&=") ||
           tok_text_is(t, "|=") || tok_text_is(t, "^=") ||
           tok_text_is(t, "<<=") || tok_text_is(t, ">>=") ||
           tok_text_is(t, "&&") || tok_text_is(t, "||") ||
           tok_text_is(t, "=>");
}

static bool fmt_paren_needs_space(const FTok *prev, bool prev_unary) {
    if (prev == NULL) {
        return false;
    }
    if (prev->kind == FK_PUNCT) {
        if (prev_unary &&
            (tok_text_is(prev, "-") || tok_text_is(prev, "*") ||
             tok_text_is(prev, "!") || tok_text_is(prev, "&") ||
             tok_text_is(prev, "~"))) {
            return false;
        }
        if (tok_text_is(prev, ",") || tok_text_is(prev, ":") ||
            fmt_is_binary_op(prev)) {
            return true;
        }
        return false;
    }
    if (prev->kind == FK_WORD) {
        return tok_text_is(prev, "if") || tok_text_is(prev, "while") ||
               tok_text_is(prev, "for") || tok_text_is(prev, "match") ||
               tok_text_is(prev, "return") || tok_text_is(prev, "catch") ||
               tok_text_is(prev, "requires") || tok_text_is(prev, "ensures") ||
               tok_text_is(prev, "invariant") ||
               tok_text_is(prev, "decreases");
    }
    return false;
}

static bool fmt_bracket_needs_space(const FTok *prev, bool prev_unary) {
    if (prev == NULL) {
        return false;
    }
    if (prev->kind == FK_PUNCT) {
        if (prev_unary &&
            (tok_text_is(prev, "-") || tok_text_is(prev, "*") ||
             tok_text_is(prev, "!") || tok_text_is(prev, "&") ||
             tok_text_is(prev, "~"))) {
            return false;
        }
        if (tok_text_is(prev, ",") || tok_text_is(prev, ":") ||
            fmt_is_binary_op(prev)) {
            return true;
        }
        return false;
    }
    if (prev->kind == FK_WORD) {
        return tok_text_is(prev, "return") || tok_text_is(prev, "else") ||
               tok_text_is(prev, "mut");
    }
    return false;
}

static bool can_merge_chars(char a, char b) {
    if (is_word_cont((unsigned char)a) && is_word_cont((unsigned char)b)) {
        return true;
    }
    if ((a == '=' && (b == '=' || b == '>')) || (a == '!' && b == '=') ||
        (a == '<' && (b == '=' || b == '<')) ||
        (a == '>' && (b == '=' || b == '>')) ||
        (a == '&' && (b == '&' || b == '=')) ||
        (a == '|' && (b == '|' || b == '=')) ||
        (a == '^' && b == '=') ||
        (a == ':' && b == ':') ||
        ((a == '+' || a == '-' || a == '*' || a == '/' || a == '%') &&
         b == '=') ||
        (a == '/' && (b == '/' || b == '*'))) {
        return true;
    }
    return false;
}

static void sb_indent(SBuf *b, int indent) {
    int i;
    for (i = 0; i < indent; i++) {
        sb_putc(b, ' ');
    }
}

static void emit_wrapped(SBuf *b, const OLine *l, int indent, int width) {
    size_t i;
    size_t start = 0;
    int cur_indent = indent;
    if (l->n == 0) {
        return;
    }
    for (;;) {
        size_t w = 0;
        size_t last_break = SIZE_MAX;
        size_t end = l->n;
        bool broke = false;
        for (i = start; i < l->n; i++) {
            size_t add = l->toks[i].len + ((i > start && l->toks[i].sep) ? 1u : 0u);
            if (i > start && l->toks[i].sep) {
                if (!(l->toks[i].s[0] == ')' || l->toks[i].s[0] == ']' ||
                      l->toks[i].s[0] == ',' || l->toks[i].s[0] == ';')) {
                    last_break = i;
                }
            }
            if (width > 0 && w + add + (size_t)cur_indent > (size_t)width &&
                last_break != SIZE_MAX && last_break > start) {
                end = last_break;
                broke = true;
                break;
            }
            w += add;
        }
        if (!broke) {
            end = l->n;
        }
        sb_indent(b, cur_indent);
        for (i = start; i < end; i++) {
            if (i > start && l->toks[i].sep) {
                sb_putc(b, ' ');
            }
            sb_putn(b, l->toks[i].s, l->toks[i].len);
        }
        sb_putc(b, '\n');
        if (!broke) {
            break;
        }
        start = end;
        cur_indent = indent + 4;
    }
}

/* Note: OTok has no kind field; the wrapping code checks s[0] only. */

static void fmt_emit_line(SBuf *b, OLine *line, int indent, int width) {
    if (line->n == 0) {
        return;
    }
    emit_wrapped(b, line, indent, width);
    oline_clear(line);
}

bool aegir_format_buffer(const char *input, size_t len, int width,
                         char **out, size_t *out_len) {
    FTokVec toks;
    SBuf b;
    OLine line;
    char stack[4096];
    size_t sp = 0;
    size_t i;
    int indent = 0;
    int paren_depth = 0;
    int bracket_depth = 0;
    bool at_line_start = true;
    bool pending_close = false;
    bool pending_do_close = false;
    bool prev_unary = false;
    size_t last_end_line = 0;
    bool have_prev = false;
    const FTok *prev = NULL;

    if (width <= 0) {
        width = 100;
    }
    memset(&b, 0, sizeof(b));
    memset(&line, 0, sizeof(line));
    if (!scan_tokens(input, len, &toks)) {
        return false;
    }
    for (i = 0; i < toks.len; i++) {
        const FTok *t = &toks.items[i];
        int cur_indent;
        bool cur_unary = false;
        if (pending_close) {
            bool cont = false;
            if (t->kind == FK_PUNCT &&
                (tok_text_is(t, ";") || tok_text_is(t, ",") ||
                 tok_text_is(t, ")") || tok_text_is(t, "]") ||
                 tok_text_is(t, ".") || tok_text_is(t, "::") ||
                 tok_text_is(t, "["))) {
                cont = true;
            }
            if (t->kind == FK_WORD &&
                (tok_text_is(t, "else") || tok_text_is(t, "catch"))) {
                oline_push(&line, t->s, t->len, true);
                pending_close = false;
                pending_do_close = false;
                at_line_start = false;
                prev = t;
                prev_unary = false;
                last_end_line = t->end_line;
                have_prev = true;
                continue;
            }
            if (pending_do_close && t->kind == FK_WORD &&
                tok_text_is(t, "while")) {
                oline_push(&line, t->s, t->len, true);
                pending_close = false;
                pending_do_close = false;
                at_line_start = false;
                prev = t;
                prev_unary = false;
                last_end_line = t->end_line;
                have_prev = true;
                continue;
            }
            if (cont) {
                OTok last = line.toks[line.n - 1];
                bool sep = false;
                if (t->kind == FK_PUNCT && tok_text_is(t, ";") &&
                    paren_depth == 0 && bracket_depth == 0) {
                    sep = false;
                }
                oline_push(&line, t->s, t->len,
                           sep && last.len > 0 &&
                               can_merge_chars(last.s[last.len - 1], t->s[0]));
                pending_close = false;
                pending_do_close = false;
                if (t->kind == FK_PUNCT && tok_text_is(t, ")")) {
                    if (paren_depth > 0) {
                        paren_depth--;
                    }
                } else if (t->kind == FK_PUNCT && tok_text_is(t, "]")) {
                    if (bracket_depth > 0) {
                        bracket_depth--;
                    }
                } else if (t->kind == FK_PUNCT && tok_text_is(t, "[")) {
                    bracket_depth++;
                }
                if (t->kind == FK_PUNCT && tok_text_is(t, ";") &&
                    paren_depth == 0 && bracket_depth == 0) {
                    fmt_emit_line(&b, &line, indent, width);
                    at_line_start = true;
                }
                prev = t;
                prev_unary = false;
                last_end_line = t->end_line;
                have_prev = true;
                continue;
            }
            fmt_emit_line(&b, &line, indent, width);
            pending_close = false;
            pending_do_close = false;
            at_line_start = true;
        }
        /* Blank line policy: preserve at most one blank line between
         * statements/items, never immediately after '{' or before '}'. */
        if (have_prev && at_line_start &&
            t->line > last_end_line + 1 && b.len > 0 &&
            !(prev != NULL && prev->kind == FK_PUNCT &&
              tok_text_is(prev, "{")) &&
            !(t->kind == FK_PUNCT && tok_text_is(t, "}"))) {
            sb_putc(&b, '\n');
        }
        if (t->kind == FK_LINE_COMMENT) {
            bool sep = line.n > 0;
            oline_push(&line, t->s, t->len, sep);
            fmt_emit_line(&b, &line, indent, width);
            at_line_start = true;
            prev = t;
            prev_unary = false;
            last_end_line = t->end_line;
            have_prev = true;
            continue;
        }
        if (t->kind == FK_BLOCK_COMMENT) {
            bool sep = line.n > 0;
            oline_push(&line, t->s, t->len, sep);
            if (t->end_line > t->line) {
                fmt_emit_line(&b, &line, indent, width);
                at_line_start = true;
            }
            prev = t;
            prev_unary = false;
            last_end_line = t->end_line;
            have_prev = true;
            continue;
        }
        if (t->kind == FK_PUNCT && tok_text_is(t, "{")) {
            bool sep = line.n > 0;
            bool is_do = prev != NULL && prev->kind == FK_WORD &&
                         tok_text_is(prev, "do");
            oline_push(&line, t->s, t->len, sep);
            fmt_emit_line(&b, &line, indent, width);
            indent += 4;
            if (sp < sizeof(stack)) {
                stack[sp++] = is_do ? 'd' : '{';
            }
            at_line_start = true;
            prev = t;
            prev_unary = false;
            last_end_line = t->end_line;
            have_prev = true;
            continue;
        }
        if (t->kind == FK_PUNCT && tok_text_is(t, "}")) {
            if (line.n > 0) {
                fmt_emit_line(&b, &line, indent, width);
            }
            if (indent >= 4) {
                indent -= 4;
            }
            pending_do_close = false;
            if (sp > 0) {
                sp--;
                pending_do_close = stack[sp] == 'd';
            }
            line.n = 0;
            oline_push(&line, t->s, t->len, false);
            pending_close = true;
            at_line_start = false;
            prev = t;
            prev_unary = false;
            last_end_line = t->end_line;
            have_prev = true;
            continue;
        }
        if (t->kind == FK_PUNCT && tok_text_is(t, "(")) {
            bool space_before = fmt_paren_needs_space(prev, prev_unary);
            oline_push(&line, t->s, t->len, space_before && line.n > 0);
            paren_depth++;
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, ")")) {
            oline_push(&line, t->s, t->len, false);
            if (paren_depth > 0) {
                paren_depth--;
            }
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, "[")) {
            bool space_before = fmt_bracket_needs_space(prev, prev_unary);
            oline_push(&line, t->s, t->len, space_before && line.n > 0);
            bracket_depth++;
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, "]")) {
            oline_push(&line, t->s, t->len, false);
            if (bracket_depth > 0) {
                bracket_depth--;
            }
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, ";")) {
            oline_push(&line, t->s, t->len, false);
            if (paren_depth == 0) {
                bool proto_term = sp == 0 && bracket_depth == 0 &&
                                  i + 1u < toks.len &&
                                  toks.items[i + 1u].kind == FK_PUNCT &&
                                  tok_text_is(&toks.items[i + 1u], ";");
                if (proto_term) {
                    at_line_start = false;
                } else {
                    fmt_emit_line(&b, &line, indent, width);
                    at_line_start = true;
                }
            } else {
                at_line_start = false;
            }
        } else if (t->kind == FK_PUNCT && tok_text_is(t, ",")) {
            oline_push(&line, t->s, t->len, false);
            if (sp > 0 && stack[sp - 1] == '{' &&
                paren_depth == 0 && bracket_depth == 0) {
                fmt_emit_line(&b, &line, indent, width);
                at_line_start = true;
            } else {
                at_line_start = false;
            }
        } else if (t->kind == FK_PUNCT && tok_text_is(t, "..")) {
            oline_push(&line, t->s, t->len, false);
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, ".")) {
            oline_push(&line, t->s, t->len, false);
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, "::")) {
            oline_push(&line, t->s, t->len, false);
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, "?")) {
            oline_push(&line, t->s, t->len, false);
            at_line_start = false;
        } else if (t->kind == FK_PUNCT && tok_text_is(t, ":")) {
            oline_push(&line, t->s, t->len, false);
            at_line_start = false;
        } else if (t->kind == FK_PUNCT &&
                   (tok_text_is(t, "!") || tok_text_is(t, "&")) &&
                   is_unary_context(toks.items, prev)) {
            cur_unary = true;
            oline_push(&line, t->s, t->len, line.n > 0 &&
                       prev != NULL &&
                       !(prev->kind == FK_PUNCT &&
                         (tok_text_is(prev, "(") || tok_text_is(prev, "[") ||
                          (tok_text_is(prev, "&") && prev_unary) ||
                          tok_text_is(prev, "!") ||
                          tok_text_is(prev, "~"))));
            at_line_start = false;
        } else if (t->kind == FK_PUNCT &&
                   (tok_text_is(t, "-") || tok_text_is(t, "*") ||
                    tok_text_is(t, "!") || tok_text_is(t, "~")) &&
                   (tok_text_is(t, "~") || is_unary_context(toks.items, prev))) {
            cur_unary = true;
            if (line.n > 0) {
                const FTok *lp = prev;
                bool no_sep = lp != NULL &&
                              ((lp->kind == FK_PUNCT &&
                                (tok_text_is(lp, "(") || tok_text_is(lp, "[") ||
                                 (tok_text_is(lp, "&") && prev_unary) ||
                                 tok_text_is(lp, "!") ||
                                 tok_text_is(lp, "~"))) ||
                               false);
                oline_push(&line, t->s, t->len, !no_sep);
            } else {
                oline_push(&line, t->s, t->len, false);
            }
            at_line_start = false;
        } else if (t->kind == FK_PUNCT &&
                   (tok_text_is(t, "=") || tok_text_is(t, "==") ||
                    tok_text_is(t, "!=") || tok_text_is(t, "<") ||
                    tok_text_is(t, "<=") || tok_text_is(t, ">") ||
                    tok_text_is(t, ">=") || tok_text_is(t, "+") ||
                    tok_text_is(t, "-") || tok_text_is(t, "*") ||
                    tok_text_is(t, "/") || tok_text_is(t, "%") ||
                    tok_text_is(t, "|") || tok_text_is(t, "^") ||
                    tok_text_is(t, "&") || tok_text_is(t, "<<") ||
                    tok_text_is(t, ">>") ||
                    tok_text_is(t, "+=") || tok_text_is(t, "-=") ||
                    tok_text_is(t, "*=") || tok_text_is(t, "/=") ||
                    tok_text_is(t, "%=") || tok_text_is(t, "&=") ||
                    tok_text_is(t, "|=") || tok_text_is(t, "^=") ||
                    tok_text_is(t, "<<=") || tok_text_is(t, ">>=") ||
                    tok_text_is(t, "&&") || tok_text_is(t, "||") ||
                    tok_text_is(t, "=>") || tok_text_is(t, "!"))) {
            oline_push(&line, t->s, t->len, line.n > 0);
            at_line_start = false;
        } else {
            /* Words, numbers, strings, and other punctuation. */
            bool sep = false;
            if (line.n > 0) {
                const FTok *lp = prev;
                if (lp == NULL) {
                    sep = false;
                } else if (lp->kind == FK_PUNCT &&
                           (tok_text_is(lp, "(") || tok_text_is(lp, "[") ||
                            tok_text_is(lp, ".") || tok_text_is(lp, "..") ||
                            tok_text_is(lp, "::") ||
                            (tok_text_is(lp, "&") && prev_unary) ||
                            tok_text_is(lp, "!") ||
                            tok_text_is(lp, "~") || tok_text_is(lp, "@"))) {
                    sep = false;
                } else if (lp->kind == FK_PUNCT && tok_text_is(lp, ",")) {
                    sep = true;
                } else if (lp->kind == FK_PUNCT &&
                           (tok_text_is(lp, "-") || tok_text_is(lp, "*") ||
                            tok_text_is(lp, "~")) &&
                           prev_unary) {
                    sep = false;
                } else {
                    sep = true;
                }
                if (lp != NULL) {
                    char a = lp->s[lp->len - 1];
                    char bb = t->s[0];
                    if (can_merge_chars(a, bb)) {
                        sep = true;
                    }
                }
            }
            oline_push(&line, t->s, t->len, sep);
            at_line_start = false;
        }
        prev = t;
        prev_unary = cur_unary;
        last_end_line = t->end_line;
        have_prev = true;
        (void)cur_indent;
    }
    if (line.n > 0) {
        fmt_emit_line(&b, &line, indent, width);
    }
    free(line.toks);
    free(toks.items);
    if (b.failed) {
        free(b.data);
        return false;
    }
    if (b.len == 0) {
        sb_putc(&b, '\n');
        if (b.failed) {
            free(b.data);
            return false;
        }
    }
    *out = b.data;
    *out_len = b.len;
    return true;
}

/* ------------------------------------------------------------------ */
/* Formatter configuration                                             */
/* ------------------------------------------------------------------ */

#define FMT_CONFIG_MAX_SIZE ((size_t)65536u)
#define FMT_CONFIG_MAX_LINE ((size_t)1023u)
#define FMT_CONFIG_SCHEMA 1

typedef struct FmtConfigParse {
    bool have_schema;
    bool have_width;
    int width;
} FmtConfigParse;

static void fmt_set_err(char *err, size_t cap, const char *fmt, ...)
    AEGIR_PRINTF_FMT(3, 4);
static void fmt_set_err(char *err, size_t cap, const char *fmt, ...) {
    va_list ap;
    if (err == NULL || cap == 0) {
        return;
    }
    va_start(ap, fmt);
    (void)vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static unsigned fmt_edit_distance(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    unsigned prev[64];
    unsigned cur[64];
    size_t i;
    size_t j;
    if (la >= 64u || lb >= 64u) {
        return 99u;
    }
    for (j = 0; j <= lb; j++) {
        prev[j] = (unsigned)j;
    }
    for (i = 1; i <= la; i++) {
        cur[0] = (unsigned)i;
        for (j = 1; j <= lb; j++) {
            unsigned c = a[i - 1u] == b[j - 1u] ? 0u : 1u;
            unsigned x = prev[j] + 1u;
            unsigned y = cur[j - 1u] + 1u;
            unsigned z = prev[j - 1u] + c;
            unsigned m = x < y ? x : y;
            cur[j] = m < z ? m : z;
        }
        for (j = 0; j <= lb; j++) {
            prev[j] = cur[j];
        }
    }
    return prev[lb];
}

static const char *fmt_suggest_key(const char *key) {
    static const char *const known[] = {"schema", "line_width"};
    const char *best = NULL;
    unsigned best_d = 3u;
    size_t i;
    for (i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        unsigned d = fmt_edit_distance(key, known[i]);
        if (d < best_d) {
            best_d = d;
            best = known[i];
        }
    }
    return best;
}

/* 0 = ok, -1 = non-decimal syntax, -2 = overflow. */
static int fmt_parse_decimal(const char *s, size_t len,
                             unsigned long long *out) {
    size_t i;
    unsigned long long v = 0;
    if (len == 0) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        unsigned d;
        if (s[i] < '0' || s[i] > '9') {
            return -1;
        }
        d = (unsigned)(s[i] - '0');
        if (v > (ULLONG_MAX - (unsigned long long)d) / 10u) {
            return -2;
        }
        v = v * 10u + (unsigned long long)d;
    }
    *out = v;
    return 0;
}

static bool fmt_config_read(const char *path, char **out, size_t *out_len,
                            char *err, size_t errcap) {
    struct stat sb;
    int fd;
    char *buf;
    size_t want;
    size_t off = 0;
    if (lstat(path, &sb) != 0) {
        fmt_set_err(err, errcap, "cannot read formatter config '%s': %s",
                    path, strerror(errno));
        return false;
    }
    if (S_ISLNK(sb.st_mode)) {
        fmt_set_err(err, errcap,
                    "formatter config '%s' must not be a symlink", path);
        return false;
    }
    if (!S_ISREG(sb.st_mode)) {
        fmt_set_err(err, errcap,
                    "formatter config '%s' is not a regular file", path);
        return false;
    }
    if (sb.st_size < 0 ||
        (uint64_t)sb.st_size > (uint64_t)FMT_CONFIG_MAX_SIZE) {
        fmt_set_err(err, errcap,
                    "formatter config '%s' exceeds %zu bytes", path,
                    FMT_CONFIG_MAX_SIZE);
        return false;
    }
    fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        fmt_set_err(err, errcap, "cannot read formatter config '%s': %s",
                    path, strerror(errno));
        return false;
    }
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 ||
        (uint64_t)sb.st_size > (uint64_t)FMT_CONFIG_MAX_SIZE) {
        (void)close(fd);
        fmt_set_err(err, errcap, "cannot read formatter config '%s'", path);
        return false;
    }
    want = (size_t)sb.st_size;
    buf = (char *)malloc(want + 1u);
    if (buf == NULL) {
        (void)close(fd);
        fmt_set_err(err, errcap, "out of memory reading formatter config");
        return false;
    }
    while (off < want) {
        ssize_t n = read(fd, buf + off, want - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            (void)close(fd);
            fmt_set_err(err, errcap, "cannot read formatter config '%s': %s",
                        path, strerror(errno));
            return false;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0 || off != want) {
        free(buf);
        fmt_set_err(err, errcap, "cannot read formatter config '%s'", path);
        return false;
    }
    buf[off] = '\0';
    *out = buf;
    *out_len = off;
    return true;
}

static bool fmt_config_parse(const char *path, const char *data, size_t len,
                             FmtConfigParse *cfg, char *err,
                             size_t errcap) {
    size_t pos = 0;
    size_t line_no = 0;
    memset(cfg, 0, sizeof(*cfg));
    cfg->width = AEGIR_FMT_DEFAULT_WIDTH;
    if (memchr(data, '\0', len) != NULL) {
        fmt_set_err(err, errcap,
                    "invalid formatter config '%s': contains a NUL byte",
                    path);
        return false;
    }
    while (pos < len) {
        size_t start = pos;
        size_t end;
        size_t line_len;
        char line[FMT_CONFIG_MAX_LINE + 1u];
        char *p;
        char *q;
        char *eq;
        char *key;
        char *val;
        line_no++;
        while (pos < len && data[pos] != '\n') {
            pos++;
        }
        end = pos;
        if (pos < len && data[pos] == '\n') {
            pos++;
        }
        if (end > start && data[end - 1u] == '\r') {
            end--;
        }
        line_len = end - start;
        if (line_len > FMT_CONFIG_MAX_LINE) {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "exceeds %zu bytes",
                        path, line_no, FMT_CONFIG_MAX_LINE);
            return false;
        }
        memcpy(line, data + start, line_len);
        line[line_len] = '\0';
        p = line;
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        q = p + strlen(p);
        while (q > p && (q[-1] == ' ' || q[-1] == '\t')) {
            q--;
        }
        *q = '\0';
        if (*p == '\0' || *p == '#') {
            continue;
        }
        if (*p == '[') {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "tables are not supported",
                        path, line_no);
            return false;
        }
        eq = strchr(p, '=');
        if (eq == NULL) {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "expected key = value",
                        path, line_no);
            return false;
        }
        *eq = '\0';
        key = p;
        val = eq + 1;
        q = eq;
        while (q > key && (q[-1] == ' ' || q[-1] == '\t')) {
            q--;
        }
        *q = '\0';
        while (*val == ' ' || *val == '\t') {
            val++;
        }
        q = strchr(val, '#');
        if (q != NULL) {
            *q = '\0';
        }
        q = val + strlen(val);
        while (q > val && (q[-1] == ' ' || q[-1] == '\t')) {
            q--;
        }
        *q = '\0';
        if (*key == '\0') {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "missing key before '='",
                        path, line_no);
            return false;
        }
        {
            const char *kp = key;
            bool key_ok = (*kp == '_' ||
                           (*kp >= 'A' && *kp <= 'Z') ||
                           (*kp >= 'a' && *kp <= 'z'));
            for (; key_ok && *kp != '\0'; kp++) {
                if (!(*kp == '_' || (*kp >= 'A' && *kp <= 'Z') ||
                      (*kp >= 'a' && *kp <= 'z') ||
                      (*kp >= '0' && *kp <= '9'))) {
                    key_ok = false;
                }
            }
            if (!key_ok) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "invalid key '%s'",
                            path, line_no, key);
                return false;
            }
        }
        if (*val == '\0') {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "missing value for key '%s'",
                        path, line_no, key);
            return false;
        }
        if (val[0] == '"' || val[0] == '\'') {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "key '%s' expects an integer, got a string",
                        path, line_no, key);
            return false;
        }
        if (strcmp(val, "true") == 0 || strcmp(val, "false") == 0) {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "key '%s' expects an integer, got a boolean",
                        path, line_no, key);
            return false;
        }
        if (val[0] == '[') {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "key '%s' expects an integer, got an array",
                        path, line_no, key);
            return false;
        }
        if (val[0] == '{') {
            fmt_set_err(err, errcap,
                        "invalid formatter config '%s': line %zu: "
                        "key '%s' expects an integer, got a table",
                        path, line_no, key);
            return false;
        }
        if (strcmp(key, "schema") == 0) {
            unsigned long long v = 0;
            int pr;
            if (cfg->have_schema) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "duplicate key 'schema'",
                            path, line_no);
                return false;
            }
            pr = fmt_parse_decimal(val, strlen(val), &v);
            if (pr == -2) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "value for key 'schema' is out of range",
                            path, line_no);
                return false;
            }
            if (pr != 0) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "key 'schema' expects an integer",
                            path, line_no);
                return false;
            }
            if (v != (unsigned long long)FMT_CONFIG_SCHEMA) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "unsupported schema %llu (expected %d)",
                            path, line_no, v, FMT_CONFIG_SCHEMA);
                return false;
            }
            cfg->have_schema = true;
        } else if (strcmp(key, "line_width") == 0) {
            unsigned long long v = 0;
            int pr;
            if (cfg->have_width) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "duplicate key 'line_width'",
                            path, line_no);
                return false;
            }
            pr = fmt_parse_decimal(val, strlen(val), &v);
            if (pr == -2) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "value for key 'line_width' is out of range",
                            path, line_no);
                return false;
            }
            if (pr != 0) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "key 'line_width' expects an integer",
                            path, line_no);
                return false;
            }
            if (v < 1u || v > (unsigned long long)INT_MAX) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "value for key 'line_width' is out of range "
                            "(1..%d)",
                            path, line_no, INT_MAX);
                return false;
            }
            cfg->width = (int)v;
            cfg->have_width = true;
        } else {
            const char *sug = fmt_suggest_key(key);
            if (sug != NULL) {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "unknown key '%s' (did you mean '%s'?)",
                            path, line_no, key, sug);
            } else {
                fmt_set_err(err, errcap,
                            "invalid formatter config '%s': line %zu: "
                            "unknown key '%s'",
                            path, line_no, key);
            }
            return false;
        }
    }
    if (!cfg->have_schema) {
        fmt_set_err(err, errcap,
                    "invalid formatter config '%s': missing required key "
                    "'schema' (expected schema = %d)",
                    path, FMT_CONFIG_SCHEMA);
        return false;
    }
    return true;
}

static char *fmt_abs_dir(const char *file_path, char *err, size_t errcap) {
    char *dir = NULL;
    char buf[PATH_MAX];
    char *resolved;
    const char *slash;
    if (file_path == NULL) {
        if (realpath(".", buf) == NULL) {
            return NULL;
        }
    } else {
        slash = strrchr(file_path, '/');
        if (slash == NULL) {
            if (realpath(".", buf) == NULL) {
                return NULL;
            }
        } else if (slash == file_path) {
            dir = (char *)malloc(2u);
            if (dir == NULL) {
                fmt_set_err(err, errcap, "out of memory");
                return NULL;
            }
            dir[0] = '/';
            dir[1] = '\0';
        } else {
            size_t n = (size_t)(slash - file_path);
            dir = (char *)malloc(n + 1u);
            if (dir == NULL) {
                fmt_set_err(err, errcap, "out of memory");
                return NULL;
            }
            memcpy(dir, file_path, n);
            dir[n] = '\0';
        }
        if (dir != NULL) {
            resolved = realpath(dir, buf);
            free(dir);
            if (resolved == NULL) {
                return NULL;
            }
        }
    }
    resolved = (char *)malloc(strlen(buf) + 1u);
    if (resolved == NULL) {
        fmt_set_err(err, errcap, "out of memory");
        return NULL;
    }
    memcpy(resolved, buf, strlen(buf) + 1u);
    return resolved;
}

static bool fmt_discover_config(const char *file_path, char **out_path,
                                char *err, size_t errcap) {
    char *dir = fmt_abs_dir(file_path, err, errcap);
    *out_path = NULL;
    if (dir == NULL) {
        return true;
    }
    for (;;) {
        size_t dlen = strlen(dir);
        bool root = dlen == 1u && dir[0] == '/';
        size_t need = dlen + (root ? 0u : 1u) +
                      strlen(AEGIR_FMT_CONFIG_NAME) + 1u;
        char *cand = (char *)malloc(need);
        struct stat sb;
        if (cand == NULL) {
            free(dir);
            fmt_set_err(err, errcap, "out of memory");
            return false;
        }
        if (root) {
            (void)snprintf(cand, need, "/%s", AEGIR_FMT_CONFIG_NAME);
        } else {
            (void)snprintf(cand, need, "%s/%s", dir,
                           AEGIR_FMT_CONFIG_NAME);
        }
        if (lstat(cand, &sb) == 0) {
            if (S_ISLNK(sb.st_mode)) {
                fmt_set_err(err, errcap,
                            "formatter config '%s' must not be a symlink",
                            cand);
            } else if (!S_ISREG(sb.st_mode)) {
                fmt_set_err(err, errcap,
                            "formatter config '%s' is not a regular file",
                            cand);
            } else {
                free(dir);
                *out_path = cand;
                return true;
            }
            free(cand);
            free(dir);
            return false;
        }
        if (errno != ENOENT && errno != ENOTDIR) {
            fmt_set_err(err, errcap,
                        "cannot access formatter config '%s': %s", cand,
                        strerror(errno));
            free(cand);
            free(dir);
            return false;
        }
        free(cand);
        if (root) {
            break;
        }
        {
            char *slash = strrchr(dir, '/');
            if (slash == NULL) {
                break;
            }
            if (slash == dir) {
                dir[1] = '\0';
            } else {
                *slash = '\0';
            }
        }
    }
    free(dir);
    return true;
}

bool aegir_fmt_resolve_width(const char *file_path,
                             const char *explicit_config, bool no_config,
                             int cli_width, int *out_width, char *errbuf,
                             size_t errcap) {
    const char *cfg_path = NULL;
    char *owned_cfg = NULL;
    const char *env_cfg;
    const char *env_width;
    int width = AEGIR_FMT_DEFAULT_WIDTH;
    if (out_width == NULL) {
        return false;
    }
    if (explicit_config != NULL && no_config) {
        fmt_set_err(errbuf, errcap,
                    "cannot combine --config with --no-config");
        return false;
    }
    if (explicit_config != NULL && explicit_config[0] == '\0') {
        fmt_set_err(errbuf, errcap, "formatter config path is empty");
        return false;
    }
    if (!no_config) {
        if (explicit_config != NULL) {
            cfg_path = explicit_config;
        } else {
            env_cfg = getenv("LANG_FMT_CONFIG");
            if (env_cfg != NULL) {
                if (env_cfg[0] == '\0') {
                    fmt_set_err(errbuf, errcap, "LANG_FMT_CONFIG is empty");
                    return false;
                }
                cfg_path = env_cfg;
            } else if (!fmt_discover_config(file_path, &owned_cfg, errbuf,
                                            errcap)) {
                return false;
            } else {
                cfg_path = owned_cfg;
            }
        }
    }
    if (cfg_path != NULL) {
        char *data = NULL;
        size_t len = 0;
        FmtConfigParse parsed;
        if (!fmt_config_read(cfg_path, &data, &len, errbuf, errcap)) {
            free(owned_cfg);
            return false;
        }
        if (!fmt_config_parse(cfg_path, data, len, &parsed, errbuf,
                              errcap)) {
            free(data);
            free(owned_cfg);
            return false;
        }
        free(data);
        width = parsed.width;
    }
    env_width = getenv("LANG_FMT_LINE_WIDTH");
    if (env_width != NULL) {
        unsigned long long v = 0;
        int pr = fmt_parse_decimal(env_width, strlen(env_width), &v);
        if (pr != 0 || v < 1u || v > (unsigned long long)INT_MAX) {
            fmt_set_err(errbuf, errcap,
                        "invalid LANG_FMT_LINE_WIDTH '%s' "
                        "(expected integer 1..%d)",
                        env_width, INT_MAX);
            free(owned_cfg);
            return false;
        }
        width = (int)v;
    }
    if (cli_width > 0) {
        width = cli_width;
    }
    free(owned_cfg);
    *out_width = width;
    return true;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static bool read_all_fd(int fd, uint8_t **out, size_t *out_len) {
    size_t cap = 8192;
    size_t len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        return false;
    }
    for (;;) {
        ssize_t n;
        if (len == cap) {
            uint8_t *tmp;
            if (cap > 16777216u) {
                free(buf);
                return false;
            }
            cap *= 2u;
            tmp = (uint8_t *)realloc(buf, cap);
            if (tmp == NULL) {
                free(buf);
                return false;
            }
            buf = tmp;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            return false;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
    }
    *out = buf;
    *out_len = len;
    return true;
}

static bool validate_parse(const char *path, const uint8_t *data, size_t len,
                           Diag *diag, SourceFile *src_out) {
    Arena arena;
    TokenList tokens;
    Program *prog = NULL;
    uint8_t *copy;
    (void)path;
    copy = (uint8_t *)malloc(len == 0 ? 1u : len);
    if (copy == NULL) {
        return false;
    }
    if (len > 0) {
        memcpy(copy, data, len);
    }
    source_init_take(src_out, copy, len);
    arena_init(&arena);
    memset(&tokens, 0, sizeof(tokens));
    memset(diag, 0, sizeof(*diag));
    if (len > 16777216u) {
        (void)diag_set(diag, E0205, 0, "source file exceeds 16777216 bytes");
        token_list_free(&tokens);
        arena_destroy(&arena);
        return false;
    }
    if (!lex_source(src_out, &arena, &tokens, diag) ||
        !parse_source(src_out, &tokens, &arena, diag, &prog)) {
        token_list_free(&tokens);
        arena_destroy(&arena);
        return false;
    }
    token_list_free(&tokens);
    arena_destroy(&arena);
    return true;
}

static bool write_file_atomic(const char *path, const char *data, size_t len) {
    size_t plen = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(plen + 32u);
    int fd;
    size_t off = 0;
    struct stat sb;
    mode_t mode = 0644;
    snprintf(tmp, plen + 32u, "%s.fmt.tmp.%ld", path, (long)getpid());
    if (stat(path, &sb) == 0) {
        mode = sb.st_mode & 0777u;
    }
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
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
            (void)close(fd);
            (void)unlink(tmp);
            free(tmp);
            return false;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0 || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
}

static void fmt_json_escape(const char *s) {
    size_t i;
    putchar('"');
    for (i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            putchar('\\');
            putchar((int)c);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20u) {
            printf("\\u%04x", (unsigned)c);
        } else {
            putchar((int)c);
        }
    }
    putchar('"');
}

static void print_simple_diff(const char *path, const char *old_text,
                              size_t old_len, const char *new_text,
                              size_t new_len) {
    printf("--- %s\n+++ %s\n", path, path);
    {
        size_t i = 0;
        size_t o = 0;
        size_t n = 0;
        while (o < old_len || n < new_len) {
            size_t oe = o;
            size_t ne = n;
            while (oe < old_len && old_text[oe] != '\n') oe++;
            while (ne < new_len && new_text[ne] != '\n') ne++;
            if (oe < old_len) oe++;
            if (ne < new_len) ne++;
            if (oe - o == ne - n && memcmp(old_text + o, new_text + n, oe - o) == 0) {
                printf(" %.*s", (int)(oe - o), old_text + o);
            } else {
                if (o < old_len && oe > o) {
                    printf("-%.*s", (int)(oe - o), old_text + o);
                }
                if (n < new_len && ne > n) {
                    printf("+%.*s", (int)(ne - n), new_text + n);
                }
            }
            o = oe;
            n = ne;
            i++;
            (void)i;
        }
    }
    fflush(stdout);
}

int cmd_fmt(int argc, char **argv) {
    bool check = false;
    bool json = false;
    bool use_stdin = false;
    bool no_config = false;
    const char *explicit_config = NULL;
    int cli_width = 0;
    const char *files[256];
    size_t nfiles = 0;
    int i = 2;
    int rc = 0;
    bool any_error = false;
    bool any_changed = false;
    char errbuf[512];

    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("usage: aegir fmt [files...] [--check] [--stdin] [--json] "
                   "[--line-width=N] [--config=PATH] [--no-config]\n");
            return 0;
        } else if (strcmp(a, "--check") == 0) {
            check = true;
        } else if (strcmp(a, "--json") == 0) {
            json = true;
        } else if (strcmp(a, "--stdin") == 0) {
            use_stdin = true;
        } else if (strcmp(a, "--no-config") == 0) {
            no_config = true;
        } else if (strncmp(a, "--config=", 9) == 0) {
            if (a[9] == '\0') {
                fprintf(stderr, "aegir: error: --config requires a path\n");
                return 2;
            }
            explicit_config = a + 9;
        } else if (strcmp(a, "--config") == 0) {
            if (i + 1 >= argc || argv[i + 1][0] == '\0') {
                fprintf(stderr, "aegir: error: --config requires a path\n");
                return 2;
            }
            explicit_config = argv[++i];
        } else if (strncmp(a, "--line-width=", 13) == 0) {
            unsigned long long v = 0;
            int pr = fmt_parse_decimal(a + 13, strlen(a + 13), &v);
            if (pr != 0 || v < 1u || v > (unsigned long long)INT_MAX) {
                fprintf(stderr, "aegir: error: invalid --line-width\n");
                return 2;
            }
            cli_width = (int)v;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "aegir: error: unknown option '%s'\n", a);
            return 2;
        } else {
            if (nfiles >= sizeof(files) / sizeof(files[0])) {
                fprintf(stderr, "aegir: error: too many files\n");
                return 2;
            }
            files[nfiles++] = a;
        }
    }
    if (explicit_config != NULL && no_config) {
        fprintf(stderr,
                "aegir: error: cannot combine --config with --no-config\n");
        return 2;
    }
    if (use_stdin) {
        uint8_t *data = NULL;
        size_t len = 0;
        SourceFile src;
        Diag diag;
        char *formatted = NULL;
        size_t flen = 0;
        int width = AEGIR_FMT_DEFAULT_WIDTH;
        if (!aegir_fmt_resolve_width(NULL, explicit_config, no_config,
                                     cli_width, &width, errbuf,
                                     sizeof(errbuf))) {
            fprintf(stderr, "aegir: error: %s\n", errbuf);
            return 2;
        }
        if (!read_all_fd(0, &data, &len)) {
            fprintf(stderr, "aegir: error: cannot read stdin\n");
            return 2;
        }
        if (!validate_parse("<stdin>", data, len, &diag, &src)) {
            if (json) {
                diag_render_json("<stdin>", &src, &diag);
            } else {
                diag_render("<stdin>", &src, &diag);
            }
            source_destroy(&src);
            free(data);
            return 1;
        }
        source_destroy(&src);
        if (!aegir_format_buffer((const char *)data, len, width, &formatted,
                                 &flen)) {
            fprintf(stderr, "aegir: error: cannot format stdin\n");
            free(data);
            return 1;
        }
        if (check) {
            bool changed = (flen != len ||
                            memcmp(formatted, data, len) != 0);
            if (json) {
                printf("{\"schema_version\":1,\"files\":[{\"path\":\"<stdin>\","
                       "\"changed\":%s,\"ok\":true,\"line_width\":%d}],"
                       "\"changed\":%s,\"ok\":true}\n",
                       changed ? "true" : "false", width,
                       changed ? "true" : "false");
                free(formatted);
                free(data);
                return changed ? 1 : 0;
            }
            if (changed) {
                print_simple_diff("<stdin>", (const char *)data, len,
                                  formatted, flen);
                free(formatted);
                free(data);
                return 1;
            }
            free(formatted);
            free(data);
            return 0;
        }
        if (json) {
            bool changed = (flen != len ||
                            memcmp(formatted, data, len) != 0);
            printf("{\"schema_version\":1,\"files\":[{\"path\":\"<stdin>\","
                   "\"changed\":%s,\"ok\":true,\"line_width\":%d}],"
                   "\"changed\":%s,\"ok\":true}\n",
                   changed ? "true" : "false", width,
                   changed ? "true" : "false");
        } else {
            (void)io_write_all(1, formatted, flen);
        }
        free(formatted);
        free(data);
        return 0;
    }
    if (nfiles == 0) {
        fprintf(stderr, "aegir: error: missing input file (or use --stdin)\n");
        return 2;
    }
    {
        int *file_width = (int *)calloc(nfiles, sizeof(int));
        bool *file_changed = (bool *)calloc(nfiles, sizeof(bool));
        bool *file_ok = (bool *)calloc(nfiles, sizeof(bool));
        if (file_width == NULL || file_changed == NULL || file_ok == NULL) {
            free(file_width);
            free(file_changed);
            free(file_ok);
            fprintf(stderr, "aegir: error: out of memory\n");
            return 2;
        }
        for (i = 0; i < (int)nfiles; i++) {
            int width = AEGIR_FMT_DEFAULT_WIDTH;
            if (!aegir_fmt_resolve_width(files[i], explicit_config,
                                         no_config, cli_width, &width,
                                         errbuf, sizeof(errbuf))) {
                fprintf(stderr, "aegir: error: %s\n", errbuf);
                free(file_width);
                free(file_changed);
                free(file_ok);
                return 2;
            }
            file_width[i] = width;
        }
        for (i = 0; i < (int)nfiles; i++) {
            const char *path = files[i];
            uint8_t *data = NULL;
            size_t len = 0;
            FILE *f;
            SourceFile src;
            Diag diag;
            char *formatted = NULL;
            size_t flen = 0;
            bool changed = false;
            bool ok = true;
            int width = file_width[i];
            f = fopen(path, "rb");
            if (f == NULL) {
                fprintf(stderr, "aegir: error: cannot read '%s': %s\n", path,
                        strerror(errno));
                free(file_width);
                free(file_changed);
                free(file_ok);
                return 2;
            }
            (void)read_all_fd(fileno(f), &data, &len);
            fclose(f);
            if (data == NULL) {
                fprintf(stderr, "aegir: error: cannot read '%s'\n", path);
                free(file_width);
                free(file_changed);
                free(file_ok);
                return 2;
            }
            if (!validate_parse(path, data, len, &diag, &src)) {
                if (json) {
                    diag_render_json(path, &src, &diag);
                    source_destroy(&src);
                    free(data);
                    free(file_width);
                    free(file_changed);
                    free(file_ok);
                    return 1;
                }
                diag_render(path, &src, &diag);
                any_error = true;
                ok = false;
                source_destroy(&src);
            } else {
                source_destroy(&src);
                if (!aegir_format_buffer((const char *)data, len, width,
                                         &formatted, &flen)) {
                    fprintf(stderr, "aegir: error: cannot format '%s'\n",
                            path);
                    any_error = true;
                    ok = false;
                } else {
                    changed = (flen != len ||
                               memcmp(formatted, data, len) != 0);
                    if (changed) {
                        any_changed = true;
                    }
                    if (check) {
                        if (changed && !json) {
                            print_simple_diff(path, (const char *)data,
                                              len, formatted, flen);
                        }
                    } else if (changed) {
                        if (!write_file_atomic(path, formatted, flen)) {
                            fprintf(stderr,
                                    "aegir: error: cannot write '%s'\n",
                                    path);
                            any_error = true;
                            ok = false;
                        }
                    }
                    free(formatted);
                }
            }
            free(data);
            file_changed[i] = changed;
            file_ok[i] = ok;
        }
        if (json) {
            printf("{\"schema_version\":1,\"files\":[");
            for (i = 0; i < (int)nfiles; i++) {
                printf("%s{\"path\":", i == 0 ? "" : ",");
                fmt_json_escape(files[i]);
                printf(",\"changed\":%s,\"ok\":%s,\"line_width\":%d}",
                       file_changed[i] ? "true" : "false",
                       file_ok[i] ? "true" : "false", file_width[i]);
            }
            printf("],\"changed\":%s,\"ok\":%s}\n",
                   any_changed ? "true" : "false",
                   any_error ? "false" : "true");
        }
        free(file_width);
        free(file_changed);
        free(file_ok);
    }
    if (any_error || (check && any_changed)) {
        rc = 1;
    }
    return rc;
}
