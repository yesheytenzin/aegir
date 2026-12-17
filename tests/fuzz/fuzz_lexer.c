#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/arena.h"
#include "common/diag.h"
#include "common/source.h"
#include "lexer/lexer.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    SourceFile src;
    Arena arena;
    TokenList tokens;
    Diag diag;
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
    (void)lex_source(&src, &arena, &tokens, &diag);
    token_list_free(&tokens);
    arena_destroy(&arena);
    source_destroy(&src);
    return 0;
}
