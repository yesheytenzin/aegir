#include "common/arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "common/diag.h"
#include "common/util.h"

/* Chunks grow geometrically from MIN to MAX so that small compilations stay
 * small and large ones need few system calls. Chunk memory is zero when it is
 * handed out: fresh pages already are, so allocations are not cleared again. */
#define ARENA_MIN_CHUNK ((size_t)64u * 1024u)
#define ARENA_MAX_CHUNK ((size_t)8u * 1024u * 1024u)
#define ARENA_HUGE_PAGE ((size_t)2u * 1024u * 1024u)

struct ArenaChunk {
    ArenaChunk *next;
    size_t used;
    size_t cap;
    size_t mapped; /* mapping length, or 0 for a heap chunk */
    max_align_t align_holder;
    unsigned char data[];
};

static size_t align_up(size_t n) {
    size_t a = AEGIR_ALIGNOF(max_align_t);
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
        if (c->mapped != 0) {
            (void)munmap(c, c->mapped);
        } else {
            free(c);
        }
        c = next;
    }
    arena->head = NULL;
}

/* A zeroed chunk with room for at least `cap` bytes. */
static ArenaChunk *chunk_new(size_t cap) {
    size_t total = 0;
    ArenaChunk *c;
    if (util_add_overflow(sizeof(ArenaChunk), cap, &total)) {
        internal_error_fatal("allocation size overflow");
    }
    if (total >= ARENA_HUGE_PAGE &&
        total <= SIZE_MAX - ARENA_HUGE_PAGE) {
        void *map;
        total = (total + ARENA_HUGE_PAGE - 1u) & ~(ARENA_HUGE_PAGE - 1u);
        map = mmap(NULL, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (map != MAP_FAILED) {
#ifdef MADV_HUGEPAGE
            (void)madvise(map, total, MADV_HUGEPAGE);
#endif
            c = (ArenaChunk *)map;
            c->mapped = total;
            c->cap = total - sizeof(ArenaChunk);
            return c;
        }
    }
    c = (ArenaChunk *)calloc(1u, total);
    if (c == NULL) {
        internal_error_fatal("out of memory");
    }
    c->cap = cap;
    return c;
}

void *arena_alloc(Arena *arena, size_t size) {
    size_t aligned;
    size_t cap;
    ArenaChunk *c;
    if (size > SIZE_MAX - AEGIR_ALIGNOF(max_align_t)) {
        internal_error_fatal("allocation size overflow");
    }
    aligned = align_up(size);
    if (aligned == 0) {
        aligned = AEGIR_ALIGNOF(max_align_t);
    }
    c = arena->head;
    if (c != NULL && c->cap - c->used >= aligned) {
        void *p = c->data + c->used;
        c->used += aligned;
        return p;
    }
    cap = c == NULL ? ARENA_MIN_CHUNK : c->cap * 2u;
    if (cap > ARENA_MAX_CHUNK) {
        cap = ARENA_MAX_CHUNK;
    }
    if (c != NULL && aligned > cap / 4u) {
        /* A large block gets its own chunk behind the current one, which
         * keeps serving small allocations. */
        ArenaChunk *big = chunk_new(aligned);
        big->used = aligned;
        big->next = c->next;
        c->next = big;
        return big->data;
    }
    c = chunk_new(aligned > cap ? aligned : cap);
    c->next = arena->head;
    c->used = aligned;
    arena->head = c;
    return c->data;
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
