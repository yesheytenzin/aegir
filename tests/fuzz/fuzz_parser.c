#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/source.h"
#include "lexer/lexer.h"
#include "parser/parser.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    SourceFile src;
    Arena arena;
    TokenList tokens;
    Diag diag;
    Program *prog = NULL;
    uint8_t *copy;
    if (size > 65536u) {
        return 0;
    }
    copy = (uint8_t *)malloc(size == 0 ? 1u : size);
    if (copy == NULL) {
        return 0;
    }
    if (size > 0) {
        memcpy(copy, data, size);
    }
    source_init_take(&src, copy, size);
    arena_init(&arena);
    memset(&tokens, 0, sizeof(tokens));
    diag_clear(&diag);
    if (lex_source(&src, &arena, &tokens, &diag)) {
        (void)parse_source(&src, &tokens, &arena, &diag, &prog);
    }
    token_list_free(&tokens);
    arena_destroy(&arena);
    source_destroy(&src);
    return 0;
}
