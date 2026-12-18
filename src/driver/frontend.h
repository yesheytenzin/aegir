#ifndef AEGIR_DRIVER_FRONTEND_H
#define AEGIR_DRIVER_FRONTEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ast/ast.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/source.h"
#include "lexer/lexer.h"

typedef struct AegirExtraModule {
    char *path;
    SourceFile src;
    TokenList tokens;
    size_t base;
} AegirExtraModule;

typedef struct AegirLoadedModule {
    char *display_path;
    char *canon;
    SourceFile *src;
    TokenList *tokens;
    size_t base;
    size_t imp_start;
    size_t imp_end;
    int state;
    bool is_entry;
} AegirLoadedModule;

typedef struct AegirCompile {
    SourceFile src;
    Arena arena;
    TokenList tokens;
    Program *prog;
    uint8_t *data;
    AegirExtraModule **extras;
    size_t nextras;
    size_t extras_cap;
    AegirLoadedModule *mods;
    size_t nmods;
    size_t mods_cap;
    SourceMap map;
    SourceFile *vsrc;
    const SourceModule *diag_mod;
    double lex_ms;
    double parse_ms;
    char *entry_path_owned;
    char *stdlib_dir_cache;
    char *entry_dir_cache;
    bool checked;
} AegirCompile;

void aegir_compile_init(AegirCompile *c);
void aegir_compile_destroy(AegirCompile *c);

/* Register additional dependency search roots (package manager). Roots are
 * borrowed and must outlive compilations. */
void aegir_set_dependency_roots(const char *const *roots, size_t n);
void aegir_set_stdlib_root(const char *root);

/* Load, lex, parse and import-resolve a file. Returns 0 on success, 1 on a
 * source diagnostic (diag set with global offset and c->diag_mod when needed),
 * 2 on I/O/usage failure (out_errno set; entry too large returns 1 with E0205).
 * with_prelude auto-imports stdlib/prelude.agr when available. */
int aegir_compile_load_path(const char *path, AegirCompile *out, Diag *diag,
                            int *out_errno, bool with_prelude);

/* Same but for an in-memory buffer (LSP/unsaved editor buffers). Imports are
 * resolved relative to display_path's directory and the stdlib. */
int aegir_compile_load_text(const char *display_path, const uint8_t *data,
                            size_t len, AegirCompile *out, Diag *diag,
                            int *out_errno, bool with_prelude);

/* Run semantic analysis on a loaded compilation. Returns 0 ok, 1 diagnostic.
 * aegir_compile_check_library does not require a `main` function. */
int aegir_compile_check(AegirCompile *c, Diag *diag);
int aegir_compile_check_library(AegirCompile *c, Diag *diag);

/* Render a diagnostic at a global offset through the source map. */
void aegir_compile_render_diag(const AegirCompile *c, const char *entry_path,
                               const Diag *diag, bool json);

/* Map a global offset to display path and line/col. Returns false when no
 * module contains the offset. */
bool aegir_compile_locate(const AegirCompile *c, size_t offset,
                          const char **out_path, size_t *out_line,
                          size_t *out_col, size_t *out_local_offset);

#endif
