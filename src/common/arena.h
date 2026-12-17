#ifndef AEGIR_COMMON_ARENA_H
#define AEGIR_COMMON_ARENA_H

#include <stddef.h>

typedef struct ArenaChunk ArenaChunk;

typedef struct Arena {
    ArenaChunk *head;
} Arena;

void arena_init(Arena *arena);
void arena_destroy(Arena *arena);

/* All allocations are zero-initialized and suitably aligned (max_align_t).
 * arena_alloc / arena_grow never return NULL on failure: they report E0000 and
 * exit(1).  Size overflow is also an internal error. */
void *arena_alloc(Arena *arena, size_t size);
void *arena_grow(Arena *arena, const void *old_items, size_t old_count,
                 size_t new_count, size_t elem_size);

#endif
