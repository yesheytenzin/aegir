#include "common/source.h"

#include <stdlib.h>
#include <string.h>

#include "common/util.h"
#include "common/diag.h"
#include "common/util.h"

void source_init_take(SourceFile *src, uint8_t *data, size_t len) {
    size_t content_start = 0;
    size_t count = 1;
    size_t off;
    size_t bytes = 0;
    size_t *starts;
    if (len >= 3 && data != NULL && data[0] == 0xEF && data[1] == 0xBB &&
        data[2] == 0xBF) {
        content_start = 3;
    }
    src->data = data;
    src->len = len;
    src->content_start = content_start;
    src->line_starts = NULL;
    src->line_count = 0;
    src->line_cap = 0;
    off = content_start;
    while (off < len) {
        const uint8_t *nl = (const uint8_t *)memchr(data + off, '\n',
                                                    len - off);
        if (nl == NULL) {
            break;
        }
        count++;
        off = (size_t)(nl - data) + 1u;
    }
    if (util_mul_overflow(count, sizeof(size_t), &bytes)) {
        internal_error_fatal("allocation size overflow");
    }
    starts = (size_t *)xmalloc_or_fatal(bytes);
    starts[0] = content_start;
    {
        size_t idx = 1;
        off = content_start;
        while (off < len) {
            const uint8_t *nl = (const uint8_t *)memchr(data + off, '\n',
                                                        len - off);
            if (nl == NULL) {
                break;
            }
            off = (size_t)(nl - data) + 1u;
            starts[idx++] = off;
        }
    }
    src->line_starts = starts;
    src->line_count = count;
    src->line_cap = count;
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
    if (src->line_count == 0 || src->line_starts == NULL) {
        *out_line = 1;
        *out_col = 1;
        return;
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
    if (src->line_count == 0 || src->line_starts == NULL) {
        *out_start = 0;
        *out_end = 0;
        return;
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

void source_map_init(SourceMap *map) {
    memset(map, 0, sizeof(*map));
}

void source_map_destroy(SourceMap *map) {
    size_t i;
    for (i = 0; i < map->nmods; i++) {
        free(map->mods[i].path);
    }
    free(map->mods);
    if (map->owns_virtual && map->virtual_src != NULL) {
        source_destroy(map->virtual_src);
        free(map->virtual_src);
    }
    memset(map, 0, sizeof(*map));
}

bool source_map_add_source(SourceMap *map, const char *path,
                           const SourceFile *src, size_t *out_base) {
    size_t base = 0;
    size_t i;
    char *copy;
    if (map->nmods == map->cap) {
        size_t new_cap = map->cap == 0 ? 8 : map->cap * 2;
        SourceModule *tmp = (SourceModule *)realloc(
            map->mods, new_cap * sizeof(SourceModule));
        if (tmp == NULL) {
            return false;
        }
        map->mods = tmp;
        map->cap = new_cap;
    }
    for (i = 0; i < map->nmods; i++) {
        base += map->mods[i].src->len;
    }
    copy = (char *)malloc(strlen(path) + 1u);
    if (copy == NULL) {
        return false;
    }
    memcpy(copy, path, strlen(path) + 1u);
    map->mods[map->nmods].path = copy;
    map->mods[map->nmods].src = src;
    map->mods[map->nmods].base = base;
    map->nmods++;
    if (out_base != NULL) {
        *out_base = base;
    }
    return true;
}

bool source_map_finalize(SourceMap *map, SourceFile **out_virtual) {
    size_t total = source_map_total_len(map);
    uint8_t *buf = (uint8_t *)malloc(total == 0 ? 1u : total);
    size_t off = 0;
    size_t i;
    SourceFile *vs;
    if (buf == NULL) {
        return false;
    }
    for (i = 0; i < map->nmods; i++) {
        const SourceFile *src = map->mods[i].src;
        if (src->len > 0) {
            memcpy(buf + off, src->data, src->len);
        }
        off += src->len;
    }
    vs = (SourceFile *)calloc(1, sizeof(SourceFile));
    if (vs == NULL) {
        free(buf);
        return false;
    }
    source_init_take(vs, buf, total);
    if (map->owns_virtual && map->virtual_src != NULL) {
        source_destroy(map->virtual_src);
        free(map->virtual_src);
    }
    map->virtual_src = vs;
    map->owns_virtual = true;
    if (out_virtual != NULL) {
        *out_virtual = vs;
    }
    return true;
}

bool source_map_lookup(const SourceMap *map, size_t offset,
                       size_t *out_line, size_t *out_col,
                       const SourceModule **out_mod) {
    size_t i;
    if (map == NULL || map->nmods == 0) {
        return false;
    }
    for (i = 0; i < map->nmods; i++) {
        const SourceModule *m = &map->mods[i];
        if (offset >= m->base && offset <= m->base + m->src->len) {
            size_t local = offset - m->base;
            /* Prefer the module whose range actually contains the byte; at
             * boundaries a later module starts at this offset. */
            if (offset < m->base + m->src->len ||
                i + 1 == map->nmods) {
                if (out_line != NULL || out_col != NULL) {
                    size_t line = 1;
                    size_t col = 1;
                    source_position(m->src, local, &line, &col);
                    if (out_line != NULL) {
                        *out_line = line;
                    }
                    if (out_col != NULL) {
                        *out_col = col;
                    }
                }
                if (out_mod != NULL) {
                    *out_mod = m;
                }
                return true;
            }
        }
    }
    /* EOF-like offsets: map to the last module's end. */
    {
        const SourceModule *m = &map->mods[map->nmods - 1];
        if (out_line != NULL || out_col != NULL) {
            size_t line = 1;
            size_t col = 1;
            source_position(m->src, m->src->len, &line, &col);
            if (out_line != NULL) {
                *out_line = line;
            }
            if (out_col != NULL) {
                *out_col = col;
            }
        }
        if (out_mod != NULL) {
            *out_mod = m;
        }
        return true;
    }
}

size_t source_map_total_len(const SourceMap *map) {
    size_t total = 0;
    size_t i;
    for (i = 0; i < map->nmods; i++) {
        total += map->mods[i].src->len;
    }
    return total;
}
