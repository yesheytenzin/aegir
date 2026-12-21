#include "tools/fmt.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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
                    (a == '!' && b == '=') ||
                    (a == '<' && (b == '=' || b == '<')) ||
                    (a == '>' && (b == '=' || b == '>')) ||
                    (a == '&' && (b == '&' || b == '=')) ||
                    (a == '|' && (b == '|' || b == '=')) ||
                    (a == '^' && b == '=') ||
                    (a == ':' && b == ':') ||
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

static bool is_unary_context(const FTok *prev) {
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
                                  tok_text_is(prev, "case"))) {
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
               tok_text_is(prev, "return") ||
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
        return tok_text_is(prev, "return") || tok_text_is(prev, "else");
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
            if (t->kind == FK_WORD && tok_text_is(t, "else")) {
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
                fmt_emit_line(&b, &line, indent, width);
                at_line_start = true;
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
                   is_unary_context(prev)) {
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
                   (tok_text_is(t, "~") || is_unary_context(prev))) {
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
                            tok_text_is(lp, ".") || tok_text_is(lp, "::") ||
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
    int width = 100;
    const char *files[256];
    size_t nfiles = 0;
    int i = 2;
    int rc = 0;
    bool any_error = false;
    bool any_changed = false;

    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("usage: lang fmt [files...] [--check] [--stdin] [--json] "
                   "[--line-width=N]\n");
            return 0;
        } else if (strcmp(a, "--check") == 0) {
            check = true;
        } else if (strcmp(a, "--json") == 0) {
            json = true;
        } else if (strcmp(a, "--stdin") == 0) {
            use_stdin = true;
        } else if (strncmp(a, "--line-width=", 13) == 0) {
            char *end = NULL;
            long v;
            errno = 0;
            v = strtol(a + 13, &end, 10);
            if (errno != 0 || end == a + 13 || *end != '\0' || v < 1 ||
                v > (long)INT_MAX) {
                fprintf(stderr, "lang: error: invalid --line-width\n");
                return 2;
            }
            width = (int)v;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "lang: error: unknown option '%s'\n", a);
            return 2;
        } else {
            if (nfiles >= sizeof(files) / sizeof(files[0])) {
                fprintf(stderr, "lang: error: too many files\n");
                return 2;
            }
            files[nfiles++] = a;
        }
    }
    if (use_stdin) {
        uint8_t *data = NULL;
        size_t len = 0;
        SourceFile src;
        Diag diag;
        char *formatted = NULL;
        size_t flen = 0;
        if (!read_all_fd(0, &data, &len)) {
            fprintf(stderr, "lang: error: cannot read stdin\n");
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
            fprintf(stderr, "lang: error: cannot format stdin\n");
            free(data);
            return 1;
        }
        if (check) {
            bool changed = (flen != len ||
                            memcmp(formatted, data, len) != 0);
            if (json) {
                printf("{\"schema_version\":1,\"files\":[{\"path\":\"<stdin>\","
                       "\"changed\":%s,\"ok\":true}],\"changed\":%s,"
                       "\"ok\":true}\n",
                       changed ? "true" : "false",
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
            printf("{\"schema_version\":1,\"files\":[{\"path\":\"<stdin>\",\"changed\":%s,\"ok\":true}],\"changed\":%s,\"ok\":true}\n",
                   (flen != len || memcmp(formatted, data, len) != 0) ? "true" : "false",
                   (flen != len || memcmp(formatted, data, len) != 0) ? "true" : "false");
        } else {
            (void)io_write_all(1, formatted, flen);
        }
        free(formatted);
        free(data);
        return 0;
    }
    if (nfiles == 0) {
        fprintf(stderr, "lang: error: missing input file (or use --stdin)\n");
        return 2;
    }
    {
        bool *file_changed = (bool *)calloc(nfiles, sizeof(bool));
        bool *file_ok = (bool *)calloc(nfiles, sizeof(bool));
        if (file_changed == NULL || file_ok == NULL) {
            free(file_changed);
            free(file_ok);
            fprintf(stderr, "lang: error: out of memory\n");
            return 2;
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
        f = fopen(path, "rb");
        if (f == NULL) {
            fprintf(stderr, "lang: error: cannot read '%s': %s\n", path,
                    strerror(errno));
            any_error = true;
            ok = false;
        } else {
            (void)read_all_fd(fileno(f), &data, &len);
            fclose(f);
            if (data == NULL) {
                fprintf(stderr, "lang: error: cannot read '%s'\n", path);
                any_error = true;
                ok = false;
            } else if (!validate_parse(path, data, len, &diag, &src)) {
                if (json) {
                    diag_render_json(path, &src, &diag);
                    source_destroy(&src);
                    free(data);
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
                    fprintf(stderr, "lang: error: cannot format '%s'\n", path);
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
                            print_simple_diff(path, (const char *)data, len,
                                              formatted, flen);
                        }
                    } else if (changed) {
                        if (!write_file_atomic(path, formatted, flen)) {
                            fprintf(stderr, "lang: error: cannot write '%s'\n",
                                    path);
                            any_error = true;
                            ok = false;
                        }
                    }
                    free(formatted);
                }
            }
            free(data);
        }
        file_changed[i] = changed;
        file_ok[i] = ok;
    }
    if (json) {
        printf("{\"schema_version\":1,\"files\":[");
        for (i = 0; i < (int)nfiles; i++) {
            printf("%s{\"path\":", i == 0 ? "" : ",");
            fmt_json_escape(files[i]);
            printf(",\"changed\":%s,\"ok\":%s}",
                   file_changed[i] ? "true" : "false",
                   file_ok[i] ? "true" : "false");
        }
        printf("],\"changed\":%s,\"ok\":%s}\n",
               any_changed ? "true" : "false",
               any_error ? "false" : "true");
    }
    free(file_changed);
    free(file_ok);
    }
    if (any_error || (check && any_changed)) {
        rc = 1;
    }
    return rc;
}
