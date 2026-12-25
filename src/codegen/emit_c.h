#ifndef AEGIR_CODEGEN_EMIT_C_H
#define AEGIR_CODEGEN_EMIT_C_H

#include <stdbool.h>
#include <stddef.h>

#include "ir/bytecode.h"

typedef struct EmitCOptions {
    bool emit_line_comments;
    bool trap_frames; /* emit rt_frame_enter/leave and rt_set_loc calls */
    const char *source_path; /* source path used in #line and trap frames */
    /* Optional per-function definition mask for one part of a split program.
     * Owned functions use external linkage, other functions the part uses are
     * declared extern, and only the entry part defines main and globals. */
    const bool *emit_defs;
    bool emit_main;
    bool define_globals;
    /* With emit_defs, the functions used outside the part that owns them. The
     * others stay static. NULL treats every function as shared. */
    const bool *shared;
    bool copy_small; /* private copies of small functions from other parts */
} EmitCOptions;

/* Emit deterministic plain C11 for a verified bytecode module. Returns false
 * with *err set (static message) on internal failure/unsupported IR. The caller
 * owns *out_data (free with free()). */
bool emit_c_module(const BcModule *mod, const EmitCOptions *opts,
                   char **out_data, size_t *out_len, const char **err);

/* Emit a C header declaring exported extern "C" functions and @repr(c)
 * struct types. The caller owns *out_data (free with free()). */
bool emit_c_header(const Program *prog, const BcModule *mod,
                   char **out_data, size_t *out_len, const char **err);

/* Stable textual IR/bytecode disassembler used by `aegir build --emit=ir` and
 * golden tests. Returns false with *err on allocation failure. */
bool bc_format_ir(const BcModule *mod, char **out_data, size_t *out_len,
                  const char **err);

#endif
