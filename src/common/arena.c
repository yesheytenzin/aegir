#include "common/arena.h"

#include <stdalign.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/diag.h"
#include "common/util.h"

struct ArenaChunk {
    ArenaChunk *next;
    size_t used;
    size_t cap;
    max_align_t align_holder;
    unsigned char data[];
};

static size_t align_up(size_t n) {
    size_t a = alignof(max_align_t);
    size_t rem;
    if (a == 0) {
        return n;
    }
    rem = n % a;
    if (rem == 0) {
        return n;
    }
    if (n > SIZE_MAX - (a - rem)) {
        internal_error_fatal("allocation size overflow");
    }
    return n + (a - rem);
}

void arena_init(Arena *arena) {
    arena->head = NULL;
}

void arena_destroy(Arena *arena) {
    ArenaChunk *c = arena->head;
    while (c != NULL) {
        ArenaChunk *next = c->next;
        free(c);
        c = next;
    }
    arena->head = NULL;
}

void *arena_alloc(Arena *arena, size_t size) {
    size_t aligned;
    ArenaChunk *c;
    if (size > SIZE_MAX - alignof(max_align_t)) {
        internal_error_fatal("allocation size overflow");
    }
    aligned = align_up(size);
    if (aligned == 0) {
        aligned = alignof(max_align_t);
    }
    c = arena->head;
    if (c != NULL && c->cap - c->used >= aligned) {
        size_t offset = c->used;
        c->used += aligned;
        memset(c->data + offset, 0, aligned);
        return c->data + offset;
    }
    {
        const size_t min_chunk = (size_t)64u * 1024u;
        size_t cap = aligned > min_chunk ? aligned : min_chunk;
        size_t total = 0;
        if (util_add_overflow(sizeof(ArenaChunk), cap, &total)) {
            internal_error_fatal("allocation size overflow");
        }
        c = (ArenaChunk *)malloc(total);
        if (c == NULL) {
            internal_error_fatal("out of memory");
        }
        c->next = arena->head;
        c->used = aligned;
        c->cap = cap;
        arena->head = c;
        memset(c->data, 0, aligned);
        return c->data;
    }
}

void *arena_grow(Arena *arena, const void *old_items, size_t old_count,
                 size_t new_count, size_t elem_size) {
    size_t total = 0;
    void *fresh;
    if (new_count < old_count) {
        internal_error_fatal("invalid arena grow");
    }
    if (util_mul_overflow(new_count, elem_size, &total)) {
        internal_error_fatal("allocation size overflow");
    }
    if (total == 0) {
        total = 1;
    }
    fresh = arena_alloc(arena, total);
    if (old_items != NULL && old_count > 0) {
        size_t old_bytes = 0;
        if (util_mul_overflow(old_count, elem_size, &old_bytes)) {
            internal_error_fatal("allocation size overflow");
        }
        memcpy(fresh, old_items, old_bytes);
    }
    return fresh;
}
