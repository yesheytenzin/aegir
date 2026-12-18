#ifndef AEGIR_COMMON_SOURCE_H
#define AEGIR_COMMON_SOURCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Span {
    size_t offset;
    size_t len;
} Span;

/* Owns the raw source bytes and the line-start table.  If the file begins with
 * a UTF-8 BOM, content_start is 3 and line 1 starts at byte 3 (the BOM is not
 * part of any line or token). */
typedef struct SourceFile {
    uint8_t *data;
    size_t len;
    size_t content_start;
    size_t *line_starts;
    size_t line_count;
    size_t line_cap;
} SourceFile;

/* Takes ownership of data (allocated with malloc/xmalloc). Builds line table. */
void source_init_take(SourceFile *src, uint8_t *data, size_t len);
void source_destroy(SourceFile *src);

/* 1-based line and byte column for an absolute byte offset. */
void source_position(const SourceFile *src, size_t offset, size_t *out_line,
                     size_t *out_col);

/* Display bounds of a 1-based line, excluding LF and a trailing CR. */
void source_line_bounds(const SourceFile *src, size_t line, size_t *out_start,
                        size_t *out_end);

size_t source_line1_offset(const SourceFile *src);

/* Multi-module source context: each loaded module owns its SourceFile; token
 * and AST byte offsets are shifted by a disjoint base so diagnostics and
 * contracts can map an offset back to its module. A concatenated virtual
 * SourceFile (same offsets) is used for span text extraction. */
typedef struct SourceModule {
    char *path;             /* display path (owned by source map) */
    const SourceFile *src;  /* borrowed; owned by the compilation */
    size_t base;            /* global offset base for this module */
} SourceModule;

typedef struct SourceMap {
    SourceModule *mods;
    size_t nmods;
    size_t cap;
    SourceFile *virtual_src; /* owned; data is concatenation */
    bool owns_virtual;
} SourceMap;

void source_map_init(SourceMap *map);
void source_map_destroy(SourceMap *map);
bool source_map_add_source(SourceMap *map, const char *path,
                           const SourceFile *src, size_t *out_base);
bool source_map_finalize(SourceMap *map, SourceFile **out_virtual);
/* Map a global offset to its module; when found sets out_mod (may be NULL)
 * and computes line/col in the module's own SourceFile. */
bool source_map_lookup(const SourceMap *map, size_t offset,
                       size_t *out_line, size_t *out_col,
                       const SourceModule **out_mod);
/* Total offset base after the last module (for EOF checks). */
size_t source_map_total_len(const SourceMap *map);

#endif
