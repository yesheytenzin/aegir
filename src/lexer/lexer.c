#include "lexer/lexer.h"

#include <stdlib.h>
#include <string.h>

#include "common/util.h"

#define AEGIR_MAX_IDENT 255u
#define AEGIR_MAX_STRING 65535u
#define AEGIR_STRING_BUF (AEGIR_MAX_STRING + 1u)

typedef struct LexState {
    const SourceFile *src;
    Arena *arena;
    Diag *diag;
    TokenList *out;
    uint8_t *strbuf;
    size_t base;
} LexState;

static bool is_ident_start(uint8_t c) {
    return (c >= (uint8_t)'A' && c <= (uint8_t)'Z') ||
           (c >= (uint8_t)'a' && c <= (uint8_t)'z') || c == (uint8_t)'_';
}

static bool is_ident_cont(uint8_t c) {
    return is_ident_start(c) || (c >= (uint8_t)'0' && c <= (uint8_t)'9');
}

static bool is_digit(uint8_t c) {
    return c >= (uint8_t)'0' && c <= (uint8_t)'9';
}

static const char *keyword_for(const uint8_t *s, size_t len, TokenKind *out) {
    static const struct {
        const char *text;
        size_t len;
        TokenKind kind;
    } kws[] = {
        {"void", 4, TK_KW_VOID},
        {"bool", 4, TK_KW_BOOL},
        {"i32", 3, TK_KW_I32},
        {"i64", 3, TK_KW_I64},
        {"u32", 3, TK_KW_U32},
        {"u64", 3, TK_KW_U64},
        {"f32", 3, TK_KW_F32},
        {"f64", 3, TK_KW_F64},
        {"str", 3, TK_KW_STR},
        {"true", 4, TK_KW_TRUE},
        {"false", 5, TK_KW_FALSE},
        {"if", 2, TK_KW_IF},
        {"else", 4, TK_KW_ELSE},
        {"while", 5, TK_KW_WHILE},
        {"loop", 4, TK_KW_LOOP},
        {"do", 2, TK_KW_DO},
        {"defer", 5, TK_KW_DEFER},
        {"goto", 4, TK_KW_GOTO},
        {"return", 6, TK_KW_RETURN},
        {"break", 5, TK_KW_BREAK},
        {"continue", 8, TK_KW_CONTINUE},
        {"struct", 6, TK_KW_STRUCT},
        {"enum", 4, TK_KW_ENUM},
        {"match", 5, TK_KW_MATCH},
        {"mut", 3, TK_KW_MUT},
        {"as", 2, TK_KW_AS},
        {"extern", 6, TK_KW_EXTERN},
        {"spawn", 5, TK_KW_SPAWN},
        {"chan", 4, TK_KW_CHAN},
        {"mutex", 5, TK_KW_MUTEX},
        {"atomic", 6, TK_KW_ATOMIC},
        {"requires", 8, TK_KW_REQUIRES},
        {"ensures", 7, TK_KW_ENSURES},
        {"invariant", 9, TK_KW_INVARIANT},
        {"decreases", 9, TK_KW_DECREASES},
        {"import", 6, TK_KW_IMPORT},
        {"for", 3, TK_KW_FOR},
        {"drop", 4, TK_KW_DROP},
        {"unchecked", 9, TK_KW_UNCHECKED},
        {"const", 5, TK_KW_CONST},
        {"global", 6, TK_KW_GLOBAL},
        {"trait", 5, TK_KW_TRAIT},
        {"impl", 4, TK_KW_IMPL},
        {"fn", 2, TK_KW_FN},
        {"throw", 5, TK_KW_THROW},
        {"try", 3, TK_KW_TRY},
        {"catch", 5, TK_KW_CATCH},
        {"pub", 3, TK_KW_PUB},
        {"select", 6, TK_KW_SELECT},
        {"scope", 5, TK_KW_SCOPE},
        {"async", 5, TK_KW_ASYNC},
    };
    static const uint8_t starts[(size_t)'z' + 1u] = {
        ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1,
        ['g'] = 1, ['i'] = 1, ['l'] = 1, ['m'] = 1, ['p'] = 1, ['r'] = 1,
        ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1};
    size_t i;
    if (len < 2u || len > 9u || s[0] > (uint8_t)'z' || starts[s[0]] == 0u) {
        return NULL;
    }
    for (i = 0; i < sizeof(kws) / sizeof(kws[0]); i++) {
        if (kws[i].len == len && kws[i].text[0] == (char)s[0] &&
            memcmp(kws[i].text, s, len) == 0) {
            *out = kws[i].kind;
            return kws[i].text;
        }
    }
    return NULL;
}

static bool push_token(LexState *ls, TokenKind kind, size_t offset, size_t len,
                       uint64_t int_value, const uint8_t *str_data,
                       size_t str_len) {
    Token *tok;
    if (ls->out->count == ls->out->cap) {
        size_t new_cap = ls->out->cap == 0 ? 64 : ls->out->cap * 2;
        size_t bytes = 0;
        if (new_cap < ls->out->cap ||
            util_mul_overflow(new_cap, sizeof(Token), &bytes)) {
            internal_error_fatal("token capacity overflow");
        }
        ls->out->items = (Token *)xrealloc_or_fatal(ls->out->items, bytes);
        ls->out->cap = new_cap;
    }
    tok = &ls->out->items[ls->out->count++];
    tok->kind = kind;
    tok->span.offset = offset + ls->base;
    tok->span.len = len;
    tok->int_value = int_value;
    tok->str_data = str_data;
    tok->str_len = str_len;
    return true;
}

static bool utf8_seq_len(const uint8_t *data, size_t len, size_t pos,
                         size_t *out_len) {
    uint8_t b0 = data[pos];
    if (b0 < 0x80u) {
        *out_len = 1;
        return true;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (pos + 1 >= len) {
            return false;
        }
        if (data[pos + 1] < 0x80u || data[pos + 1] > 0xBFu) {
            return false;
        }
        *out_len = 2;
        return true;
    }
    if (b0 == 0xE0u) {
        if (pos + 2 >= len) {
            return false;
        }
        if (data[pos + 1] < 0xA0u || data[pos + 1] > 0xBFu ||
            data[pos + 2] < 0x80u || data[pos + 2] > 0xBFu) {
            return false;
        }
        *out_len = 3;
        return true;
    }
    if ((b0 >= 0xE1u && b0 <= 0xECu) || b0 == 0xEEu || b0 == 0xEFu) {
        if (pos + 2 >= len) {
            return false;
        }
        if (data[pos + 1] < 0x80u || data[pos + 1] > 0xBFu ||
            data[pos + 2] < 0x80u || data[pos + 2] > 0xBFu) {
            return false;
        }
        *out_len = 3;
        return true;
    }
    if (b0 == 0xEDu) {
        if (pos + 2 >= len) {
            return false;
        }
        if (data[pos + 1] < 0x80u || data[pos + 1] > 0x9Fu ||
            data[pos + 2] < 0x80u || data[pos + 2] > 0xBFu) {
            return false;
        }
        *out_len = 3;
        return true;
    }
    if (b0 == 0xF0u) {
        if (pos + 3 >= len) {
            return false;
        }
        if (data[pos + 1] < 0x90u || data[pos + 1] > 0xBFu ||
            data[pos + 2] < 0x80u || data[pos + 2] > 0xBFu ||
            data[pos + 3] < 0x80u || data[pos + 3] > 0xBFu) {
            return false;
        }
        *out_len = 4;
        return true;
    }
    if (b0 >= 0xF1u && b0 <= 0xF3u) {
        if (pos + 3 >= len) {
            return false;
        }
        if (data[pos + 1] < 0x80u || data[pos + 1] > 0xBFu ||
            data[pos + 2] < 0x80u || data[pos + 2] > 0xBFu ||
            data[pos + 3] < 0x80u || data[pos + 3] > 0xBFu) {
            return false;
        }
        *out_len = 4;
        return true;
    }
    if (b0 == 0xF4u) {
        if (pos + 3 >= len) {
            return false;
        }
        if (data[pos + 1] < 0x80u || data[pos + 1] > 0x8Fu ||
            data[pos + 2] < 0x80u || data[pos + 2] > 0xBFu ||
            data[pos + 3] < 0x80u || data[pos + 3] > 0xBFu) {
            return false;
        }
        *out_len = 4;
        return true;
    }
    return false;
}

static bool lex_line_comment(LexState *ls, size_t *pos) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t p = *pos + 2;
    while (p < len && data[p] != (uint8_t)'\n') {
        if (data[p] == 0) {
            diag_set(ls->diag, E0101, p, NULL);
            return false;
        }
        if (data[p] < 0x80u) {
            p++;
            continue;
        }
        {
            size_t sl = 0;
            if (!utf8_seq_len(data, len, p, &sl)) {
                diag_set(ls->diag, E0101, p, NULL);
                return false;
            }
            p += sl;
        }
    }
    *pos = p;
    return true;
}

static bool lex_block_comment(LexState *ls, size_t *pos) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t open = *pos;
    size_t p = *pos + 2;
    while (p < len) {
        if (data[p] == (uint8_t)'*' && p + 1 < len &&
            data[p + 1] == (uint8_t)'/') {
            *pos = p + 2;
            return true;
        }
        if (data[p] == 0) {
            diag_set(ls->diag, E0101, p, NULL);
            return false;
        }
        if (data[p] < 0x80u) {
            p++;
            continue;
        }
        {
            size_t sl = 0;
            if (!utf8_seq_len(data, len, p, &sl)) {
                diag_set(ls->diag, E0101, p, NULL);
                return false;
            }
            p += sl;
        }
    }
    diag_set(ls->diag, E0103, open, NULL);
    return false;
}

static bool lex_string(LexState *ls, size_t *pos) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t open = *pos;
    size_t p = *pos + 1;
    size_t declen = 0;
    while (true) {
        uint8_t b;
        if (p >= len) {
            diag_set(ls->diag, E0102, open, NULL);
            return false;
        }
        b = data[p];
        if (b == (uint8_t)'"') {
            const uint8_t *stored = NULL;
            p++;
            if (declen > 0) {
                uint8_t *storage =
                    (uint8_t *)arena_alloc(ls->arena, declen);
                memcpy(storage, ls->strbuf, declen);
                stored = storage;
            }
            push_token(ls, TK_STRING, open, p - open, 0, stored, declen);
            *pos = p;
            return true;
        }
        if (b == (uint8_t)'\n' || b == (uint8_t)'\r') {
            diag_set(ls->diag, E0102, open, NULL);
            return false;
        }
        if (b == (uint8_t)'\\') {
            size_t bs = p;
            uint8_t decoded;
            p++;
            if (p >= len) {
                diag_set(ls->diag, E0102, open, NULL);
                return false;
            }
            b = data[p];
            if (b == (uint8_t)'\n' || b == (uint8_t)'\r') {
                diag_set(ls->diag, E0102, open, NULL);
                return false;
            }
            if (b == 0) {
                diag_set(ls->diag, E0101, p, NULL);
                return false;
            }
            switch (b) {
            case (uint8_t)'n': decoded = 0x0Au; break;
            case (uint8_t)'t': decoded = 0x09u; break;
            case (uint8_t)'r': decoded = 0x0Du; break;
            case (uint8_t)'\\': decoded = 0x5Cu; break;
            case (uint8_t)'"': decoded = 0x22u; break;
            case (uint8_t)'0': decoded = 0x00u; break;
            default:
                diag_set(ls->diag, E0104, bs, NULL);
                return false;
            }
            if (declen >= AEGIR_MAX_STRING) {
                diag_set(ls->diag, E0107, open, NULL);
                return false;
            }
            ls->strbuf[declen++] = decoded;
            p++;
            continue;
        }
        if (b < 0x20u || b == 0x7Fu) {
            diag_set(ls->diag, E0101, p, NULL);
            return false;
        }
        if (b < 0x80u) {
            if (declen >= AEGIR_MAX_STRING) {
                diag_set(ls->diag, E0107, open, NULL);
                return false;
            }
            ls->strbuf[declen++] = b;
            p++;
            continue;
        }
        {
            size_t sl = 0;
            if (!utf8_seq_len(data, len, p, &sl)) {
                diag_set(ls->diag, E0101, p, NULL);
                return false;
            }
            if (sl > AEGIR_MAX_STRING - declen) {
                diag_set(ls->diag, E0107, open, NULL);
                return false;
            }
            memcpy(ls->strbuf + declen, data + p, sl);
            declen += sl;
            p += sl;
        }
    }
}

static size_t scan_digit_group(const uint8_t *data, size_t len, size_t p) {
    while (p < len) {
        uint8_t c = data[p];
        if (is_digit(c)) {
            p++;
        } else if (c == (uint8_t)'_' && p + 1 < len &&
                   is_digit(data[p + 1])) {
            p++;
        } else {
            break;
        }
    }
    return p;
}

static bool lex_number(LexState *ls, size_t *pos) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t start = *pos;
    size_t p = scan_digit_group(data, len, start);
    size_t int_end = p;
    bool is_float = false;
    uint64_t value = 0;
    size_t i;

    if (p + 1u < len && data[p] == (uint8_t)'.' &&
        is_digit(data[p + 1])) {
        is_float = true;
        p = scan_digit_group(data, len, p + 1u);
    }
    if (p < len && (data[p] == (uint8_t)'e' || data[p] == (uint8_t)'E')) {
        size_t q = p + 1u;
        if (q < len && (data[q] == (uint8_t)'+' || data[q] == (uint8_t)'-')) {
            q++;
        }
        if (q < len && is_digit(data[q])) {
            is_float = true;
            p = scan_digit_group(data, len, q);
        }
    }
    if (is_float) {
        size_t raw_len = p - start;
        uint8_t *norm = (uint8_t *)arena_alloc(ls->arena, raw_len);
        size_t n = 0;
        for (i = start; i < p; i++) {
            if (data[i] != (uint8_t)'_') {
                norm[n++] = data[i];
            }
        }
        push_token(ls, TK_FLOAT, start, raw_len, 0, norm, n);
        *pos = p;
        return true;
    }
    for (i = start; i < int_end; i++) {
        uint8_t c = data[i];
        if (c == (uint8_t)'_') {
            continue;
        }
        {
            uint64_t digit = (uint64_t)(c - (uint8_t)'0');
            if (value > (UINT64_MAX - digit) / 10u) {
                diag_set(ls->diag, E0106, start, NULL);
                return false;
            }
            value = value * 10u + digit;
        }
    }
    push_token(ls, TK_INT, start, int_end - start, value, NULL, 0);
    *pos = int_end;
    return true;
}

static bool lex_ident_or_keyword(LexState *ls, size_t *pos) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t start = *pos;
    size_t p = *pos;
    size_t n;
    TokenKind kind = TK_IDENT;
    (void)keyword_for;
    while (p < len && is_ident_cont(data[p])) {
        p++;
    }
    n = p - start;
    if (n > AEGIR_MAX_IDENT) {
        diag_set(ls->diag, E0105, start, NULL);
        return false;
    }
    (void)keyword_for(data + start, n, &kind);
    push_token(ls, kind, start, n, 0, NULL, 0);
    *pos = p;
    return true;
}

static bool lex_simple(LexState *ls, size_t *pos) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t p = *pos;
    uint8_t c = data[p];
    uint8_t next = (p + 1 < len) ? data[p + 1] : 0;
    TokenKind kind;
    size_t tlen = 1;

    switch (c) {
    case (uint8_t)'(' : kind = TK_LPAREN; break;
    case (uint8_t)')' : kind = TK_RPAREN; break;
    case (uint8_t)'{' : kind = TK_LBRACE; break;
    case (uint8_t)'}' : kind = TK_RBRACE; break;
    case (uint8_t)'[' : kind = TK_LBRACKET; break;
    case (uint8_t)']' : kind = TK_RBRACKET; break;
    case (uint8_t)';' : kind = TK_SEMI; break;
    case (uint8_t)',' : kind = TK_COMMA; break;
    case (uint8_t)'+' :
        if (next == (uint8_t)'=') { kind = TK_PLUS_ASSIGN; tlen = 2; }
        else { kind = TK_PLUS; }
        break;
    case (uint8_t)'-' :
        if (next == (uint8_t)'>') { kind = TK_ARROW; tlen = 2; }
        else if (next == (uint8_t)'=') { kind = TK_MINUS_ASSIGN; tlen = 2; }
        else { kind = TK_MINUS; }
        break;
    case (uint8_t)'*' :
        if (next == (uint8_t)'=') { kind = TK_STAR_ASSIGN; tlen = 2; }
        else { kind = TK_STAR; }
        break;
    case (uint8_t)'%' :
        if (next == (uint8_t)'=') { kind = TK_PERCENT_ASSIGN; tlen = 2; }
        else { kind = TK_PERCENT; }
        break;
    case (uint8_t)'/' :
        if (next == (uint8_t)'=') { kind = TK_SLASH_ASSIGN; tlen = 2; }
        else { kind = TK_SLASH; }
        break;
    case (uint8_t)'=':
        if (next == (uint8_t)'=') { kind = TK_EQ; tlen = 2; }
        else if (next == (uint8_t)'>') { kind = TK_FATARROW; tlen = 2; }
        else { kind = TK_ASSIGN; }
        break;
    case (uint8_t)'.':
        if (next == (uint8_t)'.') { kind = TK_DOTDOT; tlen = 2; }
        else { kind = TK_DOT; }
        break;
    case (uint8_t)':':
        if (next == (uint8_t)':') { kind = TK_COLONCOLON; tlen = 2; }
        else { kind = TK_COLON; }
        break;
    case (uint8_t)'!':
        if (next == (uint8_t)'=') { kind = TK_NE; tlen = 2; } else { kind = TK_BANG; }
        break;
    case (uint8_t)'~': kind = TK_TILDE; break;
    case (uint8_t)'^':
        if (next == (uint8_t)'=') { kind = TK_CARET_ASSIGN; tlen = 2; }
        else { kind = TK_CARET; }
        break;
    case (uint8_t)'<':
        if (next == (uint8_t)'<' && p + 2 < len &&
            data[p + 2] == (uint8_t)'=') {
            kind = TK_SHL_ASSIGN; tlen = 3;
        } else if (next == (uint8_t)'<') { kind = TK_SHL; tlen = 2; }
        else if (next == (uint8_t)'=') { kind = TK_LE; tlen = 2; }
        else { kind = TK_LT; }
        break;
    case (uint8_t)'>':
        if (next == (uint8_t)'>' && p + 2 < len &&
            data[p + 2] == (uint8_t)'=') {
            kind = TK_SHR_ASSIGN; tlen = 3;
        } else if (next == (uint8_t)'>') { kind = TK_SHR; tlen = 2; }
        else if (next == (uint8_t)'=') { kind = TK_GE; tlen = 2; }
        else { kind = TK_GT; }
        break;
    case (uint8_t)'&':
        if (next == (uint8_t)'&') { kind = TK_ANDAND; tlen = 2; }
        else if (next == (uint8_t)'=') { kind = TK_AMP_ASSIGN; tlen = 2; }
        else { kind = TK_AMP; }
        break;
    case (uint8_t)'|':
        if (next == (uint8_t)'|') { kind = TK_OROR; tlen = 2; }
        else if (next == (uint8_t)'=') { kind = TK_PIPE_ASSIGN; tlen = 2; }
        else { kind = TK_PIPE; }
        break;
    case (uint8_t)'?': kind = TK_QUESTION; break;
    case (uint8_t)'@': kind = TK_AT; break;
    default:
        diag_set(ls->diag, E0101, p, NULL);
        return false;
    }
    push_token(ls, kind, p, tlen, 0, NULL, 0);
    *pos = p + tlen;
    return true;
}

#define AEGIR_MAX_INTERP_DEPTH 256u

static bool lex_interp_string(LexState *ls, size_t *pos, size_t depth);
static bool lex_interp_expr(LexState *ls, size_t *pos, size_t quote,
                            size_t dollar, size_t depth);

static void interp_push_chunk(LexState *ls, size_t start, size_t len,
                              uint64_t final, const uint8_t *data,
                              size_t n) {
    const uint8_t *stored = NULL;
    if (n > 0) {
        uint8_t *storage = (uint8_t *)arena_alloc(ls->arena, n);
        memcpy(storage, data, n);
        stored = storage;
    }
    push_token(ls, TK_ISTRING, start, len, final, stored, n);
}

static bool interp_can_add(LexState *ls, size_t quote, size_t total,
                           size_t declen, size_t add) {
    if (add > AEGIR_MAX_STRING - total - declen) {
        diag_set(ls->diag, E0107, quote, NULL);
        return false;
    }
    return true;
}

static bool lex_interp_string(LexState *ls, size_t *pos, size_t depth) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t dollar = *pos;
    size_t quote = dollar + 1u;
    size_t p = quote + 1u;
    size_t chunk_start = dollar;
    size_t declen = 0;
    size_t total = 0;

    if (depth > AEGIR_MAX_INTERP_DEPTH) {
        diag_set(ls->diag, E0205, dollar, NULL);
        return false;
    }
    for (;;) {
        uint8_t b;
        if (p >= len) {
            diag_set(ls->diag, E0102, quote, NULL);
            return false;
        }
        b = data[p];
        if (b == (uint8_t)'"') {
            interp_push_chunk(ls, chunk_start, (p + 1u) - chunk_start, 1u,
                              ls->strbuf, declen);
            *pos = p + 1u;
            return true;
        }
        if (b == (uint8_t)'\n' || b == (uint8_t)'\r') {
            diag_set(ls->diag, E0102, quote, NULL);
            return false;
        }
        if (b == (uint8_t)'\\') {
            size_t bs = p;
            uint8_t decoded;
            p++;
            if (p >= len) {
                diag_set(ls->diag, E0102, quote, NULL);
                return false;
            }
            b = data[p];
            if (b == (uint8_t)'\n' || b == (uint8_t)'\r') {
                diag_set(ls->diag, E0102, quote, NULL);
                return false;
            }
            if (b == 0) {
                diag_set(ls->diag, E0101, p, NULL);
                return false;
            }
            switch (b) {
            case (uint8_t)'n': decoded = 0x0Au; break;
            case (uint8_t)'t': decoded = 0x09u; break;
            case (uint8_t)'r': decoded = 0x0Du; break;
            case (uint8_t)'\\': decoded = 0x5Cu; break;
            case (uint8_t)'"': decoded = 0x22u; break;
            case (uint8_t)'0': decoded = 0x00u; break;
            default:
                diag_set(ls->diag, E0104, bs, NULL);
                return false;
            }
            if (!interp_can_add(ls, quote, total, declen, 1u)) {
                return false;
            }
            ls->strbuf[declen++] = decoded;
            p++;
            continue;
        }
        if (b == (uint8_t)'{') {
            if (p + 1u < len && data[p + 1u] == (uint8_t)'{') {
                if (!interp_can_add(ls, quote, total, declen, 1u)) {
                    return false;
                }
                ls->strbuf[declen++] = (uint8_t)'{';
                p += 2u;
                continue;
            }
            interp_push_chunk(ls, chunk_start, p - chunk_start, 0u, ls->strbuf,
                              declen);
            total += declen;
            push_token(ls, TK_LBRACE, p, 1u, 0, NULL, 0);
            p++;
            if (!lex_interp_expr(ls, &p, quote, dollar, depth)) {
                return false;
            }
            chunk_start = p;
            declen = 0;
            continue;
        }
        if (b == (uint8_t)'}') {
            if (p + 1u < len && data[p + 1u] == (uint8_t)'}') {
                if (!interp_can_add(ls, quote, total, declen, 1u)) {
                    return false;
                }
                ls->strbuf[declen++] = (uint8_t)'}';
                p += 2u;
                continue;
            }
            diag_set(ls->diag, E0101, p,
                     "single '}' in interpolated string; use '}}'");
            return false;
        }
        if (b < 0x20u || b == 0x7Fu) {
            diag_set(ls->diag, E0101, p, NULL);
            return false;
        }
        if (b < 0x80u) {
            if (!interp_can_add(ls, quote, total, declen, 1u)) {
                return false;
            }
            ls->strbuf[declen++] = b;
            p++;
            continue;
        }
        {
            size_t sl = 0;
            if (!utf8_seq_len(data, len, p, &sl)) {
                diag_set(ls->diag, E0101, p, NULL);
                return false;
            }
            if (!interp_can_add(ls, quote, total, declen, sl)) {
                return false;
            }
            memcpy(ls->strbuf + declen, data + p, sl);
            declen += sl;
            p += sl;
        }
    }
}

static bool lex_interp_expr(LexState *ls, size_t *pos, size_t quote,
                            size_t dollar, size_t depth) {
    const uint8_t *data = ls->src->data;
    size_t len = ls->src->len;
    size_t p = *pos;
    size_t brace_depth = 0;
    (void)dollar;
    while (p < len) {
        uint8_t b = data[p];
        if (b == (uint8_t)' ' || b == (uint8_t)'\t' ||
            b == (uint8_t)'\n' || b == (uint8_t)'\r') {
            p++;
            continue;
        }
        if (b == (uint8_t)'/' && p + 1u < len) {
            if (data[p + 1u] == (uint8_t)'/') {
                if (!lex_line_comment(ls, &p)) {
                    return false;
                }
                continue;
            }
            if (data[p + 1u] == (uint8_t)'*') {
                if (!lex_block_comment(ls, &p)) {
                    return false;
                }
                continue;
            }
        }
        if (b == (uint8_t)':' && brace_depth == 0 &&
            !(p + 1u < len && data[p + 1u] == (uint8_t)':')) {
            size_t colon = p;
            size_t q = p + 1u;
            while (q < len && data[q] != (uint8_t)'}') {
                uint8_t sb = data[q];
                if (sb < 0x21u || sb > 0x7Eu ||
                    sb == (uint8_t)'"' || sb == (uint8_t)'\\' ||
                    sb == (uint8_t)'{') {
                    diag_set(ls->diag, E0101, q, NULL);
                    return false;
                }
                q++;
            }
            if (q >= len) {
                diag_set(ls->diag, E0102, quote, NULL);
                return false;
            }
            {
                size_t n = q - (colon + 1u);
                const uint8_t *stored = NULL;
                if (n > 0) {
                    uint8_t *storage = (uint8_t *)arena_alloc(ls->arena, n);
                    memcpy(storage, data + colon + 1u, n);
                    stored = storage;
                }
                push_token(ls, TK_FMT, colon, 1u + n, 0, stored, n);
            }
            p = q;
            continue;
        }
        if (b == (uint8_t)'}') {
            if (brace_depth == 0) {
                push_token(ls, TK_RBRACE, p, 1u, 0, NULL, 0);
                p++;
                *pos = p;
                return true;
            }
            brace_depth--;
            push_token(ls, TK_RBRACE, p, 1u, 0, NULL, 0);
            p++;
            continue;
        }
        if (b == (uint8_t)'{') {
            brace_depth++;
            push_token(ls, TK_LBRACE, p, 1u, 0, NULL, 0);
            p++;
            continue;
        }
        if (b == (uint8_t)'$' && p + 1u < len &&
            data[p + 1u] == (uint8_t)'"') {
            if (!lex_interp_string(ls, &p, depth + 1u)) {
                return false;
            }
            continue;
        }
        if (b == (uint8_t)'"') {
            if (!lex_string(ls, &p)) {
                return false;
            }
            continue;
        }
        if (is_digit(b)) {
            if (!lex_number(ls, &p)) {
                return false;
            }
            continue;
        }
        if (is_ident_start(b)) {
            if (!lex_ident_or_keyword(ls, &p)) {
                return false;
            }
            continue;
        }
        if (!lex_simple(ls, &p)) {
            return false;
        }
    }
    diag_set(ls->diag, E0102, quote, NULL);
    return false;
}

bool lex_source_ex(const SourceFile *src, Arena *arena, TokenList *out, Diag *diag,
                   size_t base_offset) {
    LexState ls;
    size_t pos = src->content_start;
    bool ok = false;

    memset(out, 0, sizeof(*out));
    ls.src = src;
    ls.arena = arena;
    ls.diag = diag;
    ls.out = out;
    ls.base = base_offset;
    ls.strbuf = (uint8_t *)xmalloc_or_fatal(AEGIR_STRING_BUF);

    while (pos < src->len) {
        uint8_t c = src->data[pos];
        if (c == (uint8_t)' ' || c == (uint8_t)'\t' || c == (uint8_t)'\n' ||
            c == (uint8_t)'\r') {
            pos++;
            continue;
        }
        if (c == (uint8_t)'/' && pos + 1 < src->len) {
            uint8_t next = src->data[pos + 1];
            if (next == (uint8_t)'/') {
                if (!lex_line_comment(&ls, &pos)) {
                    goto done;
                }
                continue;
            }
            if (next == (uint8_t)'*') {
                if (!lex_block_comment(&ls, &pos)) {
                    goto done;
                }
                continue;
            }
        }
        if (is_digit(c)) {
            if (!lex_number(&ls, &pos)) {
                goto done;
            }
            continue;
        }
        if (is_ident_start(c)) {
            if (!lex_ident_or_keyword(&ls, &pos)) {
                goto done;
            }
            continue;
        }
        if (c == (uint8_t)'"') {
            if (!lex_string(&ls, &pos)) {
                goto done;
            }
            continue;
        }
        if (c == (uint8_t)'$' && pos + 1u < src->len &&
            src->data[pos + 1u] == (uint8_t)'"') {
            if (!lex_interp_string(&ls, &pos, 0)) {
                goto done;
            }
            continue;
        }
        if (!lex_simple(&ls, &pos)) {
            goto done;
        }
    }
    push_token(&ls, TK_EOF, src->len, 0, 0, NULL, 0);
    ok = true;

done:
    free(ls.strbuf);
    return ok;
}

bool lex_source(const SourceFile *src, Arena *arena, TokenList *out, Diag *diag) {
    return lex_source_ex(src, arena, out, diag, 0);
}

void token_list_free(TokenList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}
