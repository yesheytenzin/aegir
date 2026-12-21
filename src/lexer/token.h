#ifndef AEGIR_LEXER_TOKEN_H
#define AEGIR_LEXER_TOKEN_H

#include <stddef.h>
#include <stdint.h>

#include "common/source.h"

typedef enum TokenKind {
    TK_EOF = 0,
    TK_IDENT,
    TK_INT,
    TK_FLOAT,
    TK_STRING,
    TK_ISTRING,
    TK_FMT,
    TK_KW_VOID,
    TK_KW_BOOL,
    TK_KW_I32,
    TK_KW_I64,
    TK_KW_U32,
    TK_KW_U64,
    TK_KW_F32,
    TK_KW_F64,
    TK_KW_STR,
    TK_KW_TRUE,
    TK_KW_FALSE,
    TK_KW_IF,
    TK_KW_ELSE,
    TK_KW_WHILE,
    TK_KW_LOOP,
    TK_KW_DO,
    TK_KW_DEFER,
    TK_KW_GOTO,
    TK_KW_RETURN,
    TK_KW_BREAK,
    TK_KW_CONTINUE,
    TK_KW_STRUCT,
    TK_KW_ENUM,
    TK_KW_MATCH,
    TK_KW_MUT,
    TK_KW_AS,
    TK_KW_EXTERN,
    TK_KW_SPAWN,
    TK_KW_CHAN,
    TK_KW_MUTEX,
    TK_KW_ATOMIC,
    TK_KW_REQUIRES,
    TK_KW_ENSURES,
    TK_KW_INVARIANT,
    TK_KW_DECREASES,
    TK_KW_IMPORT,
    TK_KW_FOR,
    TK_KW_DROP,
    TK_KW_UNCHECKED,
    TK_KW_CONST,
    TK_KW_GLOBAL,
    TK_KW_TRAIT,
    TK_KW_IMPL,
    TK_KW_FN,
    TK_KW_THROW,
    TK_KW_TRY,
    TK_KW_CATCH,
    TK_ARROW,
    TK_KW_PUB,
    TK_KW_SELECT,
    TK_KW_SCOPE,
    TK_KW_ASYNC,
    TK_LPAREN,
    TK_RPAREN,
    TK_LBRACE,
    TK_RBRACE,
    TK_LBRACKET,
    TK_RBRACKET,
    TK_SEMI,
    TK_COMMA,
    TK_ASSIGN,
    TK_PLUS_ASSIGN,
    TK_MINUS_ASSIGN,
    TK_STAR_ASSIGN,
    TK_SLASH_ASSIGN,
    TK_PERCENT_ASSIGN,
    TK_AMP_ASSIGN,
    TK_PIPE_ASSIGN,
    TK_CARET_ASSIGN,
    TK_SHL_ASSIGN,
    TK_SHR_ASSIGN,
    TK_PLUS,
    TK_MINUS,
    TK_STAR,
    TK_SLASH,
    TK_PERCENT,
    TK_BANG,
    TK_TILDE,
    TK_PIPE,
    TK_CARET,
    TK_SHL,
    TK_SHR,
    TK_EQ,
    TK_NE,
    TK_LT,
    TK_LE,
    TK_GT,
    TK_GE,
    TK_ANDAND,
    TK_OROR,
    TK_AMP,
    TK_DOT,
    TK_DOTDOT,
    TK_COLON,
    TK_COLONCOLON,
    TK_FATARROW,
    TK_QUESTION,
    TK_AT
} TokenKind;

typedef struct Token {
    TokenKind kind;
    Span span;
    uint64_t int_value;    /* TK_INT magnitude 0..2^64-1 */
    /* TK_STRING/TK_ISTRING decoded bytes, or TK_FLOAT normalized decimal text
     * (underscores removed); arena-allocated, may be NULL when len is 0.
     * For TK_ISTRING, int_value is 1 for the final literal chunk (closed by
     * `"`) and 0 for a chunk followed by a `{` interpolation placeholder.
     * For TK_FMT, str_data holds the raw format-specifier bytes after `:` and
     * the span starts at the `:` byte. */
    const uint8_t *str_data;
    size_t str_len;
} Token;

#endif
