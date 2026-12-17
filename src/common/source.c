#include "common/source.h"

#include <stdlib.h>
#include <string.h>

#include "common/util.h"
#include "common/diag.h"

static void push_line_start(SourceFile *src, size_t off) {
    if (src->line_count == src->line_cap) {
        size_t new_cap = src->line_cap == 0 ? 64 : src->line_cap * 2;
        size_t bytes = 0;
        if (new_cap < src->line_cap || util_mul_overflow(new_cap, sizeof(size_t), &bytes)) {
            internal_error_fatal("allocation size overflow");
        }
        src->line_starts = (size_t *)xrealloc_or_fatal(src->line_starts, bytes);
        src->line_cap = new_cap;
    }
    src->line_starts[src->line_count++] = off;
}

void source_init_take(SourceFile *src, uint8_t *data, size_t len) {
    size_t i;
    src->data = data;
    src->len = len;
    src->line_starts = NULL;
    src->line_count = 0;
    src->line_cap = 0;
    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        src->content_start = 3;
    } else {
        src->content_start = 0;
    }
    push_line_start(src, src->content_start);
    for (i = src->content_start; i < len; i++) {
        if (data[i] == 0x0A) {
            push_line_start(src, i + 1);
        }
    }
}

void source_destroy(SourceFile *src) {
    free(src->data);
    free(src->line_starts);
    src->data = NULL;
    src->len = 0;
    src->line_starts = NULL;
    src->line_count = 0;
    src->line_cap = 0;
    src->content_start = 0;
}

void source_position(const SourceFile *src, size_t offset, size_t *out_line,
                     size_t *out_col) {
    size_t lo;
    size_t hi;
    size_t idx;
    if (offset > src->len) {
        offset = src->len;
    }
    if (offset < src->content_start) {
        offset = src->content_start;
    }
    lo = 0;
    hi = src->line_count;
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (src->line_starts[mid] <= offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    idx = lo;
    *out_line = idx + 1;
    *out_col = offset - src->line_starts[idx] + 1;
}

void source_line_bounds(const SourceFile *src, size_t line, size_t *out_start,
                        size_t *out_end) {
    size_t idx;
    size_t start;
    size_t end;
    if (line == 0) {
        line = 1;
    }
    if (line > src->line_count) {
        line = src->line_count;
    }
    idx = line - 1;
    start = src->line_starts[idx];
    if (idx + 1 < src->line_count) {
        end = src->line_starts[idx + 1] - 1; /* position of LF */
    } else {
        end = src->len;
    }
    if (end > src->len) {
        end = src->len;
    }
    if (end > start && src->data[end - 1] == 0x0D) {
        end--;
    }
    *out_start = start;
    *out_end = end;
}

size_t source_line1_offset(const SourceFile *src) {
    return src->content_start;
}
