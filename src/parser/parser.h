#ifndef AEGIR_PARSER_PARSER_H
#define AEGIR_PARSER_PARSER_H

#include <stdbool.h>

#include "ast/ast.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/source.h"
#include "lexer/lexer.h"

/* Parse a complete token stream. On success stores an arena-allocated Program
 * in *out and returns true. On the first syntax error sets diag and returns
 * false. */
bool parse_source(const SourceFile *src, const TokenList *tokens, Arena *arena,
                  Diag *diag, Program **out);

#endif
