#ifndef AEGIR_LEXER_LEXER_H
#define AEGIR_LEXER_LEXER_H

#include <stdbool.h>
#include <stddef.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/source.h"
#include "lexer/token.h"

typedef struct TokenList {
    Token *items;
    size_t count;
    size_t cap;
} TokenList;

void token_list_free(TokenList *list);

/* Lex the entire source. On success appends a trailing TK_EOF token (offset ==
 * src->len) and returns true. On the first lexical error sets diag and returns
 * false; the caller must still free list with token_list_free. */
bool lex_source(const SourceFile *src, Arena *arena, TokenList *out, Diag *diag);
bool lex_source_ex(const SourceFile *src, Arena *arena, TokenList *out, Diag *diag,
                   size_t base_offset);

#endif
